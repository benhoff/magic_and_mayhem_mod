#pragma once

#include "../../renderer/blit.hpp"
#include <QJsonObject>

namespace mnm::legacy {struct CanvasProducerStream;}
namespace mnm::scene {struct LiveSceneWorldInput; class LiveSceneWorldPlayer;}

// Validates the full one-way cohort before changing any operation. The source
// stream has already passed its usual descriptor and return checks.
std::size_t stageResidentSceneTerrain(mnm::scene::LiveSceneWorldPlayer&,
    const mnm::scene::LiveSceneWorldInput&,mnm::legacy::CanvasProducerStream&,bool commit);

// Keeps SceneSession and its simulation types on the renderer side of the
// application boundary. Capture is on the source thread, drawing on the
// resident GL owner.
class ResidentLiveScene {
public:
    ResidentLiveScene(const std::string& channel,std::uint64_t nonce,
                      const std::string& game,const std::string& manifest);
    ~ResidentLiveScene();
    std::shared_ptr<const mnm::scene::LiveSceneWorldInput> capture(std::uint64_t world);
    mnm::render::GpuFrame draw(mnm::render::GlBlitter&,
        const std::shared_ptr<const mnm::scene::LiveSceneWorldInput>&,
        const mnm::render::GpuFrame&,mnm::render::SurfaceId);
    enum class TerrainBatch { disabled, shadow, replace, fullCapture };
    static TerrainBatch terrainBatchMode();
    void prepareTerrain(mnm::render::GlBlitter&,
        const std::shared_ptr<const mnm::scene::LiveSceneWorldInput>&,
        mnm::legacy::CanvasProducerStream&);
    void pollRetirement();
    void retire();
    QJsonObject report() const;
    std::uint64_t comparisonReadbacks() const;
private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};
