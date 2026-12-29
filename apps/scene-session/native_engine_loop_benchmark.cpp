#include "encounter_scene.hpp"
#include "../native-encounter/encounter_combat_api.hpp"
#include "../native-encounter/encounter_profile.hpp"
#include "../../renderer/scenes/engine_loop_benchmark.hpp"
#include <QCoreApplication>
#include <QGuiApplication>
#include <QOpenGLContext>
#include <QOpenGLFunctions_3_3_Core>
#include <QOpenGLShaderProgram>
#include <QOpenGLVersionFunctionsFactory>
#include <QSurfaceFormat>
#include <QWindow>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <unistd.h>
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
  std::optional<unsigned> stitchedRegionId{};
  bool isCampaignMission = false;
  bool pe32DualOwnerBrain = false;
};

encounter::RealmBattleRequest buildRequest(const ArmSpec &spec) {
  encounter::RealmBattleRequest req;
  req.realm = spec.realm;
  req.section = spec.section;
  if (spec.stitchedRegionId) {
    req.regionId = *spec.stitchedRegionId;
    req.regionSeed = spec.seed;
  }
  req.summonRoster = {1u, 2u, 4u, 5u, 7u, 11u, 16u, 19u, 21u};
  req.poolCapacity = spec.wizardCount > 4u ? 48u : 24u;
  req.startingMana = 600u;
  req.humanPlayer = true;
  req.enableFullSpellbook = true;
  req.enableStrategicAI = true;
  req.enablePe32DualOwnerBrain = spec.pe32DualOwnerBrain;
  req.defaultCastWindup = 2u;
  req.talismans = {5u, 5u, 5u};
  req.playerControlLimit = 14u;
  req.grantIngredients = {1u, 2u, 3u, 5u, 6u, 7u, 8u, 12u, 13u, 14u, 15u, 16u, 17u, 18u};
  req.extraSpells = {33u, 34u, 38u, 43u, 46u, 52u, 54u, 55u, 58u, 65u, 69u,
                     70u, 71u, 72u, 74u, 78u, 80u, 82u, 83u, 84u, 85u, 86u, 87u};
  if (spec.wizardCount > 2u) {
    if (spec.wizardCount > 4u)
      req.quickBattleLives = 10u;
    static constexpr std::array<const char *, 8> kWzdPaths = {
        "Wizards/_start.wzd",      "Wizards/Celtic11.wzd",
        "Wizards/Greek11.wzd",     "Wizards/Medieval11.wzd",
        "Wizards/Celtic81.wzd",    "Wizards/Celtic82.wzd",
        "Wizards/Celtic83.wzd",    "Wizards/Medieval165.wzd",
    };
    req.wizards.clear();
    for (unsigned i = 0; i < spec.wizardCount; ++i) {
      const unsigned team = spec.team2v2 ? (i % 2u) : i;
      const std::string wzd =
          spec.stitchedRegionId ? std::string(kWzdPaths[i % kWzdPaths.size()]) : std::string{};
      req.wizards.push_back({wzd, team, i == 0u, spec.stitchedRegionId.has_value()});
    }
  }
  return req;
}

double readProcessRssMiB() {
  std::ifstream in("/proc/self/statm");
  std::uint64_t sizePages = 0, rssPages = 0;
  if (!(in >> sizePages >> rssPages))
    return 0.0;
  const long pageSize = ::sysconf(_SC_PAGESIZE);
  return (double(rssPages) * double(pageSize > 0 ? pageSize : 4096)) / (1024.0 * 1024.0);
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
      scene.castAtCell(status->wizard, 69u, clampCell(0, 2)); // Totem of Life
      break;
    case 24u:
      scene.castAtCell(status->wizard, 71u, clampCell(3, 1)); // Fireball (71) + FXA dynamic light
      break;
    case 28u:
      scene.castAtCell(status->wizard, 72u, clampCell(2, 1)); // Lightning (72) + PE32 fractal bolts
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

// Visible OpenGL swapchain presenter sharing its context with EncounterScene so
// zero-readback GpuFrame textures are blitted directly onto a visible QWindow
// and swapped via QOpenGLContext::swapBuffers() (measuring compositor / VSync
// latency separately from active World-to-pacer work).
class VisibleSwapchainPresenter {
public:
  VisibleSwapchainPresenter(int width, int height, int swapInterval)
      : width_(width), height_(height), swapInterval_(swapInterval) {
    QSurfaceFormat fmt;
    fmt.setRenderableType(QSurfaceFormat::OpenGL);
    fmt.setVersion(3, 3);
    fmt.setProfile(QSurfaceFormat::CoreProfile);
    fmt.setSwapBehavior(QSurfaceFormat::DoubleBuffer);
    fmt.setSwapInterval(swapInterval_);
    QSurfaceFormat::setDefaultFormat(fmt);

    window_.setSurfaceType(QSurface::OpenGLSurface);
    window_.setFormat(fmt);
    window_.setTitle(QStringLiteral("Magic & Mayhem • Swapchain Benchmark"));
    window_.resize(width_, height_);
    window_.show();

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!window_.isExposed() && std::chrono::steady_clock::now() < deadline) {
      QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    require(window_.isExposed(),
            "Visible benchmark QWindow failed to expose on active display/compositor");

    context_.setFormat(window_.format());
    require(context_.create(), "Failed to create visible OpenGL 3.3 Core context");
    require(context_.makeCurrent(&window_),
            "Failed to make visible OpenGL context current");

    gl_ = QOpenGLVersionFunctionsFactory::get<QOpenGLFunctions_3_3_Core>(&context_);
    require(gl_ != nullptr && gl_->initializeOpenGLFunctions(),
            "Failed to resolve OpenGL 3.3 Core functions for visible swapchain");

    require(shader_.addShaderFromSourceCode(
                QOpenGLShader::Vertex,
                "#version 330 core\n"
                "void main() {\n"
                "  vec2 p[3] = vec2[3](vec2(-1.0,-1.0), vec2(3.0,-1.0), vec2(-1.0,3.0));\n"
                "  gl_Position = vec4(p[gl_VertexID], 0.0, 1.0);\n"
                "}\n"),
            "Failed to compile visible swapchain vertex shader");
    require(shader_.addShaderFromSourceCode(
                QOpenGLShader::Fragment,
                "#version 330 core\n"
                "out vec4 color;\n"
                "uniform usampler2D frame;\n"
                "uniform ivec2 dstExtent;\n"
                "uniform ivec2 srcExtent;\n"
                "void main() {\n"
                "  uvec2 p = uvec2(clamp(ivec2(gl_FragCoord.xy), ivec2(0), dstExtent - 1));\n"
                "  p.y = uint(dstExtent.y) - 1u - p.y;\n"
                "  ivec2 sp = ivec2(((2u * p + 1u) * uvec2(srcExtent)) / (2u * uvec2(dstExtent)));\n"
                "  color = vec4(texelFetch(frame, clamp(sp, ivec2(0), srcExtent - 1), 0)) / 255.0;\n"
                "}\n"),
            "Failed to compile visible swapchain fragment shader");
    require(shader_.link(), "Failed to link visible swapchain blit shader");

    gl_->glGenVertexArrays(1, &vao_);
    context_.doneCurrent();
  }

  ~VisibleSwapchainPresenter() {
    if (context_.isValid() && window_.isExposed() && context_.makeCurrent(&window_)) {
      if (vao_ != 0u && gl_)
        gl_->glDeleteVertexArrays(1, &vao_);
      shader_.removeAllShaders();
      context_.doneCurrent();
    }
    window_.hide();
  }

  QOpenGLContext &context() { return context_; }
  int swapInterval() const { return swapInterval_; }
  int actualSwapInterval() const { return context_.format().swapInterval(); }

  void resizeWindow(int width, int height) {
    width_ = width;
    height_ = height;
    window_.resize(width_, height_);
    QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
  }

  void blitFrame(const render::GpuFrame &gpuFrame) {
    require(gpuFrame.valid(), "VisibleSwapchainPresenter received invalid GpuFrame");
    require(context_.makeCurrent(&window_),
            "Failed to make visible OpenGL context current for blit");
    const qreal dpr = window_.devicePixelRatio();
    const int dstW = std::max(1, int(std::lround(double(window_.width()) * dpr)));
    const int dstH = std::max(1, int(std::lround(double(window_.height()) * dpr)));
    const QSize src = gpuFrame.size();
    gl_->glBindFramebuffer(GL_FRAMEBUFFER, 0);
    gl_->glViewport(0, 0, dstW, dstH);
    gl_->glDisable(GL_DEPTH_TEST);
    gl_->glDisable(GL_BLEND);
    gl_->glActiveTexture(GL_TEXTURE0);
    gl_->glBindTexture(GL_TEXTURE_2D, gpuFrame.textureForCurrentContext());
    shader_.bind();
    shader_.setUniformValue("frame", 0);
    gl_->glUniform2i(shader_.uniformLocation("dstExtent"), dstW, dstH);
    gl_->glUniform2i(shader_.uniformLocation("srcExtent"), src.width(), src.height());
    gl_->glBindVertexArray(vao_);
    gl_->glDrawArrays(GL_TRIANGLES, 0, 3);
    gl_->glBindVertexArray(0);
    shader_.release();
    gpuFrame.samplingComplete();
    context_.doneCurrent();
  }

  double swapBuffers() {
    const auto start = std::chrono::steady_clock::now();
    require(context_.makeCurrent(&window_),
            "Failed to make visible OpenGL context current for swapBuffers");
    context_.swapBuffers(&window_);
    context_.doneCurrent();
    const double swapMs =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
            .count();
    QCoreApplication::processEvents(QEventLoop::AllEvents, 0);
    return swapMs;
  }

private:
  int width_ = 1280;
  int height_ = 720;
  int swapInterval_ = 1;
  QWindow window_;
  QOpenGLContext context_;
  QOpenGLFunctions_3_3_Core *gl_ = nullptr;
  QOpenGLShaderProgram shader_;
  GLuint vao_ = 0u;
};

render::EngineLoopArmSummary runArm(const std::filesystem::path &install,
                                    const ArmSpec &spec,
                                    unsigned measuredTicks,
                                    unsigned warmupTicks,
                                    double paceHz,
                                    double simHz,
                                    double renderHz,
                                    bool visibleWindow,
                                    int swapInterval,
                                    bool stressResize = false) {
  std::unique_ptr<VisibleSwapchainPresenter> presenter;
  if (visibleWindow)
    presenter = std::make_unique<VisibleSwapchainPresenter>(1280, 720, swapInterval);

  std::unique_ptr<scene::EncounterScene> scenePtr;
  if (spec.isCampaignMission) {
    encounter::InstalledMissionLoadOptions mopts;
    mopts.realm = spec.realm;
    mopts.regionId = int(spec.stitchedRegionId.value_or(1u));
    mopts.difficulty = 1;
    mopts.seed = spec.seed;
    mopts.regionSeed = spec.seed;
    mopts.poolCapacity = 96u;
    mopts.stitchFullRegion = true;
    mopts.startEnemyWizardDormant = false;
    mopts.loadCampaignWizardProfiles = true;
    mopts.autoCompleteDialogue = true;
    mopts.enablePe32DualOwnerBrain = spec.pe32DualOwnerBrain;
    scenePtr = scene::EncounterScene::createMissionUnique(
        install, mopts, presenter ? &presenter->context() : nullptr);
  } else {
    auto req = buildRequest(spec);
    auto state = encounter::newRealmBattle(install, req, spec.seed);
    scenePtr = std::make_unique<scene::EncounterScene>(
        install, std::move(state), presenter ? &presenter->context() : nullptr);
  }
  scene::EncounterScene &scene = *scenePtr;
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

  static constexpr std::array<std::pair<int, int>, 6> kResizeSizes = {{
      {800, 600}, {1280, 720}, {1440, 1000}, {640, 480}, {1024, 768}, {1280, 720},
  }};
  const unsigned totalSteps = warmupTicks + measuredTicks;
  for (unsigned step = 0u; step < totalSteps; ++step) {
    if (stressResize && presenter && (step % 6u == 3u)) {
      const auto &[rw, rh] = kResizeSizes[(step / 6u) % kResizeSizes.size()];
      presenter->resizeWindow(rw, rh);
    }
    if (spec.scriptShowcaseSpells)
      triggerDeterministicShowcaseSpell(scene, step);

    if (!decoupled) {
      const std::uint32_t tickBefore = scene.tick();
      const auto statsBefore = scene.renderStats();

      pacer.beginWorldUpdate();
      scene.step();

      const auto presentStart = std::chrono::steady_clock::now();
      auto gpuFrame = scene.presentGpu();
      require(!gpuFrame.size().isEmpty(), "EncounterScene::presentGpu returned empty frame");
      if (presenter)
        presenter->blitFrame(gpuFrame);
      const double presentGpuMs =
          std::chrono::duration<double, std::milli>(
              std::chrono::steady_clock::now() - presentStart)
              .count();

      const std::uint32_t tickAfter = scene.tick();
      const bool acceptedAdvancing = (tickAfter > tickBefore);
      double swapBuffersMs = 0.0;
      render::PacerMeasurement paced{};
      if (presenter) {
        const double ttpMs = pacer.markPacerEntry();
        swapBuffersMs = presenter->swapBuffers();
        paced = pacer.finishPaceAfterExternalWait(acceptedAdvancing, ttpMs);
      } else {
        paced = pacer.enterAndPace(acceptedAdvancing);
      }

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
      sample.swapBuffersMs = swapBuffersMs;
      sample.simulationMs = timing.simulationMs;
      sample.prepareMs = timing.prepareMs;
      sample.renderMs = timing.renderMs;
      sample.presentGpuMs = presentGpuMs;
      sample.vfxDraws = vfx.vfxDraws + vfx.pe32ParticleDraws + vfx.pe32LightningDraws +
                        vfx.pe32MagicMistDraws;
      sample.dynamicLights = vfx.dynamicLights;
      sample.dynamicLightDraws = vfx.dynamicLightDraws;
      sample.fowDraws = vfx.fowDraws;
      sample.fowShadedTiles = vfx.fowShadedTiles;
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
      require(!gpuFrame.size().isEmpty(), "EncounterScene::presentGpu returned empty frame");
      if (presenter)
        presenter->blitFrame(gpuFrame);
      const double presentGpuMs =
          std::chrono::duration<double, std::milli>(
              std::chrono::steady_clock::now() - presentStart)
              .count();

      const std::uint32_t tickAfter = scene.tick();
      const bool acceptedAdvancing =
          didSimStep ? (tickAfter > tickBefore) : (scene.renderedFrameCount() > renderedBefore);
      double swapBuffersMs = 0.0;
      render::PacerMeasurement paced{};
      if (presenter) {
        const double ttpMs = pacer.markPacerEntry();
        swapBuffersMs = presenter->swapBuffers();
        paced = pacer.finishPaceAfterExternalWait(acceptedAdvancing, ttpMs);
      } else {
        paced = pacer.enterAndPace(acceptedAdvancing);
      }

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
      sample.swapBuffersMs = swapBuffersMs;
      sample.simulationMs = didSimStep ? timing.simulationMs : 0.0;
      sample.prepareMs = timing.prepareMs;
      sample.renderMs = timing.renderMs;
      sample.presentGpuMs = presentGpuMs;
      sample.vfxDraws = vfx.vfxDraws + vfx.pe32ParticleDraws + vfx.pe32LightningDraws +
                        vfx.pe32MagicMistDraws;
      sample.dynamicLights = vfx.dynamicLights;
      sample.dynamicLightDraws = vfx.dynamicLightDraws;
      sample.fowDraws = vfx.fowDraws;
      sample.fowShadedTiles = vfx.fowShadedTiles;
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
  const std::string surfaceSuffix =
      visibleWindow
          ? ("visible_swapchain_vsync" + std::to_string(swapInterval))
          : "offscreen_gl";
  render::EngineLoopArmMetadata meta;
  meta.armId = spec.armId;
  meta.workloadId = spec.workloadTag + "_t" + std::to_string(measuredTicks) +
                    "_w" + std::to_string(warmupTicks) +
                    (decoupled ? ("_s" + std::to_string(int(std::lround(simHz))) +
                                  "_r" + std::to_string(int(std::lround(effectiveRenderHz))))
                               : "") +
                    (visibleWindow ? ("_vsync" + std::to_string(swapInterval)) : "");
  meta.boundaryId = decoupled
                        ? ("decoupled_sim" + std::to_string(int(std::lround(simHz))) +
                           "hz_render" + std::to_string(int(std::lround(effectiveRenderHz))) +
                           "hz_frame_entry_to_pacer_entry_" + surfaceSuffix)
                        : ("world_update_entry_to_pacer_entry_" + surfaceSuffix);
  meta.realm = spec.realm + "/" + spec.section;
  meta.seed = spec.seed;
  meta.wizards = spec.wizardCount;
  meta.warmupTicks = warmupTicks;
  meta.targetPaceHz = paceHz;
  meta.inWorldSpellVfx = spec.inWorldSpellVfx;
  meta.inWorldFogOfWar = spec.inWorldFogOfWar;
  meta.visibleWindow = visibleWindow;
  meta.swapInterval = visibleWindow ? swapInterval : -1;
  meta.driverVendor = drv.vendor;
  meta.driverRenderer = drv.renderer;
  meta.driverVersion = drv.version;
  if (visibleWindow) {
    meta.scopeLimitations = {
        "Measures pure-native EncounterScene World update + SceneSession prepare/render + GPU-direct visible QWindow default-framebuffer blit before pacer entry, and measures QOpenGLContext::swapBuffers() (swapInterval=" +
            std::to_string(swapInterval) +
            ") and software pacer wait separately; excludes QWidget HUD paint (covered separately by mnm-native --native-battle-report).",
        "When run under private KWin --virtual / Xwayland, compositor swap cadence reflects virtual-output VSync rather than physical display panel scanout.",
        "Pure-native benchmark only; does not assert original PE32 live_equivalence or live_replacement.",
    };
  } else {
    meta.scopeLimitations = {
        "Measures pure-native EncounterScene World update + SceneSession prepare/render + offscreen presentGpu on one engine thread; excludes window-system compositor swap-buffer wait and QWidget HUD paint.",
        "Pure-native benchmark only; does not assert original PE32 live_equivalence or live_replacement.",
    };
  }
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
        "[--visible-window] [--swap-interval N] [--arm ID] [--json [PATH|-]] [--allow-readbacks]");
  }

  const std::filesystem::path install(argv[1]);
  unsigned ticks = 36u;
  unsigned warmup = 4u;
  double paceHz = 0.0;
  double simHz = 0.0;
  double renderHz = 0.0;
  bool visibleWindow = false;
  int swapInterval = 1;
  std::string armFilter;
  bool emitJson = false;
  std::string jsonPath;
  bool requireZeroReadbacks = true;
  bool stressResize = false;
  unsigned lifecycleCycles = 0u;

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
    } else if (arg == "--visible-window") {
      visibleWindow = true;
    } else if (arg == "--swap-interval" && i + 1 < argc) {
      const long v = std::stol(argv[++i]);
      require(v >= 0 && v <= 4, "--swap-interval must be in [0, 4]");
      swapInterval = static_cast<int>(v);
    } else if (arg == "--arm" && i + 1 < argc) {
      armFilter = argv[++i];
    } else if (arg == "--json") {
      emitJson = true;
      if (i + 1 < argc && argv[i + 1][0] != '-')
        jsonPath = argv[++i];
    } else if (arg == "--allow-readbacks") {
      requireZeroReadbacks = false;
    } else if (arg == "--stress-resize") {
      stressResize = true;
    } else if (arg == "--stress-lifecycle-cycles" && i + 1 < argc) {
      lifecycleCycles = static_cast<unsigned>(std::stoul(argv[++i]));
    } else {
      throw std::invalid_argument("unknown argument: " + arg);
    }
  }

  const std::vector<ArmSpec> allSpecs = {
      {"celtic_forest_vfx_off", "CFsec01_2w_seed19", "Celtic/Forest", "CFsec01",
       19u, 2u, false, false, false, true, std::nullopt, false},
      {"celtic_forest_full_vfx", "CFsec01_2w_seed19", "Celtic/Forest", "CFsec01",
       19u, 2u, false, true, true, true, std::nullopt, false},
      {"greek_plains_2v2_full", "GPsec01_4w_seed29", "Greek/Plains", "GPsec01",
       29u, 4u, true, true, true, false, std::nullopt, false},
      {"medieval_camelot_4ffa_full", "MCsec00_4w_seed41", "Medieval/Camelot", "MCsec00",
       41u, 4u, false, true, true, false, std::nullopt, false},
      {"multiplayer_r2_100x100_8ffa_full", "MP_R2_100x100_8w_seed29", "Multiplayer", "REGION2",
       29u, 8u, false, true, true, false, 2u, false, false},
      {"multiplayer_r2_100x100_8ffa_dualbrain", "MP_R2_100x100_8w_seed29", "Multiplayer", "REGION2",
       29u, 8u, false, true, true, false, 2u, false, true},
      {"campaign_dinas_emrys_100x100_7w_full", "Medieval_R16_100x100_7w_seed17", "Medieval", "REGION16",
       17u, 7u, false, true, true, false, 16u, true, false},
      {"campaign_dinas_emrys_100x100_7w_dualbrain", "Medieval_R16_100x100_7w_seed17", "Medieval", "REGION16",
       17u, 7u, false, true, true, false, 16u, true, true},
  };

  if (lifecycleCycles > 0u) {
    const ArmSpec &soakSpec = allSpecs[1]; // celtic_forest_full_vfx
    const double rssBefore = readProcessRssMiB();
    double rssAfterFirst = 0.0;
    double rssFinal = 0.0;
    for (unsigned cyc = 0u; cyc < lifecycleCycles; ++cyc) {
      auto s = runArm(install, soakSpec, std::min(ticks, 12u), 2u, paceHz, simHz, renderHz,
                      visibleWindow, swapInterval, stressResize);
      if (requireZeroReadbacks) {
        require(s.totalRgbaReadbacks == 0u,
                "Lifecycle soak triggered unexpected CPU rgbaReadbacks");
      }
      const double rssNow = readProcessRssMiB();
      if (cyc == 0u)
        rssAfterFirst = rssNow;
      rssFinal = rssNow;
      std::cout << "[lifecycle] cycle=" << (cyc + 1u) << "/" << lifecycleCycles
                << " ttp_med=" << s.timeToPacerMs.medianMs << "ms"
                << " ttp_p95=" << s.timeToPacerMs.p95Ms << "ms"
                << " rss=" << rssNow << "MiB\n";
    }
    const double growthAfterWarm = rssFinal - rssAfterFirst;
    std::cout << "[lifecycle_summary] cycles=" << lifecycleCycles
              << " rss_before=" << rssBefore << "MiB"
              << " rss_after_1=" << rssAfterFirst << "MiB"
              << " rss_final=" << rssFinal << "MiB"
              << " growth_after_warm=" << growthAfterWarm << "MiB\n";
    require(growthAfterWarm < 128.0,
            "EncounterScene GL lifecycle soak leaked excessive RSS after warmup");
    return 0;
  }

  std::vector<render::EngineLoopArmSummary> summaries;
  for (const auto &spec : allSpecs) {
    if (!armFilter.empty() && spec.armId != armFilter)
      continue;
    auto summary = runArm(install, spec, ticks, warmup, paceHz, simHz, renderHz, visibleWindow,
                          swapInterval, stressResize);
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
  const render::EngineLoopArmSummary *mp8Full = nullptr;
  const render::EngineLoopArmSummary *mp8Dual = nullptr;
  const render::EngineLoopArmSummary *dinasFull = nullptr;
  const render::EngineLoopArmSummary *dinasDual = nullptr;
  for (const auto &s : summaries) {
    if (s.meta.armId == "celtic_forest_vfx_off")
      celticOff = &s;
    else if (s.meta.armId == "celtic_forest_full_vfx")
      celticFull = &s;
    else if (s.meta.armId == "multiplayer_r2_100x100_8ffa_full")
      mp8Full = &s;
    else if (s.meta.armId == "multiplayer_r2_100x100_8ffa_dualbrain")
      mp8Dual = &s;
    else if (s.meta.armId == "campaign_dinas_emrys_100x100_7w_full")
      dinasFull = &s;
    else if (s.meta.armId == "campaign_dinas_emrys_100x100_7w_dualbrain")
      dinasDual = &s;
  }
  if (celticOff && celticFull) {
    if (!(celticFull->maxVfxDraws > 0u && celticFull->maxDynamicLights > 0u &&
          (celticFull->maxFowDraws > 0u || celticFull->maxFowShadedTiles > 0u) &&
          celticFull->maxColorLutActors > 0u && celticFull->maxPrintFxActors > 0u)) {
      throw std::runtime_error(
          "celtic_forest_full_vfx arm did not exercise all VFX subsystems: vfx=" +
          std::to_string(celticFull->maxVfxDraws) +
          " lights=" + std::to_string(celticFull->maxDynamicLights) +
          " fow=" + std::to_string(celticFull->maxFowDraws) +
          " fowShaded=" + std::to_string(celticFull->maxFowShadedTiles) +
          " lut=" + std::to_string(celticFull->maxColorLutActors) +
          " pfx=" + std::to_string(celticFull->maxPrintFxActors));
    }
    comparisons.push_back(render::compareEngineLoopArms(*celticOff, *celticFull));
  }
  if (mp8Full && mp8Dual)
    comparisons.push_back(render::compareEngineLoopArms(*mp8Full, *mp8Dual));
  if (dinasFull && dinasDual)
    comparisons.push_back(render::compareEngineLoopArms(*dinasFull, *dinasDual));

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
