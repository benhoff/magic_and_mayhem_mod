#include "live_terrain_plan.hpp"
#include "mnm/terrain_handoff_v1.h"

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
}

int main() try {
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
    std::cout << "{\"success\":true,\"orientations\":4,\"refusals\":8,\"revision_edit\":true}\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
