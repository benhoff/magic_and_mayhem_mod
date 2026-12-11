#include "live_world_source.hpp"
#include "../../protocols/include/mnm/live_scene_world_v1.h"
#include "../../protocols/include/mnm/published_light_reader.hpp"
#include "../../protocols/include/mnm/terrain_handoff_ring.h"
#include "../../protocols/include/mnm/world_body_assets_v2.h"
#include <atomic>
#include <cstring>
#include <filesystem>
#include <set>
#include <sys/mman.h>

namespace mnm::scene {
namespace {
using Word=std::uint32_t;
using Byte=std::uint8_t;
Word word(const Byte* p) {return mnm_thr_word(p);}
std::uint64_t wide(const Byte* p) {return word(p)|(std::uint64_t(word(p+4))<<32);}
int signedWord(const Byte* p) {
    const auto n=word(p);
    return n<=0x7fffffff ? int(n) : int(std::int64_t(n)-0x100000000ll);
}
void put(Byte* p,Word value) {
    for (unsigned i=0;i<4;++i) p[i]=Byte(value>>(i*8));
}
void require(bool valid,const char* message) {
    if (!valid) throw std::invalid_argument(message);
}
class Mapping {
public:
    Mapping(const std::filesystem::path& path,std::size_t size,bool create=false)
        :size_(size) {
        const auto fd=open(path.c_str(),O_CLOEXEC|O_NOFOLLOW|
            (create?O_RDWR|O_CREAT|O_EXCL:O_RDONLY),0600);
        if (fd<0) throw std::runtime_error("Cannot open live scene channel "+path.string());
        struct stat info{};
        const auto view=(create && ftruncate(fd,size)) || fstat(fd,&info) ||
            !S_ISREG(info.st_mode) || std::uint64_t(info.st_size)!=size
            ? MAP_FAILED : mmap(nullptr,size,PROT_READ|(create?PROT_WRITE:0),MAP_SHARED,fd,0);
        close(fd);
        if (view==MAP_FAILED) throw std::runtime_error("Invalid live scene mapping "+path.string());
        data_=static_cast<Byte*>(view);
    }
    ~Mapping() {munmap(data_,size_);}
    Mapping(const Mapping&)=delete;
    Mapping& operator=(const Mapping&)=delete;
    Byte* data() const {return data_;}
private:
    Byte* data_;
    std::size_t size_;
};

void header(const assets::Bytes& bytes,std::uint64_t session,std::uint64_t world) {
    const auto* p=bytes.data();
    require(bytes.size()>=MNM_LSW_HEADER && bytes.size()<=MNM_LSW_SHADOW_BYTES &&
        !std::memcmp(p,MNM_LSW_MAGIC,8) &&
        (word(p+8)==MNM_LSW_VERSION || word(p+8)==MNM_LSW_TERRAIN_VERSION ||
         word(p+8)==MNM_LSW_CREATURE_VERSION || word(p+8)==MNM_LSW_TERRAIN_DELTA_VERSION ||
         word(p+8)==MNM_LSW_CREATURE_DELTA_VERSION || word(p+8)==MNM_LSW_SHADOW_VERSION) &&
        !word(p+MNM_LSW_STATUS) && word(p+MNM_LSW_BYTES_AT)==bytes.size() && word(p+MNM_LSW_BUILD_AT)==MNM_LSW_BUILD &&
        session && wide(p+MNM_LSW_SESSION)==session && world && wide(p+MNM_LSW_WORLD)==world,
        "Live scene header/World identity");
}
} // namespace

LiveSceneWorldInput decodeLiveSceneWorld(const assets::Bytes& bytes,std::uint64_t session,
        std::uint64_t world,std::shared_ptr<const LiveTerrain> terrain,std::vector<std::int8_t> light) {
    header(bytes,session,world);
    const auto* p=bytes.data();
    const auto entities=word(p+MNM_LSW_ENTITIES), edits=word(p+MNM_LSW_EDITS);
    const auto version=word(p+8);
    const bool shadow=version==MNM_LSW_SHADOW_VERSION;
    const bool deltas=version==MNM_LSW_TERRAIN_DELTA_VERSION || version==MNM_LSW_CREATURE_DELTA_VERSION;
    const bool creatures=version==MNM_LSW_CREATURE_VERSION || version==MNM_LSW_CREATURE_DELTA_VERSION;
    const auto rowBytes=creatures?MNM_LSW_CREATURE_BYTES:MNM_LSW_ENTITY_BYTES;
    require(entities<=(creatures?MNM_LSW_ACTORS:MNM_LSW_MAX_ENTITIES) && edits<=MNM_LSW_MAX_EDITS,
        "Live scene entity/terrain extent");
    const auto snapshotBytes=MNM_LSW_HEADER+entities*rowBytes+edits*MNM_LSW_EDIT_BYTES;
    require(shadow?bytes.size()>=snapshotBytes+MNM_LSW_SHADOW_HEADER:bytes.size()==snapshotBytes,
        "Live scene snapshot extent");
    require(terrain && terrain->generation==word(p+MNM_LSW_MAP) &&
        terrain->revision==word(p+MNM_LSW_TERRAIN), "Live scene terrain identity");
    const auto& map=terrain->geometry;
    const auto serial=word(p+MNM_LSW_LIGHT);
    require(serial && !(serial&1) && light.size()==std::size_t(map.width)*map.height*((map.layers+1)/2),
        "Live scene light publication");
    LiveSceneWorldInput input{};
    input.world=world;
    input.creaturePublication=creatures;
    input.terrainDeltaPublication=deltas;
    input.committedTerrainOnly=version!=MNM_LSW_VERSION && !shadow;
    input.wireBytes=bytes.size();
    require(!input.committedTerrainOnly ||
        ((!entities || creatures) && (!edits || deltas) && !word(p+MNM_LSW_TERRAIN_ART)),
        "Committed terrain publication has unexpected dynamic inputs");
    input.tick=word(p+MNM_LSW_TICK);
    input.terrainFrames=word(p+MNM_LSW_TERRAIN_FRAMES);
    input.terrainArt=word(p+MNM_LSW_TERRAIN_ART);
    input.terrain=std::move(terrain);
    if (shadow) {
        const auto* witness=p+snapshotBytes;
        const auto count=word(witness+4*MNM_LSW_SHADOW_COUNT);
        require(count<=MNM_LSW_SHADOW_ROWS &&
            bytes.size()==snapshotBytes+MNM_LSW_SHADOW_HEADER+count*MNM_LSW_SHADOW_ROW,
            "Live scene queue witness extent");
        const auto read=[&](unsigned field) {return signedWord(witness+4*field);};
        LiveSceneQueueWitness reference{{},read(MNM_LSW_SHADOW_MOUSE_X),
            read(MNM_LSW_SHADOW_MOUSE_Y),
            {read(MNM_LSW_SHADOW_PICK_X),read(MNM_LSW_SHADOW_PICK_Y),read(MNM_LSW_SHADOW_PICK_Z)},
            read(MNM_LSW_SHADOW_PICK_DEPTH)};
        reference.rows.reserve(count);
        const auto* row=witness+MNM_LSW_SHADOW_HEADER;
        for (Word i=0;i<count;++i,row+=MNM_LSW_SHADOW_ROW)
            reference.rows.push_back({signedWord(row),signedWord(row+4),
                signedWord(row+8),signedWord(row+12)});
        input.reference=std::move(reference);
    }
    input.surface={signedWord(p+MNM_LSW_SURFACE),signedWord(p+MNM_LSW_SURFACE+4)};
    const auto* v=p+MNM_LSW_VIEWPORT;
    input.traversalViewport={signedWord(v),signedWord(v+4),signedWord(v+8),signedWord(v+12)};
    const auto& [width,height]=input.surface;
    const auto& box=input.traversalViewport;
    // 004fcfcc copies the viewport and adds these traversal margins before
    // the four view calls. Projection needs that box, while GPU import clips
    // to the original render destination rectangle.
    require(width>0 && height>0 && width<=2048 && height<=2048 &&
        box.left>=32 && box.top>=16 && box.right<=width+32 && box.bottom<=height+80 &&
        box.left<box.right && box.bottom>80 && box.top<box.bottom-64 &&
        input.terrainFrames && input.terrainFrames<=4096 && (input.terrainArt || input.committedTerrainOnly),
        "Live scene destination or terrain art");
    input.viewport={box.left-32,box.top-16,box.right-32,box.bottom-80};
    auto& camera=input.camera;
    const auto* c=p+MNM_LSW_CAMERA;
    camera.view=word(c);camera.span=word(c+4);camera.diagonal=word(c+8);
    camera.cutLevel=word(c+12);camera.mode=word(c+16);input.player=word(c+20);
    camera.column=signedWord(c+24);camera.row=signedWord(c+28);
    camera.f11=signedWord(c+32);camera.f15=signedWord(c+36);
    camera.f41=signedWord(c+40);camera.f45=signedWord(c+44);camera.f49=signedWord(c+48);
    camera.f4d=signedWord(c+52);camera.f51=signedWord(c+56);camera.f55=signedWord(c+60);
    camera.specialLayer=word(c+64);camera.wrapColumnPriority=map.width*32;camera.wrapRowPriority=map.height*32;
    const auto* lighting=p+MNM_LSW_LIGHTING;
    require(camera.view==0 && input.player<=3 && word(lighting+8)<=1 && signedWord(lighting+4)>0,
        "Live scene camera/light controls");
    input.light={std::move(light),signedWord(lighting),signedWord(lighting+4),word(lighting+8)!=0};

    const auto* editRow=p+MNM_LSW_HEADER+(deltas?0:entities*rowBytes);
    input.edits.reserve(edits);
    for (Word i=0;i<edits;++i,editRow+=MNM_LSW_EDIT_BYTES) {
        LiveSceneWorldInput::Edit edit{word(editRow),word(editRow+4),word(editRow+8)};
        require(edit.cell<map.cells.size() && edit.definition<input.terrain->catalog.records.size() &&
            (input.edits.empty() || edit.cell>input.edits.back().cell),"Live scene terrain edits");
        input.edits.push_back(edit);
    }

    const auto* row=p+MNM_LSW_HEADER+(deltas?edits*MNM_LSW_EDIT_BYTES:0);
    if (creatures) {
        Word previous=0;
        input.creatureBodies.reserve(entities);
        for (Word i=0;i<entities;++i,row+=rowBytes) {
            const auto get=[&](unsigned field){return word(row+4*field);};
            const auto value=[&](unsigned field){return signedWord(row+4*field);};
            const auto sequence=get(MNM_LSC_SEQUENCE), slot=get(MNM_LSC_SLOT);
            const auto allocation=get(MNM_LSC_ALLOCATION), family=get(MNM_LSC_FAMILY);
            const auto frame=get(MNM_LSC_FRAME), kind=get(MNM_LSC_KIND);
            require(sequence>previous && slot<MNM_LSW_ACTORS && allocation &&
                family<MNM_WB_EFFECT_FIRST && family!=17 && frame<MNM_WB_MAX_FRAMES &&
                kind>=3 && kind<=5 && get(MNM_LSC_TERRAIN_TIE)<=1,
                "Live scene creature body identity");
            input.creatureBodies.push_back({sequence,family,frame,kind,
                {{game::Family::creature,slot,allocation},
                 {value(MNM_LSC_CELL_X),value(MNM_LSC_CELL_Y),value(MNM_LSC_CELL_Z)},
                 {value(MNM_LSC_FINE_X),value(MNM_LSC_FINE_Y),value(MNM_LSC_FINE_Z)},
                 {value(MNM_LSC_RESIDUAL_X),value(MNM_LSC_RESIDUAL_Y)},
                 {value(MNM_LSC_ANCHOR_X),value(MNM_LSC_ANCHOR_Y)},
                 {value(MNM_LSC_OFFSET_X),value(MNM_LSC_OFFSET_Y)},
                 value(MNM_LSC_LAYER),value(MNM_LSC_PRIORITY)},
                {value(MNM_LSC_X),value(MNM_LSC_Y),value(MNM_LSC_DEPTH)},
                {get(MNM_LSC_RASTER_DELTA_X),get(MNM_LSC_RASTER_DELTA_Y)},
                get(MNM_LSC_TERRAIN_TIE)!=0});
            previous=sequence;
        }
        return input;
    }
    std::set<std::pair<Word,Word>> slots;
    for (Word i=0;i<entities;++i,row+=MNM_LSW_ENTITY_BYTES) {
        const auto family=word(row+MNM_LSW_ENTITY_FAMILY), slot=word(row+MNM_LSW_ENTITY_SLOT);
        const auto allocation=word(row+MNM_LSW_ENTITY_ALLOCATION);
        require(family<=1 && slot<(family?MNM_LSW_EFFECTS:MNM_LSW_ACTORS) && allocation &&
            slots.emplace(family,slot).second, "Live scene entity identity");
        LiveSceneEntity entity{};
        entity.identity={game::Family(family),slot,allocation};
        entity.type=word(row+MNM_LSW_ENTITY_TYPE);
        entity.owner=signedWord(row+MNM_LSW_ENTITY_OWNER);
        entity.health=word(row+MNM_LSW_ENTITY_HEALTH);
        const auto point=[](const Byte* bytes) {
            return game::Point{signedWord(bytes),signedWord(bytes+4),signedWord(bytes+8)};
        };
        entity.cell=point(row+MNM_LSW_ENTITY_CELL);
        entity.fine=point(row+MNM_LSW_ENTITY_FINE);
        entity.width=word(row+MNM_LSW_ENTITY_WIDTH);
        entity.frame=word(row+MNM_LSW_ENTITY_FRAME);
        entity.bytes=word(row+MNM_LSW_ENTITY_FRAME_BYTES);
        entity.hash=word(row+MNM_LSW_ENTITY_FRAME_HASH);
        entity.offset={signedWord(row+MNM_LSW_ENTITY_OFFSET),signedWord(row+MNM_LSW_ENTITY_OFFSET+4)};
        const auto visual=word(row+MNM_LSW_ENTITY_VISUAL);
        require(visual<=MNM_LSW_DISPLAY_UNSUPPORTED,"Live scene entity display branch");
        entity.display=LiveSceneDisplay(visual);
        entity.art=word(row+MNM_LSW_ENTITY_ART);
        entity.frames=word(row+MNM_LSW_ENTITY_FRAMES);
        if (entity.display==LiveSceneDisplay::frame)
            require(entity.bytes>=40 && entity.bytes<=128*1024 && entity.art &&
                entity.frames<=8192 && entity.frame<entity.frames &&
                (entity.width==1 || entity.width==2),"Live scene entity frame extent");
        else
            require(!entity.frame && !entity.bytes && !entity.hash && !entity.art && !entity.frames &&
                !entity.offset.x && !entity.offset.y,"Unexpected live scene frame data");
        input.entities.push_back(entity);
    }
    return input;
}

class LiveSceneWorldSource::Impl {
public:
    Impl(const std::string& path,std::uint64_t session,bool shadow):session(session),
        extent(shadow?MNM_LSW_SHADOW_BYTES:MNM_LSW_BYTES),
        channel(path+MNM_LSW_SUFFIX,extent,true), root(std::filesystem::path(path).parent_path()) {
        auto* p=channel.data();
        std::memcpy(p,MNM_LSW_MAGIC,8);
        put(p+8,MNM_LSW_VERSION);
        put(p+MNM_LSW_BUILD_AT,MNM_LSW_BUILD);
        put(p+MNM_LSW_SESSION,Word(session));
        put(p+MNM_LSW_SESSION+4,Word(session>>32));
    }
    std::uint64_t session;
    std::size_t extent;
    Mapping channel;
    std::filesystem::path root;
    std::unique_ptr<Mapping> ring;
    std::atomic<const Byte*> publishedRing{nullptr};
    std::unique_ptr<protocol::PublishedLightReader> light;
    std::shared_ptr<const LiveTerrain> terrain;
};

LiveSceneWorldSource::LiveSceneWorldSource(const std::string& path,std::uint64_t session,bool shadow)
    :impl_(std::make_unique<Impl>(path,session,shadow)) {}
LiveSceneWorldSource::~LiveSceneWorldSource()=default;

std::shared_ptr<const LiveSceneWorldInput> LiveSceneWorldSource::capture(std::uint64_t world) {
    auto& state=*impl_;
    const auto* channel=state.channel.data();
    const auto* serial=reinterpret_cast<const Word*>(channel+MNM_LSW_SERIAL);
    const auto commit=__atomic_load_n(serial,__ATOMIC_ACQUIRE);
    const auto size=word(channel+MNM_LSW_BYTES_AT);
    if (!commit || commit&1 || size<MNM_LSW_HEADER || size>state.extent ||
        wide(channel+MNM_LSW_WORLD)!=world)
        return {};
    try {
        assets::Bytes packet(channel,channel+size);
        __atomic_thread_fence(__ATOMIC_ACQ_REL);
        require(__atomic_load_n(serial,__ATOMIC_ACQUIRE)==commit,"Live scene publication changed");
        header(packet,state.session,world);
        if (!state.ring) {
            state.ring=std::make_unique<Mapping>(state.root/"terrain-handoff"/"channel.bin",MNM_THR_BYTES);
            state.publishedRing.store(state.ring->data(),std::memory_order_release);
        }
        const auto* ring=state.ring->data();
        const auto revision=word(packet.data()+MNM_LSW_TERRAIN);
        require(!std::memcmp(ring,MNM_THR_MAGIC,8) && word(ring+8)==MNM_THR_BYTES &&
            word(ring+12)==MNM_THR_STRIDE && revision && mnm_thr_committed(ring)==revision,
            "Live scene terrain commit");
        if (!state.terrain || state.terrain->revision!=revision) {
            const auto* record=ring+MNM_THR_HEADER+((revision-1)%MNM_THR_SLOTS)*MNM_THR_STRIDE;
            const auto length=word(record+MNM_TH_SIZE);
            require(length>=MNM_TH_HEADER+MNM_TH_TRAILER && length<=MNM_THR_STRIDE,"Live scene terrain bytes");
            assets::Bytes terrain(record,record+length);
            __atomic_thread_fence(__ATOMIC_ACQ_REL);
            require(mnm_thr_committed(ring)==revision,"Live scene terrain publication changed");
            state.terrain=LiveTerrainCache::readPublished(terrain,revision);
        }
        if (!state.light)
            state.light=std::make_unique<protocol::PublishedLightReader>((state.root/"published-light.bin").c_str());
        const auto& map=state.terrain->geometry;
        const auto lightSerial=word(packet.data()+MNM_LSW_LIGHT);
        const auto* light=state.light->bind(lightSerial,word(packet.data()+MNM_LSW_MAP),
            word(packet.data()+MNM_LSW_TICK),map.width,map.height,map.layers);
        std::vector<std::int8_t> samples(map.width*map.height*((map.layers+1)/2));
        std::memcpy(samples.data(),light,samples.size());
        require(state.light->current(lightSerial),"Live scene light publication changed");
        return std::make_shared<const LiveSceneWorldInput>(
            decodeLiveSceneWorld(packet,state.session,world,state.terrain,std::move(samples)));
    } catch (const std::invalid_argument&) {
        return {};
    } catch (const std::runtime_error&) {
        return {};
    }
}
bool LiveSceneWorldSource::mapRetired(Word generation) const {
    const auto* ring=impl_->publishedRing.load(std::memory_order_acquire);
    const auto revision=mnm_thr_committed(ring);
    if (!revision) return false;
    const auto* record=ring+MNM_THR_HEADER+((revision-1)%MNM_THR_SLOTS)*MNM_THR_STRIDE;
    const auto map=word(record+MNM_TH_GENERATION), kind=word(record+MNM_TH_KIND);
    __atomic_thread_fence(__ATOMIC_ACQ_REL);
    return mnm_thr_committed(ring)==revision &&
        (map>generation || (map==generation && kind==MNM_TH_RELEASED));
}
}
