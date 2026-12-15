#pragma once

#include "../../renderer/blit.hpp"
#include <QJsonObject>
#include <memory>

class HostPickCoordinator;
namespace mnm::legacy {struct CanvasProducerStream;}
namespace mnm::scene {struct LiveSceneWorldInput; class LiveSceneWorldPlayer;}

// Validates the full one-way cohort before changing any operation. The source
// stream has already passed its usual descriptor and return checks.
std::size_t stageResidentSceneTerrain(mnm::scene::LiveSceneWorldPlayer&,
    const mnm::scene::LiveSceneWorldInput&,mnm::legacy::CanvasProducerStream&,bool commit);

struct ResidentCreatureBatchResult {
    std::size_t draws=0, terrainTies=0;
};
ResidentCreatureBatchResult stageResidentSceneCreatures(
    const mnm::scene::LiveSceneWorldInput&,mnm::legacy::CanvasProducerStream&,bool commit);

// Keeps SceneSession and its simulation types on the renderer side of the
// application boundary. Capture is on the source thread, drawing on the
// resident GL owner.
class ResidentLiveScene {
public:
    ResidentLiveScene(const std::string& channel,std::uint64_t nonce,
                      const std::string& game,const std::string& manifest);
    ~ResidentLiveScene();
    static bool forestPresentationEnabled();
    bool hostBypassActive() const;
    std::shared_ptr<HostPickCoordinator> hostPick() const;
    std::shared_ptr<const mnm::scene::LiveSceneWorldInput> capture(std::uint64_t world);
    mnm::render::GpuFrame drawBypass(mnm::render::GlBlitter&,
        const std::shared_ptr<const mnm::scene::LiveSceneWorldInput>&,
        mnm::render::SurfaceId residentSurface,
        QOpenGLContext* shareContext=nullptr,QOffscreenSurface* offscreen=nullptr);
    void capturePreWorldCanvas(mnm::render::GlBlitter&,mnm::render::SurfaceId residentSurface);
    void setTargetViewport(std::optional<std::array<int,2>> surface,
                           std::optional<std::array<int,4>> viewport={});
    mnm::render::GpuFrame draw(mnm::render::GlBlitter&,
        const std::shared_ptr<const mnm::scene::LiveSceneWorldInput>&,
        const mnm::render::GpuFrame&,mnm::render::SurfaceId,QOpenGLContext*,QOffscreenSurface*,
        const mnm::legacy::CanvasProducerStream&,const mnm::render::Image* rasterEntry=nullptr);
    bool rasterTrace(const std::shared_ptr<const mnm::scene::LiveSceneWorldInput>&) const;
    enum class TerrainBatch { disabled, shadow, replace, fullCapture };
    static TerrainBatch terrainBatchMode();
    enum class CreatureBatch { disabled, shadow, replace };
    static CreatureBatch creatureBatchMode();
    void prepareTerrain(mnm::render::GlBlitter&,
        const std::shared_ptr<const mnm::scene::LiveSceneWorldInput>&,
        mnm::legacy::CanvasProducerStream&);
    void terrainReady(std::uint64_t world, double renderingMs);
    void terrainImported(std::uint64_t world);
    void viewportImported(std::uint64_t world);
    void pollRetirement();
    void retire();
    QJsonObject report() const;
    std::uint64_t comparisonReadbacks() const;
private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};
