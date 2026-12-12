#include "../apps/scene-session/live_world_source.hpp"
#include "../apps/scene-session/creature_cell_draw.hpp"
#include "../apps/scene-session/particle_cell_draw.hpp"
#include "../apps/scene-session/resource_manifest.hpp"
#include "../assets/save_world.hpp"
#include "../protocols/include/mnm/live_scene_world_v1.h"
#include "../protocols/include/mnm/terrain_handoff_v1.h"
#include "../protocols/include/mnm/published_light_v1.h"
#include "../reconstruction/rendering/sprite_queue.hpp"
#include "../reconstruction/rendering/terrain_traversal.hpp"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <algorithm>
#include <fstream>
#include <filesystem>
#include <cstring>
#include <iostream>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>

namespace {
using namespace mnm;
using Row = scene::LiveSceneQueueWitness::Row;

assets::Bytes readFile(const char* path, std::size_t maximum) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    const auto end = input.tellg();
    if (end < 0 || std::uint64_t(end) > maximum)
        throw std::invalid_argument(std::string("Cannot read bounded input ") + path);
    assets::Bytes bytes(static_cast<std::size_t>(end));
    if (!input.seekg(0).read(reinterpret_cast<char*>(bytes.data()), bytes.size()))
        throw std::invalid_argument(std::string("Cannot read input ") + path);
    return bytes;
}

template<class T, class Error> T checked(std::variant<T, Error> result) {
    if (const auto* error = std::get_if<Error>(&result))
        throw std::invalid_argument(error->detail);
    return std::get<T>(std::move(result));
}

std::uint16_t half(const assets::Bytes& data, std::size_t at) {
    return data.at(at) | std::uint16_t(data.at(at + 1)) << 8;
}

std::uint32_t word(const assets::Bytes& data, std::size_t at) {
    return half(data, at) | std::uint32_t(half(data, at + 2)) << 16;
}

std::uint64_t wide(const assets::Bytes& data, std::size_t at) {
    return word(data, at) | std::uint64_t(word(data, at + 4)) << 32;
}

const assets::WorldBlock& block(const assets::SavedWorld& world, const char* name) {
    const auto item = std::find_if(world.blocks.begin(), world.blocks.end(),
                                   [&](const auto& value) { return value.name == name; });
    if (item == world.blocks.end()) throw std::invalid_argument("Missing saved World block");
    return *item;
}

assets::MapAsset savedMap(const char* checkpoint) {
    const auto save = checked(assets::decodeSavedGame(checked(assets::decodePackedContainer(
        readFile(checkpoint, 32 * 1024 * 1024), {}, assets::ContainerTransform::noCdSave)).decoded));
    assets::WorldLimits limits;
    limits.records = 128 * 128 * 32;
    const auto world = checked(assets::decodeSavedWorld(save, limits));
    const auto descriptor = block(world, "descriptor").offset;
    const auto& cells = block(world, "cells");
    assets::MapAsset map{};
    map.width = word(world.raw, descriptor + 4);
    map.height = word(world.raw, descriptor + 8);
    map.layers = word(world.raw, descriptor + 12);
    if (!map.width || map.width > 128 || !map.height || map.height > 128 ||
        !map.layers || map.layers > 32 || cells.size != map.width * map.height * map.layers * 12)
        throw std::invalid_argument("Invalid saved map extent");
    for (std::size_t p = cells.offset; p < cells.offset + cells.size; p += 12) {
        map.cells.push_back({half(world.raw, p),
            {half(world.raw, p + 2), half(world.raw, p + 4), half(world.raw, p + 6)},
            half(world.raw, p + 8), half(world.raw, p + 10)});
    }
    return map;
}

QJsonArray tuple(const Row& row) { return {row[0], row[1], row[2], row[3]}; }

int coordinate(std::int64_t value) {
    if (value < std::numeric_limits<int>::min() || value > std::numeric_limits<int>::max())
        throw std::out_of_range("Draw-list coordinate outside signed range");
    return int(value);
}

struct BodyPair {
    Row body;
    std::size_t bodyOrdinal, shadowOrdinal;
    std::set<unsigned> actorSlots;
};

using VisitsByCell = std::multimap<std::array<unsigned, 3>, reconstruction::TerrainVisit>;

VisitsByCell terrainVisits(const scene::LiveSceneWorldInput& input, const assets::MapAsset& map) {
    const auto visits = reconstruction::traverseTerrain(
        map.width, map.height, map.layers, input.camera, input.traversalViewport,
        [&](unsigned x, unsigned y, unsigned z) {
            const auto& tile = map.cell(x, y, z);
            return std::array<std::uint16_t, 2>{tile.flags8, tile.flags10};
        });
    VisitsByCell byCell;
    for (const auto& visit : visits)
        byCell.emplace(std::array<unsigned, 3>{visit.column, visit.row, visit.layer}, visit);
    return byCell;
}

std::vector<BodyPair> pairBodies(const std::vector<Row>& rows, std::vector<bool>& consumed) {
    std::map<Row, std::vector<std::size_t>> shadows;
    for (std::size_t i = 0; i < rows.size(); ++i)
        if (rows[i][3] == 1) shadows[rows[i]].push_back(i);
    std::vector<BodyPair> result;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const auto& [depth, x, y, kind] = rows[i];
        if (kind != 31) continue;
        const std::int64_t shadowDepth = std::int64_t(depth) - 3, shadowY = std::int64_t(y) + 2;
        if (shadowDepth < std::numeric_limits<int>::min() || shadowY > std::numeric_limits<int>::max())
            continue;
        const auto found = shadows.find({int(shadowDepth), x, int(shadowY), 1});
        if (found == shadows.end() || found->second.empty()) continue;
        const auto shadow = found->second.back();
        found->second.pop_back();
        consumed[i] = consumed[shadow] = true;
        result.push_back({rows[i], i, shadow, {}});
    }
    return result;
}

// Read-only hypothesis for poses with zero drawing residual, no route advance
// or alternate animation view, and an ordinary body. Admission and selectors
// are absent from this capture. A match is a candidate attribution only.
QJsonArray associateActors(const scene::LiveSceneWorldInput& input, const VisitsByCell& byCell,
                           std::vector<BodyPair>& pairs) {
    QJsonArray actors;
    for (const auto& actor : input.entities) {
        if (actor.identity.family != game::Family::creature) continue;
        const auto slot = actor.identity.slot;
        const auto cell = actor.cell;
        const auto [first, last] = byCell.equal_range({unsigned(cell.x), unsigned(cell.y), unsigned(cell.z)});
        QJsonArray placements;
        for (auto at = first; at != last; ++at) {
            if (actor.display != scene::LiveSceneDisplay::frame || actor.type == 17) break;
            const auto& visit = at->second;
            const auto dx = std::int64_t(actor.fine.x) - 32 * cell.x;
            const auto dy = std::int64_t(actor.fine.y) - 32 * cell.y;
            const int front = actor.width == 2 ? 32 : 0;
            const Row candidate{
                reconstruction::spriteDepthKey({32 * cell.x + 16 + front,
                    32 * cell.y + 16 + front, 16 * cell.z, visit.priority + 6}, 0),
                coordinate(visit.anchorX + dx - dy + actor.offset.x),
                coordinate(visit.anchorY + (dx + dy) / 2 + 16 * cell.z -
                           actor.fine.z + actor.offset.y),
                31};
            placements.append(tuple(candidate));
            for (auto& pair : pairs)
                if (pair.body == candidate) pair.actorSlots.insert(slot);
        }
        actors.append(QJsonObject{{"slot", int(slot)}, {"type", int(actor.type)},
            {"owner", actor.owner}, {"visited_cell", first != last}, {"hypotheses", placements}});
    }
    return actors;
}

QJsonArray matchKnownEffects(const scene::LiveSceneWorldInput& input, const VisitsByCell& visits,
                             std::vector<bool>& consumed) {
    const auto& rows = input.reference->rows;
    std::map<Row, std::vector<std::size_t>> unmatched;
    for (std::size_t i = 0; i < rows.size(); ++i)
        if (!consumed[i] && (rows[i][3] == 4 || rows[i][3] == 31))
            unmatched[rows[i]].push_back(i);
    QJsonArray matched;
    for (const auto& effect : input.entities) {
        if (effect.identity.family != game::Family::missileEffect ||
            effect.display != scene::LiveSceneDisplay::frame ||
            (effect.type != 5 && effect.type != 19)) continue;
        const auto cell = effect.cell;
        const auto [first, last] = visits.equal_range({unsigned(cell.x), unsigned(cell.y), unsigned(cell.z)});
        for (auto at = first; at != last; ++at) {
            const auto& visit = at->second;
            const auto dx = std::int64_t(effect.fine.x) - 32 * cell.x - 16;
            const auto dy = std::int64_t(effect.fine.y) - 32 * cell.y - 16;
            const Row candidate{
                reconstruction::spriteDepthKey({effect.fine.x, effect.fine.y,
                    effect.fine.z, visit.priority + 7}, 0),
                coordinate(visit.anchorX + dx - dy + effect.offset.x),
                coordinate(visit.anchorY + (dx + dy) / 2 - (effect.fine.z & 15) + effect.offset.y),
                effect.type == 19 ? 4 : 31};
            const auto found = unmatched.find(candidate);
            if (found == unmatched.end() || found->second.empty()) continue;
            const auto ordinal = found->second.back();
            found->second.pop_back();
            consumed[ordinal] = true;
            matched.append(QJsonObject{{"ordinal", int(ordinal)}, {"row", tuple(candidate)},
                {"effect_type", int(effect.type)}, {"slot", int(effect.identity.slot)}});
        }
    }
    return matched;
}

class OwnerIconCandidates {
public:
    OwnerIconCandidates(const assets::AssetStore& store, const scene::SceneManifest& profile)
        : store_(store), profile_(profile) {}

    std::set<Row> at(const scene::LiveSceneEntity& actor, const Row& body) {
        const scene::SceneTypeProfile* match = nullptr;
        for (const auto& type : profile_.types) {
            if (type.family != actor.identity.family || type.type != actor.type ||
                (type.owner && *type.owner != std::uint32_t(actor.owner))) continue;
            if (!match || type.owner.has_value() > match->owner.has_value()) match = &type;
        }
        if (!match || match->width != actor.width || match->layers.size() != 1) return {};
        const auto& id = match->layers.front().animation.resource;
        const auto asset = std::find_if(profile_.assets.begin(), profile_.assets.end(),
            [&](const auto& item) { return item.id.kind == id.kind && item.id.name == id.name; });
        if (asset == profile_.assets.end() || !asset->recipe.animation) return {};
        const auto& path = *asset->recipe.animation;
        auto known = animations_.find(path);
        if (known == animations_.end()) {
            auto file = checked(store_.open(path));
            known = animations_.emplace(path, checked(assets::loadAnimation(*file))).first;
        }
        std::set<Row> result;
        for (const auto& record : known->second.records) {
            if (record.opcode != 0 || std::uint32_t(record.argument) != actor.frame) continue;
            const auto offset = reconstruction::spriteOffset(record, actor.width, 0);
            if (offset.x != actor.offset.x || offset.y != actor.offset.y) continue;
            const auto point = reconstruction::attachmentOffset(
                record, reconstruction::AttachmentPoint::first, actor.width, 0);
            result.insert({coordinate(std::int64_t(body[0]) + 5),
                coordinate(std::int64_t(body[1]) - offset.x + point.x),
                coordinate(std::int64_t(body[2]) - offset.y + point.y), 31});
        }
        return result;
    }
private:
    const assets::AssetStore& store_;
    const scene::SceneManifest& profile_;
    std::map<std::string, assets::Animation> animations_;
};

QJsonObject compareCellCreatures(const scene::LiveSceneWorldInput& input,
        const assets::MapAsset& map,const std::vector<BodyPair>& pairs,const std::vector<bool>& consumed) {
    scene::SceneSourceSnapshot source;
    source.creatureCells=input.creatureCells;
    source.terrainPlayer=input.player;
    source.publishedLight=input.light;
    for (const auto& entry:input.entities) {
        if (entry.identity.family!=game::Family::creature) continue;
        scene::SceneEntitySource actor;
        actor.identity=entry.identity;
        actor.type=entry.type;
        actor.owner=entry.owner;
        actor.cell=entry.cell;
        actor.fine=entry.fine;
        actor.width=entry.width;
        actor.creatureDraw=entry.creatureDraw;
        if (entry.display==scene::LiveSceneDisplay::frame) {
            actor.layers.resize(1);
            actor.layers[0].animation.fixedFrame=entry.frame;
            actor.layers[0].animation.fixedFrameOffset=entry.offset;
        }
        source.entities.push_back(std::move(actor));
    }
    const auto visits=reconstruction::traverseTerrain(
        map.width,map.height,map.layers,input.camera,input.traversalViewport,
        [&](unsigned x,unsigned y,unsigned z) {
            const auto& tile=map.cell(x,y,z);
            return std::array<std::uint16_t,2>{tile.flags8,tile.flags10};
        });
    const auto rows=scene::planCreatureCellDraws(source,map,input.terrain->catalog,visits,input.camera);
    std::map<Row,std::size_t> original,pairBodies,pairShadows,remainingAuxiliary;
    for (std::size_t i=0;i<input.reference->rows.size();++i) {
        const auto& row=input.reference->rows[i];
        ++original[row];
        if (!consumed[i] && row[3]!=33) ++remainingAuxiliary[row];
    }
    for (const auto& pair:pairs) {
        ++pairBodies[pair.body];
        ++pairShadows[input.reference->rows[pair.shadowOrdinal]];
    }
    const auto take=[](auto& remaining,const Row& row) {
        const auto at=remaining.find(row);
        if (at==remaining.end() || !at->second) return false;
        --at->second;
        return true;
    };
    int matched=0, matchedBodies=0, matchedShadows=0;
    QJsonArray planned, unmatched;
    for (const auto& row:rows) {
        if (row.ownerIconFrame) continue;
        const Row key{row.depth,row.x,row.y,row.kind};
        const QJsonObject entry{{"row",tuple(key)},{"slot",int(source.entities[row.entity].identity.slot)}};
        planned.append(entry);
        if (take(original,key)) ++matched;
        else unmatched.append(entry);
        const bool body=take(pairBodies,key), shadow=take(pairShadows,key);
        matchedBodies+=body;
        matchedShadows+=shadow;
        if (!body && !shadow) take(remainingAuxiliary,key);
    }
    QJsonObject result{{"planned",planned},{"unmatched",unmatched},{"matched_rows",matched},
        {"matched_paired_bodies",matchedBodies},{"matched_paired_shadows",matchedShadows}};
    if (input.creatureCells->ownerIcons) {
        QJsonArray icons, missing, left;
        int matchedIcons=0;
        for (const auto& row:rows) {
            if (!row.ownerIconFrame) continue;
            const Row key{row.depth,row.x,row.y,row.kind};
            const QJsonObject entry{{"row",tuple(key)},{"slot",int(source.entities[row.entity].identity.slot)},
                {"marker_frame",int(*row.ownerIconFrame)}};
            icons.append(entry);
            if (take(remainingAuxiliary,key)) ++matchedIcons;
            else missing.append(entry);
        }
        for (const auto& [tupleKey,count]:remainingAuxiliary)
            for (std::size_t i=0;i<count;++i) left.append(tuple(tupleKey));
        result["owner_icons"]=QJsonObject{{"planned",icons},{"unmatched",missing},
            {"matched_rows",matchedIcons},{"remaining_original_auxiliary",left}};
    }
    return result;
}

QJsonObject compareParticles(const scene::LiveSceneWorldInput& input,const assets::MapAsset& map) {
    const auto& particles=*input.particles;
    const auto rows=scene::planParticleCellDraws(particles,map,input.camera,input.player);
    std::map<Row,std::size_t> remaining;
    for (const auto& row:input.reference->rows)
        if (row[3]==8) ++remaining[row];
    QJsonArray planned, unmatched, originalOnly;
    int matched=0;
    for (const auto& row:rows) {
        const Row key{row.depth,row.x,row.y,8};
        const auto& particle=particles.objects[row.slot];
        const QJsonObject entry{{"slot",int(row.slot)},{"row",tuple(key)},
            {"fly",particle.raster==scene::SceneParticleRaster::fly},{"owner_visible",particle.ownerVisible},
            {"supported",particle.raster!=scene::SceneParticleRaster::unsupported}};
        planned.append(entry);
        const auto at=remaining.find(key);
        if (at==remaining.end() || !at->second) unmatched.append(entry);
        else {--at->second; ++matched;}
    }
    for (const auto& [key,count]:remaining)
        for (std::size_t i=0;i<count;++i) originalOnly.append(tuple(key));
    return {{"planned",planned},{"unmatched",unmatched},{"matching_rows",matched},
        {"remaining_original",originalOnly}};
}

QJsonObject analyze(const scene::LiveTerrain& savedTerrain,
                    OwnerIconCandidates& iconCandidates, const char* capture) {
    const auto packet = readFile(capture, MNM_LSW_SHADOW_CLIP_WITNESS_BYTES);
    const auto version = word(packet,8), revision = word(packet,MNM_LSW_TERRAIN);
    const auto world=wide(packet,MNM_LSW_WORLD);
    const auto directory=std::filesystem::path(capture).parent_path();
    const bool ownerIcons=version==MNM_LSW_OWNER_ICON_SHADOW_VERSION ||
        version==MNM_LSW_PARTICLE_SHADOW_VERSION || version==MNM_LSW_MIXED_SHADOW_VERSION ||
        version==MNM_LSW_SHADOW_CLIP_WITNESS_VERSION;
    std::shared_ptr<const scene::LiveTerrain> terrain;
    if (ownerIcons || version==MNM_LSW_CELL_CREATURE_SHADOW_VERSION) {
        const auto record = directory /
            ("terrain-" + std::to_string(revision) + ".bin");
        terrain = scene::LiveTerrainCache::readPublished(
            readFile(record.c_str(), MNM_TH_MAX_BYTES), revision);
    } else {
        auto checkpoint = std::make_shared<scene::LiveTerrain>(savedTerrain);
        checkpoint->generation = word(packet, MNM_LSW_MAP);
        checkpoint->revision = revision;
        terrain = std::move(checkpoint);
    }
    const auto& grid=terrain->geometry;
    std::vector<std::int8_t> light(grid.width*grid.height*((grid.layers+1)/2));
    if (ownerIcons) {
        const auto path=directory/("light-"+std::to_string(world)+".bin");
        const auto bytes=readFile(path.c_str(),MNM_PL_BYTES);
        const auto read=[&](unsigned ordinal) {return word(bytes,ordinal*4);};
        if (bytes.size()!=MNM_PL_HEADER+light.size() || std::memcmp(bytes.data(),MNM_PL_MAGIC,8) ||
            read(MNM_PL_SIZE)!=MNM_PL_BYTES || read(MNM_PL_SERIAL)!=word(packet,MNM_LSW_LIGHT) ||
            read(MNM_PL_GENERATION)!=terrain->generation || read(MNM_PL_TICK)!=word(packet,MNM_LSW_TICK) ||
            read(MNM_PL_WIDTH)!=grid.width || read(MNM_PL_HEIGHT)!=grid.height || read(MNM_PL_LAYERS)!=grid.layers)
            throw std::invalid_argument("Owner icon replay requires the committed light from that World");
        std::memcpy(light.data(),bytes.data()+MNM_PL_HEADER,light.size());
    }
    const auto input = scene::decodeLiveSceneWorld(packet,wide(packet,MNM_LSW_SESSION),world,
        terrain,std::move(light));
    if (!input.reference) throw std::invalid_argument("A consumer witness is required");
    auto map = terrain->geometry;
    for (const auto& edit : input.edits) {
        auto& cell = map.cells.at(edit.cell);
        cell.definition = std::uint16_t(edit.definition);
        cell.flags8 = std::uint16_t(edit.flags);
        cell.flags10 = std::uint16_t(edit.flags >> 16);
        if (edit.occupant) cell.references[1]=*edit.occupant;
    }
    const auto& rows = input.reference->rows;
    const auto visits = terrainVisits(input, map);
    std::vector<bool> consumed(rows.size());
    const auto effects = matchKnownEffects(input, visits, consumed);
    auto pairs = pairBodies(rows, consumed);
    const auto actors = associateActors(input, visits, pairs);
    QJsonArray paired, remaining;
    std::map<Row, std::vector<unsigned>> iconSlots;
    std::size_t unique = 0;
    for (const auto& pair : pairs) {
        QJsonArray slots;
        for (unsigned slot : pair.actorSlots) {
            slots.append(int(slot));
            const auto actor = std::find_if(input.entities.begin(), input.entities.end(), [&](const auto& entity) {
                return entity.identity.family == game::Family::creature && entity.identity.slot == slot;
            });
            if (actor == input.entities.end()) throw std::logic_error("Actor hypothesis lost its source");
            for (const auto& placement : iconCandidates.at(*actor, pair.body))
                iconSlots[placement].push_back(slot);
        }
        unique += slots.size() == 1;
        paired.append(QJsonObject{{"body", tuple(pair.body)}, {"body_ordinal", int(pair.bodyOrdinal)},
            {"shadow_ordinal", int(pair.shadowOrdinal)}, {"actor_slot_candidates", slots}});
    }
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const auto& row = rows[i];
        if (consumed[i] || row[3] == 33) continue;
        QJsonArray peers;
        QJsonArray slots;
        if (row[3] == 31) {
            // The ordinary owner marker is at body priority + 5. Other
            // producers can coincide at the same depth; retain every peer.
            for (const auto& pair : pairs)
                if (std::int64_t(pair.body[0]) + 5 == row[0])
                    peers.append(int(pair.bodyOrdinal));
            if (const auto found = iconSlots.find(row); found != iconSlots.end())
                for (unsigned slot : found->second) slots.append(int(slot));
        }
        remaining.append(QJsonObject{{"row", tuple(row)}, {"ordinal", int(i)},
            {"body_ordinals_at_depth_minus_five", peers}, {"owner_icon_slot_candidates", slots}});
    }
    QJsonObject result{{"world", QString::number(input.world)}, {"tick", int(input.tick)},
        {"queue_count", int(rows.size())}, {"unique_actor_candidates", int(unique)},
        {"actors", actors}, {"paired_rows", paired}, {"known_effect_rows", effects},
        {"unpaired_nonterrain_rows", remaining}};
    if (input.creatureCells) result["snapshot_creatures"]=compareCellCreatures(input,map,pairs,consumed);
    if (input.particles) result["snapshot_particles"]=compareParticles(input,map);
    if (const auto& presort=input.reference->presort) {
        std::vector<reconstruction::SpriteQueueEntry> order;
        order.reserve(presort->size());
        for (std::uint32_t i=0;i<presort->size();++i) order.push_back({(*presort)[i][0],i});
        reconstruction::sortSpriteQueue(order);
        int differences=0;
        for (std::size_t i=0;i<rows.size();++i)
            differences+=rows[i]!=(*presort)[order[i].payload];
        result["original_presort_rows"]=int(presort->size());
        result["sort_to_consumer_differences"]=differences;
    }
    return result;
}
}

int main(int argc, char** argv) try {
    if (argc < 5)
        throw std::invalid_argument("usage: analyze-forest-draw-list asset-root profile checkpoint witness...");
    const auto store = checked(assets::AssetStore::create(argv[1]));
    const auto profile = scene::decodeSceneManifest(readFile(argv[2], 1024 * 1024), store);
    OwnerIconCandidates icons(store, profile);
    auto terrain = std::make_shared<scene::LiveTerrain>();
    terrain->geometry = savedMap(argv[3]);
    terrain->mapLabel = "Realms/Celtic/Forest";
    auto catalog = checked(store.open(terrain->mapLabel + "/Terrain.ttd"));
    terrain->catalog = checked(assets::loadTerrainCatalog(*catalog));
    QJsonArray worlds;
    for (int i = 4; i < argc; ++i) worlds.append(analyze(*terrain, icons, argv[i]));
    std::cout << QJsonDocument(QJsonObject{
        {"map", QJsonArray{int(terrain->geometry.width), int(terrain->geometry.height), int(terrain->geometry.layers)}},
        {"worlds", worlds}}).toJson(QJsonDocument::Compact).constData() << '\n';
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
