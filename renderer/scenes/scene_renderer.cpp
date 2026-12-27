#include "scene_renderer.hpp"
#include "../failure_diagnostics.hpp"
#include "../sprites/tint_outline.hpp"
#include "../../assets/sprite_run_clipping.hpp"
#include <algorithm>
#include <stdexcept>
#include <type_traits>
#include <limits>
#include <cstdlib>
#include <cstring>

namespace mnm::render {
SceneRenderer::SceneRenderer(GlBlitter& renderer,assets::ResourceManager& resources,const Image& background,SceneLimits limits)
    :renderer_(renderer),resources_(resources),cache_(renderer,resources,limits.cache),limits_(limits),
     viewport_{0,0,background.width,background.height},thread_(std::this_thread::get_id()){
    if(!limits.draws || limits.draws>65536||!limits.maxAdditiveSprites||limits.maxAdditiveSprites>512||!limits.maxAdditiveRectangles||limits.maxAdditiveRectangles>512||(limits.colourCacheSlots!=64&&limits.colourCacheSlots!=256))throw std::invalid_argument("Scene draw/additive budget outside limits");
    const auto format=limits_.colourRgb555?PixelFormat{16,{0x7c00,0x3e0,0x1f}}:spriteFormat;
    background_=renderer_.create(background,format);
    try{canvas_=renderer_.create(background,format);}catch(...){renderer_.destroy(background_);throw;}
}
SceneRenderer::SceneRenderer(GlBlitter& renderer,assets::ResourceManager& resources,
                             SurfaceId canvas,int width,int height,SceneLimits limits)
    :renderer_(renderer),resources_(resources),cache_(renderer,resources,limits.cache),limits_(limits),
     canvas_(canvas),ownsCanvas_(false),viewport_{0,0,width,height},thread_(std::this_thread::get_id()){
    if(limits.colourRgb555||!limits.draws||limits.draws>65536||!limits.maxAdditiveSprites||limits.maxAdditiveSprites>512||!limits.maxAdditiveRectangles||limits.maxAdditiveRectangles>512||(limits.colourCacheSlots!=64&&limits.colourCacheSlots!=256)||width<1||height<1||width>4096||height>4096)
        throw std::invalid_argument("Borrowed scene limits");
    const auto frame=renderer_.presentGpu(canvas);
    if(frame.size()!=QSize(width,height))throw std::invalid_argument("Borrowed scene canvas extent");
    valid_=true;
}
SceneRenderer::~SceneRenderer(){cache_.clear();if(additiveMask_)renderer_.destroy(additiveMask_);if(additiveSource_)renderer_.destroy(additiveSource_);if(colourMask_)renderer_.destroy(colourMask_);if(colourAtlas_)renderer_.destroy(colourAtlas_);if(ownsCanvas_)renderer_.destroy(canvas_);if(background_)renderer_.destroy(background_);}
ColourRectangleCacheStats SceneRenderer::colourCacheStats() const {checkThread();auto s=colourStats_;s.entries=std::count_if(colourTiles_.begin(),colourTiles_.end(),[](const auto& t){return !t.image.pixels.empty();});const std::uint64_t side=limits_.colourCacheSlots==256?1024ull:512ull;s.pixels=colourAtlas_?2*side*side:0;return s;}
static std::uint64_t hashColourImage(const Image& image){
    std::uint64_t h=14695981039346656037ull;
    auto mix=[&](std::uint64_t v){h^=v;h*=1099511628211ull;};
    mix(static_cast<std::uint64_t>(static_cast<std::uint32_t>(image.width)));
    mix(static_cast<std::uint64_t>(static_cast<std::uint32_t>(image.height)));
    const auto n=image.pixels.size();
    const std::uint32_t* p=image.pixels.data();
    std::size_t i=0;
    for(;i+1<n;i+=2)mix(static_cast<std::uint64_t>(p[i])|(static_cast<std::uint64_t>(p[i+1])<<32));
    if(i<n)mix(static_cast<std::uint64_t>(p[i]));
    return h;
}
void SceneRenderer::rebuildColourHash(){
    colourHashSlots_.fill(-1);
    colourHashInit_=true;
    for(std::size_t i=0;i<colourTiles_.size();++i){
        if(colourTiles_[i].image.pixels.empty())continue;
        std::size_t b=std::size_t(colourTiles_[i].hash)&511u;
        while(colourHashSlots_[b]!=-1)b=(b+1u)&511u;
        colourHashSlots_[b]=std::int16_t(i);
    }
}
void SceneRenderer::drawColourRectangle(const Image& image,Rect rect,int x,int y,const SpriteComposite& mode,bool forceCache){
    if(!limits_.cacheColourRectangles&&!forceCache){renderer_.colourRect(canvas_,image,rect,x,y,mode);return;}
    if(colourAge_==std::numeric_limits<std::uint64_t>::max())throw std::overflow_error("Colour cache age exhausted");
    // Exact owned source pixels form the key (hash is only a fast prefilter); no
    // pointer identity, palette, destination screenshot or frame-generation inference enters the cache.
    const auto sameTile=[&](const ColourTile& t){return t.image.width==image.width&&t.image.height==image.height&&t.image.pixels==image.pixels;};
    const int atlasGrid=limits_.colourCacheSlots==256?16:8;
    const int atlasSide=atlasGrid*64;
    if(!colourHashInit_){colourHashSlots_.fill(-1);colourHashInit_=true;}
    auto found=colourTiles_.end();
    if(lastColourTile_<colourTiles_.size()&&sameTile(colourTiles_[lastColourTile_])){
        found=colourTiles_.begin()+std::ptrdiff_t(lastColourTile_);
    }else{
        const auto hash=hashColourImage(image);
        for(std::size_t b=std::size_t(hash)&511u;colourHashSlots_[b]!=-1;b=(b+1u)&511u){
            const auto idx=std::size_t(colourHashSlots_[b]);
            if(colourTiles_[idx].hash==hash&&sameTile(colourTiles_[idx])){
                found=colourTiles_.begin()+std::ptrdiff_t(idx);
                break;
            }
        }
        if(found==colourTiles_.end()){
            if(!colourAtlas_){
                auto atlas=renderer_.allocate(atlasSide,atlasSide,limits_.colourRgb555?PixelFormat{16,{0x7c00,0x3e0,0x1f}}:spriteFormat);
                try{colourMask_=renderer_.create({atlasSide,atlasSide,std::vector<std::uint32_t>(std::size_t(atlasSide)*atlasSide,1)},{8,{}});}
                catch(...){renderer_.destroy(atlas);throw;}
                colourAtlas_=atlas;
            }
            bool evicted=false;
            found=std::find_if(colourTiles_.begin(),colourTiles_.end(),[](const auto& t){return t.image.pixels.empty();});
            if(found==colourTiles_.end()){
                if(colourTiles_.size()<limits_.colourCacheSlots){colourTiles_.emplace_back();found=colourTiles_.end()-1;}
                else{found=std::min_element(colourTiles_.begin(),colourTiles_.end(),[](const auto& a,const auto& b){return a.age<b.age;});++colourStats_.evictions;evicted=true;}
            }
            const auto slot=std::size_t(found-colourTiles_.begin());
            // update() flushes overlapping pending copies before a slot is overwritten.
            // On an upload failure its old key must not remain eligible for a cache hit.
            const bool hadOld=!found->image.pixels.empty();
            found->image={};found->hash=0;
            if(hadOld||evicted)rebuildColourHash();
            renderer_.update(colourAtlas_,int(slot%std::size_t(atlasGrid))*64,int(slot/std::size_t(atlasGrid))*64,image);
            found->image=image;found->hash=hash;++colourStats_.uploads;
            found->age=++colourAge_;lastColourTile_=slot;
            std::size_t b=std::size_t(hash)&511u;
            while(colourHashSlots_[b]!=-1)b=(b+1u)&511u;
            colourHashSlots_[b]=std::int16_t(slot);
            const int left=int(slot%std::size_t(atlasGrid))*64,top=int(slot/std::size_t(atlasGrid))*64;
            rect={rect.left+left,rect.top+top,rect.right+left,rect.bottom+top};
            renderer_.composite(colourAtlas_,canvas_,rect,x,y,colourMask_,mode);
            return;
        }
    }
    ++colourStats_.hits;
    found->age=++colourAge_;const auto slot=std::size_t(found-colourTiles_.begin());lastColourTile_=slot;
    const int left=int(slot%std::size_t(atlasGrid))*64,top=int(slot/std::size_t(atlasGrid))*64;
    rect={rect.left+left,rect.top+top,rect.right+left,rect.bottom+top};
    renderer_.composite(colourAtlas_,canvas_,rect,x,y,colourMask_,mode);
}
void SceneRenderer::checkThread() const{
    if(std::this_thread::get_id()!=thread_)throw std::runtime_error("SceneRenderer used from another thread");
}
void SceneRenderer::validate(const SceneDraw& draw,ValidateCache& vcache,bool* allIndexedReady,
                             std::size_t drawIndex,std::vector<std::size_t>* unreadyOut,
                             ValidatedDrawMeta* metaOut){
    if(!draw.visible)return;
    if(limits_.colourRgb555&&!draw.colourRectangle)
        throw std::invalid_argument("RGB555 scene admits only owned colour rectangles");
    if(draw.rowEffect&&(draw.additive||draw.colourRectangle||!draw.clip||draw.composite.mode!=CompositeMode::copy||draw.wholeOpaqueRunClipping))
        throw std::invalid_argument("Row effect requires a clipped sprite and a plain composite");
    if(draw.colourRectangle){
        const auto& p=draw.colourRectangle->pixels;
        const bool validColourMode=draw.composite.mode==CompositeMode::copy||draw.composite.mode==CompositeMode::half||
            draw.composite.mode==CompositeMode::quarterSource||draw.composite.mode==CompositeMode::quarterDestination||
            (!limits_.colourRgb555&&draw.composite.mode==CompositeMode::additive);
        if(draw.additive||draw.colours||!draw.clip||p.width<1||p.height<1||p.width>64||p.height>64||p.pixels.size()!=std::size_t(p.width)*p.height||
            !validColourMode)throw std::invalid_argument("Invalid colour rectangle");
        std::uint32_t maxMask=0;
        for(auto v:p.pixels)maxMask|=v;
        if(maxMask>65535u)throw std::invalid_argument("Invalid colour rectangle");
        if(draw.viewport){const auto c=*draw.viewport;if(c.left<0||c.top<0||c.right<=c.left||c.bottom<=c.top||c.right>viewport_.right||c.bottom>viewport_.bottom)throw std::invalid_argument("Colour clip outside canvas");}
        if(limits_.colourRgb555&&maxMask>0x7fffu)
            throw std::invalid_argument("RGB555 colour source has noncanonical high bit");
        return;
    }
    if(draw.additive){
        const auto& a=*draw.additive;
        if(a.width<1||a.height<1||a.width>4096||a.height>4096||draw.colours||draw.composite.mode!=CompositeMode::copy||!draw.clip)
            throw std::invalid_argument("Invalid additive scene geometry/state");
        if(draw.viewport){const auto r=*draw.viewport;if(r.left<0||r.top<0||r.right<=r.left||r.bottom<=r.top||r.right>viewport_.right||r.bottom>viewport_.bottom)throw std::invalid_argument("Additive clip outside canvas");}
        return;
    }
    std::uint64_t resHash=0;
    const ValidateCache::Entry* cached=vcache.lookup(draw.resource,resHash);
    if(!cached){
        const auto& res=limits_.cache.residentOnly?resources_.resident(draw.resource):resources_.load(draw.resource);
        const auto* spr=std::get_if<assets::Sprite>(&res.image);
        const bool idx=(spr&&spr->storage==assets::SpriteStorage::indexed8)||std::holds_alternative<assets::PcxImage>(res.image);
        cached=&vcache.remember(draw.resource,resHash,&res,res.revision,idx);
    }
    const auto& resource=*cached->resource;
    const bool indexed=cached->indexed;
    if(metaOut)*metaOut={cached->resource,cached->revision,indexed};
    if(draw.frame>=resource.frameCount())throw std::out_of_range("Scene frame outside resource");
    std::int64_t width=0,height=0,x=draw.anchorX,y=draw.anchorY;
    if(const auto* spr=std::get_if<assets::Sprite>(&resource.image)){
        const auto& frame=spr->frames[draw.frame];width=frame.width;height=frame.height;x-=frame.originX;y-=frame.originY;
    }else{
        std::visit([&](const auto& image){
            if constexpr(!std::is_same_v<std::decay_t<decltype(image)>,assets::Sprite>){width=image.width;height=image.height;}
        },resource.image);
    }
    if(width>2048 || height>2048 || std::uint64_t(width*height)*2>limits_.cache.pixels)
        throw std::runtime_error("Scene frame exceeds renderer/cache extent");
    if(draw.colours && !indexed)throw std::invalid_argument("Scene colour table requires indexed input");
    if(draw.viewport){const auto r=*draw.viewport;if(!draw.clip||r.left<0||r.top<0||r.right<=r.left||r.bottom<=r.top||r.right>viewport_.right||r.bottom>viewport_.bottom)throw std::invalid_argument("Scene draw viewport outside canvas");}
    if(draw.composite.mode!=CompositeMode::copy&&draw.composite.mode!=CompositeMode::half&&draw.composite.mode!=CompositeMode::quarterSource&&draw.composite.mode!=CompositeMode::quarterDestination&&draw.composite.mode!=CompositeMode::displace&&draw.composite.mode!=CompositeMode::projectedShadow&&draw.composite.mode!=CompositeMode::additive&&draw.composite.mode!=CompositeMode::runOutline&&draw.composite.mode!=CompositeMode::tintOutline)throw std::invalid_argument("Unsupported scene composite");
    if((unreadyOut || (allIndexedReady && *allIndexedReady)) &&
       draw.composite.mode!=CompositeMode::tintOutline &&
       !(draw.rowEffect && draw.rowEffect->kind==RowEffectKind::sampleDestination) &&
       !(draw.composite.mode==CompositeMode::additive && limits_.batchAdditiveSprites)){
        bool readyNow=false;
        if(draw.composite.mode==CompositeMode::projectedShadow){
            if(const auto* sprite=std::get_if<assets::Sprite>(&resource.image);sprite&&draw.clip){
                const auto& f=sprite->frames[draw.frame];
                const auto r=draw.viewport.value_or(viewport_);
                const auto top=y+height/2;
                if(!f.width||!f.height||x<r.left||x+width+height/2>r.right||top>=r.bottom||top+height<=r.top){
                    readyNow=true;
                }else{
                    const int first=int(std::max<std::int64_t>(0,r.top-top));
                    const int last=int(std::min(height,std::int64_t(r.bottom)-top));
                    readyNow=(first>=last)||cache_.isShadowReady(draw.resource,cached->revision,draw.frame,ShadowRows{first,last});
                }
            }
        }else if(indexed){
            readyNow=cache_.isIndexedReady(draw.resource,cached->revision,draw.frame);
        }
        if(!readyNow){
            if(allIndexedReady)*allIndexedReady=false;
            if(unreadyOut)unreadyOut->push_back(drawIndex);
        }
    }
    if(draw.rowEffect){
        const auto* sprite=std::get_if<assets::Sprite>(&resource.image);if(!sprite)throw std::invalid_argument("Row effect requires owned SPR runs");
        const auto clip=draw.viewport.value_or(viewport_);
        (void)planRowEffect(sprite->frames[draw.frame],*draw.rowEffect,x,y,clip.left,clip.top,clip.right,clip.bottom,viewport_.right,viewport_.bottom);
    }
    if(draw.composite.mode==CompositeMode::tintOutline){
        const auto* sprite=std::get_if<assets::Sprite>(&resource.image);const auto clip=draw.viewport.value_or(viewport_);
        if(!sprite||!draw.colours||!draw.clip||x<clip.left||x+width>clip.right||
           std::any_of(draw.colours->begin(),draw.colours->end(),[&](auto value){return value!=(*draw.colours)[0];}))
            throw std::invalid_argument("Tint outline requires an owned SPR, uniform tint and unclipped horizontal geometry");
        const auto& f=sprite->frames[draw.frame];
        if(f.opaqueRuns.empty()&&std::any_of(f.opaqueMask.begin(),f.opaqueMask.end(),[](auto value){return value!=0;}))
            throw std::invalid_argument("Tint outline lacks encoded run boundaries");
        (void)tintOutlineSpans(f,x,y,clip.top,clip.bottom,viewport_.right,viewport_.bottom);
    }
    if(draw.composite.mode==CompositeMode::runOutline){
        const auto* sprite=std::get_if<assets::Sprite>(&resource.image);
        if(!sprite||(sprite->frames[draw.frame].opaqueRuns.empty()&&std::any_of(sprite->frames[draw.frame].opaqueMask.begin(),sprite->frames[draw.frame].opaqueMask.end(),[](auto v){return v!=0;})))
            throw std::invalid_argument("Run outline requires preserved SPR run boundaries");
    }
    if(draw.composite.mode==CompositeMode::projectedShadow){
        const auto* sprite=std::get_if<assets::Sprite>(&resource.image);if(!sprite||!draw.clip)throw std::invalid_argument("Projected shadow requires clipped SPR input");
        const auto r=draw.viewport.value_or(viewport_);const auto top=y+height/2;
        if(x>=r.left&&x+width+height/2<=r.right&&top<r.bottom&&top+height>r.top){
            const int first=int(std::max<std::int64_t>(0,r.top-top)),last=int(std::min(height,std::int64_t(r.bottom)-top));
            if(width+last/2>2048)throw std::invalid_argument("Projected shadow exceeds storage");
            validateShadowStorage(sprite->frames[draw.frame],x,top,{first,last},{viewport_.right,viewport_.bottom});
        }
    }
    if(draw.composite.mode==CompositeMode::displace){const auto& c=draw.composite;if(!c.rowPeriod||c.rowPeriod>16)throw std::invalid_argument("Invalid displacement period");int reach=0;for(unsigned i=0;i<c.rowPeriod;++i){if(c.rowOffsets[i]<0||c.rowOffsets[i]>16)throw std::invalid_argument("Invalid displacement offset");reach=std::max(reach,c.rowOffsets[i]);}const auto r=draw.viewport.value_or(viewport_);
        const auto left=std::max(x,std::int64_t(r.left)),right=std::min(x+width,std::int64_t(r.right));
        const auto top=std::max(y,std::int64_t(r.top)),bottom=std::min(y+height,std::int64_t(r.bottom));
        if(!c.retainOutsideDisplacement&&left<right&&top<bottom&&(bottom-1)*viewport_.right+right-1+reach>=std::int64_t(viewport_.right)*viewport_.bottom){
            const auto* sprite=std::get_if<assets::Sprite>(&resource.image);
            for(auto row=top;row<bottom;++row)for(auto col=left;col<right;++col){
                if(sprite&&!sprite->frames[draw.frame].opaqueMask.at(std::size_t(row-y)*width+col-x))continue;
                const auto at=row*viewport_.right+col+c.rowOffsets[unsigned(row)%c.rowPeriod];
                if(at>=std::int64_t(viewport_.right)*viewport_.bottom)throw std::invalid_argument("Scene covered displacement samples outside canvas");
            }
        }
    }
    if(width && !draw.clip && (x<0 || y<0 || x+width>viewport_.right || y+height>viewport_.bottom))
        throw std::invalid_argument("Unclipped scene draw outside canvas");
}
void SceneRenderer::draw(const std::vector<SceneDraw>& draws){
    if(limits_.cache.preparedOnly)throw std::runtime_error("Prepared scenes require incremental drawing");
    beginFrame(draws);while(!drawNext(limits_.draws)){}
}
void SceneRenderer::adoptNativeCanvas(const Image& image){
    checkThread();
    if(drawing_)throw std::runtime_error("Cannot hand off into an incomplete World frame");
    if(image.width!=viewport_.right||image.height!=viewport_.bottom||
       image.pixels.size()!=std::size_t(image.width)*image.height||
       std::any_of(image.pixels.begin(),image.pixels.end(),[](auto p){return p>65535;}))
        throw std::invalid_argument("Native World handoff requires matching fully defined RGB565 storage");
    valid_=false;
    renderer_.update(canvas_,0,0,image);
    valid_=true;
}
void SceneRenderer::adoptGpuCanvas(const GpuFrame& frame){
    checkThread();if(drawing_)throw std::runtime_error("Previous scene frame is incomplete");
    valid_=false;
    renderer_.importGpu565(canvas_,frame);
    valid_=true;
}
void SceneRenderer::beginFrame(const std::vector<SceneDraw>& draws,SceneStart start){
    auto owned=draws;
    beginFrame(std::move(owned),start);
}
void SceneRenderer::beginFrame(std::vector<SceneDraw>&& draws,SceneStart start){
    checkThread();if(draws.size()>limits_.draws)throw std::invalid_argument("Scene draw budget exceeded");
    if(drawing_)throw std::runtime_error("Previous scene frame is incomplete");
    if(start!=SceneStart::background&&start!=SceneStart::retainedCanvas)throw std::invalid_argument("Unsupported scene start");
    if(start==SceneStart::background&&!background_)throw std::invalid_argument("Borrowed scene has no background");
    if(start==SceneStart::retainedCanvas&&!valid_)throw std::runtime_error("No complete native canvas to retain");
    ValidateCache vcache;
    std::size_t smallBlendedCount=0;
    const bool checkSmallBatch=limits_.batchSmallSprites;
    for(const auto& draw:draws){
        validate(draw,vcache);
        if(checkSmallBatch&&draw.visible&&!draw.additive&&!draw.colourRectangle&&!draw.rowEffect&&!draw.wholeOpaqueRunClipping&&
           (draw.composite.mode==CompositeMode::half||draw.composite.mode==CompositeMode::quarterSource||draw.composite.mode==CompositeMode::quarterDestination))
            ++smallBlendedCount;
    }
    // Sparse scenes already benefit from the texture-copy batcher. Reserve
    // pixel expansion for dense blended effects such as the Bury burst.
    smallSpriteBatchActive_=checkSmallBatch&&smallBlendedCount>=64;
    const auto ownerProfile=std::getenv("MNM_WORLD_OWNER_PROFILE");
    additiveProfile_={};additiveProfile_.enabled=ownerProfile&&std::strcmp(ownerProfile,"1")==0;
    // Admission errors preserve the previous completed frame. An execution error
    // refuses presentation of partial pixels until a later successful full draw.
    auto owned=std::move(draws);valid_=false;
    if(start==SceneStart::background)renderer_.copy(background_,canvas_,viewport_,0,0);
    pending_=std::move(owned);cursor_=0;drawing_=true;need_.reset();supplied_=false;
}
void SceneRenderer::reclaimPendingBuffer(std::vector<SceneDraw>& out){
    checkThread();
    if(!drawing_&&pending_.empty())out.swap(pending_);
}
std::optional<ResourceUploadRequest> SceneRenderer::request(const SceneDraw& draw){
    if(!draw.visible||draw.additive||draw.colourRectangle||draw.composite.mode==CompositeMode::tintOutline||
       (draw.rowEffect&&draw.rowEffect->kind==RowEffectKind::sampleDestination))return {};
    if(draw.composite.mode!=CompositeMode::projectedShadow)return cache_.request(draw.resource,draw.frame,draw.colours?&*draw.colours:nullptr);
    const auto& f=std::get<assets::Sprite>(resources_.resident(draw.resource).image).frames.at(draw.frame);
    const auto r=draw.viewport.value_or(viewport_);
    const auto left=std::int64_t(draw.anchorX)-f.originX,top=std::int64_t(draw.anchorY)-f.originY+f.height/2;
    if(!f.width||!f.height||left<r.left||left+f.width+f.height/2>r.right||top>=r.bottom||top+f.height<=r.top)return {};
    const int first=int(std::max<std::int64_t>(0,r.top-top)),last=int(std::min<std::int64_t>(f.height,r.bottom-top));
    if(first>=last)return {};
    return cache_.request(draw.resource,draw.frame,nullptr,ShadowRows{first,last});
}
std::optional<SceneUploadNeed> SceneRenderer::uploadNeed() const{checkThread();return supplied_?std::nullopt:need_;}
void SceneRenderer::supplyUpload(const SceneUploadNeed& need,PreparedSpriteFrame prepared){
    checkThread();if(!drawing_||!need_||supplied_||need.draw!=cursor_||!(need.request==need_->request))throw std::runtime_error("Stale scene upload completion");
    // Verify geometry without scanning/converting pixels on the GUI thread.
    const auto& resource=resources_.resident(need.request.id);int width=0,height=0,ox=0,oy=0;
    std::visit([&](const auto& image){using T=std::decay_t<decltype(image)>;
        if constexpr(std::is_same_v<T,assets::Sprite>){const auto& f=image.frames.at(need.request.frame);width=f.width;height=f.height;ox=f.originX;oy=f.originY;}
        else{width=image.width;height=image.height;}
    },resource.image);
    if(need.request.shadow){const auto r=*need.request.shadow;width+=r.last/2;height=(r.last-r.first+1)/2;ox=oy=0;}
    if(prepared.pixels.width!=width||prepared.pixels.height!=height||prepared.originX!=ox||prepared.originY!=oy)throw std::runtime_error("Prepared upload geometry differs");
    cache_.supply(need.request,std::move(prepared));supplied_=true;
}
bool SceneRenderer::drawAdditives(std::size_t end,std::chrono::steady_clock::time_point deadline,std::size_t& uploadBytes){
    const bool rectangles=bool(pendingDraw(cursor_).additive);
    if(!(rectangles?limits_.batchAdditiveRectangles:limits_.batchAdditiveSprites)||GlBlitter::isolatedRecoveryEnabled())return false;
    using Clock=std::chrono::steady_clock;
    const auto elapsed=[](auto start){return std::chrono::duration<double,std::milli>(Clock::now()-start).count();};
    auto phase=additiveProfile_.enabled?Clock::now():Clock::time_point{};
    struct Source {const assets::SpriteFrame* frame;const SpriteColourTable* colours;Rect region;int x,y;std::uint16_t constant;};
    std::vector<Source> sources;Rect area{};std::size_t visited=0,next=cursor_;
    const assets::ResourceId* lastAddId=nullptr;
    const assets::Sprite* lastAddSprite=nullptr;
    const auto cap=rectangles?limits_.maxAdditiveRectangles:limits_.maxAdditiveSprites;
    for(;next<end&&next-cursor_<cap;++next){
        if(next!=cursor_&&std::chrono::steady_clock::now()>=deadline)break;
        const auto& d=pendingDraw(next);
        if(!d.visible||!d.clip||bool(d.additive)!=rectangles||d.colourRectangle||d.rowEffect||d.wholeOpaqueRunClipping)break;
        const assets::SpriteFrame* frame=nullptr;std::uint16_t constant=0;
        std::int64_t x=d.anchorX,y=d.anchorY;int width=0,height=0;
        if(rectangles){
            const auto& a=*d.additive;
            // The recovered rectangle kernel wraps each addition to16bits
            // before clamping. Only this domain is associative for every
            // possible destination channel; larger increments stay serial.
            if(a.channels[0]>65535-31||a.channels[1]>65535-63||a.channels[2]>65535-31)break;
            width=a.width;height=a.height;
            constant=std::uint16_t((std::min(unsigned(a.channels[0]),31u)<<11)|(std::min(unsigned(a.channels[1]),63u)<<5)|std::min(unsigned(a.channels[2]),31u));
        }else{
            if(!d.colours||d.composite.mode!=CompositeMode::additive)break;
            const assets::Sprite* sprite=nullptr;
            if(hasValidatedMeta_&&validatedMetaScratch_[next].resource){
                sprite=std::get_if<assets::Sprite>(&validatedMetaScratch_[next].resource->image);
            }else if(lastAddId&&*lastAddId==d.resource){
                sprite=lastAddSprite;
            }else{
                const auto& resource=limits_.cache.residentOnly?resources_.resident(d.resource):resources_.load(d.resource);
                sprite=std::get_if<assets::Sprite>(&resource.image);
                lastAddId=&d.resource;lastAddSprite=sprite;
            }
            if(!sprite||sprite->storage!=assets::SpriteStorage::indexed8)break;
            frame=&sprite->frames.at(d.frame);width=frame->width;height=frame->height;
            x-=frame->originX;y-=frame->originY;
        }
        const auto clip=d.viewport.value_or(viewport_);
        const auto left=std::max(x,std::int64_t(clip.left)),top=std::max(y,std::int64_t(clip.top));
        const auto right=std::min(x+width,std::int64_t(clip.right)),bottom=std::min(y+height,std::int64_t(clip.bottom));
        if(left>=right||top>=bottom)continue;
        const Rect region{int(left),int(top),int(right),int(bottom)};
        const Rect combined=sources.empty()?region:Rect{std::min(area.left,region.left),std::min(area.top,region.top),std::max(area.right,region.right),std::max(area.bottom,region.bottom)};
        const auto pixels=std::size_t(right-left)*(bottom-top);
        const auto cost=std::size_t(combined.right-combined.left)*(combined.bottom-combined.top)*4+(additiveMask_?0:128*128*4);
        if(combined.right-combined.left>128||combined.bottom-combined.top>128||visited+pixels>65536||cost>uploadBytes)break;
        area=combined;visited+=pixels;sources.push_back({frame,d.colours?&*d.colours:nullptr,region,int(x),int(y),constant});
    }
    if(next-cursor_<2)return false;
    if(additiveProfile_.enabled){additiveProfile_.planningMs+=elapsed(phase);++additiveProfile_.batches;(rectangles?additiveProfile_.rectangles:additiveProfile_.sprites)+=next-cursor_;additiveProfile_.visitedPixels+=visited;phase=Clock::now();}
    if(!sources.empty()){
        Image pixels{area.right-area.left,area.bottom-area.top,{}};
        pixels.pixels.swap(additivePixelsScratch_);
        pixels.pixels.assign(std::size_t(pixels.width)*pixels.height,0u);
        for(const auto& s:sources){
            const std::uint8_t* maskData=s.frame?s.frame->opaqueMask.data():nullptr;
            const std::uint8_t* idxData=s.frame?std::get<std::vector<std::uint8_t>>(s.frame->pixels).data():nullptr;
            const auto* palData=s.colours?s.colours->data():nullptr;
            const int fw=s.frame?int(s.frame->width):0;
            for(int y=s.region.top;y<s.region.bottom;++y){
                std::uint32_t* dstRow=pixels.pixels.data()+std::size_t(y-area.top)*pixels.width;
                if(s.frame){
                    const std::size_t srcRowOff=std::size_t(y-s.y)*fw;
                    for(int x=s.region.left;x<s.region.right;++x){
                        const std::size_t at=srcRowOff+std::size_t(x-s.x);
                        if(!maskData[at])continue;
                        const auto colour=palData[idxData[at]];
                        auto& sum=dstRow[x-area.left];
                        sum=(std::min((sum>>11)+(colour>>11),31u)<<11)|(std::min(((sum>>5)&63u)+((colour>>5)&63u),63u)<<5)|std::min((sum&31u)+(colour&31u),31u);
                    }
                }else{
                    const auto colour=s.constant;
                    const std::uint32_t cr=colour>>11,cg=(colour>>5)&63u,cb=colour&31u;
                    for(int x=s.region.left;x<s.region.right;++x){
                        auto& sum=dstRow[x-area.left];
                        sum=(std::min((sum>>11)+cr,31u)<<11)|(std::min(((sum>>5)&63u)+cg,63u)<<5)|std::min((sum&31u)+cb,31u);
                    }
                }
            }
        }
        // Saturating nonnegative channel sums are associative. Zero source
        // words leave uncovered destination pixels unchanged, including holes.
        if(additiveProfile_.enabled){additiveProfile_.combinationMs+=elapsed(phase);phase=Clock::now();}
        if(!additiveSource_)additiveSource_=renderer_.allocate(128,128,spriteFormat);
        if(!additiveMask_){additiveMask_=renderer_.create({128,128,std::vector<std::uint32_t>(128*128,1)},{8,{}});uploadBytes-=128*128*4;}
        renderer_.update(additiveSource_,0,0,pixels);uploadBytes-=pixels.pixels.size()*4;
        pixels.pixels.swap(additivePixelsScratch_);
        if(additiveProfile_.enabled){additiveProfile_.uploadMs+=elapsed(phase);additiveProfile_.uploadPixels+=std::size_t(pixels.width)*pixels.height;phase=Clock::now();}
        SpriteComposite mode;mode.mode=CompositeMode::additive;
        renderer_.composite(additiveSource_,canvas_,{0,0,pixels.width,pixels.height},area.left,area.top,additiveMask_,mode);
        if(additiveProfile_.enabled)additiveProfile_.compositeMs+=elapsed(phase);
    }
    cursor_=next;need_.reset();supplied_=false;return true;
}
bool SceneRenderer::drawDisplacements(std::size_t end,std::chrono::steady_clock::time_point deadline){
    if(!limits_.batchDisplacements||!renderer_.canBatchDestinationSamples())return false;
    if(cursor_+1>=end)return false;
    const auto& d1=pendingDraw(cursor_+1);
    if(!d1.visible||!d1.clip||d1.additive||d1.colourRectangle||d1.rowEffect||d1.composite.mode!=CompositeMode::displace)return false;
    const int W=viewport_.right,H=viewport_.bottom,canvasPixels=W*H;
    if(int(displacementFlat_.size())!=canvasPixels){
        displacementFlat_.assign(std::size_t(canvasPixels),-1);
        displacementRowMin_.assign(std::size_t(H),W);
        displacementRowMax_.assign(std::size_t(H),-1);
    }
    int minY=H,maxY=-1;
    struct Reset {
        std::vector<int>& flat;
        std::vector<int>& rmin;
        std::vector<int>& rmax;
        int W,&minY,&maxY;
        ~Reset(){
            for(int y=minY;y<=maxY;++y){
                const int rx0=rmin[y],rx1=rmax[y];
                if(rx0<=rx1){
                    int* row=flat.data()+std::size_t(y)*W;
                    std::fill(row+rx0,row+rx1+1,-1);
                    rmin[y]=W;rmax[y]=-1;
                }
            }
        }
    } reset{displacementFlat_,displacementRowMin_,displacementRowMax_,W,minY,maxY};
    auto& changes=displacementChanges_;
    std::size_t next=cursor_,visited=0;
    const assets::ResourceId* lastDispId=nullptr;
    const assets::Sprite* lastDispSprite=nullptr;
    int* const flatData=displacementFlat_.data();
    for(;next<end&&next-cursor_<128;++next){
        if(next!=cursor_&&((next-cursor_)&7u)==0u&&std::chrono::steady_clock::now()>=deadline)break;
        const auto& d=pendingDraw(next);
        if(!d.visible||!d.clip||d.additive||d.colourRectangle||d.rowEffect||d.composite.mode!=CompositeMode::displace)break;
        const assets::Sprite* sprite=nullptr;
        if(lastDispId&&*lastDispId==d.resource){sprite=lastDispSprite;}
        else{
            const auto& resource=limits_.cache.residentOnly?resources_.resident(d.resource):resources_.load(d.resource);
            sprite=std::get_if<assets::Sprite>(&resource.image);
            lastDispId=&d.resource;lastDispSprite=sprite;
        }
        if(!sprite)break;
        const auto& f=sprite->frames.at(d.frame);const auto clip=d.viewport.value_or(viewport_);
        const auto left=std::int64_t(d.anchorX)-f.originX,top=std::int64_t(d.anchorY)-f.originY;
        // Whole-run clipping can split one sprite into several ordered snapshots;
        // preserve that existing path whenever horizontal clipping is required.
        if(f.width>128||f.height>128||visited+std::size_t(f.width)*f.height>65536||
           (d.wholeOpaqueRunClipping&&(left<clip.left||left+f.width>clip.right)))break;
        visited+=std::size_t(f.width)*f.height;changes.clear();
        const auto* maskData=f.opaqueMask.data();
        const int y0=int(std::max(top,std::int64_t(clip.top))),y1=int(std::min(top+f.height,std::int64_t(clip.bottom)));
        const int x0=int(std::max(left,std::int64_t(clip.left))),x1=int(std::min(left+f.width,std::int64_t(clip.right)));
        if(y0<y1&&x0<x1){
            for(int y=y0;y<y1;++y){
                const auto* maskRow=maskData+std::size_t(y-top)*f.width;
                const int rowBase=y*W;
                const int rowOff=d.composite.rowOffsets[unsigned(y)%d.composite.rowPeriod];
                int rowFirst=W,rowLast=-1;
                for(int x=x0;x<x1;++x){
                    if(!maskRow[x-left])continue;
                    const int target=rowBase+x,sample=target+rowOff;
                    if(sample>=canvasPixels)continue; // preflight admits only the explicit retain-outside policy
                    const int prior=flatData[sample];
                    changes.emplace_back(target,prior==-1?sample:prior);
                    if(rowFirst==W)rowFirst=x;
                    rowLast=x;
                }
                if(rowLast>=rowFirst){
                    if(rowFirst<displacementRowMin_[y])displacementRowMin_[y]=rowFirst;
                    if(rowLast>displacementRowMax_[y])displacementRowMax_[y]=rowLast;
                    if(y<minY)minY=y;
                    if(y>maxY)maxY=y;
                }
            }
            // All samples for this sprite refer to the state before this sprite.
            for(const auto& change:changes)flatData[change.first]=change.second;
        }
    }
    if(next-cursor_<2)return false;
    auto& spans=displacementSpans_;spans.clear();
    for(int y=minY;y<=maxY;++y){
        const int rx0=displacementRowMin_[y],rx1=displacementRowMax_[y];
        if(rx0>rx1)continue;
        displacementRowMin_[y]=W;displacementRowMax_[y]=-1;
        const int rowBase=y*W;
        int* rowPtr=flatData+rowBase;
        for(int x=rx0;x<=rx1;++x){
            const int src=rowPtr[x];
            if(src==-1)continue;
            rowPtr[x]=-1;
            if(src==rowBase+x)continue;
            int sy=y,sx=src-rowBase;
            if(sx>=W){
                if(sx<2*W){sx-=W;++sy;}
                else{sy=src/W;sx=src-sy*W;}
            }
            if(!spans.empty()){auto& s=spans.back();if(s.y==y&&s.sourceY==sy&&s.x+s.width==x&&s.sourceX+s.width==sx){++s.width;continue;}}
            spans.push_back({x,y,sx,sy,1});
        }
    }
    minY=H;maxY=-1;
    renderer_.sampleDestination(canvas_,spans);cursor_=next;need_.reset();supplied_=false;return true;
}
bool SceneRenderer::drawSmallSprites(std::size_t end,std::chrono::steady_clock::time_point deadline){
    if(!smallSpriteBatchActive_||!renderer_.canBatchSmallSprites())return false;
    const auto before=cursor_;
    std::vector<SmallColourDraw> writes;writes.reserve(4096);
    const auto flush=[&]{if(!writes.empty()){renderer_.smallSpriteRects(canvas_,writes);writes.clear();}};
    const auto append=[&](SmallColourDraw write){writes.push_back(std::move(write));if(writes.size()==4096)flush();};
    while(cursor_<end&&(cursor_==before||std::chrono::steady_clock::now()<deadline)){
        const auto& draw=pendingDraw(cursor_);
        if(!draw.visible){++cursor_;continue;}
        const auto mode=draw.composite.mode;
        if(draw.additive||draw.colourRectangle||draw.rowEffect||draw.wholeOpaqueRunClipping||
           (mode!=CompositeMode::copy&&mode!=CompositeMode::half&&mode!=CompositeMode::quarterSource&&mode!=CompositeMode::quarterDestination))break;
        const auto& resource=limits_.cache.residentOnly?resources_.resident(draw.resource):resources_.load(draw.resource);
        const auto* sprite=std::get_if<assets::Sprite>(&resource.image);if(!sprite)break;
        const auto& frame=sprite->frames.at(draw.frame);
        if(!frame.width||!frame.height||frame.width>32||frame.height>32)break;
        // Reuse the canonical source/palette/mask preparation. Only covered
        // pixels become writes, including opaque palette index/word zero.
        const auto source=prepareSpriteFrame(*sprite,draw.frame,draw.colours?&*draw.colours:nullptr);
        const auto x=std::int64_t(draw.anchorX)-source.originX,y=std::int64_t(draw.anchorY)-source.originY;
        const auto clip=draw.clip?draw.viewport.value_or(viewport_):viewport_;
        const auto l=std::max(x,std::int64_t(clip.left)),t=std::max(y,std::int64_t(clip.top));
        const auto r64=std::min(x+frame.width,std::int64_t(clip.right)),b64=std::min(y+frame.height,std::int64_t(clip.bottom));
        if(l>=r64||t>=b64){++cursor_;continue;}
        // Intersect in wide coordinates before narrowing extreme clipped anchors.
        const int left=int(l),top=int(t),right=int(r64),bottom=int(b64);
        const auto index=[&](int px,int py){return std::size_t(py-y)*frame.width+std::size_t(px-x);};
        for(int py=top;py<bottom;py+=2)for(int px=left;px<right;px+=2){
            const int r=std::min(px+2,right),b=std::min(py+2,bottom);
            SmallColourDraw tile{{px,py,r,b},{},mode};bool covered=true;
            for(int ty=py;ty<b;++ty)for(int tx=px;tx<r;++tx){const auto i=index(tx,ty);
                covered=covered&&source.mask.pixels[i]!=0;tile.pixels[std::size_t(ty-py)*2+tx-px]=source.pixels.pixels[i];}
            if(covered)append(tile);
            else for(int ty=py;ty<b;++ty)for(int tx=px;tx<r;++tx){const auto i=index(tx,ty);
                if(source.mask.pixels[i])append({{tx,ty,tx+1,ty+1},{source.pixels.pixels[i],0,0,0},mode});}
        }
        ++cursor_;
    }
    // The existing kernel retains input order for each destination pixel,
    // including every integer rounding step across overlapping sprites.
    flush();
    if(cursor_!=before){need_.reset();supplied_=false;return true;}
    return false;
}
void SceneRenderer::batch(const std::function<void()>& operations){
    checkThread();
    renderer_.batch(operations);
}
void SceneRenderer::preuploadPending(const std::function<PreparedSpriteFrame(const ResourceUploadRequest&)>& prepare){
    checkThread();
    if(!drawing_||cursor_!=0||!limits_.cache.preparedOnly||!cache_.hasIndexedAtlas()||!prepare)return;
    struct ResSlot {
        const assets::ResourceId* id=nullptr;
        std::uint64_t rev=0;
        bool indexed=false;
    };
    std::array<ResSlot,4> resCache{};
    std::size_t resCacheNext=0;
    auto lookupIndexed=[&](const assets::ResourceId& id,std::uint64_t& revOut,bool& indexedOut){
        for(const auto& slot:resCache){
            if(slot.id&&*slot.id==id){revOut=slot.rev;indexedOut=slot.indexed;return;}
        }
        const auto& res=resources_.resident(id);
        const auto* spr=std::get_if<assets::Sprite>(&res.image);
        revOut=res.revision;
        indexedOut=(spr&&spr->storage==assets::SpriteStorage::indexed8)||std::holds_alternative<assets::PcxImage>(res.image);
        resCache[resCacheNext]={&id,revOut,indexedOut};
        resCacheNext=(resCacheNext+1u)&3u;
    };
    const std::size_t total=pendingCount();
    for(std::size_t di=0;di<total;++di){
        const auto& draw=pendingDraw(di);
        if(!draw.visible||draw.additive||draw.colourRectangle||draw.composite.mode==CompositeMode::tintOutline||
           (draw.rowEffect&&draw.rowEffect->kind==RowEffectKind::sampleDestination))continue;
        if(draw.composite.mode==CompositeMode::additive&&limits_.batchAdditiveSprites)continue;
        if(draw.composite.mode!=CompositeMode::projectedShadow){
            std::uint64_t rev=0;bool indexed=false;
            lookupIndexed(draw.resource,rev,indexed);
            if(indexed&&cache_.isIndexedReady(draw.resource,rev,draw.frame))continue;
        }
        const auto req=request(draw);
        if(!req||cache_.ready(*req))continue;
        cache_.supply(*req,prepare(*req));
        auto unlimited=std::numeric_limits<std::size_t>::max();
        while(!cache_.advance(*req,unlimited)){}
    }
}
bool SceneRenderer::drawNext(std::size_t budget){
    return drawNext(SceneBatchBudget{budget,std::numeric_limits<std::size_t>::max(),std::chrono::hours(1)});
}
bool SceneRenderer::drawNext(const SceneBatchBudget& budget){
    checkThread();if(!drawing_)throw std::runtime_error("No admitted scene frame");
    if(!budget.draws||budget.draws>limits_.draws||budget.uploadBytes<8192||budget.time.count()<=0)throw std::invalid_argument("Invalid scene batch budget");
    const auto deadline=std::chrono::steady_clock::now()+budget.time;auto bytes=budget.uploadBytes;
    const std::size_t total=pendingCount();
    const auto end=cursor_+std::min(budget.draws,total-cursor_);
    try{renderer_.batch([&]{
        bool first=true;
        const bool checkClockEveryDraw=budget.time<std::chrono::milliseconds(5);
        const bool hasAtlas=cache_.hasIndexedAtlas();
        std::size_t clockTick=0;
        struct DrawResSlot {
            std::uint64_t hash=0;
            const assets::ResourceId* id=nullptr;
            std::uint64_t rev=0;
            bool indexed=false;
        };
        std::array<DrawResSlot,64> drawResCache{};
        const DrawResSlot* lastDrawRes=nullptr;
        const bool usePrevalidated=hasValidatedMeta_;
        while(cursor_<end && (first||(!checkClockEveryDraw&&(++clockTick&31u)!=0u)||std::chrono::steady_clock::now()<deadline)){first=false;const auto& draw=pendingDraw(cursor_);
            if(!draw.visible){++cursor_;need_.reset();supplied_=false;continue;}
            if(hasAtlas&&!draw.additive&&!draw.colourRectangle&&!draw.rowEffect&&!draw.wholeOpaqueRunClipping&&
               draw.composite.mode!=CompositeMode::additive&&
               draw.composite.mode!=CompositeMode::tintOutline&&
               !(smallSpriteBatchActive_&&(draw.composite.mode==CompositeMode::copy||draw.composite.mode==CompositeMode::half||draw.composite.mode==CompositeMode::quarterSource||draw.composite.mode==CompositeMode::quarterDestination))){
                if(draw.composite.mode==CompositeMode::projectedShadow){
                    if(usePrevalidated&&draw.clip){
                        const auto& meta=validatedMetaScratch_[cursor_];
                        const auto* spr=meta.resource?std::get_if<assets::Sprite>(&meta.resource->image):nullptr;
                        if(spr){
                            const auto& f=spr->frames[draw.frame];
                            if(!f.width||!f.height){++cursor_;need_.reset();supplied_=false;continue;}
                            const auto r=draw.viewport.value_or(viewport_);
                            const auto left=std::int64_t(draw.anchorX)-f.originX;
                            const auto top=std::int64_t(draw.anchorY)-f.originY+f.height/2;
                            if(left<r.left||left+f.width+f.height/2>r.right||top>=r.bottom||top+f.height<=r.top){
                                ++cursor_;need_.reset();supplied_=false;continue;
                            }
                            const int firstRow=int(std::max<std::int64_t>(0,r.top-top));
                            const int lastRow=int(std::min<std::int64_t>(f.height,r.bottom-top));
                            if(firstRow>=lastRow){++cursor_;need_.reset();supplied_=false;continue;}
                            SpriteComposite darken;darken.mode=CompositeMode::half;
                            try{
                                if(cache_.drawShadowFast(draw.resource,meta.revision,draw.frame,ShadowRows{firstRow,lastRow},
                                    canvas_,int(left),int(top+firstRow),viewport_,darken)){
                                    ++cursor_;need_.reset();supplied_=false;continue;
                                }
                            }catch(...){
                                DiagnosticCall diagnostic("scene_draw",{std::uint64_t(cursor_),std::uint64_t(end),std::uint64_t(draw.frame),std::uint64_t(draw.anchorX),std::uint64_t(draw.anchorY),std::uint64_t(draw.composite.mode),canvas_});
                                diagnostic.label(draw.resource.name);
                                throw;
                            }
                        }
                    }
                }else{
                    std::uint64_t resRev=0;bool resIndexed=false;
                    if(usePrevalidated){
                        const auto& meta=validatedMetaScratch_[cursor_];
                        resRev=meta.revision;resIndexed=meta.indexed;
                    }else if(lastDrawRes&&lastDrawRes->id&&(lastDrawRes->id==&draw.resource||*lastDrawRes->id==draw.resource)){
                        resRev=lastDrawRes->rev;resIndexed=lastDrawRes->indexed;
                    }else{
                        const auto dh=ValidateCache::hashId(draw.resource);
                        auto& dslot=drawResCache[dh&63u];
                        if(dslot.id&&dslot.hash==dh&&*dslot.id==draw.resource){
                            resRev=dslot.rev;resIndexed=dslot.indexed;lastDrawRes=&dslot;
                        }else{
                            const auto& res=limits_.cache.residentOnly?resources_.resident(draw.resource):resources_.load(draw.resource);
                            const auto* spr=std::get_if<assets::Sprite>(&res.image);
                            resRev=res.revision;
                            resIndexed=(spr&&spr->storage==assets::SpriteStorage::indexed8)||std::holds_alternative<assets::PcxImage>(res.image);
                            dslot={dh,&draw.resource,resRev,resIndexed};
                            lastDrawRes=&dslot;
                        }
                    }
                    if(resIndexed){
                        try{
                            if(cache_.drawIndexedFast(draw.resource,resRev,draw.frame,canvas_,draw.anchorX,draw.anchorY,
                                draw.clip?std::make_optional(draw.viewport.value_or(viewport_)):std::nullopt,draw.colours.get(),draw.composite,draw.colours.stamp())){
                                ++cursor_;need_.reset();supplied_=false;continue;
                            }
                        }catch(...){
                            DiagnosticCall diagnostic("scene_draw",{std::uint64_t(cursor_),std::uint64_t(end),std::uint64_t(draw.frame),std::uint64_t(draw.anchorX),std::uint64_t(draw.anchorY),std::uint64_t(draw.composite.mode),canvas_});
                            diagnostic.label(draw.resource.name);
                            throw;
                        }
                    }
                }
            }
            DiagnosticCall diagnostic("scene_draw",{std::uint64_t(cursor_),std::uint64_t(end),std::uint64_t(draw.frame),std::uint64_t(draw.anchorX),std::uint64_t(draw.anchorY),std::uint64_t(draw.composite.mode),canvas_});
            diagnostic.label(draw.resource.name);
            if((draw.additive||draw.composite.mode==CompositeMode::additive)&&drawAdditives(end,deadline,bytes))continue;
            if(limits_.cacheColourRectangles&&limits_.batchSmallColourRectangles&&draw.visible&&draw.colourRectangle&&
               draw.composite.mode!=CompositeMode::additive&&
               draw.colourRectangle->pixels.width<=2&&draw.colourRectangle->pixels.height<=2){
                std::vector<SmallColourDraw> small;
                // Consume only this caller's admitted draw/time budget. A sprite,
                // hidden draw or larger primitive is an ordering barrier.
                do{
                    const auto& next=pendingDraw(cursor_);
                    if(!next.visible||!next.colourRectangle||next.composite.mode==CompositeMode::additive||next.colourRectangle->pixels.width>2||next.colourRectangle->pixels.height>2)break;
                    const auto& image=next.colourRectangle->pixels;const auto clip=next.viewport.value_or(viewport_);
                    const int left=std::max(next.anchorX,clip.left),top=std::max(next.anchorY,clip.top);
                    const int right=int(std::min<std::int64_t>(std::int64_t(next.anchorX)+image.width,clip.right));
                    const int bottom=int(std::min<std::int64_t>(std::int64_t(next.anchorY)+image.height,clip.bottom));
                    if(left<right&&top<bottom){
                        SmallColourDraw write{{left,top,right,bottom},{},next.composite.mode};
                        for(int y=top;y<bottom;++y)for(int x=left;x<right;++x)
                            write.pixels[std::size_t(y-top)*2+x-left]=image.pixels[std::size_t(y-next.anchorY)*image.width+x-next.anchorX];
                        small.push_back(write);
                    }
                    ++cursor_;
                }while(cursor_<end&&small.size()<512&&std::chrono::steady_clock::now()<deadline);
                renderer_.smallColourRects(canvas_,small);need_.reset();supplied_=false;continue;
            }
            if(drawSmallSprites(end,deadline))continue;
            if(draw.composite.mode==CompositeMode::displace&&!hasAtlas&&drawDisplacements(end,deadline))continue;
            if(limits_.cache.preparedOnly){const auto req=request(draw);
                if(req&&!cache_.ready(*req)){
                    if(need_&&!(need_->request==*req))throw std::runtime_error("Resource changed during pending upload");
                    if(!need_){need_=SceneUploadNeed{cursor_,*req};supplied_=false;}
                    if(!supplied_)break;
                    const auto before=bytes;
                    if(!cache_.advance(*req,bytes)){if(bytes==before)break;else continue;}
                }
            }
            if(draw.visible&&draw.rowEffect){
                const auto& resource=limits_.cache.residentOnly?resources_.resident(draw.resource):resources_.load(draw.resource);
                const auto& frame=std::get<assets::Sprite>(resource.image).frames.at(draw.frame);const auto clip=draw.viewport.value_or(viewport_);
                const auto plan=planRowEffect(frame,*draw.rowEffect,std::int64_t(draw.anchorX)-frame.originX,std::int64_t(draw.anchorY)-frame.originY,
                    clip.left,clip.top,clip.right,clip.bottom,viewport_.right,viewport_.bottom);
                const bool sample=draw.rowEffect->kind==RowEffectKind::sampleDestination;
                std::vector<DestinationSample> samples;
                std::size_t sampled=0;
                bool regional=sample&&renderer_.canBatchDestinationSamples();
                if(regional)for(const auto& span:plan){
                    auto destination=span.destination,source=span.sample;int copied=0;
                    while(copied<span.count){
                        const int x=int(destination%viewport_.right),y=int(destination/viewport_.right);
                        const int sx=int(source%viewport_.right),sy=int(source/viewport_.right);
                        const int count=std::min(span.count-copied,std::min(viewport_.right-x,viewport_.right-sx));
                        sampled+=count;
                        if(sampled>65536||samples.size()==65536){regional=false;break;}
                        samples.push_back({x,y,sx,sy,count});destination+=count;source+=count;copied+=count;
                    }
                    if(!regional)break;
                }
                if(regional)renderer_.sampleDestination(canvas_,samples);
                else{
                    // Oversize and isolated operations retain the frozen-canvas
                    // path; splitting them would change cross-span history.
                    SurfaceId frozen=sample&&!plan.empty()?renderer_.cloneSurface(canvas_):0;
                    try{
                        for(const auto& span:plan){auto destination=span.destination,source=span.sample;int copied=0;
                            while(copied<span.count){
                                const int x=int(destination%viewport_.right),y=int(destination/viewport_.right);
                                const int sx=int(source%viewport_.right),sy=int(source/viewport_.right);
                                const int count=std::min(span.count-copied,std::min(viewport_.right-x,sample?viewport_.right-sx:viewport_.right));
                                if(sample)renderer_.copy(frozen,canvas_,{sx,sy,sx+count,sy+1},x,y);
                                else cache_.drawRegion(draw.resource,draw.frame,canvas_,{span.sourceFirst+copied,span.sourceRow,span.sourceFirst+copied+count,span.sourceRow+1},x,y,draw.colours?&*draw.colours:nullptr);
                                destination+=count;source+=count;copied+=count;
                            }
                        }
                    }catch(...){if(frozen)renderer_.destroy(frozen);throw;}
                    if(frozen)renderer_.destroy(frozen);
                }
            }else if(draw.visible&&draw.composite.mode==CompositeMode::tintOutline){
                const auto& resource=limits_.cache.residentOnly?resources_.resident(draw.resource):resources_.load(draw.resource);
                const auto& f=std::get<assets::Sprite>(resource.image).frames.at(draw.frame);const auto clip=draw.viewport.value_or(viewport_);
                const auto spans=tintOutlineSpans(f,std::int64_t(draw.anchorX)-f.originX,std::int64_t(draw.anchorY)-f.originY,
                    clip.top,clip.bottom,viewport_.right,viewport_.bottom);
                for(const auto& span:spans)for(auto at=span.first;at<span.last;){
                    const int y=int(at/viewport_.right),x=int(at%viewport_.right),end=int(std::min(span.last,(std::int64_t(y)+1)*viewport_.right)-at);
                    const auto colour=(*draw.colours)[0];
                    drawColourRectangle({2,1,{colour,colour}},{0,0,end,1},x,y,{},true);at+=end;
                }
            }else if(draw.visible&&draw.colourRectangle){
                const auto& pixels=draw.colourRectangle->pixels;const auto clip=draw.viewport.value_or(viewport_);
                const auto left=std::max<std::int64_t>(draw.anchorX,clip.left),top=std::max<std::int64_t>(draw.anchorY,clip.top);
                const auto right=std::min<std::int64_t>(std::int64_t(draw.anchorX)+pixels.width,clip.right),bottom=std::min<std::int64_t>(std::int64_t(draw.anchorY)+pixels.height,clip.bottom);
                if(left<right&&top<bottom)drawColourRectangle(pixels,{int(left-draw.anchorX),int(top-draw.anchorY),int(right-draw.anchorX),int(bottom-draw.anchorY)},int(left),int(top),draw.composite);
            }else if(draw.visible&&draw.additive){
                const auto& a=*draw.additive;const auto clip=draw.viewport.value_or(viewport_);
                const auto left=std::max<std::int64_t>(draw.anchorX,clip.left),top=std::max<std::int64_t>(draw.anchorY,clip.top);
                const auto right=std::min<std::int64_t>(std::int64_t(draw.anchorX)+a.width,clip.right),bottom=std::min<std::int64_t>(std::int64_t(draw.anchorY)+a.height,clip.bottom);
                if(left<right&&top<bottom)renderer_.additiveRect(canvas_,{int(left),int(top),int(right),int(bottom)},a.channels);
            }else if(draw.visible){
                bool split=false;
                if(draw.wholeOpaqueRunClipping){
                    if(!draw.clip||draw.composite.mode!=CompositeMode::displace)throw std::invalid_argument("Whole-run clip requires displacement");
                    const auto& resource=limits_.cache.residentOnly?resources_.resident(draw.resource):resources_.load(draw.resource);
                    const auto* sprite=std::get_if<assets::Sprite>(&resource.image);
                    if(!sprite)throw std::invalid_argument("Whole-run clip requires owned SPR runs");
                    const auto& f=sprite->frames.at(draw.frame);const auto clip=draw.viewport.value_or(viewport_);
                    const auto left=std::int64_t(draw.anchorX)-f.originX,top=std::int64_t(draw.anchorY)-f.originY;
                    if(left<clip.left||left+f.width>clip.right){
                        split=true;
                        for(const auto& run:assets::clipWholeOpaqueRuns(f,std::int64_t(clip.left)-left,std::int64_t(clip.right)-left)){
                            const auto y=top+run.row;if(y<clip.top||y>=clip.bottom)continue;
                            cache_.draw(draw.resource,draw.frame,canvas_,draw.anchorX,draw.anchorY,
                                Rect{int(left+run.left),int(y),int(left+run.right),int(y+1)},draw.colours?&*draw.colours:nullptr,draw.composite);
                        }
                    }
                }
                if(!split)cache_.draw(draw.resource,draw.frame,canvas_,draw.anchorX,draw.anchorY,
                    draw.clip?std::make_optional(draw.viewport.value_or(viewport_)):std::nullopt,draw.colours?&*draw.colours:nullptr,draw.composite);
            }
            ++cursor_;need_.reset();supplied_=false;
        }
    });}catch(...){drawing_=false;pending_.clear();need_.reset();throw;}
    const auto used=budget.uploadBytes-bytes;uploadStats_.bytes+=used;++uploadStats_.ticks;uploadStats_.maxTickBytes=std::max(uploadStats_.maxTickBytes,std::uint64_t(used));
    if(cursor_!=total)return false;
    drawing_=false;pending_.clear();pendingPtrs_=nullptr;valid_=true;return true;
}
void SceneRenderer::drawSynchronous(const std::vector<const SceneDraw*>& draws,
                                    SceneStart start,
                                    const SceneBatchBudget& budget,
                                    const std::function<PreparedSpriteFrame(const ResourceUploadRequest&)>& prepare,
                                    GpuFrame* presentOut){
    checkThread();if(draws.size()>limits_.draws)throw std::invalid_argument("Scene draw budget exceeded");
    if(drawing_)throw std::runtime_error("Previous scene frame is incomplete");
    if(start!=SceneStart::background&&start!=SceneStart::retainedCanvas)throw std::invalid_argument("Unsupported scene start");
    if(start==SceneStart::background&&!background_)throw std::invalid_argument("Borrowed scene has no background");
    if(start==SceneStart::retainedCanvas&&!valid_)throw std::runtime_error("No complete native canvas to retain");
    if(!budget.draws||budget.draws>limits_.draws||budget.uploadBytes<8192||budget.time.count()<=0)
        throw std::invalid_argument("Invalid scene batch budget");
    ValidateCache vcache;
    std::size_t smallBlendedCount=0;
    const bool checkSmallBatch=limits_.batchSmallSprites;
    const bool trackUnready=limits_.cache.preparedOnly&&cache_.hasIndexedAtlas()&&static_cast<bool>(prepare);
    const bool saveMeta=limits_.cache.residentOnly;
    unreadyDrawsScratch_.clear();
    if(saveMeta)validatedMetaScratch_.assign(draws.size(),ValidatedDrawMeta{});
    for(std::size_t di=0;di<draws.size();++di){
        const SceneDraw* dp=draws[di];
        if(!dp)throw std::invalid_argument("Null borrowed scene draw");
        const auto& draw=*dp;
        validate(draw,vcache,nullptr,di,trackUnready?&unreadyDrawsScratch_:nullptr,
                 saveMeta?&validatedMetaScratch_[di]:nullptr);
        if(checkSmallBatch&&draw.visible&&!draw.additive&&!draw.colourRectangle&&!draw.rowEffect&&!draw.wholeOpaqueRunClipping&&
           (draw.composite.mode==CompositeMode::half||draw.composite.mode==CompositeMode::quarterSource||draw.composite.mode==CompositeMode::quarterDestination))
            ++smallBlendedCount;
    }
    smallSpriteBatchActive_=checkSmallBatch&&smallBlendedCount>=64;
    const auto ownerProfile=std::getenv("MNM_WORLD_OWNER_PROFILE");
    additiveProfile_={};additiveProfile_.enabled=ownerProfile&&std::strcmp(ownerProfile,"1")==0;
    struct Guard {
        const std::vector<const SceneDraw*>*& ptrs;
        bool& drawing;
        bool& hasMeta;
        ~Guard(){ptrs=nullptr;drawing=false;hasMeta=false;}
    } guard{pendingPtrs_,drawing_,hasValidatedMeta_};
    valid_=false;
    pending_.clear();
    pendingPtrs_=&draws;
    hasValidatedMeta_=saveMeta;
    cursor_=0;drawing_=true;need_.reset();supplied_=false;
    bool completed=false;
    renderer_.batch([&]{
        if(start==SceneStart::background)renderer_.copy(background_,canvas_,viewport_,0,0);
        if(!unreadyDrawsScratch_.empty()){
            for(const std::size_t di:unreadyDrawsScratch_){
                const auto& dd=pendingDraw(di);
                if(hasValidatedMeta_){
                    const auto& meta=validatedMetaScratch_[di];
                    if(meta.indexed&&dd.composite.mode!=CompositeMode::projectedShadow&&
                       dd.composite.mode!=CompositeMode::tintOutline&&!dd.additive&&!dd.colourRectangle&&
                       cache_.isIndexedReady(dd.resource,meta.revision,dd.frame))
                        continue;
                }
                const auto req=request(dd);
                if(!req||cache_.ready(*req))continue;
                cache_.supply(*req,prepare(*req));
                auto unlimited=std::numeric_limits<std::size_t>::max();
                while(!cache_.advance(*req,unlimited)){}
            }
        }
        for(std::size_t i=0;i<100000;++i){
            if(drawNext(budget)){
                if(presentOut)*presentOut=renderer_.presentGpu(canvas_);
                completed=true;
                return;
            }
            if(auto need=uploadNeed())
                supplyUpload(*need,prepare(need->request));
        }
    });
    if(!completed)throw std::length_error("Scene frame exceeded bounded submission iterations");
}
Image SceneRenderer::read(){checkThread();if(!valid_)throw std::runtime_error("No complete scene frame");return renderer_.read(canvas_);}
QImage SceneRenderer::present(){checkThread();if(!valid_)throw std::runtime_error("No complete scene frame");return renderer_.present(canvas_);}
GpuFrame SceneRenderer::presentGpu(){checkThread();if(!valid_)throw std::runtime_error("No complete scene frame");return renderer_.presentGpu(canvas_);}
ResourceCacheStats SceneRenderer::cacheStats() const{checkThread();return cache_.stats();}
void SceneRenderer::release(const assets::ResourceId& id){checkThread();cache_.release(id);}
void SceneRenderer::releaseCachedImages(){
    checkThread();if(drawing_)throw std::runtime_error("Cannot evict images during an incomplete scene frame");
    cache_.clear();
    std::vector<int>().swap(displacementFlat_);
    std::vector<int>().swap(displacementRowMin_);
    std::vector<int>().swap(displacementRowMax_);
    std::vector<std::pair<int,int>>().swap(displacementChanges_);
    std::vector<DestinationSample>().swap(displacementSpans_);
    std::vector<ValidatedDrawMeta>().swap(validatedMetaScratch_);
    std::vector<std::uint32_t>().swap(additivePixelsScratch_);
    if(additiveMask_){renderer_.destroy(additiveMask_);additiveMask_=0;}
    if(additiveSource_){renderer_.destroy(additiveSource_);additiveSource_=0;}
    colourStats_.evictions+=colourCacheStats().entries;colourTiles_.clear();colourHashSlots_.fill(-1);colourHashInit_=true;lastColourTile_=0;
    if(colourMask_){renderer_.destroy(colourMask_);colourMask_=0;}
    if(colourAtlas_){renderer_.destroy(colourAtlas_);colourAtlas_=0;}
}
}
