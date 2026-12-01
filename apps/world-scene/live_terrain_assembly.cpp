#include "live_terrain_assembly.hpp"
#include "../../reconstruction/rendering/ground_picking.hpp"
#include "../../reconstruction/rendering/sprite_visibility.hpp"
#include "mnm/world_terrain_assembly_v1.h"
#include "mnm/world_terrain_snapshot_v1.h"

#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <unordered_map>

namespace mnm::scene {
namespace {
using Word = std::uint32_t;
using Byte = std::uint8_t;
using namespace reconstruction;

void require(bool admitted, const std::string& reason) {
    if (!admitted) throw std::invalid_argument(reason);
}

Word word(const Byte* bytes) {
    return Word(bytes[0]) | Word(bytes[1])<<8 | Word(bytes[2])<<16 | Word(bytes[3])<<24;
}

std::int32_t signedBits(Word word) {
    std::int32_t value;
    std::memcpy(&value, &word, sizeof value);
    return value;
}

struct ObservedOwner {
    std::size_t index;
    Word before, after;
};

struct VisibilityInputs {
    std::vector<VisibilityOwner> owners;
    std::vector<Word> expectedFlags;
    std::vector<SpriteVisibilityEntry> entries;
};

bool sameShape(const std::optional<SpriteVisibilityShape>& left,
               const std::optional<SpriteVisibilityShape>& right) {
    return left.has_value()==right.has_value() &&
        (!left || (left->originX==right->originX && left->originY==right->originY &&
         left->testRows==right->testRows && left->coverRows==right->coverRows));
}

VisibilityInputs visibilityInputs(const Byte* bytes, const Byte* end,
        const VerifiedTerrainWorld& world, const LiveTerrain& terrain, const assets::Sprite& sprite) {
    VisibilityInputs result;
    result.entries.reserve(world.queueSize);
    std::unordered_map<Word, ObservedOwner> identities;
    std::vector<const LiveTerrainBodyRow*> terrainAt(world.queueSize,nullptr);
    for (const auto& body : world.bodies)
        terrainAt.at(body.sortedSlot)=&body.body;

    for (std::size_t i=0; i<world.sortedQueue.size(); ++i) {
        require(end-bytes>=MNM_WA_VIS_ROW, "Truncated World visibility input");
        const auto& row=world.sortedQueue[i];
        const auto cell=word(bytes), role=word(bytes+4);
        const auto before=word(bytes+8), after=word(bytes+12);
        const auto maskRows=word(bytes+24);
        require((maskRows==MNM_WA_ABSENT || maskRows<=255) && !word(bytes+28), "World visibility input domain");
        require((i!=0 || (cell==MNM_WA_ABSENT && maskRows==MNM_WA_ABSENT)) &&
                (cell!=MNM_WA_ABSENT || (!role && !before && !after)), "World visibility owner skip");
        SpriteVisibilityEntry entry{{},signedBits(row[2]),signedBits(row[3]),signedBits(row[6]),role?role:4,{}};
        if (cell!=MNM_WA_ABSENT) {
            require(cell<terrain.geometry.cells.size() && row[5] && role<=3, "World visibility owner domain");
            auto [it, added]=identities.emplace(cell,ObservedOwner{result.owners.size(),before,after});
            require(it->second.before==before && it->second.after==after, "World visibility owner aliases differ");
            entry.owner=it->second.index;
            if (added) {
                result.owners.push_back({1,2,3,std::uint16_t(before),std::uint16_t(before>>16)});
                result.expectedFlags.push_back(after);
            }
        }
        if (maskRows!=MNM_WA_ABSENT) {
            require(end-bytes-MNM_WA_VIS_ROW>=maskRows*8u, "Truncated World visibility planes");
            entry.shape=SpriteVisibilityShape{signedBits(word(bytes+16)),signedBits(word(bytes+20)),{},{}};
            for (Word line=0; line<maskRows; ++line) {
                const auto* pair=bytes+MNM_WA_VIS_ROW+line*8;
                entry.shape->testRows.push_back(word(pair));
                entry.shape->coverRows.push_back(word(pair+4));
            }
        }
        if (i && terrainAt[i]) {
            const auto& body=*terrainAt[i];
            require(cell==body.cell && role==1, "Native terrain visibility role differs");
            const auto& art=sprite.frames.at(body.draw.frame);
            auto shape=decodeSpriteVisibility(art.auxiliaryData[0],art.auxiliaryData[1],art.originX,art.originY);
            require(sameShape(entry.shape,shape), "Native terrain asset visibility mask differs");
            entry.shape=std::move(shape);
        }
        result.entries.push_back(std::move(entry));
        bytes+=MNM_WA_VIS_ROW+(maskRows==MNM_WA_ABSENT?0:maskRows*8);
    }
    require(bytes==end, "World visibility input extent differs");
    return result;
}

}

bool verifyTerrainWorldGround(const VerifiedTerrainWorld& world, const LiveTerrainWorldInput& input,
                  const assets::Sprite& sprite, std::int32_t mouseX, std::int32_t mouseY) {
    const auto& geometry=input.map.geometry;
    std::vector<GroundTile> cells;
    cells.reserve(geometry.cells.size());
    for (const auto& cell : geometry.cells) cells.push_back({cell.definition,cell.flags8,cell.flags10});
    std::vector<TerrainDefinition> definitions;
    definitions.reserve(input.map.catalog.records.size());
    for (const auto& definition : input.map.catalog.records)
        definitions.push_back(decodeTerrainDefinition(definition));
    std::vector<PickingMask> masks;
    masks.reserve(sprite.frames.size());
    for (const auto& frame : sprite.frames)
        masks.emplace_back(frame.width,frame.height,frame.originX,frame.originY,frame.opaqueMask);

    const auto& frame=input.frame;
    const auto picked=pickWorldGround(geometry.width,geometry.height,geometry.layers,frame.camera,frame.viewport,
        frame.player,frame.forceVisible,cells,definitions,masks,mouseX,mouseY);
    const auto& original=world.picking;
    require(picked.ground.has_value()==(original.column!=-1) && picked.terrainDepth==original.depth,
        "World ground pick presence or depth differs at pointer "+std::to_string(mouseX)+","+std::to_string(mouseY)+
        " (native depth "+std::to_string(picked.terrainDepth)+", original "+std::to_string(original.depth)+")");
    if (!picked.ground) return false;
    const auto& ground=*picked.ground;
    require(ground.column==Word(original.column) && ground.row==Word(original.row) &&
            ground.layer==Word(original.layer), "World ground candidate XYZ differs");
    if (picked.terrainDepth>-std::int32_t(geometry.width*64)) {
        const auto body=std::find_if(world.bodies.begin(),world.bodies.end(),
            [&](const auto& row) { return row.body.terrainRow==picked.depthRow; });
        require(body!=world.bodies.end() && body->submissionSlot==original.submissionSlot,
                "World ground maximum-depth mixed slot differs");
    }
    return true;
}

namespace {
struct AssemblyEnvelope {
    const Byte* header;
    const Byte* consumer;
    Word rows, bodies, mode, inputs;
};

AssemblyEnvelope assemblyEnvelope(const assets::Bytes& assembly, bool tagged) {
    require(assembly.size()>=MNM_WA_HEADER+MNM_WA_TRAILER && assembly.size()<=MNM_WA_LIMIT,
            "World assembly shadow extent");
    const auto* header=assembly.data();
    require(!std::memcmp(header,MNM_WA_MAGIC,8) && word(header+8)==1 &&
            word(header+MNM_WA_SIZE)==assembly.size(), "World assembly header");
    const auto count=word(header+MNM_WA_ROWS), bodies=word(header+MNM_WA_BODIES);
    const auto inputBytes=word(header+MNM_WA_INPUT_BYTES), mode=word(header+MNM_WA_MODE);
    require((tagged?bodies!=0:bodies==0) && count && bodies<=count && count<=MNM_WT_MAX_QUEUE && mode<=2 &&
            (mode==0)==(inputBytes==0) && std::uint64_t(MNM_WA_HEADER)+bodies*MNM_WA_BINDING+
            inputBytes+count*MNM_WT_QUEUE_ROW+MNM_WA_TRAILER==assembly.size(),
            "World assembly payload");
    const auto* consumer=header+MNM_WA_HEADER+bodies*MNM_WA_BINDING+inputBytes;
    const auto* trailer=consumer+count*MNM_WT_QUEUE_ROW;
    require(word(trailer)==word(header+MNM_WA_WORLD) && word(trailer+4)==assembly.size(), "World assembly commit");
    return {header,consumer,count,bodies,mode,inputBytes};
}

TerrainAssemblyObservation verifyAssembly(VerifiedTerrainWorld world,const LiveTerrainWorldInput& input,
        const assets::VisualResource& resource,const AssemblyEnvelope& envelope) {
    const auto [header,consumer,count,bodies,mode,inputBytes]=envelope;
    require(input.frame.camera.view==0 && world.world==word(header+MNM_WA_WORLD) &&
            world.tick==word(header+MNM_WA_TICK) && world.queueSize==count, "World assembly observation identity");
    const auto& sprite=std::get<assets::Sprite>(resource.image);
    Word hidden=0, writes=0, equal=0, mixedEqual=0;
    if (mode) {
        auto visibility=visibilityInputs(consumer-inputBytes,consumer,world,input.map,sprite);
        for (std::size_t i=0; i<visibility.owners.size(); ++i) {
            const auto& owner=visibility.owners[i];
            writes+=(Word(owner.flags8)|(Word(owner.flags10)<<16))!=visibility.expectedFlags[i];
        }
        SpriteVisibilityGrid grid(mode==2);
        applySpriteVisibility(visibility.entries,grid,visibility.owners);
        for (std::size_t i=0; i<visibility.owners.size(); ++i) {
            const auto& owner=visibility.owners[i];
            require((Word(owner.flags8)|(Word(owner.flags10)<<16))==visibility.expectedFlags[i],
                "World visibility cell flag writes differ");
        }
        for (std::size_t i=0; i<visibility.entries.size(); ++i) {
            hidden+=visibility.entries[i].kind==-2 && signedBits(world.sortedQueue[i][6])!=-2;
            world.sortedQueue[i][6]=Word(visibility.entries[i].kind);
        }
    }
    std::vector<bool> terrainSlots(count);
    for (const auto& body : world.bodies) terrainSlots[body.sortedSlot]=true;
    for (Word i=0; i<count; ++i) {
        const auto& row=world.sortedQueue[i];
        if (i && row[0]==world.sortedQueue[i-1][0]) {
            ++equal;
            mixedEqual+=terrainSlots[i]!=terrainSlots[i-1];
        }
        for (Word lane=0; lane<row.size(); ++lane)
            require(row[lane]==word(consumer+i*MNM_WT_QUEUE_ROW+4*lane),
                    "World consumer entry differs at sorted slot "+std::to_string(i)+", lane "+std::to_string(lane));
    }
    const auto groundHit=verifyTerrainWorldGround(world,input,sprite,signedBits(word(header+MNM_WA_MOUSE_X)),
                                                    signedBits(word(header+MNM_WA_MOUSE_Y)));
    return {std::move(world),mode,hidden,equal,writes,mixedEqual,groundHit};
}
}

TerrainAssemblyObservation verifyTerrainAssemblyShadow(const assets::Bytes& original,const assets::Bytes& assembly,
        const assets::ResourceId& terrainId,const assets::VisualResource& resource) {
    const auto envelope=assemblyEnvelope(assembly,true);
    const auto* header=envelope.header;
    const auto bodies=envelope.bodies;
    std::vector<TerrainWorldBodyBinding> bindings;
    bindings.reserve(bodies);
    for (Word i=0; i<bodies; ++i) {
        const auto* binding=header+MNM_WA_HEADER+i*MNM_WA_BINDING;
        require(word(binding) && word(binding+4), "World terrain binding identity");
        bindings.push_back({word(binding),word(binding+4),word(binding+8),word(binding+12)});
    }
    auto world=verifyLiveTerrainWorld(original,terrainId,resource,bindings);
    const auto input=decodeLiveTerrainWorldInput(original);
    return verifyAssembly(std::move(world),input,resource,envelope);
}

TerrainAssemblyObservation verifyTerrainAssemblyShadow(VerifiedTerrainWorld world,const LiveTerrainWorldInput& input,
        const assets::Bytes& assembly,const assets::VisualResource& resource) {
    return verifyAssembly(std::move(world),input,resource,assemblyEnvelope(assembly,false));
}
}
