#include "live_terrain_world.hpp"
#include "../reconstruction/rendering/published_visibility.hpp"
#include "../runtime/terrain-handoff/world_plan_budget.h"
#include "../runtime/terrain-handoff/world_plan_overrides.h"
#include "mnm/terrain_handoff_v1.h"
#include "mnm/world_terrain_plan_reference_v1.h"
#include "mnm/world_terrain_snapshot_v1.h"
#include "mnm/world_terrain_queue_v1.h"
#include "mnm/world_terrain_layout_v1.h"
#include "mnm/world_terrain_queue_shadow_v1.h"

#include <algorithm>
#include <iostream>
#include <stdexcept>

namespace {
using namespace mnm;
constexpr unsigned width = 4, height = 4, layers = 2;
using Cells = std::array<assets::MapCell, width*height*layers>;

void check(bool condition, const char* reason) {
    if (!condition)
        throw std::runtime_error(reason);
}

void put(std::uint8_t* bytes, std::uint32_t value, unsigned size) {
    for (unsigned i = 0; i < size; ++i)
        bytes[i] = static_cast<std::uint8_t>(value >> (i*8));
}

assets::TerrainCatalog catalog() {
    assets::TerrainCatalog value;
    value.records.resize(4);
    for (unsigned view = 0; view < 4; ++view) {
        put(value.records[1].data()+0x84+view*4, 1+view, 4);
        put(value.records[1].data()+0xd0+view*4, 2, 4);
        put(value.records[2].data()+0x84+view*4, 3, 4);
        put(value.records[3].data()+0x84+view*4, 10, 4);
    }
    return value;
}

assets::Bytes record(unsigned sequence, unsigned generation, const Cells& after,
                     const assets::TerrainCatalog& definitions, const Cells* before = nullptr) {
    constexpr auto cellBytes = std::tuple_size_v<Cells>*MNM_TH_CELL;
    const auto beforeBytes = before ? cellBytes : 0;
    assets::Bytes bytes(MNM_TH_HEADER+MNM_TH_LABEL+(height+layers)*4+
        definitions.records.size()*MNM_TH_CATALOG+beforeBytes+cellBytes+MNM_TH_TRAILER);
    auto* data = bytes.data();
    std::copy_n(MNM_TH_MAGIC, 8, data);
    put(data+8, MNM_TH_VERSION, 4);
    put(data+MNM_TH_SIZE, bytes.size(), 4);
    put(data+MNM_TH_SEQUENCE, sequence, 4);
    put(data+MNM_TH_GENERATION, generation, 4);
    put(data+MNM_TH_KIND, before ? MNM_TH_DAMAGE : MNM_TH_INITIALIZED, 4);
    put(data+MNM_TH_WIDTH, width, 4);
    put(data+MNM_TH_HEIGHT, height, 4);
    put(data+MNM_TH_LAYERS, layers, 4);
    put(data+MNM_TH_DEFINITIONS, definitions.records.size(), 4);
    put(data+MNM_TH_BEFORE_BYTES, beforeBytes, 4);
    auto* cursor = data+MNM_TH_HEADER+MNM_TH_LABEL;
    for (unsigned y = 0; y < height; ++y, cursor += 4)
        put(cursor, y*width, 4);
    for (unsigned z = 0; z < layers; ++z, cursor += 4)
        put(cursor, z*width*height, 4);
    for (const auto& row : definitions.records) {
        std::copy_n(row.data()+0x84, 16, cursor+32);
        std::copy_n(row.data()+0xd0, 32, cursor+48);
        cursor += MNM_TH_CATALOG;
    }
    const auto append = [&](const Cells& cells) {
        for (const auto& cell : cells) {
            put(cursor, cell.definition, 2);
            for (unsigned i = 0; i < cell.references.size(); ++i)
                put(cursor+2+i*2, cell.references[i], 2);
            put(cursor+8, cell.flags8, 2);
            put(cursor+10, cell.flags10, 2);
            cursor += MNM_TH_CELL;
        }
    };
    if (before)
        append(*before);
    append(after);
    put(cursor, sequence, 4);
    put(cursor+4, bytes.size(), 4);
    return bytes;
}

unsigned verifyLayout(const assets::Bytes& prefix, std::size_t beforeAt,
                      const assets::ResourceId& id,const assets::VisualResource& resource) {
    using Row=scene::TerrainWorldQueueRow;
    constexpr auto marker=0x8ad08ad0u;
    // The mixed owner emits in this order: outer prefix, first cell and its
    // child and creature, kind 31, next cell and effect, elevated body and
    // child, then an outer suffix. Physical tails differ at every slot.
    const std::vector<Row> entries{
        {22,200,0,0,0,0,8,0,101},
        {32,11,64,64,0x1fff4,50,33,marker,102},
        {32,12,64,64,0x1fff4,50,33,marker,103},
        {32,201,4,3,0,0,1,0,104},
        {64,13,96,80,0x1fff4,51,31,marker,105},
        {64,10,32,80,0x1ff81,52,33,marker,106},
        {std::uint32_t(-2),202,0,0,0,0,8,0,107},
        {45,11,64,48,0xfff8,53,33,marker,108},
        {45,12,64,48,0xfff8,53,33,marker,109},
        {45,203,0,0,0,0,9,0,110}
    };
    std::vector<reconstruction::SpriteQueueEntry> order;
    for (std::uint32_t i=0;i<entries.size();++i)
        order.push_back({i==6?-2:static_cast<std::int32_t>(entries[i][0]),i});
    reconstruction::sortSpriteQueue(order);
    const auto appendRow=[](assets::Bytes& bytes,const Row& row) {
        const auto at=bytes.size();
        bytes.resize(at+MNM_WT_QUEUE_ROW);
        for (std::size_t i=0;i<row.size();++i) put(bytes.data()+at+i*4,row[i],4);
    };
    assets::Bytes capture(prefix.begin(),prefix.begin()+beforeAt);
    put(capture.data()+MNM_WT_BODY_COUNT,0,4);
    put(capture.data()+MNM_WT_QUEUE_COUNT,entries.size(),4);
    for (const auto& row : entries) appendRow(capture,row);
    for (const auto& entry : order) appendRow(capture,entries[entry.payload]);
    capture.resize(capture.size()+MNM_WT_TRAILER);
    put(capture.data()+MNM_WT_SIZE,capture.size(),4);
    put(capture.data()+capture.size()-8,42,4);
    put(capture.data()+capture.size()-4,capture.size(),4);

    const std::array<std::uint32_t,12> visits{0,50,2, 1,51,2, 4,52,3, 16,53,3};
    const std::array<std::uint32_t,5> sprites{10,11,12,13,14};
    assets::Bytes layout(MNM_WL_HEADER+(visits.size()+sprites.size()+entries.size())*4);
    auto* header=layout.data();
    std::copy_n(MNM_WL_MAGIC,8,header);
    put(header+8,1,4);
    put(header+MNM_WL_WORLD,42,4);
    put(header+MNM_WL_ROWS,entries.size(),4);
    put(header+MNM_WL_VISITS,visits.size()/3,4);
    put(header+MNM_WL_FRAMES,sprites.size(),4);
    put(header+MNM_WL_LEGACY,4,4);
    put(header+MNM_WL_PREFIX,1,4);
    auto* payload=header+MNM_WL_HEADER;
    for (auto value : visits) {put(payload,value,4);payload+=4;}
    for (auto value : sprites) {put(payload,value,4);payload+=4;}
    for (const auto& row : entries) {put(payload,row[8],4);payload+=4;}
    for (auto slot : {0u,3u,6u,9u}) appendRow(layout,entries[slot]);
    layout.resize(layout.size()+MNM_WL_TRAILER);
    put(layout.data()+MNM_WL_SIZE,layout.size(),4);
    put(layout.data()+layout.size()-8,42,4);
    put(layout.data()+layout.size()-4,layout.size(),4);
    const auto result=scene::verifyTerrainWorldLayout(capture,layout,id,resource);
    check(result.visits==4 && result.rows==6 && result.linkedRows==2 && result.kind31Rows==1,
          "Layout missed a terrain role");
    auto request=capture;
    request.erase(request.begin()+beforeAt+entries.size()*MNM_WT_QUEUE_ROW,
                  request.end()-MNM_WT_TRAILER);
    put(request.data()+MNM_WT_SIZE,request.size(),4);
    put(request.data()+request.size()-4,request.size(),4);
    const auto live=scene::prepareTerrainWorldLayoutOrder(request,scene::decodeLiveTerrainWorldInput(request),
        layout,id,resource);
    check(live.world.drawOrder==result.world.drawOrder && live.world.bodies.size()==4 &&
          live.world.bodies[1].submissionSlot==4 && live.world.bodies[1].body.draw.kind==31,
          "Untagged layout request lost a ground body or mixed ordering");
    const auto full=scene::decodeLiveTerrainWorldInput(capture);
    const auto cells=full.map.geometry.cells.size();
    auto committed=full.map;
    committed.geometry.cells[0].flags8^=0x8004;
    assets::Bytes compact(MNM_WT_HEADER+MNM_WPR_LIGHT_REFERENCE_BYTES+MNM_WPR_SPARSE_FLAG_BYTES);
    std::copy_n(capture.begin(),MNM_WT_HEADER,compact.begin());
    std::copy_n(MNM_WPR_SPARSE_MAGIC,8,compact.begin());
    for (const auto [offset,value] : std::array<std::array<unsigned,2>,9>{{
        {8,MNM_WPR_SPARSE_VERSION},{MNM_WT_SIZE,unsigned(compact.size())},{MNM_WT_MAP_BYTES,0},
        {MNM_WT_LIGHT_BYTES,0},{MNM_WPR_GENERATION,committed.generation},{MNM_WPR_SPARSE_FLAG_COUNT,1},
        {MNM_WPR_LIGHT_SERIAL,2},{MNM_WPR_OVERRIDES,0},{MNM_WT_BODY_COUNT,0}}})
        put(compact.data()+offset,value,4);
    put(compact.data()+MNM_WT_HEADER+MNM_WPR_LIGHT_REFERENCE_BYTES+4,
        full.map.geometry.cells[0].flags8|(unsigned(full.map.geometry.cells[0].flags10)<<16),4);
    const auto* light=reinterpret_cast<const std::uint8_t*>(full.frame.publishedLight.data());
    const auto reference=scene::decodeTerrainQueueShadowInput(compact.data(),compact.size(),committed,19,0,light);
    check(reference.map.geometry.cells[0].flags8==full.map.geometry.cells[0].flags8 &&
          committed.geometry.cells[0].flags8!=reference.map.geometry.cells[0].flags8,
          "Compact queue failed to materialize the live flag override");
    const auto flagBytes=(cells+3)/4;
    assets::Bytes suffix(MNM_WQA_HEADER+flagBytes);
    std::copy_n(MNM_WQA_MAGIC,8,suffix.begin());
    put(suffix.data()+8,1,4);
    put(suffix.data()+MNM_WQA_ROWS,entries.size(),4);
    put(suffix.data()+MNM_WQA_LAYOUT_BYTES,layout.size(),4);
    std::copy_n(capture.begin()+MNM_WT_PICK,20,suffix.begin()+MNM_WQA_PICK);
    for (std::size_t i=0;i<cells;++i) {
        const auto flags=capture[beforeAt-cells*2+i*2] | (unsigned(capture[beforeAt-cells*2+i*2+1])<<8);
        suffix[MNM_WQA_HEADER+i/4]|=(((flags>>2)&1)|((flags>>14)&2))<<(i%4*2);
    }
    for (const auto& row : entries) appendRow(suffix,row);
    for (const auto& slot : order) appendRow(suffix,entries[slot.payload]);
    suffix.insert(suffix.end(),layout.begin(),layout.end());
    put(suffix.data()+MNM_WQA_SIZE,suffix.size(),4);
    scene::LiveTerrainLayout planned;
    auto plan=scene::planLiveTerrainWorld(reference,id,resource,&planned);
    assets::Bytes assembly;
    const auto observed=scene::assembleTerrainQueueShadow(suffix.data(),suffix.size(),reference,plan,planned,assembly);
    check(observed.world.drawOrder==result.world.drawOrder && observed.world.sortedQueue==result.world.sortedQueue,
          "Compact queue produced a different diagnostic permutation");
    unsigned compactRefusals=0;
    for (const auto offset : {std::size_t(MNM_WQA_HEADER),MNM_WQA_HEADER+flagBytes,
                             MNM_WQA_HEADER+flagBytes+entries.size()*MNM_WT_QUEUE_ROW}) {
        auto changed=suffix;
        changed[offset]^=1;
        try {
            (void)scene::assembleTerrainQueueShadow(changed.data(),changed.size(),reference,plan,planned,assembly);
        } catch (const std::invalid_argument&) {
            ++compactRefusals;
        }
    }
    check(compactRefusals==3,"Compact queue accepted a different write or queue order");
    auto sortRequest=suffix;
    const auto sortedStart=sortRequest.begin()+MNM_WQA_HEADER+flagBytes+entries.size()*MNM_WT_QUEUE_ROW;
    sortRequest.erase(sortedStart,sortedStart+entries.size()*MNM_WT_QUEUE_ROW);
    std::copy_n(MNM_WQA_SORT_MAGIC,8,sortRequest.begin());
    put(sortRequest.data()+MNM_WQA_SIZE,sortRequest.size(),4);
    const auto prepared=scene::assembleTerrainQueueOrder(sortRequest.data(),sortRequest.size(),reference,plan,planned);
    check(prepared.world.drawOrder==observed.world.drawOrder && prepared.world.sortedQueue==observed.world.sortedQueue,
          "Compact sort request changed the original mixed permutation");
    unsigned sortRefusals=0;
    for (const auto offset : {std::size_t(MNM_WQA_ASSEMBLY_BYTES),std::size_t(MNM_WQA_HEADER),
                            MNM_WQA_HEADER+flagBytes}) {
        auto changed=sortRequest;
        changed[offset]^=1;
        try {
            (void)scene::assembleTerrainQueueOrder(changed.data(),changed.size(),reference,plan,planned);
        } catch (const std::invalid_argument&) {
            ++sortRefusals;
        }
    }
    check(sortRefusals==3,"Compact sort request accepted an invalid lane");
    const auto keysAt=MNM_WQA_HEADER+flagBytes;
    assets::Bytes assemblyRequest(sortRequest.begin(),sortRequest.begin()+keysAt);
    std::copy_n(MNM_WQA_ASSEMBLE_MAGIC,8,assemblyRequest.begin());
    assemblyRequest.resize(keysAt+entries.size()*4);
    for (std::size_t i=0;i<entries.size();++i)
        put(assemblyRequest.data()+keysAt+i*4,entries[i][0],4);
    assemblyRequest.insert(assemblyRequest.end(),layout.begin(),layout.end());
    put(assemblyRequest.data()+MNM_WQA_SIZE,assemblyRequest.size(),4);
    const auto assembled=scene::assembleTerrainQueueOrder(
        assemblyRequest.data(),assemblyRequest.size(),reference,plan,planned);
    check(assembled.world.drawOrder==observed.world.drawOrder &&
          assembled.world.sortedQueue==observed.world.sortedQueue &&
          assembled.linkedRows==observed.linkedRows && assembled.emptyVisits==observed.emptyVisits,
          "Depth-only mixed assembly changed a linked or skipped terrain slot");
    for (const auto offset : {std::size_t(MNM_WQA_HEADER),keysAt,keysAt+entries.size()*4+MNM_WL_TICK}) {
        auto changed=assemblyRequest;
        changed[offset]^=1;
        bool refused=false;
        try {
            (void)scene::assembleTerrainQueueOrder(changed.data(),changed.size(),reference,plan,planned);
        } catch (const std::invalid_argument&) { refused=true; }
        check(refused,"Depth-only mixed assembly accepted an invalid witness");
    }
    auto forward=assemblyRequest;
    forward.erase(forward.begin()+keysAt,forward.begin()+keysAt+entries.size()*4);
    std::copy_n(MNM_WQA_FORWARD_MAGIC,8,forward.begin());
    put(forward.data()+MNM_WQA_SIZE,forward.size(),4);
    const auto forwarded=scene::assembleTerrainQueueOrder(
        forward.data(),forward.size(),reference,plan,planned);
    check(forwarded.world.drawOrder==observed.world.drawOrder &&
          forwarded.world.sortedQueue==observed.world.sortedQueue &&
          forwarded.linkedRows==observed.linkedRows && forwarded.emptyVisits==observed.emptyVisits,
          "Forward assembly changed a mixed, linked, or skipped slot");
    auto changed=forward;
    changed[keysAt+MNM_WL_TICK]^=1;
    bool refusedForward=false;
    try {
        (void)scene::assembleTerrainQueueOrder(changed.data(),changed.size(),reference,plan,planned);
    } catch (const std::invalid_argument&) { refusedForward=true; }
    check(refusedForward,"Forward assembly accepted a stale visit tick");
    unsigned refusals=0;
    for (auto offset : {std::size_t(MNM_WL_TICK),std::size_t(MNM_WL_HEADER+8),
                        MNM_WL_HEADER+visits.size()*4+8,
                        MNM_WL_HEADER+(visits.size()+sprites.size())*4+8}) {
        auto damaged=layout;
        damaged[offset]^=1;
        try { (void)scene::verifyTerrainWorldLayout(capture,damaged,id,resource); }
        catch (const std::invalid_argument&) {++refusals;}
    }
    check(refusals==4,"Layout admitted a stale identity, shifted row, wrong art, or wrong tail");
    return refusals+compactRefusals;
}

unsigned verifyWorld(const Cells& original, const scene::LiveTerrainBodyPlan& terrain,
                     const assets::ResourceId& id, const assets::VisualResource& resource) {
    auto committed = record(1, 1, original, *resource.terrainCatalog);
    const std::string label = "Forest";
    put(committed.data()+MNM_TH_LABEL_LENGTH, label.size(), 4);
    std::copy(label.begin(), label.end(), committed.begin()+MNM_TH_HEADER);
    constexpr unsigned rows = 6, bodies = 3;
    const auto lightAt = MNM_WT_HEADER+committed.size();
    const auto flagsAt = lightAt+width*height;
    const auto beforeAt = flagsAt+original.size()*2;
    const auto sortedAt = beforeAt+rows*MNM_WT_QUEUE_ROW;
    const auto tagsAt = sortedAt+rows*MNM_WT_QUEUE_ROW;
    assets::Bytes capture(tagsAt+bodies*MNM_WT_BODY_ROW+MNM_WT_TRAILER);
    std::copy_n(MNM_WT_MAGIC, 8, capture.data());
    const auto field = [&](std::size_t offset, std::uint32_t value) {
        put(capture.data()+offset, value, 4);
    };
    field(8, MNM_WT_VERSION);
    field(MNM_WT_SIZE, capture.size());
    field(MNM_WT_WORLD, 42);
    field(MNM_WT_BUILD_ID, MNM_WT_BUILD);
    field(MNM_WT_MAP_BYTES, committed.size());
    field(MNM_WT_LIGHT_BYTES, width*height);
    field(MNM_WT_FLAG_COUNT, original.size());
    field(MNM_WT_QUEUE_COUNT, rows);
    field(MNM_WT_BODY_COUNT, bodies);
    field(MNM_WT_MAP_REVISION, 19);
    field(MNM_WT_FRAME_COUNT, 5);
    const std::array<std::uint32_t,17> camera{
        0, 2, 1, 2, 0, 1, 1, 1, 64, 64, 2, 0, 0, 0, 0, 0, 1};
    for (unsigned i = 0; i < camera.size(); ++i)
        field(MNM_WT_CAMERA+i*4, camera[i]);
    field(MNM_WT_LIGHTING, 4);
    field(MNM_WT_LIGHTING+4, 4);
    field(MNM_WT_VIEWPORT+8, 512);
    field(MNM_WT_VIEWPORT+12, 256);
    field(MNM_WT_PICK+8, 1);
    field(MNM_WT_PICK+12, 5);
    field(MNM_WT_PICK+16, 45);
    std::copy(committed.begin(), committed.end(), capture.begin()+MNM_WT_HEADER);
    std::fill_n(capture.begin()+lightAt, width*height, std::uint8_t(-11));
    capture[lightAt+4] = std::uint8_t(-124);
    for (const auto& write : terrain.flags8)
        put(capture.data()+flagsAt+write.cell*2, write.after, 2);

    // Four equal keys interleave a body, child, creature and effect.
    for (unsigned i = 0; i < rows; ++i) {
        const auto row = beforeAt+i*MNM_WT_QUEUE_ROW;
        field(row, 32);
        field(row+4, i+1);
        field(row+24, i==1?33 : i==2?1 : 8);
    }
    const std::array<unsigned, bodies> slots{0,4,5};
    for (unsigned i = 0; i < bodies; ++i) {
        const auto& body = terrain.bodies[i];
        const auto row = beforeAt+slots[i]*MNM_WT_QUEUE_ROW;
        const auto tag = tagsAt+i*MNM_WT_BODY_ROW;
        field(row, body.draw.key);
        field(row+8, body.draw.anchorX);
        field(row+12, body.draw.anchorY);
        // Layer 0 uses bias 4 and palette 1. Layer 1 uses bias and palette 0.
        const auto shade = i==2 ? -8 : body.draw.shade;
        field(row+16, (std::uint32_t(i!=2)<<16) | std::uint16_t(shade));
        field(row+24, 33);
        field(tag, slots[i]);
        field(tag+4, body.cell);
        field(tag+8, body.draw.frame);
    }
    const std::array<unsigned, rows> originalSort{2,1,0,3,5,4};
    for (unsigned i = 0; i < rows; ++i)
        std::copy_n(capture.begin()+beforeAt+originalSort[i]*MNM_WT_QUEUE_ROW,
                    MNM_WT_QUEUE_ROW, capture.begin()+sortedAt+i*MNM_WT_QUEUE_ROW);
    field(capture.size()-8, 42);
    field(capture.size()-4, capture.size());

    const auto placed = scene::verifyLiveTerrainWorld(capture, id, resource);
    check(placed.world==42 && placed.mapGeneration==1 && placed.mapRevision==19 &&
          placed.bodies.size()==3 && placed.bodies[0].sortedSlot==2 &&
          placed.bodies[1].sortedSlot==5 && placed.bodies[2].sortedSlot==4 &&
          placed.bodies[0].body.palette==1 && placed.bodies[2].body.palette==0 && placed.flagWrites.size()==terrain.flags8.size(),
          "Mixed World placement lost the original ties or committed identity");
    using Owner = scene::TerrainWorldOwner;
    check(placed.owners.bodyPlan==Owner::nativePlanner &&
          placed.owners.picking==Owner::originalWorldTraversal &&
          placed.owners.callerWrites==Owner::originalWorldTraversal &&
          placed.owners.drawHistory==Owner::originalWorldVisibilityAndDraw &&
          placed.picking.submissionSlot==5 && placed.picking.depth==45,
          "World comparison took ownership of legacy outputs");

    // The live worker receives the pre-sort domain without the observed order.
    assets::Bytes request(capture.begin(),capture.begin()+sortedAt);
    request.resize(sortedAt+bodies*MNM_WQ_TAG+MNM_WT_TRAILER);
    for (unsigned i=0; i<bodies; ++i) {
        const auto row=beforeAt+slots[i]*MNM_WT_QUEUE_ROW;
        const auto tag=sortedAt+i*MNM_WQ_TAG;
        std::copy_n(capture.begin()+tagsAt+i*MNM_WT_BODY_ROW,MNM_WT_BODY_ROW,request.begin()+tag);
        put(request.data()+row+20,i+17,4);
        put(request.data()+row+28,i+33,4);
        put(request.data()+tag+12,i+33,4);
    }
    put(request.data()+MNM_WT_SIZE,request.size(),4);
    put(request.data()+request.size()-8,42,4);
    put(request.data()+request.size()-4,request.size(),4);
    const auto candidate=scene::prepareTerrainWorldOrder(request,scene::decodeLiveTerrainWorldInput(request),id,resource);
    check(candidate.drawOrder==std::vector<std::uint32_t>(originalSort.begin(),originalSort.end()),
          "Pre-sort request lost the original mixed equal-depth permutation");
    request[sortedAt+12]^=1;
    bool markerRefused=false;
    try {
        (void)scene::prepareTerrainWorldOrder(request,scene::decodeLiveTerrainWorldInput(request),id,resource);
    } catch (const std::invalid_argument&) {
        markerRefused=true;
    }
    check(markerRefused,"Pre-sort request admitted a different caller binding");

    const auto full = scene::decodeLiveTerrainWorldInput(capture);
    const auto layoutRefusals = verifyLayout(capture,beforeAt,id,resource);
    auto cached = full.map;
    for (auto& cell : cached.geometry.cells) {
        cell.flags8 ^= 0x8004;
        cell.flags10 ^= 8;
    }
    const auto changedCell=placed.bodies.front().body.cell;
    cached.geometry.cells[changedCell].definition=0;
    const auto deltaAt=MNM_WT_HEADER + width*height + original.size()*MNM_WPR_FLAG_BYTES;
    assets::Bytes compact(deltaAt+MNM_WPR_OVERRIDE_BYTES);
    std::copy_n(capture.begin(),MNM_WT_HEADER,compact.begin());
    std::copy_n(MNM_WPR_MAGIC,8,compact.begin());
    const auto compactField = [&](std::size_t offset, std::uint32_t value) {
        put(compact.data()+offset,value,4);
    };
    compactField(MNM_WT_SIZE,compact.size());
    compactField(MNM_WT_MAP_BYTES,0);
    compactField(MNM_WT_QUEUE_COUNT,0);
    compactField(MNM_WT_BODY_COUNT,0);
    compactField(MNM_WPR_GENERATION,1);
    compactField(MNM_WPR_OVERRIDES,1);
    compactField(deltaAt,changedCell);
    compactField(deltaAt+4,original[changedCell].definition);
    std::copy_n(capture.begin()+lightAt,width*height,compact.begin()+MNM_WT_HEADER);
    auto* liveFlags = compact.data()+MNM_WT_HEADER+width*height;
    for (const auto& cell : original) {
        put(liveFlags,cell.flags8,2);
        put(liveFlags+2,cell.flags10,2);
        liveFlags += MNM_WPR_FLAG_BYTES;
    }
    const auto frame = scene::decodeLiveTerrainWorldReference(compact.data(),compact.size(),cached,19);
    auto shared=compact;
    shared.erase(shared.begin()+MNM_WT_HEADER+MNM_WPR_LIGHT_REFERENCE_BYTES,
                 shared.begin()+MNM_WT_HEADER+width*height);
    std::copy_n(MNM_WPR_LIGHT_MAGIC,8,shared.begin());
    put(shared.data()+MNM_WT_SIZE,shared.size(),4);
    put(shared.data()+MNM_WT_LIGHT_BYTES,0,4);
    put(shared.data()+MNM_WPR_LIGHT_SERIAL,2,4);
    const auto published = scene::decodeLiveTerrainWorldReference(shared.data(),shared.size(),cached,19,
                                                                 capture.data()+lightAt);
    check(published.publishedLight==frame.publishedLight && published.liveFlags.size()==frame.liveFlags.size() &&
          published.liveDefinitions.size()==1 && published.liveDefinitions[0].cell==changedCell &&
          published.liveDefinitions[0].definition==original[changedCell].definition,
          "Published World light request changed the decoded inputs");
    const auto referenced = scene::planLiveTerrainWorld(cached,frame,full.frameCount,id,resource);
    check(referenced.bodies.size()==placed.bodies.size() &&
          referenced.flags8.size()==placed.flagWrites.size(), "Live flags did not replace cached flags");
    for (std::size_t i=0;i<referenced.bodies.size();++i) {
        const auto& a=referenced.bodies[i];
        const auto& b=placed.bodies[i].body;
        check(std::tie(a.cell,a.palette,a.draw.frame,a.draw.key,a.draw.anchorX,a.draw.anchorY,a.draw.shade)==
              std::tie(b.cell,b.palette,b.draw.frame,b.draw.key,b.draw.anchorX,b.draw.anchorY,b.draw.shade),
              "Referenced and full World body plans differ");
    }
    for (std::size_t i=0;i<referenced.flags8.size();++i) {
        const auto& a=referenced.flags8[i];
        const auto& b=placed.flagWrites[i];
        check(std::tie(a.cell,a.before,a.after)==std::tie(b.cell,b.before,b.after),
              "Referenced and full World flag writes differ");
    }
    for (const auto at : std::array<std::size_t,6>{MNM_WPR_GENERATION, MNM_WT_MAP_REVISION,
            MNM_WT_LIGHT_BYTES, MNM_WT_FLAG_COUNT, MNM_WPR_OVERRIDES, deltaAt+5}) {
        auto invalid=compact;
        invalid[at] ^= 1;
        try {
            scene::decodeLiveTerrainWorldReference(invalid.data(),invalid.size(),cached,19);
        } catch (const std::invalid_argument&) {
            continue;
        }
        throw std::runtime_error("Invalid revision, light or live flags admitted");
    }

    auto sparseBase = full.map;
    sparseBase.geometry.cells[changedCell].definition = 0;
    sparseBase.geometry.cells[changedCell].flags10 ^= 8;
    const unsigned other = (changedCell+1)%original.size();
    sparseBase.geometry.cells[other].flags8 ^= 0x8004;
    Cells sparseCells;
    std::copy(sparseBase.geometry.cells.begin(),sparseBase.geometry.cells.end(),sparseCells.begin());
    const auto baseline = record(1,1,sparseCells,*resource.terrainCatalog);
    const auto cellOffset = baseline.size()-MNM_TH_TRAILER-original.size()*MNM_TH_CELL;
    const auto flagOffset = MNM_WT_HEADER+width*height;
    assets::Bytes sparse(flagOffset+original.size()*MNM_WPR_FLAG_BYTES+
                         MNM_WPR_MAX_OVERRIDES*MNM_WPR_OVERRIDE_BYTES);
    std::copy_n(compact.begin(),flagOffset,sparse.begin());
    std::copy_n(MNM_WPR_SPARSE_MAGIC,8,sparse.begin());
    WorldPlanOverrides collected{};
    check(world_plan_collect_overrides(committed.data()+cellOffset, baseline.data()+cellOffset,
              original.size(), resource.terrainCatalog->records.size(), 1,
              sparse.data()+flagOffset, &collected) && collected.sparse &&
          collected.flags==2 && collected.definitions==1, "Sparse producer did not encode both flag words");
    const auto definitionOffset = flagOffset+collected.flags*MNM_WPR_SPARSE_FLAG_BYTES;
    sparse.resize(definitionOffset+MNM_WPR_OVERRIDE_BYTES);
    put(sparse.data()+8,MNM_WPR_SPARSE_VERSION,4);
    put(sparse.data()+MNM_WT_SIZE,sparse.size(),4);
    put(sparse.data()+MNM_WPR_SPARSE_FLAG_COUNT,collected.flags,4);
    const auto sparseFrame = scene::decodeLiveTerrainWorldReference(sparse.data(),sparse.size(),sparseBase,19);
    assets::Bytes sharedSparse(sparse.size()-width*height+MNM_WPR_LIGHT_REFERENCE_BYTES);
    std::copy_n(sparse.begin(),MNM_WT_HEADER,sharedSparse.begin());
    std::copy(sparse.begin()+flagOffset,sparse.end(),
              sharedSparse.begin()+MNM_WT_HEADER+MNM_WPR_LIGHT_REFERENCE_BYTES);
    put(sharedSparse.data()+MNM_WT_SIZE,sharedSparse.size(),4);
    put(sharedSparse.data()+MNM_WT_LIGHT_BYTES,0,4);
    put(sharedSparse.data()+MNM_WPR_LIGHT_SERIAL,8,4);
    const auto sharedSparseFrame = scene::decodeLiveTerrainWorldReference(
        sharedSparse.data(),sharedSparse.size(),sparseBase,19,capture.data()+lightAt);
    check(sharedSparseFrame.publishedLight==sparseFrame.publishedLight &&
          sharedSparseFrame.liveFlagOverrides.size()==2 &&
          sharedSparseFrame.liveFlagOverrides[0].flags==sparseFrame.liveFlagOverrides[0].flags &&
          sharedSparseFrame.liveFlagOverrides[1].flags==sparseFrame.liveFlagOverrides[1].flags &&
          sharedSparseFrame.liveDefinitions.size()==1 &&
          sharedSparseFrame.liveDefinitions[0].cell==changedCell,
          "Shared light changed the sparse terrain inputs");
    const auto sparsePlan = scene::planLiveTerrainWorld(sparseBase,sparseFrame,full.frameCount,id,resource);
    check(sparseFrame.liveFlags.empty() && sparseFrame.liveFlagOverrides.size()==2 &&
          sparsePlan.terrainRows==referenced.terrainRows &&
          sparsePlan.bodies.size()==referenced.bodies.size() &&
          sparsePlan.flags8.size()==referenced.flags8.size(), "Sparse terrain plan cardinality differs");
    for (std::size_t i=0;i<sparsePlan.bodies.size();++i) {
        const auto compare = [](const auto& row) {
            const auto& d = row.draw;
            return std::tie(row.cell,row.visit,row.terrainRow,row.palette,d.frame,d.role,d.key,
                            d.anchorX,d.anchorY,d.shade,d.kind,d.depth.x,d.depth.y,d.depth.height,d.depth.priority);
        };
        check(compare(sparsePlan.bodies[i])==compare(referenced.bodies[i]), "Sparse terrain body order differs");
    }
    for (std::size_t i=0;i<sparsePlan.flags8.size();++i) {
        const auto& a=sparsePlan.flags8[i];
        const auto& b=referenced.flags8[i];
        check(std::tie(a.cell,a.before,a.after)==std::tie(b.cell,b.before,b.after),
              "Sparse terrain flag writes differ");
    }
    const auto rejectSparse = [&](const assets::Bytes& invalid) {
        try {
            scene::decodeLiveTerrainWorldReference(invalid.data(),invalid.size(),sparseBase,19);
        } catch (const std::invalid_argument&) {
            return;
        }
        throw std::runtime_error("Invalid sparse flag request admitted");
    };
    auto invalidSparse=sparse;
    rejectSparse(sharedSparse);
    put(invalidSparse.data()+flagOffset,original.size(),4);
    rejectSparse(invalidSparse);
    invalidSparse=sparse;
    std::copy_n(invalidSparse.begin()+flagOffset,4,
                invalidSparse.begin()+flagOffset+MNM_WPR_SPARSE_FLAG_BYTES);
    rejectSparse(invalidSparse);
    invalidSparse=sparse;
    const auto& firstFlag = sparseCells[std::min(changedCell,other)];
    put(invalidSparse.data()+flagOffset+4,firstFlag.flags8,2);
    put(invalidSparse.data()+flagOffset+6,firstFlag.flags10,2);
    rejectSparse(invalidSparse);
    invalidSparse=sparse;
    put(invalidSparse.data()+8,MNM_WT_VERSION,4);
    rejectSparse(invalidSparse);

    assets::Bytes selected(original.size()*MNM_WPR_FLAG_BYTES+
                           MNM_WPR_MAX_OVERRIDES*MNM_WPR_OVERRIDE_BYTES);
    check(world_plan_collect_overrides(committed.data()+cellOffset,committed.data()+cellOffset,
              original.size(),resource.terrainCatalog->records.size(),1,selected.data(),&collected) &&
          collected.sparse && !collected.flags && !collected.definitions,
          "Unchanged map must use an empty sparse override list");
    Cells widespread=original;
    for (std::size_t i=0;i<original.size()/2;++i)
        widespread[i].flags8 ^= 0x8004;
    widespread[changedCell].definition=0;
    const auto denseBase=record(1,1,widespread,*resource.terrainCatalog);
    for (const int capable : {0,1}) {
        check(world_plan_collect_overrides(committed.data()+cellOffset,denseBase.data()+cellOffset,
                  original.size(),resource.terrainCatalog->records.size(),capable,selected.data(),&collected) &&
              !collected.sparse && !collected.flags && collected.definitions==1 &&
              std::equal(compact.begin()+flagOffset,compact.end(),selected.begin()),
              "Dense fallback changed flags or definition bytes");
    }

    const std::array<std::size_t,9> mutations{MNM_WT_WORLD, MNM_WT_MAP_REVISION,
        MNM_WT_LIGHT_BYTES, lightAt+4, flagsAt+1, sortedAt+4, tagsAt, tagsAt+8,
        MNM_WT_HEADER+MNM_TH_HEADER};
    unsigned rejected=0;
    for (const auto at : mutations) {
        auto invalid = capture;
        if (at==MNM_WT_MAP_REVISION)
            put(invalid.data()+at, 0, 4);
        else
            invalid[at] ^= at==flagsAt+1?0x80:0x08;
        try {
            scene::verifyLiveTerrainWorld(invalid, id, resource);
        } catch (const std::invalid_argument&) {
            ++rejected;
        }
    }
    check(rejected==mutations.size(), "A mixed World mismatch was admitted");
    return rejected+layoutRefusals;
}
}

static void visibilitySamples() {
    using namespace mnm::reconstruction;
    const std::vector<std::int8_t> before{-127, 127, -1, -128, 0, -127, 42, 1};
    const PublishedTerrainField world(2, 2, 3, before);
    const MinimapFog fog{true, -127};
    for (std::uint32_t z = 0; z < 3; ++z)
        for (std::uint32_t y = 0; y < 2; ++y)
            for (std::uint32_t x = 0; x < 2; ++x) {
                const auto expected = before[(z / 2) * 4 + y * 2 + x];
                if (world.at(x, y, z) != expected ||
                    fog.hidden(static_cast<std::uint8_t>(world.at(x, y, z))) != (expected == -127))
                    throw std::runtime_error("World and minimap disagreed on the published field");
            }
    for (unsigned i = 0; i < 256; ++i) {
        const auto byte = static_cast<std::uint8_t>(i);
        if (fog.hidden(byte) != (i == 129) || MinimapFog{true, 129}.hidden(byte) ||
            MinimapFog{false, -127}.hidden(byte))
            throw std::runtime_error("Incorrect signed or disabled fog predicate");
    }
    const std::vector<std::int8_t> reloaded(8, -1);
    const PublishedTerrainField replacement(2, 2, 3, reloaded);
    if (fog.hidden(static_cast<std::uint8_t>(replacement.at(0, 0, 0))) ||
        !fog.hidden(static_cast<std::uint8_t>(world.at(0, 0, 0))))
        throw std::runtime_error("Same-size replacement reused the prior visibility");
}

int main() try {
    check(world_plan_wait_budget(1010, 1000, 50) == 25, "Planner wait exceeded its cap");
    check(world_plan_wait_budget(1038, 1000, 50) == 8, "Planner ignored remaining update time");
    check(world_plan_wait_budget(1046, 1000, 50) == 0, "Planner spent time reserved for original drawing");
    check(world_plan_wait_budget(1060, 1000, 50) == 0, "Planner waited on an overdue update");
    check(world_plan_wait_budget(34, 0xfffffff4u, 50) == 0, "Unexpected DWORD wrapping deadline");
    check(world_plan_wait_budget(26, 0xfffffff4u, 50) == 8, "Planner mishandled DWORD clock wrap");
    check(world_plan_wait_budget(1020, 1000, 33) == 0, "Planner admitted an unsupported pacing period");

    visibilitySamples();
    using namespace mnm;
    const assets::ResourceId terrainId{assets::ResourceKind::terrain, "forest"};
    assets::VisualResource resource;
    resource.revision = 7;
    resource.terrainCatalog = catalog();
    assets::Sprite sprite;
    sprite.storage = assets::SpriteStorage::indexed8;
    sprite.frames.resize(5);
    resource.image = std::move(sprite);

    Cells original;
    for (auto& cell : original)
        cell = {1, {0xffff, 0xffff, 0xffff}, 0, 0x4000};
    original[0].flags10 = original[4].flags10 = original[16].flags10 = 0;
    original[1].definition = 2;
    original[1].flags10 = 8;
    original[4].definition = 3;
    scene::LiveTerrainCache cache;
    cache.apply(record(1, 1, original, *resource.terrainCatalog));
    const auto committed = cache.current();

    scene::LiveTerrainFrame frame;
    frame.generation = 1;
    frame.worldGeneration = 42;
    frame.assetRevision = 7;
    frame.camera.span = 2;
    frame.camera.diagonal = 1;
    frame.camera.column = frame.camera.row = 1;
    frame.camera.cutLevel = 2;
    frame.camera.f11 = frame.camera.f15 = 64;
    frame.camera.f41 = 2;
    frame.lightBias = 4;
    frame.shadeQuantum = 4;
    frame.publishedLight.assign(width*height, -11);
    frame.publishedLight[4] = -124;
    const auto plan = scene::planLiveTerrainBodies(cache, frame, terrainId, resource);
    check(plan.worldGeneration == 42 && plan.assetRevision == 7 &&
          plan.generation == 1 && plan.revision == 0 && plan.terrain.name == "forest",
          "Lost frame, map or asset identity");
    check(plan.bodies.size() == 3 && plan.terrainRows == 6 &&
          plan.bodies[0].cell == 0 && plan.bodies[0].visit == 0 &&
          plan.bodies[0].terrainRow == 0 &&
          plan.bodies[1].cell == 4 && plan.bodies[1].visit == 2 &&
          plan.bodies[1].terrainRow == 3 &&
          plan.bodies[2].cell == 16 && plan.bodies[2].terrainRow == 4,
          "Ordinary body order did not retain the skipped child and linked rows");
    const auto& first = plan.bodies[0].draw;
    check(first.frame == 1 && first.anchorX == 64 && first.anchorY == 64 &&
          first.key == 32 && first.shade == -12 && first.kind == 33 &&
          plan.bodies[1].draw.frame == 0 && plan.bodies[1].draw.shade == -127 &&
          plan.bodies[2].draw.shade == -12 && plan.bodies[2].draw.key == 45,
          "Projected anchor, frame-zero fallback, depth or signed shade differs");
    check(plan.flags8.size() == 4 && plan.flags8[0].cell == 0 &&
          plan.flags8[0].before == 0 && plan.flags8[0].after == 0x8000 &&
          plan.flags8[1].cell == 1 && plan.flags8[1].after == 0x8004 &&
          cache.current() == committed && committed->geometry.cells[0].flags8 == 0,
          "Caller flag expectations or immutable cache changed");

    scene::LiveTerrainLayout visits;
    visits.includeVisitState=true;
    scene::planLiveTerrainBodies(*committed,frame,terrainId,resource,&visits);
    const auto& firstVisit=visits.visitState.front();
    check(visits.visits.front().cell==0 && visits.visits.front().terrainEnd==2 && firstVisit.beforeFlags8==0 &&
          firstVisit.afterFlags8==0x8000 && firstVisit.rawShade==-15 &&
          firstVisit.pickFrames[0]==1 && firstVisit.pickFrames[1]==2 && !firstVisit.pickFrames[2],
          "Visit reply lost linked frame bindings, raw shade or ordered flag writes");
    check(visits.rows.size()==6 && visits.visits.size()==visits.visitState.size() &&
          visits.visits.back().terrainEnd==visits.rows.size(),
          "Visit reply omitted terrain rows or visit state");
    auto emptyVisitFrame=frame;
    emptyVisitFrame.camera.mode=1;
    emptyVisitFrame.liveDefinitions={{0,0}};
    emptyVisitFrame.liveFlagOverrides={{0,{2,0}}};
    scene::LiveTerrainLayout emptyVisit;
    emptyVisit.includeVisitState=true;
    scene::planLiveTerrainBodies(*committed,emptyVisitFrame,terrainId,resource,&emptyVisit);
    check(emptyVisit.visits.front().cell==0 && !emptyVisit.visits.front().terrainEnd &&
          emptyVisit.visitState.front().liveLinkGate && !emptyVisit.visitState.front().playerBlocked,
          "Empty visit must defer the player gate to live cell links");
    const auto worldRefusals = verifyWorld(original, plan, terrainId, resource);

    unsigned refusals = 0;
    const auto reject = [&](const auto& request, const auto& assets) {
        try {
            scene::planLiveTerrainBodies(cache, request, terrainId, assets);
        } catch (const std::invalid_argument&) {
            ++refusals;
            return;
        }
        throw std::runtime_error("Unsupported terrain frame was admitted");
    };
    auto invalid = frame;
    invalid.worldGeneration = 0;
    reject(invalid, resource);
    invalid = frame;
    invalid.generation = 2;
    reject(invalid, resource);
    invalid = frame;
    --invalid.assetRevision;
    reject(invalid, resource);
    invalid = frame;
    invalid.publishedLight.pop_back();
    reject(invalid, resource);
    invalid = frame;
    invalid.shadeQuantum = 0;
    reject(invalid, resource);
    auto incompatible = resource;
    put(incompatible.terrainCatalog->records[1].data()+0xd0, 3, 4);
    reject(frame, incompatible);

    auto edited = original;
    edited[0].flags10 = 0x4000;
    cache.apply(record(2, 1, edited, *resource.terrainCatalog, &original));
    reject(frame, resource);
    ++frame.revision;
    ++frame.worldGeneration;
    const auto next = scene::planLiveTerrainBodies(cache, frame, terrainId, resource);
    check(next.bodies.size() == 2 && next.bodies[0].cell == 4 &&
          next.bodies[0].terrainRow == 1 && committed->geometry.cells[0].flags10 == 0,
          "Committed edit did not change the next plan independently of the prior map");

    Cells rotated;
    rotated.fill({1, {0xffff, 0xffff, 0xffff}, 0, 0});
    cache.apply(record(3, 2, rotated, *resource.terrainCatalog));
    frame.generation = 2;
    frame.revision = 0;
    frame.camera.column = frame.camera.row = 2;
    frame.camera.cutLevel = 1;
    const std::array<std::uint32_t, 4> firstCells{5, 7, 15, 13};
    for (unsigned view = 0; view < 4; ++view) {
        frame.camera.view = view;
        const auto turned = scene::planLiveTerrainBodies(cache, frame, terrainId, resource);
        check(turned.bodies.front().cell == firstCells[view] &&
              turned.bodies.front().draw.frame == view+1, "Wrong rotated start or asset frame");
    }
    frame.camera.view = 2;
    frame.camera.column = frame.camera.row = 0;
    frame.camera.diagonal = 0;
    reject(frame, resource);
    check(refusals == 8, "Missing refusal controls");
    std::cout << "{\"success\":true,\"orientations\":4,\"refusals\":8,\"revision_edit\":true,\"world_refusals\":"
              << worldRefusals << "}\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
