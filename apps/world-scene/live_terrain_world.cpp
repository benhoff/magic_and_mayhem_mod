#include "live_terrain_world.hpp"
#include "mnm/terrain_handoff_v1.h"
#include "mnm/world_terrain_snapshot_v1.h"
#include "mnm/world_terrain_queue_v1.h"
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

void verifyFlagWrites(const LiveTerrain& map, const std::vector<LiveTerrainFlagChange>& writes,
                      const Byte* observed) {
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
        require(((flags[i]^half(observed+i*2))&absent)==0,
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
        const assets::ResourceId& terrainId, const assets::VisualResource& resource) {
    require(!map.mapLabel.empty() && terrainPath(map.mapLabel)==terrainPath(terrainId.name),
            "World terrain snapshot and cached asset name differ");
    const auto* sprite = std::get_if<assets::Sprite>(&resource.image);
    require(sprite && sprite->frames.size()==frameCount, "World terrain cached bag extent");
    frame.assetRevision = resource.revision;
    return planLiveTerrainBodies(map, frame, terrainId, resource);
}

LiveTerrainBodyPlan planLiveTerrainWorld(const LiveTerrainWorldInput& input,
        const assets::ResourceId& terrainId, const assets::VisualResource& resource) {
    return planLiveTerrainWorld(input.map,input.frame,input.frameCount,terrainId,resource);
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
    verifyFlagWrites(map, plan.flags8, light+lightBytes);

    const auto* before = light+lightBytes+flagCount*2;
    const auto* after = before+queueCount*MNM_WT_QUEUE_ROW;
    const auto* tags = after+(observedSort?queueCount*MNM_WT_QUEUE_ROW:0);
    const auto* pick = header+MNM_WT_PICK;
    TerrainWorldPicking picking{signedWord(pick), signedWord(pick+4), signedWord(pick+8),
                                word(pick+12), signedWord(pick+16)};
    require(picking.column==-1 || (picking.column>=0 && picking.row>=0 && picking.layer>=0 &&
            picking.submissionSlot<queueCount), "World terrain original picking state");
    VerifiedTerrainWorld result{world, map.generation, map.revision, input.tick, queueCount,
                                {}, picking, {}, std::move(plan.flags8), {}, {}};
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

VerifiedTerrainWorld prepareTerrainWorldOrder(const assets::Bytes& record, const LiveTerrainWorldInput& input,
        const assets::ResourceId& terrainId, const assets::VisualResource& resource) {
    require(input.frame.camera.view==0,"World queue pilot requires view zero");
    return orderTerrainWorld(record,input,terrainId,resource,{},false);
}
}
