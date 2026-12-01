#pragma once

#include "../../renderer/blit.hpp"

namespace mnm::scene {struct LiveSceneWorldInput;}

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
    void pollRetirement();
    void retire();
    std::uint64_t snapshots() const;
    std::uint64_t frames() const;
    std::uint64_t fallbacks() const;
    const std::string& refusal() const;
private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};
