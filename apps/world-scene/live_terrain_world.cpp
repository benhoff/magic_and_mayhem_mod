#include "live_terrain_world.hpp"
#include "mnm/terrain_handoff_v1.h"
#include "mnm/world_terrain_snapshot_v1.h"
#include "mnm/world_terrain_layout_v1.h"
#include "mnm/world_terrain_queue_v1.h"
#include "mnm/world_terrain_queue_shadow_v1.h"
#include "mnm/world_terrain_assembly_v1.h"
#include "mnm/world_terrain_plan_reference_v1.h"

#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace mnm::scene {
namespace {
using Byte = std::uint8_t;
using Word = std::uint32_t;
using QueueRow = TerrainWorldQueueRow;

void require(bool valid, const char* reason) {
    if (!valid)
        throw std::invalid_argument(reason);
}
Word half(const Byte* p) {
    return Word(p[0]) | Word(p[1]) << 8;
}
Word word(const Byte* p) {
    return half(p) | half(p+2) << 16;
}
std::int32_t signedWord(const Byte* p) {
    auto bits = word(p);
    std::int32_t value;
    std::memcpy(&value, &bits, sizeof value);
    return value;
}

std::string terrainPath(std::string_view path) {
    std::string result;
    for (auto c : path) {
        if (c=='\\' || c=='/') {
            if (!result.empty() && result.back()!='/')
                result.push_back('/');
        } else {
            result.push_back(c>='A' && c<='Z' ? char(c-'A'+'a') : c);
        }
    }
    if (!result.empty() && result.back()=='/')
        result.pop_back();
    return result;
}

LiveTerrainFrame frameState(const Byte* header, const LiveTerrain& map, Word world,
                            std::uint64_t assetRevision, const Byte* light, Word lightBytes) {
    LiveTerrainFrame frame;
    frame.generation = map.generation;
    frame.revision = map.revision;
    frame.worldGeneration = world;
    frame.assetRevision = assetRevision;
    auto& camera = frame.camera;
    const auto* fields = header+MNM_WT_CAMERA;
    camera.view = word(fields);
    camera.span = word(fields+4);
    camera.diagonal = word(fields+8);
    camera.cutLevel = word(fields+12);
    camera.mode = word(fields+16);
    frame.player = word(fields+20);
    camera.column = signedWord(fields+24);
    camera.row = signedWord(fields+28);
    camera.f11 = signedWord(fields+32);
    camera.f15 = signedWord(fields+36);
    camera.f41 = signedWord(fields+40);
    camera.f45 = signedWord(fields+44);
    camera.f49 = signedWord(fields+48);
    camera.f4d = signedWord(fields+52);
    camera.f51 = signedWord(fields+56);
    camera.f55 = signedWord(fields+60);
    camera.specialLayer = word(fields+64);
    camera.wrapColumnPriority = map.geometry.width*32;
    camera.wrapRowPriority = map.geometry.height*32;
    fields = header+MNM_WT_LIGHTING;
    frame.layerLightRamp = signedWord(fields);
    frame.shadeQuantum = signedWord(fields+4);
    require(word(fields+8)<=1, "World terrain visibility control");
    frame.forceVisible = word(fields+8)!=0;
    fields = header+MNM_WT_VIEWPORT;
    frame.viewport = {signedWord(fields), signedWord(fields+4),
                      signedWord(fields+8), signedWord(fields+12)};
    frame.publishedLight.resize(lightBytes);
    std::memcpy(frame.publishedLight.data(), light, lightBytes);
    return frame;
}

QueueRow queueRow(const Byte* p) {
    QueueRow result{};
    for (Word i=0; i<result.size(); ++i)
        result[i] = word(p+i*4);
    return result;
}

TerrainWorldPicking pickingAt(const Byte* pick,Word queueCount) {
    TerrainWorldPicking picking{signedWord(pick),signedWord(pick+4),signedWord(pick+8),
                                word(pick+12),signedWord(pick+16)};
    require(picking.column==-1 || (picking.column>=0 && picking.row>=0 && picking.layer>=0 &&
            picking.submissionSlot<queueCount), "World terrain original picking state");
    return picking;
}

template<class Observe>
void verifyFlagWrites(const LiveTerrain& map, const std::vector<LiveTerrainFlagChange>& writes,
                      Observe observe) {
    constexpr Word absent = 0x8004;
    std::vector<std::uint16_t> flags;
    flags.reserve(map.geometry.cells.size());
    for (const auto& cell : map.geometry.cells)
        flags.push_back(cell.flags8);
    for (const auto& write : writes) {
        require(flags[write.cell]==write.before && ((write.before^write.after)&~absent)==0,
                "Terrain planner flag write preimage");
        flags[write.cell] = write.after;
    }
    for (std::size_t i=0; i<flags.size(); ++i)
        require(((flags[i]^observe(i))&absent)==0,
                "Original terrain absent-layer writes differ");
}
}

LiveTerrainWorldInput decodeLiveTerrainWorldInput(const assets::Bytes& record) {
    require(record.size()>=MNM_WT_HEADER && record.size()<=MNM_WT_MAX_RECORD,
            "World terrain input extent");
    const auto* header = record.data();
    require(std::memcmp(header,MNM_WT_MAGIC,8)==0 && word(header+8)==MNM_WT_VERSION &&
            word(header+MNM_WT_BUILD_ID)==MNM_WT_BUILD &&
            word(header+MNM_WT_RESERVED)==0 && word(header+MNM_WT_RESERVED0)==0,
            "World terrain snapshot header");
    const auto world = word(header+MNM_WT_WORLD), revision = word(header+MNM_WT_MAP_REVISION);
    const auto mapBytes = word(header+MNM_WT_MAP_BYTES), lightBytes = word(header+MNM_WT_LIGHT_BYTES);
    require(world && revision && mapBytes>=MNM_TH_HEADER+MNM_TH_TRAILER && lightBytes &&
            std::uint64_t(MNM_WT_HEADER)+mapBytes+lightBytes<=record.size(),
            "World terrain pre-traversal extent");
    const auto* mapData = header+MNM_WT_HEADER;
    require(word(mapData+MNM_TH_KIND)==MNM_TH_INITIALIZED, "World terrain pre-traversal map");
    LiveTerrainCache cache;
    const auto commit = cache.apply(assets::Bytes(mapData,mapData+mapBytes));
    LiveTerrain map = *cache.current();
    map.revision = revision;
    require(map.geometry.cells.size()==word(header+MNM_WT_FLAG_COUNT), "World terrain flags extent");
    auto frame = frameState(header, map, world, 0, mapData+mapBytes, lightBytes);
    return {std::move(map), std::move(frame), commit.tick, word(header+MNM_WT_FRAME_COUNT)};
}

LiveTerrainFrame decodeLiveTerrainWorldReference(const Byte* data, std::size_t size,
        const LiveTerrain& map, Word sequence, const Byte* sharedLight) {
    require(size>=MNM_WT_HEADER && size<=MNM_WT_MAX_RECORD,
            "World terrain revision request extent");
    const bool sparse = std::memcmp(data,MNM_WPR_SPARSE_MAGIC,8)==0;
    require((sparse ? word(data+8)==MNM_WPR_SPARSE_VERSION :
                std::memcmp(data,sharedLight?MNM_WPR_LIGHT_MAGIC:MNM_WPR_MAGIC,8)==0 &&
                word(data+8)==MNM_WT_VERSION) &&
            word(data+MNM_WT_SIZE)==size && word(data+MNM_WT_BUILD_ID)==MNM_WT_BUILD &&
            !word(data+MNM_WT_MAP_BYTES) && !word(data+MNM_WT_BODY_COUNT),
            "World terrain revision request header");
    const auto world = word(data+MNM_WT_WORLD);
    const auto count = word(data+MNM_WT_FLAG_COUNT), lightBytes = word(data+MNM_WT_LIGHT_BYTES);
    const auto overrides = word(data+MNM_WPR_OVERRIDES);
    const auto flagOverrides = word(data+MNM_WPR_SPARSE_FLAG_COUNT);
    const auto denseBytes = std::uint64_t(count)*MNM_WPR_FLAG_BYTES;
    const auto flagBytes = sparse ? std::uint64_t(flagOverrides)*MNM_WPR_SPARSE_FLAG_BYTES : denseBytes;
    const auto& grid = map.geometry;
    const auto fieldBytes = grid.width*grid.height*((grid.layers+1)/2);
    const auto lightPayload = sharedLight?MNM_WPR_LIGHT_REFERENCE_BYTES:lightBytes;
    require(world && sequence && word(data+MNM_WT_MAP_REVISION)==sequence &&
            word(data+MNM_WPR_GENERATION)==map.generation && count==grid.cells.size() &&
            lightBytes==(sharedLight?0:fieldBytes) &&
            overrides<=MNM_WPR_MAX_OVERRIDES &&
            (sparse ? flagBytes<denseBytes : flagOverrides==0) &&
            MNM_WT_HEADER+std::uint64_t(lightPayload)+flagBytes+
                std::uint64_t(overrides)*MNM_WPR_OVERRIDE_BYTES==size &&
            !word(data+MNM_WT_CAMERA), "World terrain revision request identity or extent");
    const auto* light = sharedLight?sharedLight:data+MNM_WT_HEADER;
    auto frame = frameState(data,map,world,0,light,fieldBytes);
    const auto* flags = data+MNM_WT_HEADER+lightPayload;
    if (sparse) {
        frame.liveFlagOverrides.reserve(flagOverrides);
        for (Word i=0; i<flagOverrides; ++i,flags+=MNM_WPR_SPARSE_FLAG_BYTES) {
            const auto cell = word(flags);
            require(cell<count && (!i || frame.liveFlagOverrides.back().cell<cell),
                    "World terrain flag override ordinal");
            const auto a = static_cast<std::uint16_t>(half(flags+4));
            const auto b = static_cast<std::uint16_t>(half(flags+6));
            const auto& cached = grid.cells[cell];
            require(a!=cached.flags8 || b!=cached.flags10, "World terrain unchanged flag override");
            frame.liveFlagOverrides.push_back({cell,{a,b}});
        }
    } else {
        frame.liveFlags.resize(count);
        for (auto& cell : frame.liveFlags) {
            cell = {static_cast<std::uint16_t>(half(flags)),static_cast<std::uint16_t>(half(flags+2))};
            flags += MNM_WPR_FLAG_BYTES;
        }
    }
    for (Word i=0;i<overrides;++i,flags+=MNM_WPR_OVERRIDE_BYTES) {
        const auto cell=word(flags), definition=word(flags+4);
        require(cell<count && definition<map.catalog.records.size() &&
                definition!=grid.cells[cell].definition &&
                (!i || frame.liveDefinitions.back().cell<cell), "World terrain definition delta");
        frame.liveDefinitions.push_back({cell,definition});
    }
    return frame;
}

LiveTerrainBodyPlan planLiveTerrainWorld(const LiveTerrain& map, LiveTerrainFrame frame,
        Word frameCount,
        const assets::ResourceId& terrainId, const assets::VisualResource& resource,
        LiveTerrainLayout* layout) {
    require(!map.mapLabel.empty() && terrainPath(map.mapLabel)==terrainPath(terrainId.name),
            "World terrain snapshot and cached asset name differ");
    const auto* sprite = std::get_if<assets::Sprite>(&resource.image);
    require(sprite && sprite->frames.size()==frameCount, "World terrain cached bag extent");
    frame.assetRevision = resource.revision;
    return planLiveTerrainBodies(map, frame, terrainId, resource, layout);
}

LiveTerrainBodyPlan planLiveTerrainWorld(const LiveTerrainWorldInput& input,
        const assets::ResourceId& terrainId, const assets::VisualResource& resource,
        LiveTerrainLayout* layout) {
    return planLiveTerrainWorld(input.map,input.frame,input.frameCount,terrainId,resource,layout);
}

TerrainWorldMixedQueue assembleWorldTerrainQueue(std::vector<TerrainWorldQueueRow> legacy,
        const std::vector<LiveTerrainBodyRow>& bodies, const std::vector<TerrainWorldBodySlot>& slots) {
    require(legacy.size()<=MNM_WT_MAX_QUEUE && bodies.size()==slots.size() &&
            bodies.size()<=legacy.size(), "World terrain assembly extent");
    for (std::size_t i=0; i<bodies.size(); ++i) {
        const auto slot=slots[i].slot;
        require(slot<legacy.size() && (i==0 || slots[i-1].slot<slot) &&
                legacy[slot]==QueueRow{}, "World terrain assembly slot is not reserved");
        const auto& body=bodies[i];
        const auto& draw=body.draw;
        const auto& binding=slots[i].binding;
        legacy[slot]={Word(draw.key), binding[0], Word(draw.anchorX), Word(draw.anchorY),
            (Word(body.palette)<<16) | std::uint16_t(draw.shade), binding[1],
            Word(draw.kind), binding[2], binding[3]};
    }
    std::vector<reconstruction::SpriteQueueEntry> order;
    order.reserve(legacy.size());
    for (Word i=0; i<legacy.size(); ++i) {
        std::int32_t key;
        std::memcpy(&key,&legacy[i][0],sizeof key);
        order.push_back({key,i});
    }
    reconstruction::sortSpriteQueue(order);
    std::vector<Word> slotsInOrder;
    slotsInOrder.reserve(order.size());
    for (const auto& row : order) slotsInOrder.push_back(row.payload);
    return {std::move(legacy), std::move(slotsInOrder)};
}

namespace {
VerifiedTerrainWorld orderTerrainWorld(const assets::Bytes& record, const LiveTerrainWorldInput& input,
        const assets::ResourceId& terrainId, const assets::VisualResource& resource,
        const std::vector<TerrainWorldBodyBinding>& bindings, bool observedSort) {
    require(record.size()>=MNM_WT_HEADER+MNM_WT_TRAILER && record.size()<=MNM_WT_MAX_RECORD,
            "World terrain snapshot extent");
    const auto* header = record.data();
    require(word(header+MNM_WT_SIZE)==record.size(), "World terrain snapshot record size");
    const auto world = word(header+MNM_WT_WORLD), revision = word(header+MNM_WT_MAP_REVISION);
    const auto mapBytes = word(header+MNM_WT_MAP_BYTES), lightBytes = word(header+MNM_WT_LIGHT_BYTES);
    const auto flagCount = word(header+MNM_WT_FLAG_COUNT);
    const auto queueCount = word(header+MNM_WT_QUEUE_COUNT), bodyCount = word(header+MNM_WT_BODY_COUNT);
    const auto tagBytes=observedSort?MNM_WT_BODY_ROW:MNM_WQ_TAG;
    const auto observedRows=observedSort?2u:1u;
    require(world && revision && mapBytes>=MNM_TH_HEADER+MNM_TH_TRAILER && lightBytes && flagCount &&
            queueCount<=MNM_WT_MAX_QUEUE && bodyCount<=queueCount &&
            std::uint64_t(MNM_WT_HEADER)+mapBytes+lightBytes+std::uint64_t(flagCount)*2+
                queueCount*MNM_WT_QUEUE_ROW*observedRows+bodyCount*tagBytes+MNM_WT_TRAILER==record.size(),
            "World terrain snapshot payload");
    const auto* trailer = header+record.size()-MNM_WT_TRAILER;
    require(word(trailer)==world && word(trailer+4)==record.size(), "World terrain snapshot commit");

    const auto& map = input.map;
    const auto* light = header+MNM_WT_HEADER+mapBytes;
    auto plan = planLiveTerrainWorld(input, terrainId, resource);
    require(plan.bodies.size()==bodyCount, "Original terrain body count differs");
    require(bindings.empty() || bindings.size()==bodyCount, "World terrain assembly binding count differs");
    verifyFlagWrites(map,plan.flags8,[&](auto i) {return half(light+lightBytes+i*2);});

    const auto* before = light+lightBytes+flagCount*2;
    const auto* after = before+queueCount*MNM_WT_QUEUE_ROW;
    const auto* tags = after+(observedSort?queueCount*MNM_WT_QUEUE_ROW:0);
    VerifiedTerrainWorld result{world,map.generation,map.revision,input.tick,queueCount,
                                {},pickingAt(header+MNM_WT_PICK,queueCount),{},std::move(plan.flags8),{}, {}};
    std::vector<QueueRow> legacy;
    legacy.reserve(queueCount);
    for (Word i=0; i<queueCount; ++i)
        legacy.push_back(queueRow(before+i*MNM_WT_QUEUE_ROW));
    constexpr Word unowned = 0xffffffffu;
    std::vector<Word> bodyAt(queueCount, unowned);
    std::vector<TerrainWorldBodySlot> slots;
    slots.reserve(bodyCount);
    for (Word i=0; i<bodyCount; ++i) {
        const auto* tag = tags+i*tagBytes;
        const auto slot = word(tag), cell = word(tag+4), art = word(tag+8);
        const auto& body = plan.bodies[i];
        require(slot<queueCount && (i==0 || slot>slots.back().slot) &&
                cell==body.cell && art==body.draw.frame, "World terrain body tag differs");
        const auto& observed = legacy[slot];
        // Older captures have these caller-owned lanes in the queue itself.
        const auto marker=observedSort?observed[7]:word(tag+12);
        const auto binding = bindings.empty() ? TerrainWorldBodyBinding{
            observed[1], observed[5], marker, observed[8]} : bindings[i];
        if (!observedSort)
            require(binding[0] && binding[1], "World terrain request binding identity");
        slots.push_back({slot,binding});
        legacy[slot]={};
        bodyAt[slot] = i;
        result.bodies.push_back({body, slot, unowned});
    }
    auto assembled=assembleWorldTerrainQueue(std::move(legacy),plan.bodies,slots);
    for (const auto& body : result.bodies) {
        const auto slot=body.submissionSlot;
        const auto actual=queueRow(before+slot*MNM_WT_QUEUE_ROW);
        const auto& native=assembled.entries[slot];
        for (std::size_t lane=0; lane<native.size(); ++lane) {
            if (native[lane]!=actual[lane])
                throw std::invalid_argument("World terrain native row differs at mixed slot "+
                    std::to_string(slot)+", lane "+std::to_string(lane)+
                    " (native "+std::to_string(native[lane])+", original "+
                    std::to_string(actual[lane])+")");
        }
    }
    if (!bindings.empty()) result.sortedQueue.reserve(queueCount);
    for (Word i=0; i<queueCount; ++i) {
        const auto slot = assembled.drawOrder[i];
        const auto& row = assembled.entries[slot];
        if (observedSort)
            require(row==queueRow(after+i*MNM_WT_QUEUE_ROW), "World terrain mixed sort differs");
        if (!bindings.empty()) result.sortedQueue.push_back(row);
        if (bodyAt[slot]!=unowned)
            result.bodies[bodyAt[slot]].sortedSlot = i;
    }
    result.drawOrder=std::move(assembled.drawOrder);
    return result;
}
}

VerifiedTerrainWorld verifyLiveTerrainWorld(const assets::Bytes& record,
        const assets::ResourceId& terrainId, const assets::VisualResource& resource,
        const std::vector<TerrainWorldBodyBinding>& bindings) {
    return orderTerrainWorld(record,decodeLiveTerrainWorldInput(record),terrainId,resource,bindings,true);
}

namespace {
VerifiedTerrainLayout assembleTerrainLayout(const Byte* header,std::size_t layoutBytes,
        const LiveTerrainWorldInput& input,LiveTerrainBodyPlan plan,const LiveTerrainLayout& planned,
        Word queueCount,TerrainWorldPicking picking,const Byte* before,const Byte* after,
        const Byte* depthKeys=nullptr) {
    require(layoutBytes>=MNM_WL_HEADER+MNM_WL_TRAILER && layoutBytes<=MNM_WL_LIMIT,
            "World terrain layout extent");
    const auto rows=word(header+MNM_WL_ROWS), visits=word(header+MNM_WL_VISITS);
    const auto frames=word(header+MNM_WL_FRAMES), legacyCount=word(header+MNM_WL_LEGACY);
    const auto prefix=word(header+MNM_WL_PREFIX), world=word(header+MNM_WL_WORLD);
    require(!std::memcmp(header,MNM_WL_MAGIC,8) && word(header+8)==1 &&
            word(header+MNM_WL_SIZE)==layoutBytes && world && visits && visits<=MNM_WL_MAX_VISITS &&
            rows<=MNM_WT_MAX_QUEUE && legacyCount<=rows && prefix<=legacyCount &&
            MNM_WL_HEADER+std::uint64_t(visits)*MNM_WL_VISIT+
                (std::uint64_t(frames)+rows)*4+legacyCount*MNM_WT_QUEUE_ROW+MNM_WL_TRAILER==layoutBytes,
            "World terrain layout header");
    const auto* trailer=header+layoutBytes-MNM_WL_TRAILER;
    require(word(trailer)==world && word(trailer+4)==layoutBytes, "World terrain layout commit");

    require(input.frame.camera.view==0 && input.frame.worldGeneration==world &&
            input.tick==word(header+MNM_WL_TICK) && input.frameCount==frames && rows==queueCount,
            "World terrain layout observation identity");

    if (plan.terrainRows!=rows-legacyCount || planned.visits.size()!=visits)
        throw std::invalid_argument("World terrain layout plan extent (native visits "+
            std::to_string(planned.visits.size())+", original "+std::to_string(visits)+
            ", native terrain "+std::to_string(plan.terrainRows)+", original "+
            std::to_string(rows-legacyCount)+")");
    const auto* observedVisits=header+MNM_WL_HEADER;
    const auto* sprites=observedVisits+visits*MNM_WL_VISIT;
    const auto* tails=sprites+frames*4;
    const auto* legacyRows=tails+rows*4;
    std::vector<QueueRow> mixed;
    mixed.reserve(rows);
    std::vector<TerrainWorldBodySlot> slots;
    slots.reserve(planned.rows.size());
    Word legacy=0;
    const auto appendLegacy=[&](Word end) {
        require(legacy<=end && end<=legacyCount, "World terrain layout legacy range");
        for (;legacy<end;++legacy) mixed.push_back(queueRow(legacyRows+legacy*MNM_WT_QUEUE_ROW));
    };
    appendLegacy(prefix);
    VerifiedTerrainWorld result{world,input.map.generation,input.map.revision,input.tick,rows,
        {},picking,{},std::move(plan.flags8),{}, {}};
    constexpr Word unowned=0xffffffffu;
    std::vector<Word> bodyAt(rows,unowned);
    Word terrain=0,linked=0,kind31=0,empty=0;
    for (const auto& visit : planned.visits) {
        const auto cell=word(observedVisits);
        const auto owner=word(observedVisits+4);
        require(cell==visit.cell && owner, "World terrain layout visit differs");
        empty+=terrain==visit.terrainEnd;
        for (;terrain<visit.terrainEnd;++terrain) {
            const auto& row=planned.rows[terrain];
            const Word slot=mixed.size();
            require(row.draw.frame<frames && slot<rows, "World terrain layout frame or slot");
            const auto asset=word(sprites+row.draw.frame*4);
            require(asset, "World terrain layout asset identity");
            // Both append arguments carry the recovered -30000 sentinel.
            constexpr Word terrainMarkers=0x8ad08ad0u;
            slots.push_back({slot,{asset,owner,terrainMarkers,word(tails+slot*4)}});
            mixed.push_back({});
            if (row.draw.role) ++linked;
            else {
                bodyAt[slot]=result.bodies.size();
                result.bodies.push_back({row,slot,unowned});
            }
            kind31+=row.draw.kind==31;
        }
        appendLegacy(word(observedVisits+8));
        observedVisits+=MNM_WL_VISIT;
    }
    appendLegacy(legacyCount);
    auto assembled=assembleWorldTerrainQueue(std::move(mixed),planned.rows,slots);
    require(assembled.entries.size()==rows, "World terrain layout assembled extent");
    result.sortedQueue.reserve(rows);
    for (Word i=0;i<rows;++i) {
        if (before && assembled.entries[i]!=queueRow(before+i*MNM_WT_QUEUE_ROW))
            throw std::invalid_argument("World terrain layout pre-sort row differs at slot "+std::to_string(i));
        if (depthKeys && assembled.entries[i][0]!=word(depthKeys+i*4))
            throw std::invalid_argument("World terrain layout pre-sort depth differs at slot "+std::to_string(i));
        const auto slot=assembled.drawOrder[i];
        if (after && assembled.entries[slot]!=queueRow(after+i*MNM_WT_QUEUE_ROW))
            throw std::invalid_argument("World terrain layout sorted row differs at slot "+std::to_string(i));
        result.sortedQueue.push_back(assembled.entries[slot]);
        if (bodyAt[slot]!=unowned)
            result.bodies[bodyAt[slot]].sortedSlot=i;
    }
    result.drawOrder=std::move(assembled.drawOrder);
    return {std::move(result),visits,plan.terrainRows,linked,kind31,empty};
}

VerifiedTerrainLayout orderTerrainLayout(const assets::Bytes& original,
        const LiveTerrainWorldInput& input,const assets::Bytes& layout,
        const assets::ResourceId& id,const assets::VisualResource& resource,bool observedSort) {
    require(original.size()>=MNM_WT_HEADER+MNM_WT_TRAILER && original.size()<=MNM_WT_MAX_RECORD,
            "World terrain snapshot extent");
    const auto* observation=original.data();
    const auto world=word(observation+MNM_WT_WORLD), rows=word(observation+MNM_WT_QUEUE_COUNT);
    const auto flagCount=word(observation+MNM_WT_FLAG_COUNT);
    const auto bodyCount=word(observation+MNM_WT_BODY_COUNT);
    const auto beforeOffset=MNM_WT_HEADER+std::uint64_t(word(observation+MNM_WT_MAP_BYTES))+
        word(observation+MNM_WT_LIGHT_BYTES)+std::uint64_t(flagCount)*2;
    require(word(observation+MNM_WT_SIZE)==original.size() &&
            rows<=MNM_WT_MAX_QUEUE && bodyCount<=(observedSort?rows:0) &&
            flagCount==input.map.geometry.cells.size() &&
            beforeOffset+rows*(observedSort?2:1)*MNM_WT_QUEUE_ROW+
                bodyCount*MNM_WT_BODY_ROW+MNM_WT_TRAILER==original.size(),
            "World terrain layout observation identity");
    const auto* originalTrailer=observation+original.size()-MNM_WT_TRAILER;
    require(word(originalTrailer)==world && word(originalTrailer+4)==original.size(),
            "World terrain layout observation commit");

    LiveTerrainLayout planned;
    auto plan=planLiveTerrainWorld(input,id,resource,&planned);
    const auto* before=observation+beforeOffset;
    verifyFlagWrites(input.map,plan.flags8,[&](auto i) {return half(before-flagCount*2+i*2);});
    return assembleTerrainLayout(layout.data(),layout.size(),input,std::move(plan),planned,
        rows,pickingAt(observation+MNM_WT_PICK,rows),before,observedSort?before+rows*MNM_WT_QUEUE_ROW:nullptr);
}
}

VerifiedTerrainLayout verifyTerrainWorldLayout(const assets::Bytes& original,
        const assets::Bytes& layout,const assets::ResourceId& id,const assets::VisualResource& resource) {
    return orderTerrainLayout(original,decodeLiveTerrainWorldInput(original),layout,id,resource,true);
}

VerifiedTerrainLayout prepareTerrainWorldLayoutOrder(const assets::Bytes& request,
        const LiveTerrainWorldInput& input,const assets::Bytes& layout,
        const assets::ResourceId& id,const assets::VisualResource& resource) {
    return orderTerrainLayout(request,input,layout,id,resource,false);
}

LiveTerrainWorldInput decodeTerrainQueueShadowInput(const Byte* prefix,std::size_t bytes,
        const LiveTerrain& committed,Word revision,Word tick,const Byte* light) {
    require(bytes>=MNM_WT_HEADER+MNM_WPR_LIGHT_REFERENCE_BYTES && light &&
            (!std::memcmp(prefix,MNM_WPR_LIGHT_MAGIC,8) || !std::memcmp(prefix,MNM_WPR_SPARSE_MAGIC,8)) &&
            !word(prefix+MNM_WT_LIGHT_BYTES), "World queue requires a published light reference");
    auto map=committed;
    map.revision=revision;
    auto frame=decodeLiveTerrainWorldReference(prefix,bytes,map,revision,light);
    // Give traversal, absence-write comparison and the ground picker the
    // same owned cells. The shared terrain cache retains its committed image.
    for (std::size_t i=0;i<frame.liveFlags.size();++i) {
        map.geometry.cells[i].flags8=frame.liveFlags[i][0];
        map.geometry.cells[i].flags10=frame.liveFlags[i][1];
    }
    for (const auto& flags : frame.liveFlagOverrides) {
        map.geometry.cells[flags.cell].flags8=flags.flags[0];
        map.geometry.cells[flags.cell].flags10=flags.flags[1];
    }
    for (const auto& definition : frame.liveDefinitions)
        map.geometry.cells[definition.cell].definition=definition.definition;
    frame.liveFlags.clear();
    frame.liveFlagOverrides.clear();
    frame.liveDefinitions.clear();
    return {std::move(map),std::move(frame),tick,word(prefix+MNM_WT_FRAME_COUNT)};
}

namespace {
VerifiedTerrainLayout assembleTerrainQueue(const Byte* suffix,std::size_t bytes,
        const LiveTerrainWorldInput& input,LiveTerrainBodyPlan plan,const LiveTerrainLayout& planned,
        assets::Bytes* assembly) {
    require(bytes>=MNM_WQA_HEADER && bytes<=MNM_WT_MAX_RECORD &&
            word(suffix+8)==1 && word(suffix+MNM_WQA_SIZE)==bytes, "World queue observation header");
    const bool forward=!assembly && !std::memcmp(suffix,MNM_WQA_FORWARD_MAGIC,8);
    const bool compact=!assembly && !std::memcmp(suffix,MNM_WQA_ASSEMBLE_MAGIC,8);
    const auto* magic=assembly?MNM_WQA_MAGIC:forward?MNM_WQA_FORWARD_MAGIC:
        compact?MNM_WQA_ASSEMBLE_MAGIC:MNM_WQA_SORT_MAGIC;
    require(!std::memcmp(suffix,magic,8), "World queue observation magic");
    const auto witnessStride=forward?0u:compact?4u:MNM_WT_QUEUE_ROW;
    const auto rows=word(suffix+MNM_WQA_ROWS);
    const auto layoutBytes=word(suffix+MNM_WQA_LAYOUT_BYTES);
    const auto assemblyBytes=word(suffix+MNM_WQA_ASSEMBLY_BYTES);
    const auto flagBytes=(input.map.geometry.cells.size()+3)/4;
    require(rows && rows<=MNM_WT_MAX_QUEUE && layoutBytes<=MNM_WL_LIMIT &&
            (assembly?assemblyBytes<=MNM_WA_LIMIT:assemblyBytes==0) &&
            MNM_WQA_HEADER+flagBytes+rows*(assembly?2:1)*witnessStride+
                std::uint64_t(layoutBytes)+assemblyBytes==bytes, "World queue observation extent");
    const auto* flags=suffix+MNM_WQA_HEADER;
    verifyFlagWrites(input.map,plan.flags8,[&](auto i) {
        const auto bits=flags[i/4]>>(i%4*2);
        return ((bits&1)<<2)|((bits&2)<<14);
    });
    const auto* before=flags+flagBytes;
    const auto* sorted=before+rows*witnessStride;
    const auto* layout=assembly?sorted+rows*MNM_WT_QUEUE_ROW:sorted;
    auto result=assembleTerrainLayout(layout,layoutBytes,input,std::move(plan),planned,rows,
                                      pickingAt(suffix+MNM_WQA_PICK,rows),(compact || forward)?nullptr:before,
                                      assembly?sorted:nullptr,compact?before:nullptr);
    if (assembly) assembly->assign(layout+layoutBytes,suffix+bytes);
    return result;
}
}

VerifiedTerrainLayout assembleTerrainQueueShadow(const Byte* suffix,std::size_t bytes,
        const LiveTerrainWorldInput& input,LiveTerrainBodyPlan plan,const LiveTerrainLayout& planned,
        assets::Bytes& assembly) {
    return assembleTerrainQueue(suffix,bytes,input,std::move(plan),planned,&assembly);
}

VerifiedTerrainLayout assembleTerrainQueueOrder(const Byte* suffix,std::size_t bytes,
        const LiveTerrainWorldInput& input,LiveTerrainBodyPlan plan,const LiveTerrainLayout& planned) {
    return assembleTerrainQueue(suffix,bytes,input,std::move(plan),planned,nullptr);
}

VerifiedTerrainWorld prepareTerrainWorldOrder(const assets::Bytes& record, const LiveTerrainWorldInput& input,
        const assets::ResourceId& terrainId, const assets::VisualResource& resource) {
    require(input.frame.camera.view==0,"World queue pilot requires view zero");
    return orderTerrainWorld(record,input,terrainId,resource,{},false);
}
}
