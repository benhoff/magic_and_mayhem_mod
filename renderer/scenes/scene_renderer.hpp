#pragma once
#include "resource_cache.hpp"
#include "../sprites/row_effect.hpp"
#include <chrono>
#include <functional>
#include <string_view>

namespace mnm::render {
// Ordered, owned display data. The scene adapter supplies projected anchors and
// the complete order (including its equal-depth policy). No simulation is run.
struct AdditiveRectangle {int width=0,height=0;std::array<std::uint16_t,3> channels{};};
struct ColourRectangle {Image pixels;};
struct SceneDraw {
    assets::ResourceId resource;
    std::size_t frame=0;
    int anchorX=0,anchorY=0;
    bool visible=true,clip=true;
    SharedColourTable colours{};
    std::optional<Rect> viewport{};
    SpriteComposite composite{};
    std::optional<AdditiveRectangle> additive{};
    std::optional<ColourRectangle> colourRectangle{};
    bool wholeOpaqueRunClipping=false;
    std::optional<SpriteRowEffect> rowEffect{};
};
struct SceneLimits {
    std::size_t draws=12320;
    ResourceCacheLimits cache;
    bool cacheColourRectangles=false; // bounded owned pixel atlas, independent of resource IDs
    std::size_t colourCacheSlots=64; // 64 (512x512 atlas) or 256 (1024x1024 atlas)
    bool batchSmallColourRectangles=true; // ordered owned2x2 effects, without atlas uploads
    bool batchSmallSprites=false; // owned <=32x32 masks/palettes through ordered pixel chains
    // Explicit offline colour-only policy. Sprite/effect resources remain RGB565.
    bool colourRgb555=false;
    bool batchDisplacements=true; // bounded ordered destination-coordinate composition
    bool batchAdditiveSprites=false; // exact owned source aggregation; native World opts in
    std::size_t maxAdditiveSprites=32; // synchronous native World may use up to512
    bool batchAdditiveRectangles=false; // only increments without low16 wraparound
    std::size_t maxAdditiveRectangles=32;
};
struct SceneBatchBudget {
    std::size_t draws=32,uploadBytes=256*1024;
    std::chrono::microseconds time{2000};
};
struct ColourRectangleCacheStats {std::uint64_t hits=0,uploads=0,evictions=0;std::size_t entries=0,pixels=0;};
struct SceneUploadNeed {std::size_t draw=0;ResourceUploadRequest request;};
struct SceneUploadStats {std::uint64_t bytes=0,ticks=0,maxTickBytes=0;};
struct AdditiveWorkProfile {
    bool enabled=false;
    std::uint64_t batches=0,sprites=0,rectangles=0,visitedPixels=0,uploadPixels=0;
    double planningMs=0,combinationMs=0,uploadMs=0,compositeMs=0;
};
enum class SceneStart { background, retainedCanvas };
// GUI-thread persistent RGB565 canvas/background and resource upload ownership.
// Manager/renderer outlive this object. read/present are explicit sync points;
// draw retains GPU storage and never advances an ANI/simulation clock.
class SceneRenderer final {
public:
    SceneRenderer(GlBlitter&,assets::ResourceManager&,const Image& background,SceneLimits limits={});
    // Borrow a fully defined native GPU canvas. Owner outlives the scene; no
    // CPU image is imported and background-start frames are forbidden.
    SceneRenderer(GlBlitter&,assets::ResourceManager&,SurfaceId canvas,
                  int width,int height,SceneLimits limits={});
    ~SceneRenderer();
    SceneRenderer(const SceneRenderer&)=delete;
    SceneRenderer& operator=(const SceneRenderer&)=delete;
    void draw(const std::vector<SceneDraw>&);
    // Admit once, then draw finite batches without presenting partial pixels.
    void beginFrame(const std::vector<SceneDraw>&,SceneStart start=SceneStart::background);
    void beginFrame(std::vector<SceneDraw>&&,SceneStart start=SceneStart::background);
    void reclaimPendingBuffer(std::vector<SceneDraw>&);
    // Explicit native producer handoff. Caller supplies fully defined owned
    // native pixels; original destination snapshots are not an initialization.
    void adoptNativeCanvas(const Image&);
    // GPU-to-GPU native canvas adoption without CPU readback.
    void adoptGpuCanvas(const GpuFrame&);
    // Keep one OpenGL context activation and batched draw queue across a full
    // beginFrame + incremental upload/draw loop on the owning GUI thread.
    void batch(const std::function<void()>&);
    // Synchronous hosts with an indexed atlas can pre-upload all cold frames
    // for the admitted frame before drawNext() queues GPU draw instances.
    void preuploadPending(const std::function<PreparedSpriteFrame(const ResourceUploadRequest&)>&);
    bool drawNext(std::size_t budget);
    bool drawNext(const SceneBatchBudget&);
    std::optional<SceneUploadNeed> uploadNeed() const;
    void supplyUpload(const SceneUploadNeed&,PreparedSpriteFrame);
    // Synchronous host fast path: validates, preuploads, draws, and optionally
    // presents borrowed SceneDraw pointers without copying SceneDraw payloads.
    void drawSynchronous(const std::vector<const SceneDraw*>& draws,
                         SceneStart start,
                         const SceneBatchBudget& budget,
                         const std::function<PreparedSpriteFrame(const ResourceUploadRequest&)>& prepare,
                         GpuFrame* presentOut=nullptr);
    SceneUploadStats uploadStats() const {checkThread();return uploadStats_;}
    AdditiveWorkProfile additiveProfile() const {checkThread();return additiveProfile_;}
    Image read();
    QImage present();
    GpuFrame presentGpu();
    ResourceCacheStats cacheStats() const;
    ColourRectangleCacheStats colourCacheStats() const;
    void release(const assets::ResourceId&);
    // Storage pressure outside drawing may evict images rebuilt from sources.
    // Native canvas/history, decoded resources and presentation leases survive.
    void releaseCachedImages();
private:
    // Flat row-tracked displacement map (allocated lazily to canvas pixel count,
    // cleared per touched row span) avoids hash probing, radix sorting and integer division.
    std::vector<int> displacementFlat_,displacementRowMin_,displacementRowMax_;
    std::vector<std::pair<int,int>> displacementChanges_;
    std::vector<DestinationSample> displacementSpans_;
    std::vector<SceneDraw> pending_;
    std::vector<std::size_t> unreadyDrawsScratch_;
    struct ValidatedDrawMeta {
        const assets::VisualResource* resource=nullptr;
        std::uint64_t revision=0;
        bool indexed=false;
    };
    std::vector<ValidatedDrawMeta> validatedMetaScratch_;
    bool hasValidatedMeta_=false;
    std::vector<std::uint32_t> additivePixelsScratch_;
    const std::vector<const SceneDraw*>* pendingPtrs_=nullptr;
    const SceneDraw& pendingDraw(std::size_t idx) const noexcept {
        return pendingPtrs_ ? *(*pendingPtrs_)[idx] : pending_[idx];
    }
    std::size_t pendingCount() const noexcept {
        return pendingPtrs_ ? pendingPtrs_->size() : pending_.size();
    }
    std::size_t cursor_=0;
    bool drawing_=false;
    bool smallSpriteBatchActive_=false;
    std::optional<SceneUploadNeed> need_;
    bool supplied_=false;
    SceneUploadStats uploadStats_;
    AdditiveWorkProfile additiveProfile_;
    GlBlitter& renderer_;
    assets::ResourceManager& resources_;
    ResourceCache cache_;
    SceneLimits limits_;
    SurfaceId background_=0,canvas_=0;
    bool ownsCanvas_=true;
    Rect viewport_;
    bool valid_=false;
    std::thread::id thread_;
    void checkThread() const;
    bool drawSmallSprites(std::size_t,std::chrono::steady_clock::time_point);
    struct ColourTile {Image image;std::uint64_t hash=0;std::uint64_t age=0;};
    std::vector<ColourTile> colourTiles_;
    std::array<std::int16_t,512> colourHashSlots_{};
    bool colourHashInit_=false;
    std::size_t lastColourTile_=0;
    void rebuildColourHash();
    SurfaceId colourAtlas_=0,colourMask_=0;
    SurfaceId additiveSource_=0,additiveMask_=0;
    std::uint64_t colourAge_=0;
    ColourRectangleCacheStats colourStats_;
    void drawColourRectangle(const Image&,Rect,int,int,const SpriteComposite&,bool forceCache=false);
    bool drawDisplacements(std::size_t end,std::chrono::steady_clock::time_point deadline);
    bool drawAdditives(std::size_t end,std::chrono::steady_clock::time_point deadline,std::size_t& uploadBytes);
    struct ValidateCache {
        struct Entry {
            std::uint64_t hash=0;
            const assets::ResourceId* id=nullptr;
            const assets::VisualResource* resource=nullptr;
            std::uint64_t revision=0;
            bool indexed=false;
        };
        static std::uint64_t hashId(const assets::ResourceId& id) noexcept {
            return std::uint64_t(std::hash<std::string_view>{}(id.name)) ^
                   (static_cast<std::uint64_t>(id.kind) * 0x9e3779b97f4a7c15ull);
        }
        std::array<Entry,64> entries{};
        mutable const Entry* last=nullptr;
        const Entry* lookup(const assets::ResourceId& id,std::uint64_t& hashOut) const {
            if(last&&last->id&&(last->id==&id||*last->id==id)){
                hashOut=last->hash;
                return last;
            }
            hashOut=hashId(id);
            const auto& e=entries[hashOut&63u];
            if(e.id&&e.hash==hashOut&&*e.id==id){
                last=&e;
                return &e;
            }
            return nullptr;
        }
        const Entry& remember(const assets::ResourceId& id,std::uint64_t hash,const assets::VisualResource* res,std::uint64_t rev,bool idx){
            auto& slot=entries[hash&63u];
            slot={hash,&id,res,rev,idx};
            last=&slot;
            return slot;
        }
    };
    void validate(const SceneDraw&,ValidateCache&,bool* allIndexedReady=nullptr,
                  std::size_t drawIndex=0,std::vector<std::size_t>* unreadyOut=nullptr,
                  ValidatedDrawMeta* metaOut=nullptr);
    std::optional<ResourceUploadRequest> request(const SceneDraw&);
};
}
