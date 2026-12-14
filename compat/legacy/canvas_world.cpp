#include "../../protocols/include/mnm/world_effect_raster_v1.h"
#include "../../protocols/include/mnm/world_frame_v1.h"
#include "canvas_world.hpp"
#include <cstdlib>
#include <charconv>
#include "../../protocols/include/mnm/canvas_producers_v3.h"
#include "../../protocols/include/mnm/world_raster_batch_v3.h"
#include <chrono>
#include <cstring>
#include <limits>
#include <stdexcept>
namespace mnm::legacy {
namespace {
using Clock = std::chrono::steady_clock;
double milliseconds(Clock::time_point start) {
  return std::chrono::duration<double, std::milli>(Clock::now() - start)
      .count();
}
int signedWord(unsigned w) {
  std::int32_t v;
  std::memcpy(&v, &w, 4);
  return v;
}
unsigned word(const std::vector<std::uint8_t> &b, std::size_t at) {
  if (at > b.size() || b.size() - at < 4)
    throw std::invalid_argument("Truncated World producer source");
  return b[at] | unsigned(b[at + 1]) << 8 | unsigned(b[at + 2]) << 16 |
         unsigned(b[at + 3]) << 24;
}
} // namespace
WorldDraw producerWorldDraw(const CanvasProducer &c) {
  const auto &r = c.fields;
  if(r[2]==MNM_PRODUCER_COLOUR_RECT){
    if(r[14] || r[15]>3 || !r[19] || r[19]>64 || !r[20] || r[20]>64 || c.bytes().size()!=r[19]*r[20]*2)
      throw std::invalid_argument("Unclosed colour World request");
    WorldDraw draw;draw.x=signedWord(r[8]);draw.y=signedWord(r[9]);draw.backend=12;
    draw.clip={signedWord(r[10]),signedWord(r[11]),signedWord(r[12]),signedWord(r[13])};
    render::Image pixels{int(r[19]),int(r[20]),{}};pixels.pixels.reserve(r[19]*r[20]);
    for(unsigned i=0;i<r[19]*r[20];++i)pixels.pixels.push_back(c.bytes()[i*2]|unsigned(c.bytes()[i*2+1])<<8);
    draw.colourRectangle=render::ColourRectangle{std::move(pixels)};
    draw.composite.mode=r[15]==0?render::CompositeMode::copy:r[15]==1?render::CompositeMode::quarterDestination:r[15]==2?render::CompositeMode::half:render::CompositeMode::quarterSource;
    return draw;
  }
  if(r[2]==MNM_PRODUCER_RGB_ADD){
    if(r[14] || c.bytes().size()!=20 || word(c.bytes(),0)>2048 || word(c.bytes(),4)>2048)
      throw std::invalid_argument("Unclosed additive World request");
    WorldDraw draw;draw.x=signedWord(r[8]);draw.y=signedWord(r[9]);
    draw.clip={signedWord(r[10]),signedWord(r[11]),signedWord(r[12]),signedWord(r[13])};
    render::AdditiveRectangle rectangle;rectangle.width=int(word(c.bytes(),0));rectangle.height=int(word(c.bytes(),4));
    for(unsigned i=0;i<3;++i)rectangle.channels[i]=std::uint16_t(word(c.bytes(),8+i*4));
    draw.additive=rectangle;draw.backend=11;return draw;
  }
  if(r[2]==MNM_PRODUCER_RASTER && r[14]>=8 && r[14]<=MNM_WORLD_EFFECT_CLIPPED_DESTINATION_ROWS){
    if(r[19]<40 || r[19]>1048576 || c.bytes().size()!=r[19]+r[20] ||
       word(c.bytes(),0)!=r[19] || word(c.bytes(),28) || r[23] ||
       !mnm_world_effect_raster(r[14],r[15],r[17],word(c.bytes(),8),r[20]))
      throw std::invalid_argument("Unclosed owned effect producer");
    // Use the canonical tagged decoder, including tint pairs/whole-run rows,
    // rather than casting a wire operation to a composition enum.
    const bool compact = r[14] >= MNM_WORLD_EFFECT_CLIPPED_SOURCE_ROWS;
    const bool sourceRows = r[14] == MNM_WORLD_EFFECT_CLIPPED_SOURCE_ROWS;
    const auto height = word(c.bytes(),8);
    const auto paletteBytes = sourceRows ? 512u : 0u;
    const auto stateBytes = compact ? paletteBytes + 4 * height : r[20];
    const auto payloadBytes = r[19] + stateBytes;
    QByteArray wire(144+payloadBytes,0);
    std::memcpy(wire.data(),MNM_WORLD_MAGIC,8);
    auto put=[&](unsigned at,unsigned v){for(unsigned k=0;k<4;++k)wire[at+k]=char(v>>(k*8));};
    put(8,1);put(12,80);put(16,wire.size());put(20,1);
    put(24,r[5]);put(28,r[6]);put(32,r[7]);put(36,1);put(44,MNM_WORLD_BUILD);
    put(80,64+payloadBytes);put(84,compact ? (sourceRows ? 11 : 12) : r[14]);put(88,r[8]);put(92,r[9]);
    for(unsigned k=0;k<4;++k)put(96+k*4,r[10+k]);
    put(112,r[19]);put(116,r[17]);put(120,stateBytes);put(124,r[16]);put(132,r[15]);
    if(r[14]>=11)put(140,word(c.bytes(),8));
    if (compact) {
      const auto rowData = r[19] + paletteBytes;
      const auto first = word(c.bytes(),rowData);
      const auto amplitude = word(c.bytes(),rowData+4);
      const auto left = std::int64_t(signedWord(r[8])) - signedWord(word(c.bytes(),12));
      const auto width = word(c.bytes(),4);
      if (amplitude == 0 || amplitude > 16 || (!sourceRows && amplitude <= 8) ||
          (left >= signedWord(r[10]) && left + width <= signedWord(r[12])))
        throw std::invalid_argument("Invalid clipped World effect inputs");
      std::memcpy(wire.data()+144,c.bytes().data(),rowData);
      const int center = sourceRows ? amplitude : 8;
      const auto period = 2 * center;
      for (unsigned row = 0; row < height; ++row) {
        const auto sample = std::uint32_t(first + row) % period;
        put(144 + rowData + 4 * row, std::abs(center - int(sample)));
      }
    } else {
      std::memcpy(wire.data()+144,c.bytes().data(),c.bytes().size());
    }
    auto draw=decodeWorldFrame(wire).draws.front();
    if(c.ownedPayload)draw.frame={bool(r[17]),QByteArray::fromRawData(
      reinterpret_cast<const char*>(c.bytes().data()),r[19]),c.ownedPayload};
    return draw;
  }
  if (r[2] != MNM_PRODUCER_RASTER || r[14] > 5 || r[15] > 10 || r[17] > 1 ||
      r[19] < 40 || r[19] > 1048576 || c.bytes().size() != r[19] + r[20] ||
      word(c.bytes(), 0) != r[19] || word(c.bytes(), 28) ||
      r[20] != (r[14] == 3 ? 64u
                : r[17]    ? 512u
                           : 0u))
    throw std::invalid_argument("Unclosed native World producer request");
  WorldDraw draw;
  if (c.ownedPayload) {
    draw.frame = {bool(r[17]),
                  QByteArray::fromRawData(
                      reinterpret_cast<const char *>(c.bytes().data()), r[19]),
                  c.ownedPayload};
  } else
    draw.frame = {
        bool(r[17]),
        QByteArray(reinterpret_cast<const char *>(c.bytes().data()), r[19])};
  // Closed frame bounds and pointer normalization are checked above. Identity
  // hashing belongs to WorldIdentityCache, which retains the digest for reuse.
  draw.x = signedWord(r[8]);
  draw.y = signedWord(r[9]);
  draw.clip = {signedWord(r[10]), signedWord(r[11]), signedWord(r[12]),
               signedWord(r[13])};
  draw.backend = r[15];
  draw.composite.mode = render::CompositeMode(r[14]);
  if (r[14] == 3) {
    // Original leaves may read past the logical last row. Public native World
    // storage has no such backing bytes: preserve those destination pixels.
    // This is an explicit native edge policy, not recovered equivalence.
    draw.composite.retainOutsideDisplacement = true;
    draw.composite.rowPeriod = r[16];
    if (!r[16] || r[16] > 16)
      throw std::invalid_argument("Native World displacement period");
    for (unsigned i = 0; i < 16; ++i) {
      draw.composite.rowOffsets[i] = signedWord(word(c.bytes(), r[19] + i * 4));
      if (draw.composite.rowOffsets[i] < 0 || draw.composite.rowOffsets[i] > 16)
        throw std::invalid_argument("Native World displacement offset");
    }
  } else if (r[17]) {
    render::SpriteColourTable colours{};
    for (unsigned i = 0; i < 256; ++i)
      colours[i] = std::uint16_t(c.bytes()[r[19] + i * 2] |
                                 unsigned(c.bytes()[r[19] + i * 2 + 1]) << 8);
    draw.colours = colours;
  }
  return draw;
}
CanvasWorld::CanvasWorld(render::GlBlitter &renderer,
                         const assets::AssetStore &store)
    : renderer_(renderer), store_(store), resources_(store_),
      bindings_(store_, resources_) {
  const auto alternate=std::getenv("MNM_NATIVE_ALTERNATE_CANVAS");
  alternateStats_.enabled=alternate&&std::strcmp(alternate,"1")==0;
  if(alternateStats_.enabled){
    const auto padding=[](const char* name){
      std::uint32_t value=0;const char* text=std::getenv(name);
      if(text){const auto end=text+std::strlen(text);const auto result=std::from_chars(text,end,value);
        if(result.ec!=std::errc{} || result.ptr!=end)throw std::invalid_argument("Native alternate padding setting");}
      return value;
    };
    alternateStats_.xPadding=padding("MNM_NATIVE_ALTERNATE_PADDING_X");
    alternateStats_.yPadding=padding("MNM_NATIVE_ALTERNATE_PADDING_Y");
  }
}
CanvasWorld::~CanvasWorld(){if(replayBaseline_)renderer_.destroy(replayBaseline_);}
void CanvasWorld::enablePreparedReplay(bool retainCompletedImage){
  if(active_ || completed_ || rollingCompleted_)throw std::logic_error("Prepared replay activation after source updates");
  preparedReplay_=true;
  retainCompletedImage_=retainCompletedImage;
}
render::GpuFrame CanvasWorld::replayPrepared(){
  if(!preparedReplay_ || !resident_ || active_ || !rollingCompleted_ || !baselineCaptured_)
    throw std::logic_error("No completed prepared native World");
  if(preparedReplays_==std::numeric_limits<std::uint64_t>::max())throw std::overflow_error("Prepared World frame exhaustion");
  renderer_.batch([&]{
    renderer_.restoreSurface(replayBaseline_,residentSurface_);
    if(!retainCompletedImage_){
      if(alternate_)alternate_->begin(replayBaseline_);
      scene_->beginFrame(replayDraws_,render::SceneStart::retainedCanvas);
      while(!scene_->drawNext(12320)){}
      if(alternate_){alternate_->copyBack(residentSurface_);alternate_->end();++alternateStats_.copies;}
    }
  });
  ++preparedReplays_;if(alternate_)++alternateStats_.replays;
  return alternate_?renderer_.presentGpu(residentSurface_):scene_->presentGpu();
}
void CanvasWorld::begin(const CanvasProducer &c, const render::Image &native) {
  if (rolling_ || completed_ == std::numeric_limits<unsigned>::max() ||
      c.fields[14] != completed_ + 1)
    throw std::invalid_argument("Native producer/World sequence gap, "
                                "exhaustion or mixed delivery mode");
  beginFrame(c, native);
}
void CanvasWorld::beginRolling(const CanvasProducer &c,
                               const render::Image &native,
                               std::uint64_t sequence) {
  if ((completed_ && !rolling_) ||
      rollingCompleted_ == std::numeric_limits<std::uint64_t>::max() ||
      sequence != rollingCompleted_ + 1 || c.fields[14] != 1)
    throw std::invalid_argument(
        "Rolling World sequence gap, exhaustion or mixed delivery mode");
  beginFrame(c, native);
  rolling_ = true;
  rollingSequence_ = sequence;
}
void CanvasWorld::beginResident(const CanvasProducer &c,render::SurfaceId native,
                                 std::uint64_t sequence) {
  const auto &r=c.fields;
  if(active_ || (scene_ && !resident_) || !sequence ||
     rollingCompleted_==std::numeric_limits<std::uint64_t>::max() ||
     sequence!=rollingCompleted_+1 || r[2]!=MNM_PRODUCER_QUEUE_ENTRY ||
     r[14]!=1 || !r[3])
    throw std::invalid_argument("Resident World identity or sequence");
  profile_={};
  if(preparedReplay_){replayDraws_.clear();baselineCaptured_=false;}
  const bool replace=scene_&&(residentSurface_!=native||canvas_!=r[3]||
      pending_.width!=r[5]||pending_.height!=r[6]);
  if(!scene_||replace) {
    render::SceneLimits limits;
    const auto baseline=std::getenv("MNM_WORLD_COLOUR_CACHE_BASELINE");
    limits.cacheColourRectangles=!baseline||std::strcmp(baseline,"1")!=0;
    const auto smallBaseline=std::getenv("MNM_WORLD_SMALL_COLOUR_BASELINE");
    limits.batchSmallColourRectangles=!smallBaseline||std::strcmp(smallBaseline,"1")!=0;
    const auto spriteBaseline=std::getenv("MNM_WORLD_SMALL_SPRITE_BASELINE");
    limits.batchSmallSprites=!spriteBaseline||std::strcmp(spriteBaseline,"1")!=0;
    const auto additiveBaseline=std::getenv("MNM_WORLD_ADDITIVE_BATCH_BASELINE");
    limits.batchAdditiveSprites=!additiveBaseline||std::strcmp(additiveBaseline,"1")!=0;
    limits.maxAdditiveSprites=512;
    const auto rectangleBaseline=std::getenv("MNM_WORLD_ADDITIVE_RECT_BASELINE");
    limits.batchAdditiveRectangles=!rectangleBaseline||std::strcmp(rectangleBaseline,"1")!=0;
    limits.maxAdditiveRectangles=512;
    limits.cache.indexedAtlas=true;limits.cache.atlasFrames=512;
    // Validate the new owned surface, extent and defined history before
    // retiring the old borrowed scene. Global source ordinals stay contiguous.
    std::unique_ptr<render::GpuAlternateCanvas> nextAlternate;
    if(alternateStats_.enabled){
      nextAlternate=std::make_unique<render::GpuAlternateCanvas>(renderer_,int(r[5]),int(r[6]),alternateStats_.xPadding,alternateStats_.yPadding);
      nextAlternate->begin(native);
    }
    auto next=std::make_unique<render::SceneRenderer>(renderer_,resources_,nextAlternate?nextAlternate->surface():native,
                                                    int(r[5]),int(r[6]),limits);
    scene_=std::move(next);residentSurface_=native;
    alternate_=std::move(nextAlternate);
    if(alternate_)++alternateStats_.publications;
    if(replayBaseline_){renderer_.destroy(replayBaseline_);replayBaseline_=0;}
    baselineCaptured_=false;replayDraws_.clear();
    if(replace)++residentContextChanges_;
  }else if(alternate_)alternate_->begin(native);
  if(alternate_)++alternateStats_.frames;
  pending_={r[14],r[5],r[6],r[5],{}};
  queue_=1;canvas_=r[3];queueDraws_=0;checked_=false;active_=true;bypassed_=false;
  rolling_=resident_=true;rollingSequence_=sequence;
}
void CanvasWorld::beginBypassedResident(const CanvasProducer &c,render::SurfaceId native,
                                        std::uint64_t sequence) {
  const auto &r=c.fields;
  if(active_ || (scene_ && !resident_) || !sequence ||
     rollingCompleted_==std::numeric_limits<std::uint64_t>::max() ||
     sequence!=rollingCompleted_+1 || r[2]!=MNM_PRODUCER_QUEUE_ENTRY ||
     r[14]!=1 || !r[3])
    throw std::invalid_argument("Resident World identity or sequence");
  profile_={};
  if(preparedReplay_){replayDraws_.clear();baselineCaptured_=false;}
  // Invalidate any prior SceneRenderer bound to a different canvas/extent so a
  // later compatibility fallback recreates it for the current surface.
  if(scene_ && (residentSurface_!=native||canvas_!=r[3]||
      pending_.width!=r[5]||pending_.height!=r[6])) {
    scene_.reset();
    alternate_.reset();
    if(replayBaseline_){renderer_.destroy(replayBaseline_);replayBaseline_=0;}
    ++residentContextChanges_;
  }
  residentSurface_=native;
  pending_={r[14],r[5],r[6],r[5],{}};
  queue_=1;canvas_=r[3];queueDraws_=0;checked_=false;active_=true;bypassed_=true;
  rolling_=resident_=true;rollingSequence_=sequence;
}
void CanvasWorld::beginFrame(const CanvasProducer &c,
                             const render::Image &native) {
  profile_ = {};
  const auto started = Clock::now();
  const auto &r = c.fields;
  if (resident_ || active_ || r[2] != MNM_PRODUCER_QUEUE_ENTRY || !r[3] ||
      (canvas_ && canvas_ != r[3]) || native.width != int(r[5]) ||
      native.height != int(r[6]))
    throw std::invalid_argument(
        "Native producer/World handoff identity or sequence gap");
  if (!scene_) {
    render::SceneLimits limits;
    const auto baseline=std::getenv("MNM_WORLD_COLOUR_CACHE_BASELINE");
    limits.cacheColourRectangles=!baseline||std::strcmp(baseline,"1")!=0;
    const auto smallBaseline=std::getenv("MNM_WORLD_SMALL_COLOUR_BASELINE");
    limits.batchSmallColourRectangles=!smallBaseline||std::strcmp(smallBaseline,"1")!=0;
    const auto spriteBaseline=std::getenv("MNM_WORLD_SMALL_SPRITE_BASELINE");
    limits.batchSmallSprites=!spriteBaseline||std::strcmp(spriteBaseline,"1")!=0;
    const auto additiveBaseline=std::getenv("MNM_WORLD_ADDITIVE_BATCH_BASELINE");
    limits.batchAdditiveSprites=!additiveBaseline||std::strcmp(additiveBaseline,"1")!=0;
    limits.maxAdditiveSprites=512;
    const auto rectangleBaseline=std::getenv("MNM_WORLD_ADDITIVE_RECT_BASELINE");
    limits.batchAdditiveRectangles=!rectangleBaseline||std::strcmp(rectangleBaseline,"1")!=0;
    limits.maxAdditiveRectangles=512;
    limits.cache.indexedAtlas = true;limits.cache.atlasFrames=512;
    scene_ = std::make_unique<render::SceneRenderer>(renderer_, resources_,
                                                     native, limits);
  }
  scene_->adoptNativeCanvas(native);
  pending_ = {r[14], r[5], r[6], r[5], {}};
  queue_ = r[14];
  canvas_ = r[3];
  queueDraws_ = 0;
  checked_ = false;
  active_ = true;
  profile_.adoptMs = milliseconds(started);
}
void CanvasWorld::append(const CanvasProducer &c) {
  if (!active_ || c.fields[3] != canvas_ || c.fields[5] != pending_.width ||
      c.fields[6] != pending_.height || queueDraws_ >= 12320 || pending_.draws.size() >= 12320 ||
      totalDraws_ == std::numeric_limits<std::uint64_t>::max())
    throw std::invalid_argument(
        "World producer changed destination or exceeded queue budget");
  if(c.fields[2]==MNM_PRODUCER_FILL){
    const auto& r=c.fields;
    const int left=signedWord(r[10]),top=signedWord(r[11]),right=signedWord(r[12]),bottom=signedWord(r[13]);
    if(!c.bytes().empty()||r[14]>65535||right<left||bottom<top)
      throw std::invalid_argument("Invalid constant World fill");
    const int x0=std::max(0,left),y0=std::max(0,top),x1=std::min(int(pending_.width),right),y1=std::min(int(pending_.height),bottom);
    const auto tiles=x0<x1&&y0<y1?std::size_t((x1-x0+63)/64)*((y1-y0+63)/64):0;
    if(tiles>12320-pending_.draws.size())throw std::invalid_argument("World fill exceeds expanded draw budget");
    // A fill owns its constant, without a source plane or destination snapshot.
    // Tile only the clipped visible area through the existing colour primitive.
    // Order is preserved alongside neighbouring destination-dependent draws.
    for(int y=y0;y<y1;y+=64)for(int x=x0;x<x1;x+=64){
      const int w=std::min(64,x1-x),h=std::min(64,y1-y);
      WorldDraw tile;tile.backend=12;tile.x=x;tile.y=y;tile.clip={x0,y0,x1,y1};
      tile.colourRectangle=render::ColourRectangle{{w,h,std::vector<std::uint32_t>(std::size_t(w)*h,r[14])}};
      pending_.draws.push_back(std::move(tile));
    }
    ++queueDraws_;++totalDraws_;checked_=false;profile_.visibleDraws+=unsigned(tiles);return;
  }
  auto draw = producerWorldDraw(c);
  ++queueDraws_;
  ++totalDraws_;
  checked_ = false;
  if(draw.colourRectangle){pending_.draws.push_back(std::move(draw));++profile_.visibleDraws;return;}
  if(draw.additive){if(draw.additive->width && draw.additive->height){pending_.draws.push_back(std::move(draw));++profile_.visibleDraws;}return;}
  const auto &bytes = c.bytes();
  const auto width = word(bytes, 4), height = word(bytes, 8);
  const auto left = std::int64_t(draw.x) - signedWord(word(bytes, 12));
  const auto top = std::int64_t(draw.y) - signedWord(word(bytes, 16));
  if ((draw.backend == 0 || draw.backend == 9) &&
      (left < draw.clip.left || left + width >= draw.clip.right))
    return;
  if(draw.composite.mode==render::CompositeMode::projectedShadow&&
     (left<draw.clip.left||left+width+height/2>draw.clip.right))return;
  const auto coverageTop =
      top + (draw.composite.mode == render::CompositeMode::projectedShadow
                 ? height / 2
                 : 0);
  if (!width || !height || left >= draw.clip.right ||
      left + width <= draw.clip.left || coverageTop >= draw.clip.bottom ||
      coverageTop + height <= draw.clip.top)
    return;
  pending_.draws.push_back(std::move(draw));
  ++profile_.visibleDraws;
}
void CanvasWorld::recordBypassedDraw(const CanvasProducer &c) {
  if (!active_ || !bypassed_ || c.fields[3] != canvas_ || c.fields[5] != pending_.width ||
      c.fields[6] != pending_.height || queueDraws_ >= 12320)
    throw std::invalid_argument(
        "World producer changed destination or exceeded queue budget");
  ++queueDraws_;
  checked_ = false;
}
void CanvasWorld::completeBypassedResident() {
  if (!active_ || !bypassed_)
    throw std::runtime_error("No bypassed resident World queue to complete");
  checked_ = true;
}
render::Image CanvasWorld::complete(const render::Image &reference) {
  return completeFrame(&reference);
}
render::Image CanvasWorld::completeNormal() { return completeFrame(nullptr); }
void CanvasWorld::completeResident() {
  if(!resident_)throw std::logic_error("Pixel-return World cannot complete as resident");
  completeFrame(nullptr,false);
}
render::Image CanvasWorld::completeFrame(const render::Image *reference, bool exportPixels) {
  if (!active_ || readbacks_ == std::numeric_limits<std::uint64_t>::max())
    throw std::runtime_error("No native producer/World queue to complete or "
                             "readback counter exhausted");
  if(preparedReplay_ && !retainCompletedImage_ && resident_ && !baselineCaptured_){
    if(!replayBaseline_)replayBaseline_=renderer_.cloneSurface(residentSurface_);
    else renderer_.restoreSurface(residentSurface_,replayBaseline_);
    baselineCaptured_=true;
  }
  if (!pending_.draws.empty()) {
    const auto bindingsBefore = bindings_.bindingStats();
    const auto cacheBefore = scene_->cacheStats();
    const auto identitiesBefore = bindings_.identityStats();
    auto started = Clock::now();
    const auto draws = bindings_.display(pending_);
    const auto bindingProfile=bindings_.profile();profile_.binding.enabled=bindingProfile.enabled;
    profile_.binding.identitiesMs+=bindingProfile.identitiesMs;profile_.binding.catalogueMs+=bindingProfile.catalogueMs;
    profile_.binding.resourcesMs+=bindingProfile.resourcesMs;profile_.binding.resolveMs+=bindingProfile.resolveMs;
    if(preparedReplay_ && !retainCompletedImage_ && resident_)replayDraws_.insert(replayDraws_.end(),draws.begin(),draws.end());
    const auto bindingsAfter = bindings_.bindingStats();
    const auto identitiesAfter = bindings_.identityStats();
    profile_.identityHashes += identitiesAfter.hashes - identitiesBefore.hashes;
    profile_.identityHits += identitiesAfter.hits - identitiesBefore.hits;
    profile_.identityEvictions +=
        identitiesAfter.evictions - identitiesBefore.evictions;
    profile_.identityBypasses +=
        identitiesAfter.bypasses - identitiesBefore.bypasses;
    profile_.identityFrames = identitiesAfter.frames;
    profile_.identityBytes = identitiesAfter.bytes;
    profile_.visualChecks +=
        bindingsAfter.visualChecks - bindingsBefore.visualChecks;
    profile_.visualReuses +=
        bindingsAfter.visualReuses - bindingsBefore.visualReuses;
    profile_.prepareMs += milliseconds(started);
    started = Clock::now();
    // This bounded completion already runs synchronously. Keep the private GL
    // context for the whole queue; drawNext's nested batches retain draw order.
    const auto rendererBefore = renderer_.stats();
    renderer_.batch([&] {
      const auto admission=profile_.binding.enabled?Clock::now():Clock::time_point{};
      scene_->beginFrame(draws, render::SceneStart::retainedCanvas);
      const auto drawing=profile_.binding.enabled?Clock::now():Clock::time_point{};
      if(profile_.binding.enabled)profile_.sceneAdmissionMs+=std::chrono::duration<double,std::milli>(drawing-admission).count();
      while (!scene_->drawNext(512)) {
      }
      if(profile_.binding.enabled)profile_.sceneDrawingMs+=milliseconds(drawing);
      const auto a=scene_->additiveProfile();profile_.additive.enabled=a.enabled;
      profile_.additive.batches+=a.batches;profile_.additive.sprites+=a.sprites;profile_.additive.rectangles+=a.rectangles;
      profile_.additive.visitedPixels+=a.visitedPixels;profile_.additive.uploadPixels+=a.uploadPixels;
      profile_.additive.planningMs+=a.planningMs;profile_.additive.combinationMs+=a.combinationMs;
      profile_.additive.uploadMs+=a.uploadMs;profile_.additive.compositeMs+=a.compositeMs;
    });
    const auto rendererAfter = renderer_.stats();
    profile_.copyBatches +=
        rendererAfter.copyBatches - rendererBefore.copyBatches;
    profile_.snapshotPixels +=
        rendererAfter.snapshotPixels - rendererBefore.snapshotPixels;
    profile_.scratchAllocations +=
        rendererAfter.scratchAllocations - rendererBefore.scratchAllocations;
    pending_.draws.clear();
    profile_.submitMs += milliseconds(started);
    const auto cacheAfter = scene_->cacheStats();
    profile_.cacheUploads += cacheAfter.uploads - cacheBefore.uploads;
    profile_.cacheHits += cacheAfter.hits - cacheBefore.hits;
    profile_.cacheEvictions += cacheAfter.evictions - cacheBefore.evictions;
    profile_.cacheFrames = cacheAfter.frames;
    profile_.cacheSurfaces = cacheAfter.surfaces;
  }
  if(alternate_){alternate_->copyBack(residentSurface_);++alternateStats_.copies;}
  if(!exportPixels) { checked_=true; return {}; }
  auto started = Clock::now();
  auto native = scene_->read();
  profile_.readbackMs += milliseconds(started);
  started = Clock::now();
  ++readbacks_;
  if (reference &&
      (native.width != reference->width || native.height != reference->height ||
       native.pixels != reference->pixels))
    throw std::runtime_error("Native GPU World differs from independent native "
                             "producer composition");
  profile_.compareMs += milliseconds(started);
  checked_ = true;
  return native;
}
void CanvasWorld::end(const CanvasProducer &c) {
  const bool pe32Bypass = c.fields[20] == MNM_WORLD_RETURN_SCENE_BYPASS ||
                          c.fields[20] == MNM_WORLD_RETURN_FULL_SCENE_BYPASS;
  if (!active_ || !checked_ ||
      (pe32Bypass ? (!bypassed_ || queueDraws_ != 0) : !queueDraws_) ||
      c.fields[2] != MNM_PRODUCER_QUEUE_RETURN || c.fields[14] != queue_ ||
      c.fields[3] != canvas_ || !pending_.draws.empty())
    throw std::invalid_argument("Incomplete native World return");
  // Freeze only a successfully completed native World, before later UI writes.
  // The same owned slot is reused; no destination pixels cross the bridge.
  if(!bypassed_ && preparedReplay_ && retainCompletedImage_ && resident_){
    if(retainedImageCaptures_==std::numeric_limits<std::uint64_t>::max())
      throw std::overflow_error("Retained World image capture exhaustion");
    if(!replayBaseline_)replayBaseline_=renderer_.cloneSurface(residentSurface_);
    else renderer_.restoreSurface(residentSurface_,replayBaseline_);
    baselineCaptured_=true;++retainedImageCaptures_;
  }
  if (rolling_)
    rollingCompleted_ = rollingSequence_;
  else
    completed_ = queue_;
  active_ = false;
  if(!bypassed_ && alternate_)alternate_->end();
  bypassed_ = false;
}
} // namespace mnm::legacy

mnm::render::GpuFrame mnm::legacy::CanvasWorld::presentGpu() {
  if (active_ || !checked_ || !scene_)
    throw std::logic_error("World GPU presentation before completion");
  return alternate_?renderer_.presentGpu(residentSurface_):scene_->presentGpu();
}
