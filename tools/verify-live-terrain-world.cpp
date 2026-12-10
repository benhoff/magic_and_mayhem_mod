#include "live_terrain_assembly.hpp"
#include "mnm/world_terrain_assembly_v1.h"
#include "mnm/world_terrain_queue_v1.h"
#include "mnm/world_terrain_queue_shadow_v1.h"
#include "mnm/live_scene_world_v1.h"
#include "terrain_raster_sources.hpp"
#include "mnm/world_terrain_snapshot_v1.h"
#include "mnm/world_terrain_layout_v1.h"
#include "mnm/world_terrain_plan_v1.h"
#include "mnm/world_terrain_visits_v1.h"
#include "mnm/terrain_handoff_ring.h"
#include "mnm/world_terrain_draws_v1.h"
#include "mnm/world_terrain_assets_v1.h"
#include "mnm/world_terrain_plan_reference_v1.h"
#include "mnm/published_light_reader.hpp"

#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <stdexcept>

namespace {
using namespace mnm;
std::uint32_t word(const std::uint8_t* p) {
    return p[0] | std::uint32_t(p[1])<<8 | std::uint32_t(p[2])<<16 |
           std::uint32_t(p[3])<<24;
}

assets::VisualResource loadTerrain(const char* path, const std::string& name, assets::Bytes* encoded=nullptr) {
    using File = std::unique_ptr<assets::AssetFile>;
    auto root = assets::AssetStore::create(path);
    auto* store = std::get_if<assets::AssetStore>(&root);
    if (!store)
        throw std::runtime_error("Cannot open terrain asset root");
    auto art = store->open(name+"/Terrain.spr");
    auto definitions = store->open(name+"/Terrain.ttd");
    if (!std::holds_alternative<File>(art) || !std::holds_alternative<File>(definitions))
        throw std::runtime_error("Cannot open terrain SPR/TTD pair");
    auto bytes = assets::readWhole(*std::get<File>(art), 32*1024*1024);
    auto* source = std::get_if<assets::Bytes>(&bytes);
    if (!source) throw std::runtime_error("Cannot read terrain SPR");
    auto sprite = assets::decodeSprite(*source);
    auto catalog = assets::loadTerrainCatalog(*std::get<File>(definitions));
    if (!std::holds_alternative<assets::Sprite>(sprite) ||
        !std::holds_alternative<assets::TerrainCatalog>(catalog))
        throw std::runtime_error("Cannot decode terrain SPR/TTD pair");
    assets::VisualResource resource;
    resource.revision = 1;
    resource.image = std::move(std::get<assets::Sprite>(sprite));
    resource.terrainCatalog = std::move(std::get<assets::TerrainCatalog>(catalog));
    if (encoded) *encoded = std::move(*source);
    return resource;
}

volatile std::sig_atomic_t stopWorker = 0;
void stop(int) { stopWorker = 1; }

class PlanChannel {
public:
    explicit PlanChannel(const char* name, std::uint32_t length=MNM_WP_BYTES,
                         bool writable=true) :length(length) {
        const int fd = open(name, (writable?O_RDWR:O_RDONLY)|O_NOFOLLOW|O_CLOEXEC);
        if (fd<0)
            throw std::runtime_error("Cannot open World terrain plan channel");
        struct stat info{};
        void* map = MAP_FAILED;
        if (fstat(fd, &info)==0 && S_ISREG(info.st_mode) && info.st_size==length)
            map = mmap(nullptr, length, PROT_READ|(writable?PROT_WRITE:0), MAP_SHARED, fd, 0);
        close(fd);
        if (map==MAP_FAILED)
            throw std::runtime_error("Invalid World terrain plan mapping");
        bytes = static_cast<std::uint8_t*>(map);
    }
    ~PlanChannel() { munmap(bytes, length); }
    PlanChannel(const PlanChannel&) = delete;
    PlanChannel& operator=(const PlanChannel&) = delete;

    std::uint32_t* atomic(unsigned offset) const {
        return reinterpret_cast<std::uint32_t*>(bytes+offset);
    }
    void put(unsigned offset, std::uint32_t value) {
        for (unsigned i=0; i<4; ++i)
            bytes[offset+i] = static_cast<std::uint8_t>(value>>(8*i));
    }
    std::uint8_t* bytes;
private:
    std::uint32_t length;
};

static_assert(MNM_WPV_OFFSET>=MNM_WP_HEADER+MNM_WT_MAX_QUEUE*MNM_WP_ROW);

void publishVisitPlan(PlanChannel& channel, std::uint32_t turn, const scene::LiveTerrainLayout& layout) {
    if (layout.visits.empty() || layout.visits.size()>MNM_WL_MAX_VISITS ||
        layout.rows.size()>MNM_WT_MAX_QUEUE || layout.visitState.size()!=layout.visits.size())
        throw std::invalid_argument("World terrain visit reply extent");
    std::uint32_t at=MNM_WPV_VISITS;
    for (std::size_t i=0;i<layout.visits.size();++i) {
        const auto& visit=layout.visits[i];
        const auto& state=layout.visitState[i];
        channel.put(at,visit.cell);
        channel.put(at+4,visit.terrainEnd);
        channel.put(at+8,(std::uint32_t(state.beforeFlags10)<<16)|state.beforeFlags8);
        channel.put(at+12,state.afterFlags8);
        channel.put(at+16,(state.belowCut?MNM_WPV_CONCEALED:0)|
                          (state.playerBlocked?MNM_WPV_PLAYER_BLOCKED:0)|
                          (state.liveLinkGate?MNM_WPV_LIVE_LINK_GATE:0));
        for (unsigned k=0;k<state.pickFrames.size();++k)
            channel.put(at+20+4*k,state.pickFrames[k].value_or(MNM_WPV_NO_PICK_FRAME));
        channel.put(at+32,state.rawShade);
        at+=MNM_WPV_VISIT_BYTES;
    }
    at=MNM_WPV_ROWS;
    std::uint32_t body=0;
    for (const auto& row:layout.rows) {
        channel.put(at,row.draw.frame);
        channel.put(at+4,row.draw.key);
        channel.put(at+8,row.draw.anchorX);
        channel.put(at+12,row.draw.anchorY);
        channel.put(at+16,(std::uint32_t(row.palette)<<16)|std::uint16_t(row.draw.shade));
        channel.put(at+20,row.draw.kind);
        channel.put(at+24,(!row.draw.role && row.draw.kind==33)?++body:0);
        at+=MNM_WPV_ROW_BYTES;
    }
    channel.put(MNM_WPV_OFFSET+MNM_WPV_SIZE,layout.visits.size());
    channel.put(MNM_WPV_OFFSET+MNM_WPV_ROW_COUNT,layout.rows.size());
    channel.put(MNM_WPV_OFFSET,turn);
}

std::uint32_t terrainArtRevision(const assets::Bytes& data,const assets::Sprite& sprite) {
    if (sprite.version!=4) throw std::invalid_argument("World queue requires a version 4 terrain bag");
    std::uint32_t hash=2166136261u;
    for (const auto& frame:sprite.frames) {
        hash=(hash^frame.encodedSize)*16777619u;
        hash=(hash^mnm_lsw_frame_hash(data.data()+frame.sourceOffset,frame.encodedSize))*16777619u;
    }
    return hash;
}

// Read only complete entries. PE32 publishes the observations in
// separate writes, so an incomplete tail is common while the owner is live.
assets::Bytes queueWitness(const std::filesystem::path& path,std::size_t offset,
                           unsigned headerBytes,unsigned limit) {
    std::ifstream file(path,std::ios::binary);
    if (!file) return {};
    file.seekg(offset);
    assets::Bytes record(headerBytes);
    if (!file.read(reinterpret_cast<char*>(record.data()),record.size())) return {};
    const auto size=word(record.data()+12);
    if (size<headerBytes+8 || size>limit) throw std::invalid_argument("World queue witness extent");
    record.resize(size);
    if (!file.read(reinterpret_cast<char*>(record.data()+headerBytes),size-headerBytes)) return {};
    return record;
}

void printLayout(const scene::VerifiedTerrainLayout& layout,unsigned world) {
    std::cout<<"Layout "<<world<<" visits "<<layout.visits<<" terrain "<<layout.rows
             <<" linked "<<layout.linkedRows<<" kind31 "<<layout.kind31Rows
             <<" without terrain "<<layout.emptyVisits<<std::endl;
}

class QueueWitness {
public:
    QueueWitness(const char* channel,bool layout)
        :directory_(std::filesystem::path(channel).parent_path()),layout_(layout) {}
    unsigned advance(const char* assetRoot,const assets::ResourceId& currentId,
                     const assets::VisualResource& currentResource) {
        if (count==limit()) return 0;
        const auto sorted=queueWitness(directory_/"world.bin",worldOffset_,MNM_WT_HEADER,MNM_WT_MAX_RECORD);
        if (sorted.empty()) return 0;
        const auto consumer=queueWitness(directory_/"world.bin.assembly",consumerOffset_,MNM_WA_HEADER,MNM_WA_LIMIT);
        if (consumer.empty()) return 0;
        const auto input=scene::decodeLiveTerrainWorldInput(sorted);
        auto id=currentId;
        std::string name=input.map.mapLabel;
        std::replace(name.begin(),name.end(),'\\','/');
        std::optional<assets::VisualResource> older;
        if (name!=id.name) {
            id.name=std::move(name);
            older=loadTerrain(assetRoot,id.name);
        }
        const auto& terrain=older?*older:currentResource;
        if (layout_) {
            const auto layout=queueWitness(directory_/"world.bin.layout",layoutOffset_,MNM_WL_HEADER,MNM_WL_LIMIT);
            if (layout.empty()) return 0;
            printLayout(scene::verifyTerrainWorldLayout(sorted,layout,id,terrain),count+1);
            layoutOffset_+=layout.size();
        }
        const auto observation=scene::verifyTerrainAssemblyShadow(sorted,consumer,id,terrain);
        if (observation.world.world!=count+1)
            throw std::invalid_argument("World queue witness sequence");
        ++count;
        worldOffset_+=sorted.size();
        consumerOffset_+=consumer.size();
        std::cout<<"Consumer "<<count<<" map "<<observation.world.mapGeneration
                 <<" rows "<<observation.world.queueSize<<" hidden "<<observation.hiddenRows
                 <<" cell writes "<<observation.ownerWrites<<" mixed ties "<<observation.mixedEqualDepthNeighbors
                 <<" ground "<<observation.groundHit<<std::endl;
        return observation.world.mapGeneration;
    }
    unsigned limit() const {return layout_?MNM_WL_MAX_FRAMES:MNM_WT_MAX_FRAMES;}
    unsigned count=0;
private:
    std::filesystem::path directory_;
    bool layout_;
    std::size_t worldOffset_=0,consumerOffset_=0,layoutOffset_=0;
};

void serveQueue(const char* path,const char* root,bool layout) {
    std::signal(SIGTERM,stop);
    std::signal(SIGINT,stop);
    PlanChannel channel(path,MNM_WQ_BYTES);
    auto* bytes=channel.bytes;
    const auto mode=word(bytes+MNM_WQ_MODE);
    if (std::memcmp(bytes,MNM_WQ_MAGIC,8) || word(bytes+8)!=MNM_WQ_BYTES ||
        (mode!=MNM_WQ_SHADOW && mode!=MNM_WQ_SORT) || word(bytes+MNM_WQ_STATE)!=MNM_WQ_IDLE ||
        word(bytes+MNM_WQ_TURN) || word(bytes+MNM_WQ_READY))
        throw std::invalid_argument("World terrain queue channel identity");
    const auto state=channel.atomic(MNM_WQ_STATE);
    const auto publishReady=[&](unsigned ready) {
        __atomic_store_n(channel.atomic(MNM_WQ_READY),ready,__ATOMIC_RELEASE);
    };
    assets::ResourceId id{assets::ResourceKind::terrain,{}};
    assets::VisualResource resource;
    std::uint32_t art=0,lastTurn=0;
    QueueWitness witness(path,layout);
    bool witnessFailed=false;
    auto nextWitness=std::chrono::steady_clock::now();
    publishReady(1);
    while (!stopWorker) {
        std::uint32_t expected=MNM_WQ_REQUEST;
        if (!__atomic_compare_exchange_n(state,&expected,MNM_WQ_WORKING,false,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) {
            if (!witnessFailed && witness.count<witness.limit() &&
                std::chrono::steady_clock::now()>=nextWitness) {
                nextWitness=std::chrono::steady_clock::now()+std::chrono::milliseconds(10);
                try {
                    if (const auto map=witness.advance(root,id,resource)) {
                        __atomic_store_n(channel.atomic(MNM_WQ_OBSERVED),witness.count,__ATOMIC_RELAXED);
                        __atomic_store_n(channel.atomic(MNM_WQ_OBSERVED_MAP),map,__ATOMIC_RELEASE);
                    }
                } catch (const std::exception& error) {
                    witnessFailed=true;
                    __atomic_store_n(channel.atomic(MNM_WQ_OBSERVATION_FAILED),1,__ATOMIC_RELEASE);
                    std::cerr<<"World queue consumer shadow refused: "<<error.what()<<'\n';
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            continue;
        }
        const auto turn=word(bytes+MNM_WQ_TURN);
        std::vector<std::uint32_t> order;
        try {
            const auto size=word(bytes+MNM_WQ_REQUEST_BYTES);
            const auto layoutSize=word(bytes+MNM_WQ_LAYOUT_BYTES);
            if (turn<=lastTurn || size<MNM_WT_HEADER+MNM_WT_TRAILER ||
                std::uint64_t(size)+layoutSize>MNM_WT_MAX_RECORD || layout!=(layoutSize!=0) ||
                layoutSize>MNM_WL_LIMIT)
                throw std::invalid_argument("World terrain queue turn or request extent");
            lastTurn=turn;
            const assets::Bytes request(bytes+MNM_WQ_DATA,bytes+MNM_WQ_DATA+size);
            const auto input=scene::decodeLiveTerrainWorldInput(request);
            if (input.map.generation!=word(bytes+MNM_WQ_GENERATION))
                throw std::invalid_argument("World terrain queue map generation");
            std::string name=input.map.mapLabel;
            std::replace(name.begin(),name.end(),'\\','/');
            if (name!=id.name) {
                assets::Bytes data;
                auto loaded=loadTerrain(root,name,&data);
                const auto revision=terrainArtRevision(data,std::get<assets::Sprite>(loaded.image));
                resource=std::move(loaded);
                id.name=std::move(name);
                art=revision;
            }
            if (!art || art!=word(bytes+MNM_WQ_ART))
                throw std::invalid_argument("World terrain queue asset revision differs from the original bag");
            auto candidate=layout ? scene::prepareTerrainWorldLayoutOrder(request,input,
                assets::Bytes(bytes+MNM_WQ_DATA+size,bytes+MNM_WQ_DATA+size+layoutSize),id,resource).world :
                scene::prepareTerrainWorldOrder(request,input,id,resource);
            const auto coordinate=[&](unsigned offset) {
                const auto raw=word(bytes+offset);
                std::int32_t value;
                std::memcpy(&value,&raw,sizeof value);
                return value;
            };
            const auto picked=scene::verifyTerrainWorldGround(candidate,input,std::get<assets::Sprite>(resource.image),
                coordinate(MNM_WQ_MOUSE_X),coordinate(MNM_WQ_MOUSE_Y));
            std::cout<<"Queue "<<turn<<" world "<<candidate.world<<" map "<<candidate.mapGeneration
                     <<" rows "<<candidate.queueSize<<" bodies "<<candidate.bodies.size()
                     <<" flag writes "<<candidate.flagWrites.size()<<" ground "<<picked<<" layout "<<layout<<std::endl;
            order=std::move(candidate.drawOrder);
        } catch (const std::exception& error) {
            std::cerr<<"Queue "<<turn<<" refused: "<<error.what()<<'\n';
        }
        // Only the worker owns these lanes while a request is working or
        // cancelled, and the producer cannot reuse them before IDLE or REPLY.
        for (std::size_t i=0;i<order.size();++i)
            channel.put(MNM_WQ_REPLY_DATA+i*4,order[i]);
        channel.put(MNM_WQ_COUNT,order.size());
        channel.put(MNM_WQ_COMMIT,turn);
        expected=MNM_WQ_WORKING;
        if (!__atomic_compare_exchange_n(state,&expected,MNM_WQ_REPLY,false,__ATOMIC_RELEASE,__ATOMIC_ACQUIRE))
            __atomic_store_n(state,MNM_WQ_IDLE,__ATOMIC_RELEASE);
    }
    publishReady(0);
}

class CommittedMap {
public:
    explicit CommittedMap(const char* path) :ring_(path,MNM_THR_BYTES,false) {
        if (std::memcmp(ring_.bytes,MNM_THR_MAGIC,8)!=0 || word(ring_.bytes+8)!=MNM_THR_BYTES ||
            word(ring_.bytes+12)!=MNM_THR_STRIDE)
            throw std::runtime_error("Invalid World committed-map ring");
    }

    bool current(std::uint32_t sequence) const {
        return sequence && sequence==mnm_thr_committed(ring_.bytes);
    }

    const scene::LiveTerrain& bind(std::uint32_t sequence, std::uint32_t generation) {
        if (!current(sequence)) throw std::invalid_argument("World terrain revision is stale");
        if (sequence==sequence_ && map_ && generation==map_->generation) return *map_;

        const auto* record=ring_.bytes+MNM_THR_HEADER+((sequence-1)%MNM_THR_SLOTS)*MNM_THR_STRIDE;
        const auto width=word(record+MNM_TH_WIDTH), height=word(record+MNM_TH_HEIGHT);
        const auto layers=word(record+MNM_TH_LAYERS), count=word(record+MNM_TH_DEFINITIONS);
        const auto* catalog=mnm_thr_catalog(ring_.bytes,sequence,width,height,layers,count);
        if (!catalog || !width || width>MNM_TH_MAX_XY || !height || height>MNM_TH_MAX_XY ||
            !layers || layers>MNM_TH_MAX_Z || !generation || generation!=word(record+MNM_TH_GENERATION))
            throw std::invalid_argument("World terrain revision has no committed map");
        const auto size=word(record+MNM_TH_SIZE), kind=word(record+MNM_TH_KIND);
        const auto before=word(record+MNM_TH_BEFORE_BYTES), cells=width*height*layers*MNM_TH_CELL;
        const auto prefix=std::size_t(catalog-record)+count*MNM_TH_CATALOG;
        if (before!=(mnm_th_has_before(kind)?cells:0) || size!=prefix+before+cells+MNM_TH_TRAILER)
            throw std::invalid_argument("World committed-map extent");

        // The ring's owner already validated the ordered edit. Reuse the same
        // map decoder with only that record's committed after-image, once per
        // revision, without replaying the edit or its preimage in the planner.
        assets::Bytes snapshot(record,record+prefix);
        snapshot.insert(snapshot.end(),record+prefix+before,record+size);
        if (!current(sequence)) throw std::invalid_argument("World terrain revision changed during bind");
        const auto put=[&](std::size_t at, std::uint32_t value) {
            for (unsigned i=0;i<4;++i) snapshot[at+i]=static_cast<std::uint8_t>(value>>(8*i));
        };
        put(MNM_TH_SIZE,snapshot.size());
        put(MNM_TH_SEQUENCE,1);
        put(MNM_TH_KIND,MNM_TH_INITIALIZED);
        put(MNM_TH_BEFORE_BYTES,0);
        put(snapshot.size()-8,1);
        put(snapshot.size()-4,snapshot.size());
        scene::LiveTerrainCache decoder;
        decoder.apply(snapshot);
        map_=decoder.current();
        sequence_=sequence;
        return *map_;
    }

private:
    PlanChannel ring_;
    std::shared_ptr<const scene::LiveTerrain> map_;
    std::uint32_t sequence_=0;
};
struct SharedTerrainPlan {
    std::uint32_t turn, art;
    assets::Bytes request;
    scene::LiveTerrainWorldInput input;
    std::optional<scene::LiveTerrainBodyPlan> plan;
    scene::LiveTerrainLayout layout;
};

class QueueShadow {
public:
    QueueShadow(const char* path,const char* root,const char* ring,const char* light,
                PlanChannel* forwardCatalog=nullptr)
        : root(root),channel(path,MNM_WQ_BYTES),committed(ring),published(light),
          bytes(channel.bytes),catalog(forwardCatalog) {
        const auto mode=word(bytes+MNM_WQ_MODE);
        assemble=mode==MNM_WQA_AUTO_ASSEMBLE;
        readyOrder=mode==MNM_WQA_AUTO_READY;
        forward=mode==MNM_WQA_AUTO_FORWARD || readyOrder;
        canSort=assemble || mode==MNM_WQA_AUTO_SORT;
        if (std::memcmp(bytes,MNM_WQ_MAGIC,8) || word(bytes+8)!=MNM_WQ_BYTES ||
            (!canSort && !forward && mode!=MNM_WQA_AUTO) || forward!=bool(catalog) ||
            word(bytes+MNM_WQ_STATE)!=MNM_WQ_IDLE || word(bytes+MNM_WQ_TURN) || word(bytes+MNM_WQ_READY))
            throw std::invalid_argument("Automatic World queue channel identity");
        publish(MNM_WQ_READY,1);
    }
    ~QueueShadow() { publish(MNM_WQ_READY,0); }

    void poll(SharedTerrainPlan* shared=nullptr,const assets::VisualResource* sharedResource=nullptr) {
        const auto phase=__atomic_load_n(channel.atomic(MNM_WQ_STATE),__ATOMIC_ACQUIRE);
        if (phase==MNM_WQ_IDLE || (forward && phase==MNM_WQA_INPUT)) return;
        if (phase!=MNM_WQA_INPUT && phase!=MNM_WQA_COMPLETE && phase!=MNM_WQA_DROP &&
            !(canSort && (phase==MNM_WQA_SORT_INPUT || phase==MNM_WQA_SORTED)) &&
            !(forward && phase==MNM_WQA_FORWARD_INPUT) && !(readyOrder && phase==MNM_WQA_REUSED))
            throw std::invalid_argument("Automatic World queue phase");
        const auto turn=word(bytes+MNM_WQ_TURN);
        const auto prefixSize=word(bytes+MNM_WQ_REQUEST_BYTES);
        const auto* prefix=bytes+MNM_WQ_DATA;
        if (lastTurn!=turn) {
            if (turn!=lastTurn+1 || (!canSort && !forward && turn>MNM_WQA_SAMPLES))
                throw std::invalid_argument("Automatic World queue turn");
            lastTurn=turn;
            input.reset();
            plan.reset();
            if (phase!=MNM_WQA_DROP && !forward) prepare(turn,prefix,prefixSize,phase);
        }
        if (phase==MNM_WQA_INPUT) return;
        if (readyOrder && phase==MNM_WQA_REUSED) {
            publish(MNM_WQ_STATE,MNM_WQ_IDLE);
            return;
        }
        auto* frame=forward && shared?&shared->input:input?&*input:nullptr;
        auto* pending=forward && shared?&shared->plan:&plan;
        const auto& placements=forward && shared?shared->layout:layout;
        const auto& artResource=forward && sharedResource?*sharedResource:resource;
        if (forward && phase!=MNM_WQA_DROP && (!shared || !*pending ||
                word(bytes+MNM_WQA_PLAN_TURN)!=shared->turn || shared->art!=word(bytes+MNM_WQ_ART) ||
                !matchPrefix(prefix,prefixSize,turn,*shared))) {
            refusedForward();
            return;
        }
        // The layout belongs to the queue lease, which may skip plan turns.
        // The already-checked plan turn continues to identify the catalog.
        if (forward && phase!=MNM_WQA_DROP) frame->frame.worldGeneration=turn;
        if (phase==MNM_WQA_SORT_INPUT || phase==MNM_WQA_FORWARD_INPUT) {
            if (replyTurn==turn) return;
            replyTurn=turn;
            std::vector<std::uint32_t> order;
            if (*pending) try {
                const auto size=word(bytes+MNM_WQA_OBSERVATION_BYTES);
                const auto serial=word(prefix+MNM_WPR_LIGHT_SERIAL);
                const auto limit=readyOrder?MNM_WQA_READY_REQUEST_LIMIT:MNM_WT_MAX_RECORD;
                if (std::uint64_t(prefixSize)+size>limit ||
                    frame->map.generation!=qualifiedGeneration || frame->map.revision!=qualifiedRevision)
                    throw std::invalid_argument("Automatic World queue qualification");
                const auto* suffix=prefix+prefixSize;
                if (size<MNM_WQA_HEADER || std::memcmp(suffix,forward?MNM_WQA_FORWARD_MAGIC:assemble?MNM_WQA_ASSEMBLE_MAGIC:MNM_WQA_SORT_MAGIC,8))
                    throw std::invalid_argument("Automatic World sort payload mode");
                auto placed=scene::assembleTerrainQueueOrder(suffix,size,*frame,std::move(**pending),placements);
                const auto coordinate=[&](unsigned offset) {
                    const auto raw=word(bytes+offset);
                    std::int32_t value;
                    std::memcpy(&value,&raw,sizeof value);
                    return value;
                };
                scene::verifyTerrainWorldGround(placed.world,*frame,std::get<assets::Sprite>(artResource.image),
                    coordinate(MNM_WQ_MOUSE_X),coordinate(MNM_WQ_MOUSE_Y));
                if (!published.current(serial) || !committed.current(qualifiedRevision))
                    throw std::invalid_argument("Automatic World sort revision changed during preparation");
                if (forward) {
                    forwardOrder(shared->turn,placed.world);
                    if (readyOrder) publishReadyOrder(turn,placed.world);
                    publish(MNM_WQ_STATE,MNM_WQ_IDLE);
                    return;
                }
                order=std::move(placed.world.drawOrder);
                if (++prepared<=16) std::cout<<(assemble?"Auto assembly reply ":"Auto sort reply ")<<turn<<" map "<<qualifiedGeneration
                    <<" revision "<<qualifiedRevision<<" tick "<<frame->tick
                    <<" rows "<<order.size()<<" bytes "<<prefixSize+size+order.size()*4<<std::endl;
            } catch (const std::exception& error) {
                if (forward) {
                    refusedForward(error.what());
                    return;
                }
                publish(MNM_WQ_REFUSED,++refused);
                if (refused<=16) std::cerr<<"Auto sort "<<turn<<" refused: "<<error.what()<<std::endl;
            }
            for (std::size_t i=0;i<order.size();++i)
                channel.put(MNM_WQ_REPLY_DATA+i*4,order[i]);
            channel.put(MNM_WQ_COUNT,order.size());
            publish(MNM_WQ_COMMIT,turn);
            return;
        }
        if (phase==MNM_WQA_COMPLETE && *pending) try {
            const auto size=word(bytes+MNM_WQA_OBSERVATION_BYTES);
            const auto limit=readyOrder?MNM_WQA_READY_REQUEST_LIMIT:MNM_WT_MAX_RECORD;
            if (std::uint64_t(prefixSize)+size>limit)
                throw std::invalid_argument("Automatic World queue observation extent");
            assets::Bytes assembly;
            auto placed=scene::assembleTerrainQueueShadow(prefix+prefixSize,size,*frame,
                                                          std::move(**pending),placements,assembly);
            const auto witness=scene::verifyTerrainAssemblyShadow(std::move(placed.world),*frame,assembly,artResource);
            publish(MNM_WQ_OBSERVED,++observed);
            if (canSort || forward) {
                qualifiedGeneration=witness.world.mapGeneration;
                qualifiedRevision=frame->map.revision;
                publish(MNM_WQA_QUALIFIED_REVISION,qualifiedRevision);
                if (assemble && !forward) publish(MNM_WQA_QUALIFIED_ART,art);
                publish(MNM_WQ_MATCHED,observed);
                publish(MNM_WQ_OBSERVATION_FAILED,0);
            }
            publish(MNM_WQ_OBSERVED_MAP,witness.world.mapGeneration);
            if (readyOrder) publishReadyOrder(turn,witness.world);
            std::cout<<"Auto shadow "<<turn<<" map "<<witness.world.mapGeneration<<" rows "<<witness.world.queueSize
                     <<" terrain "<<placed.rows<<" linked "<<placed.linkedRows<<" hidden "<<witness.hiddenRows
                     <<" visibility "<<witness.visibilityMode<<" cell writes "<<witness.ownerWrites
                     <<" absent writes "<<witness.world.flagWrites.size()<<" mixed ties "<<witness.mixedEqualDepthNeighbors
                     <<" ground "<<witness.groundHit<<" bytes "<<prefixSize+size<<std::endl;
        } catch (const std::exception& error) {
            publish(MNM_WQ_OBSERVATION_FAILED,1);
            publish(MNM_WQ_REFUSED,++refused);
            if (!canSort || refused<=16) std::cerr<<"Auto shadow "<<turn<<" refused: "<<error.what()<<std::endl;
        }
        if (phase==MNM_WQA_DROP && (!canSort || turn<=16))
            std::cout<<"Auto shadow "<<turn<<" dropped by owner"<<std::endl;
        publish(MNM_WQ_STATE,MNM_WQ_IDLE);
    }

private:
    void publish(unsigned offset,unsigned value) {
        __atomic_store_n(channel.atomic(offset),value,__ATOMIC_RELEASE);
    }

    static bool matchPrefix(const std::uint8_t* prefix,std::size_t size,unsigned turn,
                            const SharedTerrainPlan& shared) {
        const auto* expected=shared.request.data();
        constexpr auto after=MNM_WT_WORLD+4;
        return size>=after && size==shared.request.size() && word(prefix+MNM_WT_WORLD)==turn &&
            !std::memcmp(prefix,expected,MNM_WT_WORLD) &&
            !std::memcmp(prefix+after,expected+after,size-after);
    }

    void refusedForward(const char* error="shared plan did not match the World") {
        publish(MNM_WQ_REFUSED,++refused);
        if (refused<=16) std::cerr<<"Forward queue refused: "<<error<<std::endl;
        publish(MNM_WQ_STATE,MNM_WQ_IDLE);
    }

    void publishReadyOrder(unsigned turn,const scene::VerifiedTerrainWorld& world) {
        for (std::uint32_t sorted=0;sorted<world.queueSize;++sorted) {
            const auto slot=world.drawOrder[sorted];
            channel.put(MNM_WQ_REPLY_DATA+sorted*4,slot);
            channel.put(MNM_WQA_READY_DEPTH+slot*4,world.sortedQueue[sorted][0]);
        }
        channel.put(MNM_WQA_READY_GENERATION,world.mapGeneration);
        channel.put(MNM_WQA_READY_REVISION,world.mapRevision);
        channel.put(MNM_WQA_READY_ART,word(bytes+MNM_WQ_ART));
        channel.put(MNM_WQ_COUNT,world.queueSize);
        publish(MNM_WQ_COMMIT,turn);
    }

    void forwardOrder(unsigned planTurn,const scene::VerifiedTerrainWorld& world) {
        const auto rows=world.queueSize;
        auto* order=catalog->bytes+MNM_TF_OFFSET+MNM_TF_HOST_ORDER;
        std::memset(order,0,rows*4u);
        // assembleTerrainLayout emits ordinary bodies in traversal ordinal order.
        for (std::size_t i=0;i<world.bodies.size();++i)
            catalog->put(MNM_TF_OFFSET+MNM_TF_HOST_ORDER+world.bodies[i].sortedSlot*4u,i+1);
        catalog->put(MNM_TF_OFFSET+MNM_TF_HOST_ROWS,rows);
        __atomic_store_n(catalog->atomic(MNM_TF_OFFSET+MNM_TF_HOST_TURN),planTurn,__ATOMIC_RELEASE);
        if (++prepared<=16) std::cout<<"Forward World "<<world.tick<<" plan "<<planTurn
                                     <<" rows "<<rows<<" bodies "<<world.bodies.size()<<std::endl;
    }

    void prepare(unsigned turn,const std::uint8_t* prefix,unsigned prefixSize,unsigned phase) {
        try {
            if (prefixSize<MNM_WT_HEADER+MNM_WPR_LIGHT_REFERENCE_BYTES || prefixSize>MNM_WT_MAX_RECORD ||
                word(prefix+MNM_WT_WORLD)!=turn)
                throw std::invalid_argument("Automatic World queue prefix extent or identity");
            const auto revision=word(prefix+MNM_WT_MAP_REVISION);
            const auto generation=word(bytes+MNM_WQ_GENERATION);
            const auto tick=word(bytes+MNM_WQA_TICK);
            const auto serial=word(prefix+MNM_WPR_LIGHT_SERIAL);
            const auto& map=committed.bind(revision,generation);
            const auto& geometry=map.geometry;
            const auto* lightSamples=published.bind(serial,generation,tick,geometry.width,geometry.height,geometry.layers);
            input=scene::decodeTerrainQueueShadowInput(prefix,prefixSize,map,revision,tick,lightSamples);
            if (!published.current(serial) || !committed.current(revision))
                throw std::invalid_argument("Automatic World queue revision changed during bind");
            auto name=map.mapLabel;
            std::replace(name.begin(),name.end(),'\\','/');
            if (name!=id.name) {
                assets::Bytes encoded;
                auto loaded=loadTerrain(root,name,&encoded);
                art=terrainArtRevision(encoded,std::get<assets::Sprite>(loaded.image));
                resource=std::move(loaded);
                id.name=std::move(name);
            }
            if (!art || art!=word(bytes+MNM_WQ_ART))
                throw std::invalid_argument("Automatic World queue asset revision differs");
            plan=scene::planLiveTerrainWorld(*input,id,resource,&layout);
            if (!canSort || lastTurn<=16) std::cout<<"Auto plan "<<turn<<" map "<<generation<<" revision "<<revision<<" light "<<serial
                     <<" tick "<<tick<<" prefix "<<prefixSize<<" early "<<(phase==MNM_WQA_INPUT)<<std::endl;
        } catch (const std::exception& error) {
            publish(MNM_WQ_REFUSED,++refused);
            if (!canSort || refused<=16) std::cerr<<"Auto plan "<<turn<<" refused: "<<error.what()<<std::endl;
        }
    }

    const char* root;
    PlanChannel channel;
    CommittedMap committed;
    mnm::protocol::PublishedLightReader published;
    std::uint8_t* bytes;
    PlanChannel* catalog;
    bool assemble,forward,canSort,readyOrder;
    assets::ResourceId id{assets::ResourceKind::terrain,{}};
    assets::VisualResource resource;
    std::uint32_t art=0,lastTurn=0,observed=0,refused=0,replyTurn=0;
    std::uint32_t qualifiedGeneration=0,qualifiedRevision=0,prepared=0;
    std::optional<scene::LiveTerrainWorldInput> input;
    std::optional<scene::LiveTerrainBodyPlan> plan;
    scene::LiveTerrainLayout layout;
};

void serveQueueShadow(const char* path,const char* root,const char* ring,const char* light) {
    std::signal(SIGTERM,stop);
    std::signal(SIGINT,stop);
    QueueShadow queue(path,root,ring,light);
    while (!stopWorker) {
        queue.poll();
        std::this_thread::sleep_for(std::chrono::microseconds(100));
    }
}


void buildReadySourcePlan(PlanChannel& request, PlanChannel& catalog,
                         CommittedMap& committed, mnm::protocol::PublishedLightReader& light,
                         const assets::VisualResource& resource, const std::string& current,
                         scene::TerrainRasterSources* sources) {
    const auto* payload=request.bytes+MNM_WP_HEADER;
    const auto turn=word(request.bytes+MNM_WP_TURN);
    const auto size=word(request.bytes+MNM_WP_REQUEST_BYTES);
    const auto tick=word(request.bytes+MNM_WPR_TICK);
    const auto revision=word(payload+MNM_WT_MAP_REVISION);
    const auto generation=word(payload+MNM_WPR_GENERATION);
    const auto serial=word(payload+MNM_WPR_LIGHT_SERIAL);
    constexpr unsigned table=MNM_TA_PLAN_OFFSET;
    std::uint32_t count=0;
    try {
        if (!sources || word(catalog.bytes+MNM_TA_GENERATION)!=generation ||
            !turn || size<MNM_WT_HEADER+MNM_WPR_LIGHT_REFERENCE_BYTES ||
            size>MNM_WP_BYTES-MNM_WP_HEADER || word(payload+MNM_WT_SIZE)!=size ||
            word(payload+MNM_WT_WORLD)!=turn || word(payload+MNM_WT_LIGHT_BYTES) ||
            (std::memcmp(payload,MNM_WPR_SPARSE_MAGIC,8) &&
             std::memcmp(payload,MNM_WPR_LIGHT_MAGIC,8)))
            throw std::invalid_argument("One-way terrain plan request is unavailable");
        const auto& map=committed.bind(revision,generation);
        auto label=map.mapLabel;
        std::replace(label.begin(),label.end(),'\\','/');
        if (label!=current) throw std::invalid_argument("One-way terrain plan art changed");
        const auto* samples=light.bind(serial,generation,tick,
            map.geometry.width,map.geometry.height,map.geometry.layers);
        const auto plan=scene::planLiveTerrainWorld(map,
            scene::decodeLiveTerrainWorldReference(payload,size,map,revision,samples),
            word(payload+MNM_WT_FRAME_COUNT),{assets::ResourceKind::terrain,map.mapLabel},resource);
        if (!light.current(serial) || !committed.current(revision) ||
            plan.bodies.size()>MNM_TD_MAX_ROWS)
            throw std::invalid_argument("One-way terrain plan revision changed");
        unsigned warmBudget=32;
        bool cold=false;
        for (const auto& body : plan.bodies) {
            const auto& draw=body.draw;
            // Hidden terrain can be absent from the shipping draw dictionary.
            // Warm its immutable handles here, with a bounded turn cost.
            if (draw.shade==-127) continue;
            const auto source=sources->known(body);
            if (!source || !word(catalog.bytes+source+MNM_TS_PREPARED_ROWS)) {
                cold=true;
                if (!source && warmBudget) {
                    --warmBudget;
                    sources->prepare(body,false);
                }
                continue;
            }
            const auto at=table+MNM_TD_ROWS+count*MNM_TD_PLAN_ROW_BYTES;
            catalog.put(at,source);
            catalog.put(at+4,draw.anchorX);
            catalog.put(at+8,draw.anchorY);
            catalog.put(at+MNM_TD_PLAN_CELL,body.cell);
            catalog.put(at+MNM_TD_PLAN_FRAME,draw.frame);
            catalog.put(at+MNM_TD_PLAN_KEY,draw.key);
            catalog.put(at+MNM_TD_PLAN_STYLE,(std::uint32_t(body.palette)<<16)|std::uint16_t(draw.shade));
            catalog.put(at+MNM_TD_PLAN_CLIPPED,
                body.palette==1?sources->known(body,false,true):0);
            ++count;
        }
        if (cold) count=0;
    } catch (const std::invalid_argument&) {
        count=0;
    } catch (const std::runtime_error&) {
        count=0;
    }
    catalog.put(table+MNM_TD_COUNT,count);
    __atomic_store_n(catalog.atomic(table+MNM_TD_TURN),turn,__ATOMIC_RELEASE);
    request.put(MNM_WP_COUNT,count);
    request.put(MNM_WP_COMMIT,turn);
    if (count) __atomic_add_fetch(request.atomic(MNM_WP_BUILT),1,__ATOMIC_RELAXED);
    auto state=MNM_WP_REQUEST;
    __atomic_compare_exchange_n(request.atomic(MNM_WP_STATE),&state,MNM_WP_REPLY,
                                false,__ATOMIC_RELEASE,__ATOMIC_RELAXED);
}

void serveSources(const char* path, const char* root,
                  const char* plan, const char* ring, const char* lightPath) {
    std::signal(SIGTERM, stop);
    std::signal(SIGINT, stop);
    const auto extent=plan?MNM_TA_PLAN_BYTES:MNM_TA_BYTES;
    PlanChannel channel(path,extent);
    auto* bytes=channel.bytes;
    if (std::memcmp(bytes,MNM_TS_MAGIC,8) || word(bytes+8)!=extent ||
        std::memcmp(bytes+MNM_TS_BYTES,MNM_TA_MAGIC,8) || word(bytes+MNM_TS_USED)!=MNM_TS_DATA ||
        word(bytes+MNM_TA_STATE))
        throw std::runtime_error("Invalid one-way terrain source catalog");
    const auto set=[&](unsigned offset, std::uint32_t value) {
        __atomic_store_n(channel.atomic(offset),value,__ATOMIC_RELEASE);
    };
    std::optional<PlanChannel> request;
    std::optional<CommittedMap> committed;
    std::optional<mnm::protocol::PublishedLightReader> light;
    if (plan) {
        request.emplace(plan);
        if (std::memcmp(bytes+MNM_TA_PLAN_OFFSET,MNM_TA_PLAN_MAGIC,8) ||
            std::memcmp(request->bytes,MNM_WP_MAGIC,8) ||
            word(request->bytes+8)!=MNM_WP_BYTES || word(request->bytes+MNM_WP_TURN))
            throw std::runtime_error("Invalid one-way ready terrain plan channels");
        committed.emplace(ring);
        light.emplace(lightPath);
        __atomic_store_n(request->atomic(MNM_WP_READY),
                         MNM_WP_READY_BIT|MNM_WP_READY_SPARSE_FLAGS,__ATOMIC_RELEASE);
    }
    set(MNM_TA_READY,1);
    assets::VisualResource resource;
    std::unique_ptr<scene::TerrainRasterSources> sources;
    std::string current;
    while (!stopWorker) {
        if (__atomic_load_n(channel.atomic(MNM_TA_STATE),__ATOMIC_ACQUIRE)!=MNM_TA_REQUEST) {
            if (request && __atomic_load_n(request->atomic(MNM_WP_STATE),__ATOMIC_ACQUIRE)==MNM_WP_REQUEST)
                buildReadySourcePlan(*request,channel,*committed,*light,resource,current,sources.get());
            else
                std::this_thread::sleep_for(std::chrono::microseconds(plan?250:1000));
            continue;
        }
        const auto count=word(bytes+MNM_TA_COUNT), size=word(bytes+MNM_TA_LABEL_SIZE);
        const auto generation=word(bytes+MNM_TA_REQUEST_GENERATION);
        if (!generation || !size || size>=MNM_TA_MAX_LABEL || count>MNM_TA_MAX_MISSES)
            throw std::runtime_error("Invalid one-way terrain source request");
        std::string name(reinterpret_cast<const char*>(bytes+MNM_TA_LABEL),size);
        std::replace(name.begin(),name.end(),'\\','/');
        try {
            const bool changed=name!=current;
            if (changed) {
                set(MNM_TA_GENERATION,0);
                for (unsigned i=0;i<MNM_TA_SLOTS;++i) set(MNM_TA_INDEX+i*4,0);
                sources.reset();
                current.clear();
                assets::Bytes encoded;
                resource=loadTerrain(root,name,&encoded);
                sources=std::make_unique<scene::TerrainRasterSources>(
                    bytes,std::move(encoded),std::get<assets::Sprite>(resource.image));
                current=std::move(name);
            }
            if (sources->settings() && !changed) {
                set(MNM_TA_GENERATION,0);
                for (unsigned i=0;i<MNM_TA_SLOTS;++i) set(MNM_TA_INDEX+i*4,0);
            }
            for (unsigned i=0;i<count;++i) {
                const auto* miss=bytes+MNM_TA_MISSES+i*8;
                const auto frame=word(miss), style=word(miss+4);
                const auto handle=sources->prepareStyle(frame,style);
                if (!handle) continue;
                auto slot=mnm_ta_bucket(frame,style);
                for (unsigned probe=0;probe<MNM_TA_PROBES;++probe,slot=(slot+1)&(MNM_TA_SLOTS-1)) {
                    const auto existing=word(bytes+MNM_TA_INDEX+slot*4);
                    if (!existing || existing==handle) {
                        set(MNM_TA_INDEX+slot*4,handle);
                        break;
                    }
                }
            }
            set(MNM_TA_GENERATION,generation);
        } catch (const std::exception& error) {
            std::cerr << "One-way terrain sources: " << error.what() << '\n';
        }
        set(MNM_TA_STATE,0);
    }
    set(MNM_TA_READY,0);
    if (request) __atomic_store_n(request->atomic(MNM_WP_READY),0,__ATOMIC_RELEASE);
}
void serve(const char* path, const char* root, const char* sources, const char* ring, bool compare,
           const char* light,const char* forwardQueue) {
    std::signal(SIGTERM, stop);
    std::signal(SIGINT, stop);
    PlanChannel channel(path);
    if (std::memcmp(channel.bytes, MNM_WP_MAGIC, 8)!=0 ||
        word(channel.bytes+8)!=MNM_WP_BYTES || word(channel.bytes+MNM_WP_TURN))
        throw std::runtime_error("Invalid World terrain plan channel header");
    std::unique_ptr<PlanChannel> catalog;
    std::unique_ptr<CommittedMap> committed;
    if (ring) committed=std::make_unique<CommittedMap>(ring);
    std::unique_ptr<mnm::protocol::PublishedLightReader> published;
    if (light) published=std::make_unique<mnm::protocol::PublishedLightReader>(light);
    std::uint8_t* draws=nullptr;
    bool planReferences=false, assembled=false;
    if (sources) {
        const auto extent=std::filesystem::file_size(sources);
        assembled=extent==MNM_TD_ASSEMBLED_BYTES || extent==MNM_TD_FORWARD_BYTES;
        if (bool(forwardQueue)!=(extent==MNM_TD_FORWARD_BYTES))
            throw std::runtime_error("Native terrain forward catalog mode");
        planReferences=assembled || extent==MNM_TD_PLAN_BYTES;
        if (extent!=MNM_TS_BYTES && extent!=MNM_TD_BYTES && !planReferences)
            throw std::runtime_error("Invalid World terrain source mapping extent");
        catalog = std::make_unique<PlanChannel>(sources,static_cast<std::uint32_t>(extent));
        if (extent==MNM_TD_BYTES || planReferences) {
            draws=catalog->bytes+MNM_TD_OFFSET;
            if (std::memcmp(draws,forwardQueue?MNM_TD_FORWARD_MAGIC:assembled?MNM_TD_ASSEMBLED_MAGIC:
                                  planReferences?MNM_TD_PLAN_MAGIC:MNM_TD_MAGIC,8))
                throw std::runtime_error("Invalid World terrain draw mapping");
        }
        if (std::memcmp(catalog->bytes,MNM_TS_MAGIC,8) ||
            word(catalog->bytes+8)!=extent ||
            word(catalog->bytes+MNM_TS_USED)!=MNM_TS_DATA)
            throw std::runtime_error("Invalid World terrain source catalog header");
    }
    std::optional<QueueShadow> queue;
    if (forwardQueue) {
        if (!ring || !light || !catalog)
            throw std::runtime_error("Native terrain forward inputs");
        queue.emplace(forwardQueue,root,ring,light,catalog.get());
    }
    std::optional<SharedTerrainPlan> shared;
    std::uint32_t art=0;
    __atomic_store_n(channel.atomic(MNM_WP_READY),
                     MNM_WP_READY_BIT|MNM_WP_READY_SPARSE_FLAGS, __ATOMIC_RELEASE);
    assets::ResourceId id{assets::ResourceKind::terrain, {}};
    assets::VisualResource resource;
    std::unique_ptr<scene::TerrainRasterSources> rasterSources;
    std::vector<scene::LiveTerrainBodyRow> pendingSources;
    std::size_t nextSource = 0;
    std::uint32_t last = 0;
    // Store measurement rows off the engine thread and flush on shutdown.
    std::vector<std::array<std::uint32_t, 8>> samples;
    if (compare) samples.reserve(4096);
    while (!stopWorker) {
        if (queue) queue->poll(shared?&*shared:nullptr,&resource);
        auto state = __atomic_load_n(channel.atomic(MNM_WP_STATE), __ATOMIC_ACQUIRE);
        if (state==MNM_WP_RETIRED)
            break;
        if (state!=MNM_WP_REQUEST) {
            if (nextSource<pendingSources.size())
                rasterSources->prepare(pendingSources[nextSource++],planReferences);
            else
                std::this_thread::sleep_for(std::chrono::microseconds(500));
            continue;
        }
        shared.reset();
        pendingSources.clear();
        nextSource = 0;
        const auto turn = word(channel.bytes+MNM_WP_TURN);
        const auto size = word(channel.bytes+MNM_WP_REQUEST_BYTES);
        const auto tick = word(channel.bytes+MNM_WPR_TICK);
        const auto selection = word(channel.bytes+MNM_WPR_ARM);
        const auto arm = selection&~MNM_WPV_REQUEST_V1;
        auto* payload = channel.bytes+MNM_WP_HEADER;
        std::uint32_t count = 0;
        const bool sparse=std::memcmp(payload,MNM_WPR_SPARSE_MAGIC,8)==0;
        const bool sharedLight=std::memcmp(payload,MNM_WPR_LIGHT_MAGIC,8)==0 ||
            (sparse && word(payload+MNM_WT_LIGHT_BYTES)==0);
        const bool reference=sparse || sharedLight || std::memcmp(payload,MNM_WPR_MAGIC,8)==0;
        if (turn!=last+1 || size<MNM_WT_HEADER || size>MNM_WP_BYTES-MNM_WP_HEADER ||
            word(payload+MNM_WT_SIZE)!=size ||
            (reference?arm!=MNM_WPR_CACHED:
                std::uint64_t(word(payload+MNM_WT_MAP_BYTES))+word(payload+MNM_WT_LIGHT_BYTES)+MNM_WT_HEADER!=size))
            throw std::runtime_error("Invalid World terrain planning request extent or sequence");
        last = turn;
        const auto sequence=reference?word(payload+MNM_WT_MAP_REVISION):0;
        const auto generation=reference?word(payload+MNM_WPR_GENERATION):0;
        const auto overrides=reference?word(payload+MNM_WPR_OVERRIDES):0;
        try {
            std::optional<scene::LiveTerrainWorldInput> input;
            if (!reference) input=scene::decodeLiveTerrainWorldInput(assets::Bytes(payload,payload+size));
            if (reference && !committed) throw std::invalid_argument("World terrain ring is unavailable");
            const auto& map = reference?committed->bind(sequence,generation):input->map;
            std::uint32_t lightSerial = 0;
            const std::uint8_t* lightSamples = nullptr;
            if (sharedLight) {
                if (!published || size < MNM_WT_HEADER + MNM_WPR_LIGHT_REFERENCE_BYTES)
                    throw std::invalid_argument("Published light reference is unavailable");
                lightSerial = word(payload+MNM_WPR_LIGHT_SERIAL);
                lightSamples = published->bind(lightSerial,generation,tick,
                    map.geometry.width,map.geometry.height,map.geometry.layers);
            }
            if (id.name!=map.mapLabel) {
                assets::Bytes encoded;
                auto loaded = loadTerrain(root, map.mapLabel,catalog?&encoded:nullptr);
                rasterSources.reset();
                id.name = map.mapLabel;
                resource = std::move(loaded);
                if (queue) art=terrainArtRevision(encoded,std::get<assets::Sprite>(resource.image));
                if (catalog) rasterSources = std::make_unique<scene::TerrainRasterSources>(
                    catalog->bytes,std::move(encoded),std::get<assets::Sprite>(resource.image));
            }
            const bool transfer = rasterSources && word(catalog->bytes+MNM_TS_REQUEST)==turn;
            if (planReferences && !transfer)
                throw std::invalid_argument("Native terrain plan reference settings are unavailable");
            if (transfer) rasterSources->settings();
            const bool visits=sharedLight && planReferences && size<=MNM_WPV_OFFSET-MNM_WP_HEADER &&
                (selection&MNM_WPV_REQUEST_V1);
            scene::LiveTerrainLayout layout;
            layout.includeVisitState=visits;
            if (queue && sharedLight)
                input=scene::decodeTerrainQueueShadowInput(payload,size,map,sequence,tick,lightSamples);
            auto plan = input?scene::planLiveTerrainWorld(*input,id,resource,(queue || visits)?&layout:nullptr):
                scene::planLiveTerrainWorld(map,
                    scene::decodeLiveTerrainWorldReference(payload,size,map,sequence,lightSamples),
                    word(payload+MNM_WT_FRAME_COUNT),id,resource,visits?&layout:nullptr);
            if (visits) publishVisitPlan(channel,turn,layout);
            if (sharedLight && !published->current(lightSerial))
                throw std::invalid_argument("Published light changed during planning");
            if (reference && !committed->current(sequence))
                throw std::invalid_argument("World terrain revision changed during planning");
            if (plan.bodies.size()>MNM_WT_MAX_QUEUE)
                throw std::invalid_argument("World terrain plan has too many bodies");
            const auto rows=static_cast<std::uint32_t>(plan.bodies.size());
            if (assembled) {
                std::vector<scene::TerrainWorldBodySlot> slots;
                slots.reserve(rows);
                for (std::uint32_t i=0;i<rows;++i) slots.push_back({i,{}});
                const auto ordered=scene::assembleWorldTerrainQueue(
                    std::vector<scene::TerrainWorldQueueRow>(rows),plan.bodies,slots);
                for (std::uint32_t i=0;i<rows;++i) {
                    const auto ordinal=ordered.drawOrder[i];
                    catalog->put(MNM_TD_OFFSET+MNM_TD_ORDER+i*4,ordinal+1);
                    catalog->put(MNM_TD_OFFSET+MNM_TD_RANK+ordinal*4,i+1);
                }
            }
            count=rows;
            for (std::uint32_t i=0; i<count; ++i) {
                const auto& body = plan.bodies[i];
                const auto& draw = body.draw;
                const auto style = (std::uint32_t(body.palette)<<16) | std::uint16_t(draw.shade);
                if (!planReferences) {
                    const auto at = MNM_WP_HEADER+i*MNM_WP_ROW;
                    channel.put(at, body.cell);
                    channel.put(at+4, draw.frame);
                    channel.put(at+8, draw.key);
                    channel.put(at+12, draw.anchorX);
                    channel.put(at+16, draw.anchorY);
                    channel.put(at+20, style);
                    channel.put(at+24, draw.depth.x);
                    channel.put(at+28, draw.depth.y);
                    channel.put(at+32, draw.depth.height);
                    channel.put(at+36, draw.depth.priority);
                }
                if (transfer) {
                    const auto handle=rasterSources->known(body);
                    if (!planReferences) catalog->put(MNM_TS_ROWS+i*4,handle);
                    if (draws) {
                        const auto stride=planReferences?MNM_TD_PLAN_ROW_BYTES:MNM_TD_ROW_BYTES;
                        const auto placement=MNM_TD_OFFSET+MNM_TD_ROWS+i*stride;
                        catalog->put(placement,handle);
                        catalog->put(placement+4,draw.anchorX);
                        catalog->put(placement+8,draw.anchorY);
                        if (planReferences) {
                            catalog->put(placement+MNM_TD_PLAN_CELL,body.cell);
                            catalog->put(placement+MNM_TD_PLAN_FRAME,draw.frame);
                            catalog->put(placement+MNM_TD_PLAN_KEY,draw.key);
                            catalog->put(placement+MNM_TD_PLAN_STYLE,style);
                            catalog->put(placement+MNM_TD_PLAN_CLIPPED,
                                draw.shade==-127?rasterSources->known(body,true):
                                body.palette==1?rasterSources->known(body,false,true):0);
                        }
                    }
                }
            }
            if (transfer) {
                if (draws) {
                    catalog->put(MNM_TD_OFFSET+MNM_TD_COUNT,count);
                    __atomic_store_n(catalog->atomic(MNM_TD_OFFSET+MNM_TD_TURN),turn,__ATOMIC_RELEASE);
                }
                catalog->put(MNM_TS_REPLY,turn);
                if (queue && sharedLight) {
                    pendingSources=plan.bodies;
                    shared.emplace(SharedTerrainPlan{turn,art,assets::Bytes(payload,payload+size),
                        std::move(*input),std::move(plan),std::move(layout)});
                } else pendingSources=std::move(plan.bodies);
            }
        } catch (const std::invalid_argument&) {
            // Validly framed but outside the native planner's domain.
        } catch (const std::runtime_error&) {
            // Missing or incompatible local assets leave the original route available.
        }
        channel.put(MNM_WP_COUNT, count);
        channel.put(MNM_WP_COMMIT, turn);
        if (count)
            __atomic_add_fetch(channel.atomic(MNM_WP_BUILT), 1, __ATOMIC_RELAXED);
        __atomic_compare_exchange_n(channel.atomic(MNM_WP_STATE), &state, MNM_WP_REPLY,
                                    false, __ATOMIC_RELEASE, __ATOMIC_RELAXED);
        if (compare && samples.size()<samples.capacity())
            samples.push_back({turn,tick,arm,size,count,sequence,generation,overrides});
    }
    __atomic_store_n(channel.atomic(MNM_WP_READY), 0, __ATOMIC_RELEASE);
    for (const auto& sample : samples) {
        std::cout<<"plan";
        for (auto value : sample) std::cout<<' '<<value;
        std::cout<<'\n';
    }
}

assets::Bytes readObservation(std::istream& input,unsigned header,unsigned limit) {
    assets::Bytes record(header);
    if (!input.read(reinterpret_cast<char*>(record.data()),record.size()))
        throw std::runtime_error("Missing World terrain shadow record");
    const auto size=word(record.data()+12);
    if (size<header+8 || size>limit)
        throw std::runtime_error("World terrain shadow record extent");
    record.resize(size);
    if (!input.read(reinterpret_cast<char*>(record.data()+header),size-header))
        throw std::runtime_error("Truncated World terrain shadow record");
    return record;
}

void verify(const char* path, const assets::ResourceId& id, const assets::VisualResource& resource,
            const char* assemblyPath,const char* layoutPath) {
    std::ifstream input(path,std::ios::binary);
    if (!input)
        throw std::runtime_error("Cannot open World terrain journal");
    std::ifstream assembly,layout;
    if (assemblyPath) {
        assembly.open(assemblyPath,std::ios::binary);
        if (!assembly) throw std::runtime_error("Cannot open World terrain assembly journal");
    }
    if (layoutPath) {
        layout.open(layoutPath,std::ios::binary);
        if (!layout) throw std::runtime_error("Cannot open World terrain layout journal");
    }
    std::size_t count=0, bodies=0;
    std::uint32_t generation=0, revision=0;
    for (;;) {
        assets::Bytes record(MNM_WT_HEADER);
        input.read(reinterpret_cast<char*>(record.data()), record.size());
        if (input.eof() && !input.gcount())
            break;
        if (!input || ++count>(layoutPath?MNM_WL_MAX_FRAMES:MNM_WT_MAX_FRAMES))
            throw std::runtime_error("Truncated or over-limit World terrain journal");
        const auto size=word(record.data()+MNM_WT_SIZE);
        if (size<MNM_WT_HEADER+MNM_WT_TRAILER || size>MNM_WT_MAX_RECORD)
            throw std::runtime_error("World terrain journal record extent");
        record.resize(size);
        if (!input.read(reinterpret_cast<char*>(record.data()+MNM_WT_HEADER), size-MNM_WT_HEADER))
            throw std::runtime_error("Truncated World terrain journal payload");
        if (layoutPath)
            printLayout(scene::verifyTerrainWorldLayout(record,readObservation(layout,MNM_WL_HEADER,MNM_WL_LIMIT),
                id,resource),count);
        scene::VerifiedTerrainWorld result;
        if (assemblyPath) {
            auto shadow=scene::verifyTerrainAssemblyShadow(record,
                readObservation(assembly,MNM_WA_HEADER,MNM_WA_LIMIT),id,resource);
            std::cout << "Assembly " << shadow.world.world << " visibility " << shadow.visibilityMode
                      << " hidden " << shadow.hiddenRows << " owner changes " << shadow.ownerWrites
                      << " equal neighbors " << shadow.equalDepthNeighbors
                      << " mixed equal neighbors " << shadow.mixedEqualDepthNeighbors
                      << " ground hit " << shadow.groundHit << '\n';
            result=std::move(shadow.world);
        } else {
            result=scene::verifyLiveTerrainWorld(record,id,resource);
        }
        if (result.world!=count || result.mapGeneration<generation ||
            (result.mapGeneration==generation && result.mapRevision<=revision))
            throw std::runtime_error("World terrain journal sequence or map revision");
        generation=result.mapGeneration;
        revision=result.mapRevision;
        bodies+=result.bodies.size();
        const auto reordered=std::count_if(result.bodies.begin(),result.bodies.end(),
            [](const auto& row){return row.submissionSlot!=row.sortedSlot;});
        std::cout << "World " << result.world << " map " << generation << " revision " << revision
                  << " tick " << result.tick << " bodies " << result.bodies.size() << " of "
                  << result.queueSize << " moved " << reordered << " absent-layer writes "
                  << result.flagWrites.size() << " original ground candidate "
                  << result.picking.column << ',' << result.picking.row << ',' << result.picking.layer << '\n';
    }
    if (assemblyPath && assembly.peek()!=std::char_traits<char>::eof())
        throw std::runtime_error("Extra World terrain assembly records");
    if (layoutPath && layout.peek()!=std::char_traits<char>::eof())
        throw std::runtime_error("Extra World terrain layout records");
    if (!input.eof() || !bodies)
        throw std::runtime_error("No verified indexed terrain bodies");
}
}

int main(int argc, char** argv) try {
    if (argc==6 && std::string_view(argv[1])=="--serve-queue-shadow") {
        serveQueueShadow(argv[2],argv[3],argv[4],argv[5]);
        return 0;
    }
    if ((argc==4 || (argc==5 && std::string_view(argv[4])=="--layout-shadow")) &&
        std::string_view(argv[1])=="--serve-queue") {
        serveQueue(argv[2],argv[3],argc==5);
        return 0;
    }
    if ((argc==4 || argc==7) && std::string_view(argv[1])=="--serve-sources") {
        serveSources(argv[2],argv[3],argc==7?argv[4]:nullptr,
                     argc==7?argv[5]:nullptr,argc==7?argv[6]:nullptr);
        return 0;
    }
    if (argc>=4 && std::string_view(argv[1])=="--serve") {
        const char* ring=nullptr;
        const char* sources=nullptr;
        const char* light=nullptr;
        const char* forwardQueue=nullptr;
        bool compare=false;
        for (int i=4;i<argc;++i) {
            const std::string_view option=argv[i];
            if (option=="--map-ring" && !ring && i+1<argc) ring=argv[++i];
            else if (option=="--published-light" && !light && i+1<argc) light=argv[++i];
            else if (option=="--forward-queue" && !forwardQueue && i+1<argc) forwardQueue=argv[++i];
            else if (option=="--compare" && !compare) compare=true;
            else if (i==4 && !option.empty() && option.front()!='-') sources=argv[i];
            else throw std::invalid_argument("Unsupported World terrain planner option");
        }
        if (compare && !ring) throw std::invalid_argument("A terrain comparison requires the committed map ring");
        if (light && !ring) throw std::invalid_argument("Published light requires the committed map ring");
        serve(argv[2], argv[3], sources, ring, compare, light, forwardQueue);
        return 0;
    }
    const char* assembly=nullptr;
    const char* layout=nullptr;
    if (argc<4 || argc%2)
        throw std::invalid_argument("Usage: mnm-verify-live-terrain-world JOURNAL ASSET_ROOT TERRAIN_DIRECTORY [--assembly-shadow OBSERVATION] [--layout-shadow OBSERVATION]");
    for (int i=4;i<argc;i+=2) {
        const std::string_view option=argv[i];
        if (option=="--assembly-shadow" && !assembly) assembly=argv[i+1];
        else if (option=="--layout-shadow" && !layout) layout=argv[i+1];
        else throw std::invalid_argument("Unsupported terrain World observation option");
    }
    const mnm::assets::ResourceId id{mnm::assets::ResourceKind::terrain, argv[3]};
    verify(argv[1],id,loadTerrain(argv[2],id.name),assembly,layout);
    return 0;
} catch (const std::exception& failure) {
    std::cerr << failure.what() << '\n';
    return 1;
}
