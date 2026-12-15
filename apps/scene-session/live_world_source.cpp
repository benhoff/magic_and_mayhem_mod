#include "live_world_source.hpp"
#include "../../protocols/include/mnm/live_scene_world_v1.h"
#include "../../protocols/include/mnm/published_light_reader.hpp"
#include "../../protocols/include/mnm/terrain_handoff_ring.h"
#include "../../protocols/include/mnm/world_body_assets_v2.h"
#include "../../reconstruction/rendering/terrain_camera.hpp"
#include <atomic>
#include <cmath>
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
    require(bytes.size()>=MNM_LSW_HEADER &&
        bytes.size()<=std::max<std::size_t>(MNM_LSW_SHADOW_CLIP_WITNESS_BYTES,MNM_LSW_EXTENSIBLE_BYTES) &&
        !std::memcmp(p,MNM_LSW_MAGIC,8) &&
        (word(p+8)==MNM_LSW_VERSION || word(p+8)==MNM_LSW_TERRAIN_VERSION ||
         word(p+8)==MNM_LSW_CREATURE_VERSION || word(p+8)==MNM_LSW_TERRAIN_DELTA_VERSION ||
         word(p+8)==MNM_LSW_CREATURE_DELTA_VERSION || word(p+8)==MNM_LSW_SHADOW_VERSION ||
         word(p+8)==MNM_LSW_CELL_CREATURE_VERSION ||
         word(p+8)==MNM_LSW_CELL_CREATURE_SHADOW_VERSION ||
         word(p+8)==MNM_LSW_OWNER_ICON_VERSION || word(p+8)==MNM_LSW_OWNER_ICON_SHADOW_VERSION ||
         word(p+8)==MNM_LSW_PARTICLE_VERSION || word(p+8)==MNM_LSW_PARTICLE_SHADOW_VERSION ||
         word(p+8)==MNM_LSW_MIXED_VERSION || word(p+8)==MNM_LSW_MIXED_SHADOW_VERSION ||
         word(p+8)==MNM_LSW_SHADOW_CLIP_VERSION || word(p+8)==MNM_LSW_SHADOW_CLIP_WITNESS_VERSION ||
         word(p+8)==MNM_LSW_PARTICLE_RASTER_VERSION || word(p+8)==MNM_LSW_CREATURE_PALETTE_VERSION ||
         word(p+8)==MNM_LSW_PARTICLE_BLEND_VERSION || word(p+8)==MNM_LSW_CREATURE_HIT_VERSION ||
         word(p+8)==MNM_LSW_ARTIFACT_VERSION || word(p+8)==MNM_LSW_CREATURE_WAVE_VERSION ||
         word(p+8)==MNM_LSW_TERRAIN_TINT_VERSION || word(p+8)==MNM_LSW_EXTENSIBLE_VERSION) &&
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
    const bool extensible=version==MNM_LSW_EXTENSIBLE_VERSION;
    const bool tint=extensible || version==MNM_LSW_TERRAIN_TINT_VERSION;
    const bool waves=tint || version==MNM_LSW_CREATURE_WAVE_VERSION;
    const bool artifacts=waves || version==MNM_LSW_ARTIFACT_VERSION;
    const bool creatureHit=artifacts || version==MNM_LSW_CREATURE_HIT_VERSION;
    const bool particleBlend=creatureHit || version==MNM_LSW_PARTICLE_BLEND_VERSION;
    const bool creaturePalette=particleBlend || version==MNM_LSW_CREATURE_PALETTE_VERSION;
    const bool particleRaster=creaturePalette || version==MNM_LSW_PARTICLE_RASTER_VERSION;
    const bool shadowClip=particleRaster || version==MNM_LSW_SHADOW_CLIP_VERSION ||
        version==MNM_LSW_SHADOW_CLIP_WITNESS_VERSION;
    const bool mixed=shadowClip || version==MNM_LSW_MIXED_VERSION || version==MNM_LSW_MIXED_SHADOW_VERSION;
    const bool particles=mixed || version==MNM_LSW_PARTICLE_VERSION || version==MNM_LSW_PARTICLE_SHADOW_VERSION;
    const bool ownerIcons=particles || version==MNM_LSW_OWNER_ICON_VERSION ||
        version==MNM_LSW_OWNER_ICON_SHADOW_VERSION;
    const bool cellCreatures=ownerIcons || version==MNM_LSW_CELL_CREATURE_VERSION ||
        version==MNM_LSW_CELL_CREATURE_SHADOW_VERSION;
    const bool shadow=version==MNM_LSW_SHADOW_CLIP_WITNESS_VERSION ||
        version==MNM_LSW_MIXED_SHADOW_VERSION || version==MNM_LSW_SHADOW_VERSION ||
        version==MNM_LSW_CELL_CREATURE_SHADOW_VERSION || version==MNM_LSW_OWNER_ICON_SHADOW_VERSION ||
        version==MNM_LSW_PARTICLE_SHADOW_VERSION;
    const bool deltas=version==MNM_LSW_TERRAIN_DELTA_VERSION || version==MNM_LSW_CREATURE_DELTA_VERSION;
    const bool creatures=version==MNM_LSW_CREATURE_VERSION || version==MNM_LSW_CREATURE_DELTA_VERSION;
    const auto rowBytes=creatures?MNM_LSW_CREATURE_BYTES:MNM_LSW_ENTITY_BYTES;
    require(entities<=(creatures?MNM_LSW_ACTORS:MNM_LSW_MAX_ENTITIES) && edits<=MNM_LSW_MAX_EDITS,
        "Live scene entity/terrain extent");
    const auto editBytes=cellCreatures?MNM_LSW_CELL_EDIT_BYTES:MNM_LSW_EDIT_BYTES;
    const auto baseBytes=MNM_LSW_HEADER+entities*rowBytes+edits*editBytes;
    auto snapshotBytes=baseBytes;
    const auto cellHeader=MNM_LSW_CELL_CREATURE_HEADER+(ownerIcons?MNM_LSW_OI_HEADER_BYTES:0);
    const auto actorBytes=MNM_LSW_CC_ROW_BYTES+(ownerIcons?MNM_LSW_OI_ROW_BYTES:0)+
        (waves?MNM_LSW_CC_SECONDARY_BYTES:0);
    Word actorCount=0, secondaryCount=0;
    if (cellCreatures) {
        require(bytes.size()>=baseBytes+cellHeader,
                "Live scene creature state header extent");
        actorCount=word(p+baseBytes+4*MNM_LSW_CC_COUNT);
        secondaryCount=word(p+baseBytes+4*MNM_LSW_CC_SECONDARY_COUNT);
        require(actorCount<=MNM_LSW_ACTORS && actorCount<=entities && secondaryCount<=actorCount,
                "Live scene creature state count");
        snapshotBytes+=cellHeader+actorCount*actorBytes+4*secondaryCount;
    }
    const auto particlesAt=snapshotBytes;
    const auto particleBytes=particleRaster?MNM_LSW_PT_RASTER_ROW_BYTES:MNM_LSW_PT_ROW_BYTES;
    Word particleCount=0;
    if (particles) {
        require(bytes.size()>=snapshotBytes+MNM_LSW_PT_HEADER_BYTES+MNM_LSW_PT_RNG_BYTES,"Live scene particle header extent");
        particleCount=word(p+particlesAt+4*MNM_LSW_PT_COUNT);
        require(particleCount<=MNM_LSW_PT_MAX,"Live scene particle pool extent");
        snapshotBytes+=MNM_LSW_PT_HEADER_BYTES+MNM_LSW_PT_RNG_BYTES+particleCount*particleBytes;
    }
    const auto orderAt=snapshotBytes;
    Word effectCount=0;
    if (mixed) {
        require(bytes.size()>=baseBytes,"Live scene source extent");
        for (Word i=0;i<entities;++i)
            if (word(p+MNM_LSW_HEADER+i*rowBytes+MNM_LSW_ENTITY_FAMILY)==1) {
                snapshotBytes+=4;
                ++effectCount;
            }
    }
    const auto shadowClipAt=snapshotBytes;
    if (shadowClip) snapshotBytes+=4;
    const auto tintAt=snapshotBytes;
    if (tint) snapshotBytes+=MNM_LSW_TINT_BYTES;
    const auto artifactsAt=snapshotBytes;
    Word artifactCount=0;
    if (artifacts) {
        require(bytes.size()>=artifactsAt+MNM_LSW_ARTIFACT_HEADER,"Live scene artifact header extent");
        artifactCount=word(p+artifactsAt);
        require(artifactCount<=MNM_LSW_ARTIFACTS,"Live scene artifact count");
        snapshotBytes+=MNM_LSW_ARTIFACT_HEADER+artifactCount*MNM_LSW_ARTIFACT_ROW;
    }
    std::optional<std::pair<std::size_t,Word>> effectDrawSection;
    std::optional<std::pair<std::size_t,Word>> creatureVisualSection;
    std::optional<std::pair<std::size_t,Word>> creatureExtSection;
    std::optional<std::pair<std::size_t,Word>> particleExtSection;
    std::optional<std::pair<std::size_t,Word>> trailsSection;
    std::optional<std::pair<std::size_t,Word>> controlsSection;
    std::optional<std::pair<std::size_t,Word>> creatureOverlaysSection;
    if (extensible) {
        const auto extStart=snapshotBytes;
        require(bytes.size()>=extStart+MNM_LSW_EXT_COUNT_BYTES,"Live scene extension count extent");
        const auto sectionCount=word(p+extStart);
        require(sectionCount<=MNM_LSW_EXT_MAX_SECTIONS,"Live scene extension section count");
        snapshotBytes+=MNM_LSW_EXT_COUNT_BYTES;
        std::set<Word> seenTags;
        for (Word s=0;s<sectionCount;++s) {
            require(bytes.size()>=snapshotBytes+MNM_LSW_EXT_HEADER_BYTES,"Live scene extension header extent");
            const auto tag=word(p+snapshotBytes+4*MNM_LSW_EXT_TAG);
            const auto payloadBytes=word(p+snapshotBytes+4*MNM_LSW_EXT_SIZE);
            const auto flags=word(p+snapshotBytes+4*MNM_LSW_EXT_FLAGS);
            require(tag && seenTags.insert(tag).second && !(flags&~MNM_LSW_EXT_ALL_FLAGS),
                    "Live scene extension header tag or flags");
            snapshotBytes+=MNM_LSW_EXT_HEADER_BYTES;
            require(payloadBytes<=bytes.size()-snapshotBytes &&
                    snapshotBytes-extStart+payloadBytes<=MNM_LSW_EXT_COUNT_BYTES+MNM_LSW_EXT_MAX_BYTES,
                    "Live scene extension payload extent");
            if (tag==MNM_LSW_EXT_EFFECT_DRAW) {
                require(payloadBytes==MNM_LSW_EFFECT_DRAW_HEADER+effectCount*MNM_LSW_EFFECT_DRAW_ROW,
                        "Live scene effect draw extension size");
                effectDrawSection={snapshotBytes,payloadBytes};
            } else if (tag==MNM_LSW_EXT_CREATURE_VISUAL) {
                require(payloadBytes==MNM_LSW_CREATURE_VISUAL_HEADER+actorCount*MNM_LSW_CREATURE_VISUAL_ROW,
                        "Live scene creature visual extension size");
                creatureVisualSection={snapshotBytes,payloadBytes};
            } else if (tag==MNM_LSW_EXT_CREATURE_EXT) {
                require(payloadBytes==MNM_LSW_CREATURE_EXT_HEADER+actorCount*MNM_LSW_CREATURE_EXT_ROW,
                        "Live scene creature ext extension size");
                creatureExtSection={snapshotBytes,payloadBytes};
            } else if (tag==MNM_LSW_EXT_PARTICLE_EXT) {
                require(payloadBytes>=MNM_LSW_PARTICLE_EXT_HEADER,
                        "Live scene particle ext extension size");
                particleExtSection={snapshotBytes,payloadBytes};
            } else if (tag==MNM_LSW_EXT_TRAILS) {
                require(payloadBytes>=MNM_LSW_TRAILS_HEADER,
                        "Live scene trails extension size");
                trailsSection={snapshotBytes,payloadBytes};
            } else if (tag==MNM_LSW_EXT_SCENE_CONTROLS) {
                require(payloadBytes==MNM_LSW_SCENE_CONTROLS_BYTES,
                        "Live scene controls extension size");
                controlsSection={snapshotBytes,payloadBytes};
            } else if (tag==MNM_LSW_EXT_CREATURE_OVERLAYS) {
                require(payloadBytes>=MNM_LSW_CREATURE_OVERLAY_HEADER,
                        "Live scene creature overlays extension size");
                creatureOverlaysSection={snapshotBytes,payloadBytes};
            } else {
                require(!(flags&MNM_LSW_EXT_REQUIRED),"Unsupported required live scene extension");
            }
            snapshotBytes+=payloadBytes;
        }
    }
    if (artifacts) snapshotBytes+=4;
    const auto hitAt=snapshotBytes;
    if (creatureHit) snapshotBytes+=4;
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
    if (tint) {
        auto& values=input.terrainTint.emplace();
        for (unsigned i=0;i<values.size();++i) {
            const auto bits=wide(p+tintAt+8*i);
            static_assert(sizeof(double)==sizeof(bits));
            std::memcpy(&values[i],&bits,sizeof(bits));
            require(std::isfinite(values[i]) && std::abs(values[i])<=1000.,
                    "Live scene terrain tint coefficient");
        }
    }
    input.creaturePublication=creatures;
    input.terrainDeltaPublication=deltas;
    input.mixedCellOrder=mixed;
    if (shadowClip) {
        const auto layer=word(p+shadowClipAt);
        require(layer==~Word(0) || layer<MNM_TH_MAX_Z,"Live scene creature shadow clip layer");
        if (layer!=~Word(0)) input.shadowClipLayer=layer;
    }
    if (artifacts) {
        input.artifactLightThreshold=signedWord(p+artifactsAt+4);
        const auto hit=word(p+hitAt-4);
        bool resolved=!hit;
        std::set<Word> seen;
        const auto* row=p+artifactsAt+MNM_LSW_ARTIFACT_HEADER;
        for (Word i=0;i<artifactCount;++i,row+=MNM_LSW_ARTIFACT_ROW) {
            const auto field=[&](unsigned n) {return word(row+4*n);};
            const auto slot=field(MNM_LSW_AF_SLOT),cell=field(MNM_LSW_AF_CELL);
            const auto frame=field(MNM_LSW_AF_FRAME),frames=field(MNM_LSW_AF_FRAMES);
            const auto size=field(MNM_LSW_AF_BYTES),art=field(MNM_LSW_AF_ART);
            require(slot<MNM_LSW_ARTIFACTS && seen.insert(slot).second && cell<map.cells.size() &&
                    (!i || input.artifacts.back().pose.cell<=cell) && field(MNM_LSW_AF_LIFT)<16 &&
                    frame<frames && frames<=8192 && size>=40 && size<=128*1024 && art,
                    "Live scene artifact identity, order or frame");
            input.artifacts.push_back({{slot,cell,frame,field(MNM_LSW_AF_KIND),field(MNM_LSW_AF_LIFT),
                    {signedWord(row+4*MNM_LSW_AF_X),signedWord(row+4*MNM_LSW_AF_Y)},hit==slot+1},
                    size,field(MNM_LSW_AF_HASH),art,frames});
            resolved|=hit==slot+1;
        }
        require(resolved,"Live scene picked artifact slot");
    }
    input.committedTerrainOnly=version!=MNM_LSW_VERSION && !shadow && !cellCreatures;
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
            bytes.size()==snapshotBytes+MNM_LSW_SHADOW_HEADER+(mixed?2:1)*count*MNM_LSW_SHADOW_ROW,
            "Live scene queue witness extent");
        const auto read=[&](unsigned field) {return signedWord(witness+4*field);};
        LiveSceneQueueWitness reference{{},read(MNM_LSW_SHADOW_MOUSE_X),
            read(MNM_LSW_SHADOW_MOUSE_Y),
            {read(MNM_LSW_SHADOW_PICK_X),read(MNM_LSW_SHADOW_PICK_Y),read(MNM_LSW_SHADOW_PICK_Z)},
            read(MNM_LSW_SHADOW_PICK_DEPTH)};
        const auto* row=witness+MNM_LSW_SHADOW_HEADER;
        const auto readRows=[&](auto& rows) {
            rows.reserve(count);
            for (Word i=0;i<count;++i,row+=MNM_LSW_SHADOW_ROW)
                rows.push_back({signedWord(row),signedWord(row+4),
                    signedWord(row+8),signedWord(row+12)});
        };
        readRows(reference.rows);
        if (mixed) readRows(reference.presort.emplace());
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
    require(width>0 && height>0 && width<=4096 && height<=4096 &&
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
    if (!shadow && ((input.viewport.right-input.viewport.left)>800 ||
                    (input.viewport.bottom-input.viewport.top)>600)) {
        input.traversalViewport=reconstruction::terrainTraversalViewport(input.viewport);
        reconstruction::setTerrainCameraViewport(camera,input.viewport);
        reconstruction::expandTerrainCameraWindow(camera,map.width,map.height,map.layers,input.viewport);
    }
    const auto* lighting=p+MNM_LSW_LIGHTING;
    const bool validView=(creatures || deltas)?camera.view==0:camera.view<=3;
    require(validView && input.player<=3 && word(lighting+8)<=1 && signedWord(lighting+4)>0,
        "Live scene camera/light controls");
    input.light={std::move(light),signedWord(lighting),signedWord(lighting+4),word(lighting+8)!=0};

    const auto* editRow=p+MNM_LSW_HEADER+(deltas?0:entities*rowBytes);
    input.edits.reserve(edits);
    for (Word i=0;i<edits;++i,editRow+=editBytes) {
        LiveSceneWorldInput::Edit edit{word(editRow),word(editRow+4),word(editRow+8),{}};
        require(edit.cell<map.cells.size() && edit.definition<input.terrain->catalog.records.size() &&
            (input.edits.empty() || edit.cell>input.edits.back().cell),"Live scene terrain edits");
        if (cellCreatures) {
            const auto occupant=word(editRow+12);
            require(occupant<MNM_LSW_ACTORS || occupant==0xffff,"Live scene creature occupant");
            edit.occupant=std::uint16_t(occupant);
        }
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
    if (mixed) {
        const auto* order=p+orderAt;
        std::map<std::array<int,3>,std::set<Word>> ranks;
        for (auto& entity:input.entities) {
            if (entity.identity.family!=game::Family::missileEffect) continue;
            const auto rank=word(order);
            order+=4;
            if (rank==~Word(0)) continue;
            const auto& c=entity.cell;
            require(rank<MNM_LSW_EFFECTS && unsigned(c.x)<map.width &&
                    unsigned(c.y)<map.height && unsigned(c.z)<map.layers &&
                    ranks[{c.x,c.y,c.z}].insert(rank).second,"Live scene effect cell links");
            entity.effectCellOrder=rank;
        }
    }
    if (effectDrawSection) {
        const auto* ed=p+effectDrawSection->first;
        const auto globalFlags=word(ed);
        require(!(globalFlags&~MNM_LSW_EFFECT_BLEND_ENABLED),"Live scene effect draw global flags");
        input.effectBlendEnabled=(globalFlags&MNM_LSW_EFFECT_BLEND_ENABLED)!=0;
        ed+=MNM_LSW_EFFECT_DRAW_HEADER;
        for (auto& entity:input.entities) {
            if (entity.identity.family!=game::Family::missileEffect) continue;
            const auto kind=word(ed+4*MNM_LSW_EF_KIND);
            const auto flags=word(ed+4*MNM_LSW_EF_FLAGS);
            require(!(flags&~MNM_LSW_EF_ALL_FLAGS),"Live scene effect draw flags");
            entity.effectDraw=SceneEffectDrawState{
                kind,
                (flags&MNM_LSW_EF_LIT)!=0,
                (flags&MNM_LSW_EF_VISIBLE)!=0,
                (flags&MNM_LSW_EF_ALWAYS_VISIBLE)!=0,
                (flags&MNM_LSW_EF_HEIGHT_CLIPPED)!=0
            };
            ed+=MNM_LSW_EFFECT_DRAW_ROW;
        }
    }
    if (cellCreatures) {
        const auto* metadata=p+baseBytes;
        const auto player=signedWord(metadata+4*MNM_LSW_CC_PLAYER);
        const auto artView=word(metadata+4*MNM_LSW_CC_ART_VIEW);
        const auto fog=word(metadata+4*MNM_LSW_CC_FOG);
        const auto shadeFloor=signedWord(metadata+4*MNM_LSW_CC_OWN_SHADE_FLOOR);
        require(player>=-1 && player<8 && artView<4 && fog<=1 &&
                shadeFloor>=-32768 && shadeFloor<=32767,"Live scene creature view state");
        input.creatureCells=SceneCreatureCells{player,artView,shadeFloor,fog!=0,{}};
        if (ownerIcons) {
            const auto* icon=metadata+MNM_LSW_CELL_CREATURE_HEADER;
            const auto art=word(icon+4*MNM_LSW_OI_ART), frames=word(icon+4*MNM_LSW_OI_FRAMES);
            const auto force=word(icon+4*MNM_LSW_OI_FORCE);
            const auto floor=signedWord(icon+4*MNM_LSW_OI_SHADE_FLOOR);
            require(art && frames && frames<=8192 && force<=1 && floor>=-32768 && floor<=32767,
                    "Live scene owner icon catalog or rules");
            input.creatureCells->ownerIcons=SceneOwnerIconRules{art,frames,floor,force!=0};
        }
        std::array<LiveSceneEntity*,MNM_LSW_ACTORS> actors{};
        unsigned seen=0;
        for (auto& entity:input.entities) {
            if (entity.identity.family!=game::Family::creature) continue;
            actors[entity.identity.slot]=&entity;
            ++seen;
        }
        require(seen==actorCount,"Live scene creature state entity count");
        const auto inMap=[&](game::Point c) {
            return unsigned(c.x)<map.width && unsigned(c.y)<map.height && unsigned(c.z)<map.layers;
        };
        const auto* draw=metadata+cellHeader;
        const auto allowedFlags=MNM_LSW_CC_ALL_FLAGS | (creaturePalette?MNM_LSW_CC_BLUE_PALETTE:0u);
        for (Word i=0;i<actorCount;++i,draw+=actorBytes) {
            const auto value=[&](unsigned field) {return signedWord(draw+4*field);};
            const auto slot=unsigned(value(MNM_LSW_CC_SLOT)), flags=unsigned(value(MNM_LSW_CC_FLAGS));
            const auto facing=unsigned(value(MNM_LSW_CC_FACING));
            require(slot<actors.size() && actors[slot] && !actors[slot]->creatureDraw &&
                    !(flags&~allowedFlags) && facing<8 && inMap(actors[slot]->cell),
                    "Live scene creature state identity");
            SceneCreatureDrawState state;
            state.residual={value(MNM_LSW_CC_RESIDUAL_X),value(MNM_LSW_CC_RESIDUAL_Y)};
            const game::Point route{value(MNM_LSW_CC_ROUTE_X),value(MNM_LSW_CC_ROUTE_Y),
                                    value(MNM_LSW_CC_ROUTE_Z)};
            if (flags&MNM_LSW_CC_MOVING) {
                require(inMap(route),"Live scene creature route cell");
                state.route=route;
            } else require(route==game::Point{},"Live scene creature inactive route");
            const int combatLayer=value(MNM_LSW_CC_COMBAT_LAYER);
            if (flags&MNM_LSW_CC_COMBAT) {
                require(combatLayer>=-1 && combatLayer<int(map.layers),"Live scene creature combat layer");
                state.combatLayer=combatLayer;
            } else require(!combatLayer,"Live scene creature inactive combat layer");
            state.facing=facing;
            state.airborne=value(MNM_LSW_CC_AIRBORNE);
            state.kind=value(MNM_LSW_CC_KIND);
            state.shadowKind=value(MNM_LSW_CC_SHADOW_KIND);
            state.shadeBias=value(MNM_LSW_CC_SHADE_BIAS);
            state.shadeDamage=value(MNM_LSW_CC_SHADE_DAMAGE);
            state.visible=flags&MNM_LSW_CC_VISIBLE;
            state.markOccupied=flags&MNM_LSW_CC_MARK_OCCUPIED;
            state.shadowBelow=flags&MNM_LSW_CC_SHADOW_BELOW;
            state.unsupportedPose=flags&MNM_LSW_CC_UNSUPPORTED_POSE;
            state.bluePalette=flags&MNM_LSW_CC_BLUE_PALETTE;
            state.paletteIndex=state.bluePalette?1u:0u;
            if (waves) {
                const auto* printers=draw+MNM_LSW_CC_ROW_BYTES+MNM_LSW_OI_ROW_BYTES;
                state.secondaryKinds={signedWord(printers),signedWord(printers+4)};
            }
            if (ownerIcons) {
                const auto* icon=draw+MNM_LSW_CC_ROW_BYTES;
                const auto bits=word(icon+4*MNM_LSW_OI_FLAGS);
                const auto selector=word(icon+4*MNM_LSW_OI_SELECTOR);
                const reconstruction::AnimationOffset attachment{
                    signedWord(icon+4*MNM_LSW_OI_ATTACH_X),signedWord(icon+4*MNM_LSW_OI_ATTACH_Y)};
                require(!(bits&~MNM_LSW_OI_ALL_FLAGS),"Live scene owner icon actor flags");
                const bool unavailable=bits&MNM_LSW_OI_UNAVAILABLE;
                require(!unavailable || (!selector && !attachment.x && !attachment.y),
                        "Live scene owner icon unavailable actor state");
                state.ownerIcon=SceneOwnerIconState{attachment,
                    unavailable?std::nullopt:std::optional<Word>{selector},
                    (bits&MNM_LSW_OI_SELECTED)!=0,(bits&MNM_LSW_OI_ACTION_THREE)!=0};
            }
            actors[slot]->creatureDraw=state;
        }
        if (creatureHit) {
            const auto hit=word(p+hitAt);
            if (hit) {
                require(hit<=actors.size() && actors[hit-1] && actors[hit-1]->creatureDraw,
                        "Live scene picked creature slot");
                actors[hit-1]->creatureDraw->pointerHit=true;
            }
        }
        std::set<Word> secondary;
        for (Word i=0;i<secondaryCount;++i,draw+=4) {
            const auto slot=word(draw);
            require(slot<actors.size() && actors[slot] && secondary.insert(slot).second,
                    "Live scene secondary creature slot");
            input.creatureCells->secondary.push_back(slot);
        }
        if (creatureVisualSection) {
            const auto* cv=p+creatureVisualSection->first;
            const auto globalFlags=word(cv);
            require(!(globalFlags&~MNM_LSW_CV_SUPPRESS_AFTERIMAGES),"Live scene creature visual global flags");
            input.creatureCells->suppressAfterimages=(globalFlags&MNM_LSW_CV_SUPPRESS_AFTERIMAGES)!=0;
            cv+=MNM_LSW_CREATURE_VISUAL_HEADER;
            for (auto& entity:input.entities) {
                if (entity.identity.family!=game::Family::creature) continue;
                const auto flags=word(cv+4*MNM_LSW_CV_FLAGS);
                require(!(flags&~MNM_LSW_CV_ALL_FLAGS),"Live scene creature visual flags");
                SceneCreatureVisualState visual{};
                visual.haste=(flags&MNM_LSW_CV_HASTE)!=0;
                visual.flag8c=(flags&MNM_LSW_CV_FLAG8C)!=0;
                visual.targeted=(flags&MNM_LSW_CV_TARGETED)!=0;
                visual.allied=(flags&MNM_LSW_CV_ALLIED)!=0;
                visual.selected=entity.creatureDraw && entity.creatureDraw->ownerIcon &&
                                entity.creatureDraw->ownerIcon->selected;
                visual.task=signedWord(cv+4*MNM_LSW_CV_TASK);
                if (flags&MNM_LSW_CV_HAS_ATTACH2) {
                    visual.secondaryAttachment=reconstruction::AnimationOffset{
                        signedWord(cv+4*MNM_LSW_CV_ATTACH2_X),signedWord(cv+4*MNM_LSW_CV_ATTACH2_Y)};
                    for (unsigned k=0;k<4;++k)
                        visual.corners[k]={signedWord(cv+4*(MNM_LSW_CV_C0_X+2*k)),
                                           signedWord(cv+4*(MNM_LSW_CV_C0_Y+2*k))};
                }
                if (flags&MNM_LSW_CV_HAS_BAR) {
                    const auto bw=word(cv+4*MNM_LSW_CV_BAR_W);
                    const auto bh=word(cv+4*MNM_LSW_CV_BAR_H);
                    const auto bfill=word(cv+4*MNM_LSW_CV_BAR_FILL);
                    require(bw>=2 && bw<=64 && bh>=2 && bh<=64 && bfill<=bh-2,
                            "Live scene creature vertical bar geometry");
                    visual.healthBar=SceneVerticalBar{bw,bh,bfill};
                }
                entity.creatureDraw->visual=visual;
                cv+=MNM_LSW_CREATURE_VISUAL_ROW;
            }
        }
        if (creatureExtSection) {
            const auto* ce=p+creatureExtSection->first;
            require(!word(ce),"Live scene creature ext header");
            ce+=MNM_LSW_CREATURE_EXT_HEADER;
            for (auto& entity:input.entities) {
                if (entity.identity.family!=game::Family::creature) continue;
                const auto pal=word(ce+4*MNM_LSW_CE_PALETTE);
                const auto sink=signedWord(ce+4*MNM_LSW_CE_WATER_SINK);
                const auto flags=word(ce+4*MNM_LSW_CE_FLAGS);
                const auto histFrame=word(ce+4*MNM_LSW_CE_HISTORY_FRAME);
                require(pal<=6 && !(flags&~MNM_LSW_CE_ALL_FLAGS) &&
                        sink>=-32768 && sink<=32767,"Live scene creature ext row");
                auto& cd=*entity.creatureDraw;
                cd.paletteIndex=pal;
                cd.bluePalette=(pal==1);
                cd.waterSinkDelta=sink;
                cd.levitateJitter=(flags&MNM_LSW_CE_LEVITATE_JITTER)!=0;
                cd.resetSecondaryShade=(flags&MNM_LSW_CE_RESET_SECONDARY_SHADE)!=0;
                cd.aliveOrRaiseDead=(flags&MNM_LSW_CE_ALIVE_OR_RAISE_DEAD)!=0;
                if (histFrame!=~Word(0)) cd.historyFrameOverride=histFrame;
                ce+=MNM_LSW_CREATURE_EXT_ROW;
            }
        }
    }
    if (particles) {
        const auto* data=p+particlesAt;
        const reconstruction::TerrainViewport clip{signedWord(data+4*MNM_LSW_PT_LEFT),
            signedWord(data+4*MNM_LSW_PT_TOP),signedWord(data+4*MNM_LSW_PT_RIGHT),
            signedWord(data+4*MNM_LSW_PT_BOTTOM)};
        require(clip.left>=0 && clip.top>=0 && clip.left<clip.right && clip.top<clip.bottom &&
                clip.right<=width && clip.bottom<=height,"Live scene particle clip");
        input.particles.emplace();
        auto& state=*input.particles;
        state.clip=clip;
        auto& flies=state.flies;
        flies.art=word(data+4*MNM_LSW_PT_FLY_ART);
        flies.frames=word(data+4*MNM_LSW_PT_FLY_FRAMES);
        flies.randomFirst=word(data+4*MNM_LSW_PT_RNG_FIRST);
        flies.randomSecond=word(data+4*MNM_LSW_PT_RNG_SECOND);
        require(flies.frames<=8192 && bool(flies.art)==bool(flies.frames) &&
                flies.randomFirst<flies.randomWords.size() && flies.randomSecond<flies.randomWords.size(),
                "Live scene particle fly bank or RNG state");
        const auto* random=data+MNM_LSW_PT_HEADER_BYTES;
        for (std::size_t i=0;i<flies.randomWords.size();++i) flies.randomWords[i]=word(random+4*i);
        auto& objects=state.objects;
        objects.reserve(particleCount);
        auto* row=random+MNM_LSW_PT_RNG_BYTES;
        for (Word i=0;i<particleCount;++i,row+=particleBytes) {
            const auto read=[&](unsigned field){return signedWord(row+4*field);};
            const game::Point fine{read(MNM_LSW_PT_X),read(MNM_LSW_PT_Y),read(MNM_LSW_PT_Z)};
            const auto w=read(MNM_LSW_PT_WIDTH),h=read(MNM_LSW_PT_HEIGHT);
            const auto raster=word(row+4*MNM_LSW_PT_RASTER);
            const auto visible=word(row+4*MNM_LSW_PT_VISIBLE);
            const bool colour=raster==MNM_LSW_PT_COLOUR_COPY ||
                (particleBlend && raster>=MNM_LSW_PT_QUARTER_DESTINATION && raster<=MNM_LSW_PT_QUARTER_SOURCE);
            const bool additive=raster==MNM_LSW_PT_ADDITIVE;
            const bool extended=extensible && raster==MNM_LSW_PT_EXTENDED;
            require(fine.x>=0 && unsigned(fine.x)/32<map.width &&
                    fine.y>=0 && unsigned(fine.y)/32<map.height && fine.z>=0 && fine.z<=65535 &&
                    w>=-4096 && w<=4096 && h>=-4096 && h<=4096 &&
                    (raster<=MNM_LSW_PT_SILENT || extended ||
                     (particleRaster && (colour || additive) && w>=1 && w<=2 && h>=1 && h<=2)) && visible<=1 &&
                    (!visible || (raster==MNM_LSW_PT_FLY && flies.frames)),
                    "Live scene particle state");
            static constexpr SceneParticleRaster styles[]{SceneParticleRaster::unsupported,
                SceneParticleRaster::fly,SceneParticleRaster::silent,SceneParticleRaster::colourCopy,
                SceneParticleRaster::additive,SceneParticleRaster::quarterDestination,
                SceneParticleRaster::half,SceneParticleRaster::quarterSource,
                SceneParticleRaster::unsupported};
            SceneParticleSource object{fine,w,h,styles[raster],visible!=0};
            if (particleRaster) {
                const auto used=colour?std::size_t(w*h):additive?3u:0u;
                static_assert(MNM_LSW_PT_RASTER_WORDS==object.rasterWords.size());
                const auto* pixels=row+MNM_LSW_PT_ROW_BYTES;
                for (std::size_t px=0;px<object.rasterWords.size();++px) {
                    const auto value=pixels[2*px]|Word(pixels[2*px+1])<<8;
                    require(px<used || !value,"Unused World particle raster word");
                    object.rasterWords[px]=value;
                }
            }
            objects.push_back(object);
        }
        if (particleExtSection) {
            const auto* pe=p+particleExtSection->first;
            const auto* peEnd=pe+particleExtSection->second;
            state.cure.art=word(pe+4*MNM_LSW_PE_CURE_ART);
            state.cure.frames=word(pe+4*MNM_LSW_PE_CURE_FRAMES);
            state.subvert.art=word(pe+4*MNM_LSW_PE_SUBVERT_ART);
            state.subvert.frames=word(pe+4*MNM_LSW_PE_SUBVERT_FRAMES);
            const auto extCount=word(pe+4*MNM_LSW_PE_COUNT);
            require(state.cure.frames<=8192 && bool(state.cure.art)==bool(state.cure.frames) &&
                    state.subvert.frames<=8192 && bool(state.subvert.art)==bool(state.subvert.frames) &&
                    extCount<=objects.size(),"Live scene particle ext header");
            pe+=MNM_LSW_PARTICLE_EXT_HEADER;
            std::optional<Word> prevSlot;
            for (Word e=0;e<extCount;++e) {
                require(std::size_t(peEnd-pe)>=MNM_LSW_PARTICLE_EXT_ROW,"Live scene particle ext row extent");
                const auto slot=word(pe+4*MNM_LSW_PE_SLOT);
                const auto kind=word(pe+4*MNM_LSW_PE_KIND);
                const auto flags=word(pe+4*MNM_LSW_PE_FLAGS);
                const auto w0=word(pe+4*MNM_LSW_PE_W0), w1=word(pe+4*MNM_LSW_PE_W1);
                const auto w2=word(pe+4*MNM_LSW_PE_W2), w3=word(pe+4*MNM_LSW_PE_W3);
                const auto w4=word(pe+4*MNM_LSW_PE_W4);
                const auto shade=signedWord(pe+4*MNM_LSW_PE_SHADE);
                const auto pal=signedWord(pe+4*MNM_LSW_PE_PALETTE);
                const auto phase=word(pe+4*MNM_LSW_PE_PHASE);
                const auto pwords=word(pe+4*MNM_LSW_PE_PAYLOAD_WORDS);
                require(slot<objects.size() && (!prevSlot || slot>*prevSlot) &&
                        pwords<=std::size_t(peEnd-pe-MNM_LSW_PARTICLE_EXT_ROW)/4u,
                        "Live scene particle ext slot or payload");
                prevSlot=slot;
                auto& obj=objects[slot];
                const auto* payload=pe+MNM_LSW_PARTICLE_EXT_ROW;
                if (kind==MNM_LSW_PE_KIND_CURE) {
                    require(flags<=1 && !pwords,"Live scene cure particle");
                    obj.raster=SceneParticleRaster::cure;
                    obj.ownerVisible=flags!=0;
                } else if (kind==MNM_LSW_PE_KIND_SUBVERT) {
                    require(flags<=1 && !pwords,"Live scene subvert particle");
                    obj.raster=SceneParticleRaster::subvert;
                    obj.ownerVisible=flags!=0;
                } else if (kind==MNM_LSW_PE_KIND_FADING_GIB) {
                    require(!pwords && w0 && w1 && w1<=8192 && w2<w1 && w3>=40 && w3<=128*1024 &&
                            pal>=0 && pal<=6,"Live scene fading gib particle");
                    obj.raster=SceneParticleRaster::fadingGib;
                    obj.gib=SceneParticleGib{w0,w1,w2,w3,w4,shade,pal,phase,{}};
                } else if (kind==MNM_LSW_PE_KIND_COLOUR) {
                    require(flags<=3 && obj.width>=1 && obj.width<=int(MNM_LSW_PE_MAX_DIM) &&
                            obj.height>=1 && obj.height<=int(MNM_LSW_PE_MAX_DIM) &&
                            pwords==(std::size_t(obj.width*obj.height)+1u)/2u,
                            "Live scene extended colour particle");
                    obj.raster=SceneParticleRaster::extendedColour;
                    obj.extendedMode=flags;
                    obj.extendedPixels.resize(std::size_t(obj.width*obj.height));
                    for (std::size_t px=0;px<obj.extendedPixels.size();++px)
                        obj.extendedPixels[px]=std::uint16_t(payload[2*px]|Word(payload[2*px+1])<<8);
                } else if (kind==MNM_LSW_PE_KIND_ADDITIVE) {
                    require(!pwords && obj.width>=1 && obj.width<=int(MNM_LSW_PE_MAX_DIM) &&
                            obj.height>=1 && obj.height<=int(MNM_LSW_PE_MAX_DIM),
                            "Live scene extended additive particle");
                    obj.raster=SceneParticleRaster::extendedAdditive;
                    obj.rasterWords={std::uint16_t(w0),std::uint16_t(w1),std::uint16_t(w2),0};
                } else {
                    require(false,"Unsupported live scene particle ext kind");
                }
                pe+=MNM_LSW_PARTICLE_EXT_ROW+pwords*4u;
            }
            require(pe==peEnd,"Trailing live scene particle ext bytes");
        }
    }
    if (trailsSection) {
        const auto* tr=p+trailsSection->first;
        const auto art=word(tr+4*MNM_LSW_TR_ART);
        const auto frames=word(tr+4*MNM_LSW_TR_FRAMES);
        const auto count=word(tr+4*MNM_LSW_TR_COUNT);
        require(frames<=8192 && bool(art)==bool(frames) && count<=MNM_LSW_TRAILS_MAX &&
                trailsSection->second==MNM_LSW_TRAILS_HEADER+count*MNM_LSW_TRAILS_ROW,
                "Live scene trails header or size");
        auto& trails=input.trails.emplace();
        trails.art=art;
        trails.frames=frames;
        trails.segments.reserve(count);
        tr+=MNM_LSW_TRAILS_HEADER;
        for (Word i=0;i<count;++i,tr+=MNM_LSW_TRAILS_ROW) {
            const auto frame=word(tr+4*MNM_LSW_TR_FRAME);
            require(!frames || frame<frames,"Live scene trail frame");
            trails.segments.push_back({
                {signedWord(tr+4*MNM_LSW_TR_X0),signedWord(tr+4*MNM_LSW_TR_Y0),signedWord(tr+4*MNM_LSW_TR_Z0)},
                {signedWord(tr+4*MNM_LSW_TR_X1),signedWord(tr+4*MNM_LSW_TR_Y1),signedWord(tr+4*MNM_LSW_TR_Z1)},
                frame,signedWord(tr+4*MNM_LSW_TR_SHADE),signedWord(tr+4*MNM_LSW_TR_PALETTE)});
        }
    }
    if (controlsSection) {
        const auto* sc=p+controlsSection->first;
        const auto flags=word(sc+4*MNM_LSW_SC_FLAGS);
        const auto padX=word(sc+4*MNM_LSW_SC_CLIP_PAD_X);
        const auto padY=word(sc+4*MNM_LSW_SC_CLIP_PAD_Y);
        require(!(flags&~MNM_LSW_SC_ALL_FLAGS) && padX<=4096 && padY<=4096 &&
                !word(sc+4*MNM_LSW_SC_RESERVED),"Live scene controls flags or padding");
        input.runVisibility=(flags&MNM_LSW_SC_RUN_VISIBILITY)!=0;
        input.clipPadX=padX;
        input.clipPadY=padY;
        input.highRes=(flags&MNM_LSW_SC_HIGH_RES)!=0;
        if (flags&MNM_LSW_SC_BOX_SELECT) {
            input.boxSelectRect=reconstruction::TerrainViewport{
                signedWord(sc+4*MNM_LSW_SC_BOX_LEFT),signedWord(sc+4*MNM_LSW_SC_BOX_TOP),
                signedWord(sc+4*MNM_LSW_SC_BOX_RIGHT),signedWord(sc+4*MNM_LSW_SC_BOX_BOTTOM)};
        }
    }
    if (creatureOverlaysSection) {
        const auto* co=p+creatureOverlaysSection->first;
        const auto count=word(co);
        require(count<=MNM_LSW_CREATURE_OVERLAYS_MAX &&
                creatureOverlaysSection->second==MNM_LSW_CREATURE_OVERLAY_HEADER+count*MNM_LSW_CREATURE_OVERLAY_ROW,
                "Live scene creature overlays header or extent");
        co+=MNM_LSW_CREATURE_OVERLAY_HEADER;
        input.creatureOverlays.reserve(count);
        for (Word i=0;i<count;++i,co+=MNM_LSW_CREATURE_OVERLAY_ROW) {
            const auto slot=word(co+4*MNM_LSW_CO_SLOT);
            const auto art=word(co+4*MNM_LSW_CO_ART);
            const auto frames=word(co+4*MNM_LSW_CO_FRAMES);
            const auto frame=word(co+4*MNM_LSW_CO_FRAME);
            const auto fbytes=word(co+4*MNM_LSW_CO_FRAME_BYTES);
            const auto fhash=word(co+4*MNM_LSW_CO_FRAME_HASH);
            const auto kind=signedWord(co+4*MNM_LSW_CO_KIND);
            const auto flags=word(co+4*MNM_LSW_CO_FLAGS);
            require(slot<MNM_LSW_ACTORS && art && frames && frames<=8192 && frame<frames &&
                    fbytes>=40 && fbytes<=128*1024 && (kind==31 || kind==2) &&
                    !(flags&~MNM_LSW_CO_ALL_FLAGS) && !word(co+4*MNM_LSW_CO_RESERVED),
                    "Live scene creature overlay row");
            input.creatureOverlays.push_back({
                slot,art,frames,frame,fbytes,fhash,
                signedWord(co+4*MNM_LSW_CO_OFFSET_X),signedWord(co+4*MNM_LSW_CO_OFFSET_Y),
                signedWord(co+4*MNM_LSW_CO_PRIORITY),kind,
                (flags&MNM_LSW_CO_NO_WRAP)!=0,(flags&MNM_LSW_CO_AFTER_OWNER)!=0,
                (flags&MNM_LSW_CO_EMIT_SHADOW)!=0
            });
        }
    }
    return input;
}

void expandLiveSceneCameraWindow(LiveSceneWorldInput& input,
        std::array<int,2> targetSurface,
        std::optional<reconstruction::TerrainViewport> targetViewport) {
    require(input.terrain && targetSurface[0]>0 && targetSurface[1]>0 &&
            targetSurface[0]<=4096 && targetSurface[1]<=4096,
            "Expanded live scene target surface");
    const auto vp=targetViewport.value_or(
        reconstruction::TerrainViewport{0,0,targetSurface[0],targetSurface[1]});
    require(vp.left>=0 && vp.top>=0 && vp.right>vp.left && vp.bottom>vp.top &&
            vp.right<=targetSurface[0] && vp.bottom<=targetSurface[1],
            "Expanded live scene target viewport");
    const auto& map=input.terrain->geometry;
    input.surface=targetSurface;
    input.viewport=vp;
    input.traversalViewport=reconstruction::terrainTraversalViewport(vp);
    if (input.particles) input.particles->clip=vp;
    reconstruction::setTerrainCameraViewport(input.camera,vp);
    reconstruction::expandTerrainCameraWindow(input.camera,map.width,map.height,map.layers,vp);
}

class LiveSceneWorldSource::Impl {
public:
    Impl(const std::string& path,std::uint64_t session,bool shadow,bool cellCreatures,bool ownerIcons,
         bool particles,bool mixed,bool shadowClip,bool forestPresent)
        :session(session), requiredVersion(forestPresent?MNM_LSW_EXTENSIBLE_VERSION:
            shadowClip?(shadow?MNM_LSW_SHADOW_CLIP_WITNESS_VERSION:MNM_LSW_SHADOW_CLIP_VERSION):
            mixed?(shadow?MNM_LSW_MIXED_SHADOW_VERSION:MNM_LSW_MIXED_VERSION):0),
        extent(forestPresent?MNM_LSW_EXTENSIBLE_BYTES:
            shadowClip?(shadow?MNM_LSW_SHADOW_CLIP_WITNESS_BYTES:MNM_LSW_SHADOW_CLIP_BYTES):
            mixed?(shadow?MNM_LSW_MIXED_SHADOW_BYTES:MNM_LSW_MIXED_BYTES):
            particles?(shadow?MNM_LSW_PARTICLE_SHADOW_BYTES:MNM_LSW_PARTICLE_BYTES):
            ownerIcons?(shadow?MNM_LSW_OWNER_ICON_SHADOW_BYTES:MNM_LSW_OWNER_ICON_BYTES):
            cellCreatures?(shadow?MNM_LSW_CELL_CREATURE_SHADOW_BYTES:MNM_LSW_CELL_CREATURE_BYTES):
            (shadow?MNM_LSW_SHADOW_BYTES:MNM_LSW_BYTES)),
        channel(path+MNM_LSW_SUFFIX,extent,true), root(std::filesystem::path(path).parent_path()) {
        auto* p=channel.data();
        std::memcpy(p,MNM_LSW_MAGIC,8);
        put(p+8,MNM_LSW_VERSION);
        put(p+MNM_LSW_BUILD_AT,MNM_LSW_BUILD);
        put(p+MNM_LSW_SESSION,Word(session));
        put(p+MNM_LSW_SESSION+4,Word(session>>32));
    }
    std::uint64_t session;
    Word requiredVersion;
    std::size_t extent;
    Mapping channel;
    std::filesystem::path root;
    std::unique_ptr<Mapping> ring;
    std::atomic<const Byte*> publishedRing{nullptr};
    std::unique_ptr<protocol::PublishedLightReader> light;
    std::shared_ptr<const LiveTerrain> terrain;
};

LiveSceneWorldSource::LiveSceneWorldSource(const std::string& path,std::uint64_t session,
        bool shadow,bool cellCreatures,bool ownerIcons,bool particles,bool mixed,bool shadowClip,bool forestPresent)
    :impl_(std::make_unique<Impl>(path,session,shadow,cellCreatures,ownerIcons,particles,mixed,shadowClip,forestPresent)) {}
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
        require(!state.requiredVersion || word(packet.data()+8)==state.requiredVersion,
                "Live scene mixed publication version unavailable");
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
