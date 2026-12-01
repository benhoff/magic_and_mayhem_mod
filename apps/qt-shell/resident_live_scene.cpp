#include "resident_live_scene.hpp"
#include "../scene-session/live_world_player.hpp"
#include <QFile>

namespace {
mnm::assets::AssetStore assetStore(const std::string& game) {
    auto result=mnm::assets::AssetStore::create(game);
    if (const auto* error=std::get_if<mnm::assets::Error>(&result))
        throw std::invalid_argument(error->detail);
    return std::get<mnm::assets::AssetStore>(std::move(result));
}
mnm::scene::SceneManifest sceneManifest(const std::string& path,const mnm::assets::AssetStore& store) {
    QFile file(QString::fromStdString(path));
    if (!file.open(QIODevice::ReadOnly) || file.size()>1024*1024)
        throw std::invalid_argument("Invalid live scene manifest extent");
    const auto bytes=file.read(1024*1024+1);
    return mnm::scene::decodeSceneManifest({bytes.begin(),bytes.end()},store);
}
}
class ResidentLiveScene::Impl {
public:
    Impl(const std::string& channel,std::uint64_t nonce,const std::string& game,const std::string& manifest)
        :store(assetStore(game)),profile(sceneManifest(manifest,store)),source(channel,nonce) {}
    mnm::assets::AssetStore store;
    mnm::scene::SceneManifest profile;
    mnm::scene::LiveSceneWorldSource source;
    std::unique_ptr<mnm::scene::LiveSceneWorldPlayer> player;
    std::uint32_t map=0;
    std::uint64_t snapshots=0, frames=0, fallbacks=0;
    std::string refusal;
};
ResidentLiveScene::ResidentLiveScene(const std::string& channel,std::uint64_t nonce,
                                    const std::string& game,const std::string& manifest)
    :impl_(std::make_unique<Impl>(channel,nonce,game,manifest)) {}
ResidentLiveScene::~ResidentLiveScene()=default;
std::shared_ptr<const mnm::scene::LiveSceneWorldInput> ResidentLiveScene::capture(std::uint64_t world) {
    return impl_->source.capture(world);
}
mnm::render::GpuFrame ResidentLiveScene::draw(mnm::render::GlBlitter& gl,
        const std::shared_ptr<const mnm::scene::LiveSceneWorldInput>& input,
        const mnm::render::GpuFrame& legacy,mnm::render::SurfaceId legacySurface) {
    auto& state=*impl_;
    try {
        if (!input) throw std::invalid_argument("Pre-traversal scene publication unavailable");
        ++state.snapshots;
        if (!state.player)
            state.player=std::make_unique<mnm::scene::LiveSceneWorldPlayer>(gl,state.store,state.profile);
        auto frame=state.player->draw(*input,legacySurface);
        state.map=input->terrain->generation;
        ++state.frames;
        return frame;
    } catch (const mnm::render::GraphicsFailure&) {
        throw;
    } catch (const std::exception& e) {
        retire();
        ++state.fallbacks;
        state.refusal=e.what();
        return legacy;
    }
}
void ResidentLiveScene::pollRetirement() {
    if (impl_->map && impl_->source.mapRetired(impl_->map)) retire();
}
void ResidentLiveScene::retire() {
    impl_->player.reset();
    impl_->map=0;
}
std::uint64_t ResidentLiveScene::snapshots() const {return impl_->snapshots;}
std::uint64_t ResidentLiveScene::frames() const {return impl_->frames;}
std::uint64_t ResidentLiveScene::fallbacks() const {return impl_->fallbacks;}
const std::string& ResidentLiveScene::refusal() const {return impl_->refusal;}
