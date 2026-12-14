#include "world_rolling_session.hpp"
#include "../../protocols/include/mnm/world_raster_batch_v3.h"
#include "../../renderer/failure_diagnostics.hpp"
#include <chrono>
#include <limits>
#include <cstdlib>
#include <cstring>
namespace mnm::legacy {
namespace {
using Clock=std::chrono::steady_clock;
double elapsed(Clock::time_point start){return std::chrono::duration<double,std::milli>(Clock::now()-start).count();}
}
WorldRollingSession::WorldRollingSession(render::GlBlitter &renderer,
                                         const assets::AssetStore &store,
                                         bool verify, bool resident, bool preparedReplay,
                                         bool retainCompletedImage)
    : renderer_(renderer), mirror_(resident ? std::make_unique<render::GpuCanvasMirror>(renderer) : nullptr),
      producer_([store](const auto &name) {
        auto opened = store.open(name);
        if (auto *e = std::get_if<assets::Error>(&opened))
          throw std::runtime_error(e->detail);
        auto f =
            std::get<std::unique_ptr<assets::AssetFile>>(std::move(opened));
        auto read = assets::readWhole(*f, 16 * 1024 * 1024);
        if (auto *e = std::get_if<assets::Error>(&read))
          throw std::runtime_error(e->detail);
        return std::get<std::vector<std::uint8_t>>(std::move(read));
      }, mirror_.get()),
      world_(renderer, store), verify_(verify), resident_(resident) {
  if(mirror_)mirror_->setStoragePressureHandler([this]{world_.releaseCachedImages();});
  const auto profile=std::getenv("MNM_WORLD_OWNER_PROFILE");ownerProfile_=profile&&std::strcmp(profile,"1")==0;
  if(resident && verify)throw std::invalid_argument("Resident and pixel-reference modes are separate");
  if(retainCompletedImage && !preparedReplay)throw std::invalid_argument("Retained World image requires prepared resident presentation");
  if(preparedReplay){if(!resident)throw std::invalid_argument("Prepared World requires resident native history");world_.enablePreparedReplay(retainCompletedImage);}
}
render::Image WorldRollingSession::consume(
    std::uint64_t sequence, const std::vector<std::uint8_t> &bytes,
    const std::function<void(const CanvasProducer &, const render::Image &)>
        &checkpoint,
    const std::function<void(const CanvasProducer &, const render::Image &)>
        &entry) {
  if (failed_)
    throw std::runtime_error(
        "Rolling renderer session is terminal; create a fresh session");
  try {
    ownerCosts_={};ownerCosts_.enabled=ownerProfile_;
    const auto started=ownerProfile_?Clock::now():Clock::time_point{};
    if (completed_ == std::numeric_limits<std::uint64_t>::max() ||
        sequence != completed_ + 1)
      throw std::invalid_argument(
          "Rolling renderer sequence gap or exhaustion");
    if (!cached_ || cachedBytes_ != bytes) {
      auto decoded = decodeRollingQueue(bytes);
      auto owned = bytes;
      cached_ = std::move(decoded);
      cachedBytes_ = std::move(owned);
      ++decodes_;
    } else
      ++hits_;
    const auto &stream = *cached_;
    if(ownerProfile_)ownerCosts_.validationMs=elapsed(started);
    auto result=consumeStream(sequence, stream, checkpoint, entry);
    if(ownerProfile_)ownerCosts_.totalMs=elapsed(started);
    return result;
  } catch (const render::GraphicsFailure& e) {
    failed_=true;throw render::GraphicsFailure(render::renderFailure(e.what()).what());
  } catch (const std::exception& e) {
    failed_=true;render::throwRenderFailure(e);
  } catch (...) {
    failed_ = true;
    throw;
  }
}
render::Image
WorldRollingSession::consumeOwned(std::uint64_t sequence,
                                  const CanvasProducerStream &stream,
                                  render::Image* rasterEntry) {
  if (failed_)
    throw std::runtime_error("Terminal rolling session");
  try {
    ownerCosts_={};ownerCosts_.enabled=ownerProfile_;
    const auto start=ownerProfile_?Clock::now():Clock::time_point{};
    validateRollingQueue(stream);
    if(ownerProfile_)ownerCosts_.validationMs=elapsed(start);
    std::function<void(const CanvasProducer&,const render::Image&)> entry;
    if (rasterEntry) entry=[&](const CanvasProducer&,const render::Image& image) {
      *rasterEntry=image;
    };
    auto result=consumeStream(sequence, stream, {}, entry);
    if(ownerProfile_)ownerCosts_.totalMs=elapsed(start);
    return result;
  } catch (const render::GraphicsFailure& e) {
    failed_=true;throw render::GraphicsFailure(render::renderFailure(e.what()).what());
  } catch (const std::exception& e) {
    failed_=true;render::throwRenderFailure(e);
  } catch (...) {
    failed_ = true;
    throw;
  }
}
render::Image WorldRollingSession::consumeStream(
    std::uint64_t sequence, const CanvasProducerStream &stream,
    const std::function<void(const CanvasProducer &, const render::Image &)>
        &checkpoint,
    const std::function<void(const CanvasProducer &, const render::Image &)>
        &entry,
    const WorldBypassCallback& hostBypass,
    render::GpuFrame* bypassFrame) {
  render::DiagnosticCall generation("world_generation",{sequence,completed_,stream.version});
  try {
    if (completed_ == std::numeric_limits<std::uint64_t>::max() ||
        sequence != completed_ + 1)
      throw std::invalid_argument(
          "Rolling renderer sequence gap or exhaustion");
    assertionMs_ = 0;
    double cpuMs = 0;
    unsigned canvas = 0;
    for (const auto &c : stream.operations) {
      render::DiagnosticCall record("world_record");record.append(c.fields);record.payload(c.bytes().data(),c.bytes().size());
      const auto &r = c.fields;
      const auto start = std::chrono::steady_clock::now();
      if (resident_ && world_.active() && (r[2] == 9 || r[2] == 14 || r[2] == 26))
        {} // GPU World consumes these requests; CPU knowledge was discarded once.
      else if (verify_ || !world_.active() || r[2] != 9)
        producer_.apply(c);
      cpuMs += std::chrono::duration<double, std::milli>(
                   std::chrono::steady_clock::now() - start)
                   .count();
      if(ownerProfile_ && r[2]<ownerCosts_.producerMs.size()){
        ownerCosts_.producerMs[r[2]]+=elapsed(start);++ownerCosts_.producerCalls[r[2]];
      }
      const auto phaseStart=ownerProfile_?Clock::now():Clock::time_point{};
      if (r[2] == 11) {
        canvas = r[3];
        if(resident_) {
          producer_.publishWrites();
          producer_.discardCpuWorld(canvas);
          const auto residentSurface=mirror_->surface(canvas);
          if(entry) entry(c,renderer_.read(residentSurface));
          if(hostBypass && bypassFrame) {
            *bypassFrame=hostBypass(residentSurface);
            if(bypassFrame->valid()) {
              world_.beginBypassedResident(c,residentSurface,sequence);
              if(ownerProfile_)ownerCosts_.entryMs+=elapsed(phaseStart);
              continue;
            }
          }
          world_.beginResident(c,residentSurface,sequence);
          if(ownerProfile_)ownerCosts_.entryMs+=elapsed(phaseStart);
          continue;
        }
        auto history = producer_.read(canvas);
        if (entry) {
          const auto assertStart = std::chrono::steady_clock::now();
          entry(c, history);
          assertionMs_ += std::chrono::duration<double, std::milli>(
                              std::chrono::steady_clock::now() - assertStart)
                              .count();
        }
        world_.beginRolling(c, history, sequence);
      } else if (world_.active()) {
        if (r[2] == 9 || r[2] == 14 || r[2] == 26){
          if (world_.bypassed()) world_.recordBypassedDraw(c);
          else world_.append(c);
          if(ownerProfile_)ownerCosts_.appendMs+=elapsed(phaseStart);
        }else if (r[2] == 10 && r[3] == canvas && resident_){
          if (world_.bypassed()) world_.completeBypassedResident();
          else world_.completeResident();
          if(ownerProfile_)ownerCosts_.completeMs+=elapsed(phaseStart);
        }else if (r[2] == 10 && r[3] == canvas)
          producer_.commitNativeWorld(
              canvas, verify_ ? world_.complete(producer_.read(canvas))
                              : world_.completeNormal());
        else if (r[2] == 12){
          if ((r[20] == MNM_WORLD_RETURN_SCENE_BYPASS ||
               r[20] == MNM_WORLD_RETURN_FULL_SCENE_BYPASS) && !world_.bypassed())
            throw std::invalid_argument("PE32 scene draw bypass requires accepted host SceneSession draw");
          world_.end(c);
          if(ownerProfile_)ownerCosts_.returnMs+=elapsed(phaseStart);
        }
      }
      if (r[2] == 10 && checkpoint) {
        const auto assertStart = std::chrono::steady_clock::now();
        checkpoint(c, producer_.read(r[3]));
        assertionMs_ += std::chrono::duration<double, std::milli>(
                            std::chrono::steady_clock::now() - assertStart)
                            .count();
      }
    }
    if (world_.active() || world_.completedSequence() != sequence)
      throw std::runtime_error("Rolling renderer did not complete the packet");
    const auto &p = world_.profile();
    producerMs_ = cpuMs;
    nativeMs_ = cpuMs + p.adoptMs + p.prepareMs + p.submitMs + p.readbackMs +
                p.compareMs;
    auto result = resident_ ? render::Image{} : producer_.read(canvas);
    if(resident_){
      if(!firstWorldCanvas_)firstWorldCanvas_=canvas;
      if(lastWorldCanvas_&&lastWorldCanvas_!=canvas)++worldCanvasChanges_;
      lastWorldCanvas_=canvas;
    }
    completed_ = sequence;
    return result;
  } catch (const render::GraphicsFailure& e) {
    failed_=true;throw render::GraphicsFailure(render::renderFailure(e.what()).what());
  } catch (const std::exception& e) {
    failed_=true;render::throwRenderFailure(e);
  } catch (...) {
    failed_ = true;
    throw;
  }
}
render::GpuFrame WorldRollingSession::consumeResident(std::uint64_t sequence,
                                                       const CanvasProducerStream &stream,
                                                       render::Image* rasterEntry,
                                                       const WorldBypassCallback& hostBypass) {
  if(!resident_)throw std::logic_error("Session does not own resident canvases");
  if(failed_)throw std::runtime_error("Terminal rolling session");
  render::GpuFrame frame;
  const auto start=ownerProfile_?Clock::now():Clock::time_point{};
  renderer_.batch([&] {
    if(hostBypass) {
      try {
        ownerCosts_={};ownerCosts_.enabled=ownerProfile_;
        validateRollingQueue(stream);
        if(ownerProfile_)ownerCosts_.validationMs=elapsed(start);
        std::function<void(const CanvasProducer&,const render::Image&)> entry;
        if(rasterEntry) entry=[&](const CanvasProducer&,const render::Image& image){*rasterEntry=image;};
        render::GpuFrame bypassFrame;
        consumeStream(sequence,stream,{},entry,hostBypass,&bypassFrame);
        if(bypassFrame.valid()) {
          ++bypassedWorlds_;
          frame=std::move(bypassFrame);
        } else {
          const auto present=ownerProfile_?Clock::now():Clock::time_point{};
          frame=presentGpu();
          if(ownerProfile_)ownerCosts_.presentMs=elapsed(present);
        }
      } catch (const render::GraphicsFailure& e) {
        failed_=true;throw render::GraphicsFailure(render::renderFailure(e.what()).what());
      } catch (const std::exception& e) {
        failed_=true;render::throwRenderFailure(e);
      } catch (...) {
        failed_=true;throw;
      }
    } else {
      consumeOwned(sequence,stream,rasterEntry);
      const auto present=ownerProfile_?Clock::now():Clock::time_point{};frame=presentGpu();
      if(ownerProfile_)ownerCosts_.presentMs=elapsed(present);
    }
  });
  if(ownerProfile_)ownerCosts_.totalMs=elapsed(start);
  return frame;
}
render::GpuFrame WorldRollingSession::replayPrepared(){
  if(failed_ || !completed_)throw std::logic_error("Prepared replay after failed/incomplete source update");
  try{return world_.replayPrepared();}catch(...){failed_=true;throw;}
}
render::SurfaceId WorldRollingSession::residentSurface() const {
  if(!resident_ || failed_ || !completed_)throw std::logic_error("No completed resident surface");
  return mirror_->surface(world_.canvas());
}
render::Image WorldRollingSession::diagnosticReadResident(render::GlBlitter &renderer) {
  return renderer.read(residentSurface());
}
WorldRollingSession::PacketCacheStats
WorldRollingSession::packetCacheStats() const {
  return {decodes_,
          hits_,
          cachedBytes_.capacity(),
          cached_ ? cached_->operations.size() : 0,
          cached_ ? cached_->ownedPayloads.size() : 0,
          cached_ ? cached_->ownedPayloadBytes : 0};
}
} // namespace mnm::legacy

void mnm::legacy::WorldRollingSession::consumeSource(const CanvasProducerStream &stream) {
  render::DiagnosticCall chunk("source_chunk",{completed_,stream.version,stream.operations.size()});
  if(failed_)throw std::runtime_error("Terminal source history session");
  try {
    if(!resident_ || world_.active() || stream.version!=3 || stream.operations.empty())
      throw std::invalid_argument("Source chunk requires closed resident World");
    // Validate the whole shape before touching any resource. A queue or failure
    // cannot be smuggled into an acknowledged menu/loading chunk.
    for(const auto& c:stream.operations)
      if(c.fields[2]==11 || c.fields[2]==12 || c.fields[2]==13 || c.fields[2]==27)
        throw std::invalid_argument("World/failure record in source-only chunk");
    renderer_.batch([&]{for(const auto& c:stream.operations){
      render::DiagnosticCall record("source_record");record.append(c.fields);record.payload(c.bytes().data(),c.bytes().size());
      try{producer_.apply(c);}catch(const std::exception& e){
        throw render::renderFailure(("Source chunk record="+std::to_string(c.fields[1])+" kind="+std::to_string(c.fields[2])+" canvas="+std::to_string(c.fields[3])+" caller="+std::to_string(c.fields[22])+": "+e.what()).c_str());
      }
    }producer_.publishWrites();});
  }catch(const std::exception& e){failed_=true;render::throwRenderFailure(e);}
  catch(...){failed_=true;throw;}
}
