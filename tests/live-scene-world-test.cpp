#include "live_world_player.hpp"
#include "resource-fixtures.hpp"
#include "../protocols/include/mnm/live_scene_world_v1.h"
#include "../protocols/include/mnm/published_light_v1.h"
#include "../protocols/include/mnm/terrain_handoff_ring.h"
#include <QFile>
#include <QGuiApplication>
#include <algorithm>
#include <iostream>

using namespace mnm;
using namespace resource_test;

static void publish(const std::filesystem::path& path,std::size_t extent,
                    const Bytes& bytes,std::size_t offset=0) {
    QFile file(QString::fromStdString(path.string()));
    require(file.open(QIODevice::ReadWrite) && file.resize(extent) && file.seek(offset) &&
            file.write(reinterpret_cast<const char*>(bytes.data()),bytes.size())==qint64(bytes.size()),
            "Cannot publish live scene fixture");
}
static void testSource(const std::filesystem::path& root,Bytes packet) {
    const auto channel=root/"world-continuous.bin";
    const auto ring=root/"terrain-handoff"/"channel.bin";
    const auto light=root/"published-light.bin";
    std::filesystem::create_directory(ring.parent_path());
    scene::LiveSceneWorldSource source(channel.string(),9);
    const auto extent=MNM_TH_HEADER+MNM_TH_LABEL+(32+3)*4+MNM_TH_CATALOG+32*32*3*MNM_TH_CELL+MNM_TH_TRAILER;
    Bytes map(extent);
    std::copy_n(MNM_TH_MAGIC,8,map.begin());
    word(map,8,MNM_TH_VERSION);
    word(map,MNM_TH_SIZE,extent);
    word(map,MNM_TH_SEQUENCE,7);
    word(map,MNM_TH_GENERATION,4);
    word(map,MNM_TH_KIND,MNM_TH_INITIALIZED);
    word(map,MNM_TH_WIDTH,32);
    word(map,MNM_TH_HEIGHT,32);
    word(map,MNM_TH_LAYERS,3);
    word(map,MNM_TH_DEFINITIONS,1);
    word(map,MNM_TH_LABEL_LENGTH,7);
    std::copy_n("terrain",7,map.begin()+MNM_TH_HEADER);
    const auto tables=MNM_TH_HEADER+MNM_TH_LABEL;
    for (unsigned i=0;i<32;++i) word(map,tables+i*4,i*32);
    for (unsigned i=0;i<3;++i) word(map,tables+(32+i)*4,i*1024);
    word(map,extent-8,7);
    word(map,extent-4,extent);
    Bytes ringHeader(MNM_THR_HEADER);
    std::copy_n(MNM_THR_MAGIC,8,ringHeader.begin());
    word(ringHeader,8,MNM_THR_BYTES);
    word(ringHeader,12,MNM_THR_STRIDE);
    word(ringHeader,MNM_THR_WRITTEN,7);
    word(ringHeader,MNM_THR_READ,7);
    word(ringHeader,MNM_THR_PRODUCER,MNM_THR_ACTIVE);
    word(ringHeader,MNM_THR_CONSUMER,MNM_THR_ACTIVE);
    publish(ring,MNM_THR_BYTES,ringHeader);
    publish(ring,MNM_THR_BYTES,map,MNM_THR_HEADER+2*MNM_THR_STRIDE);
    Bytes lightHeader(MNM_PL_HEADER+2048);
    std::copy_n(MNM_PL_MAGIC,8,lightHeader.begin());
    word(lightHeader,MNM_PL_SIZE*4,MNM_PL_BYTES);
    word(lightHeader,MNM_PL_SERIAL*4,2);
    word(lightHeader,MNM_PL_GENERATION*4,4);
    word(lightHeader,MNM_PL_TICK*4,11);
    word(lightHeader,MNM_PL_WIDTH*4,32);
    word(lightHeader,MNM_PL_HEIGHT*4,32);
    word(lightHeader,MNM_PL_LAYERS*4,3);
    lightHeader.back()=214;
    publish(light,MNM_PL_BYTES,lightHeader);
    word(packet,MNM_LSW_SERIAL,2);
    publish(channel.string()+MNM_LSW_SUFFIX,MNM_LSW_BYTES,packet);
    const auto captured=source.capture(3);
    require(captured && captured->terrain->revision==7 && captured->light.samples.back()==-42 &&
            !source.capture(4),"Pre-ACK capture lost map/light identity or accepted the wrong World");
    word(lightHeader,MNM_PL_SERIAL*4,4);
    publish(light,MNM_PL_BYTES,lightHeader);
    require(!source.capture(3) && captured->light.samples.back()==-42,
            "Stale light admitted or borrowed light changed after capture");
    word(ringHeader,MNM_THR_WRITTEN,8);
    word(ringHeader,MNM_THR_READ,8);
    map.assign(MNM_TH_HEADER+MNM_TH_TRAILER,0);
    std::copy_n(MNM_TH_MAGIC,8,map.begin());
    word(map,8,MNM_TH_VERSION);
    word(map,MNM_TH_SIZE,map.size());
    word(map,MNM_TH_SEQUENCE,8);
    word(map,MNM_TH_GENERATION,4);
    word(map,MNM_TH_KIND,MNM_TH_RELEASED);
    word(map,map.size()-8,8);
    word(map,map.size()-4,map.size());
    publish(ring,MNM_THR_BYTES,map,MNM_THR_HEADER+3*MNM_THR_STRIDE);
    publish(ring,MNM_THR_BYTES,ringHeader);
    require(source.mapRetired(4) && !source.mapRetired(5),"Retirement crossed the map generation");
}

int main(int argc,char** argv) try {
    QGuiApplication app(argc,argv);
    QTemporaryDir directory;
    require(directory.isValid(),"Live scene fixture directory");
    const auto root=std::filesystem::path(directory.path().toStdString());
    std::filesystem::create_directory(root/"terrain");
    const auto body=sprite(false,0xf800);
    const auto ground=sprite(false,0x07e0);
    write(root,"body.spr",body);
    write(root,"body.ani",animation());
    write(root,"alternate.spr",ground);
    write(root,"terrain/Terrain.spr",ground);
    const auto definitions=terrain();
    write(root,"terrain/Terrain.ttd",definitions);
    const auto cache=std::make_shared<scene::LiveTerrain>();
    cache->mapLabel="terrain";
    cache->generation=4;
    cache->revision=7;
    auto& map=cache->geometry;
    map.width=map.height=32;
    map.layers=3;
    map.cells.resize(32*32*3);
    for (auto& c:map.cells) c.references={0xffff,0xffff,0xffff};
    cache->catalog=std::get<assets::TerrainCatalog>(assets::decodeTerrainCatalog(definitions));

    scene::SceneManifest manifest;
    manifest.paletteModes.clear();
    manifest.visibility=false;
    manifest.assets.push_back({manifest.terrain,spr("terrain/Terrain.spr")});
    const assets::ResourceId actor{assets::ResourceKind::creature,"body"};
    const assets::ResourceId effect{assets::ResourceKind::effect,"effect"};
    auto bodyRecipe=spr();
    bodyRecipe.animation="body.ani";
    manifest.assets.push_back({actor,bodyRecipe});
    const assets::ResourceId alternate{assets::ResourceKind::creature,"alternate"};
    auto alternateRecipe=bodyRecipe;
    alternateRecipe.image="alternate.spr";
    manifest.assets.push_back({alternate,alternateRecipe});
    manifest.assets.push_back({effect,bodyRecipe});
    scene::SceneLayerSource layer;
    layer.animation.resource=alternate;
    manifest.types.push_back({game::Family::creature,10,{},1,false,{layer}});
    layer.animation.resource=effect;
    layer.channel=3;
    manifest.types.push_back({game::Family::missileEffect,5,{},1,false,{layer}});

    Bytes packet(MNM_LSW_HEADER+2*MNM_LSW_ENTITY_BYTES+MNM_LSW_EDIT_BYTES);
    std::copy_n(MNM_LSW_MAGIC,8,packet.begin());
    word(packet,8,MNM_LSW_VERSION);
    word(packet,MNM_LSW_BYTES_AT,packet.size());
    word(packet,MNM_LSW_BUILD_AT,MNM_LSW_BUILD);
    word(packet,MNM_LSW_SESSION,9);
    word(packet,MNM_LSW_WORLD,3);
    word(packet,MNM_LSW_MAP,cache->generation);
    word(packet,MNM_LSW_TERRAIN,cache->revision);
    word(packet,MNM_LSW_TICK,11);
    word(packet,MNM_LSW_LIGHT,2);
    word(packet,MNM_LSW_SURFACE,384);
    word(packet,MNM_LSW_SURFACE+4,240);
    word(packet,MNM_LSW_VIEWPORT,32);
    word(packet,MNM_LSW_VIEWPORT+4,16);
    word(packet,MNM_LSW_VIEWPORT+8,288);
    word(packet,MNM_LSW_VIEWPORT+12,272);
    word(packet,MNM_LSW_CAMERA+4,4);
    word(packet,MNM_LSW_CAMERA+8,2);
    word(packet,MNM_LSW_CAMERA+12,2);
    word(packet,MNM_LSW_CAMERA+24,10);
    word(packet,MNM_LSW_CAMERA+28,10);
    word(packet,MNM_LSW_CAMERA+32,128);
    word(packet,MNM_LSW_CAMERA+64,0xffffffffu);
    word(packet,MNM_LSW_ENTITIES,2);
    word(packet,MNM_LSW_EDITS,1);
    word(packet,MNM_LSW_TERRAIN_FRAMES,3);
    word(packet,MNM_LSW_LIGHTING+4,1);
    std::uint32_t terrainArt=2166136261u;
    for (unsigned i=0;i<3;++i) {
        const auto bytes=i<2?55u:40u;
        terrainArt=(terrainArt^bytes)*16777619u;
        terrainArt=(terrainArt^mnm_lsw_frame_hash(ground.data()+36+i*55,bytes))*16777619u;
    }
    std::uint32_t bodyArt=2166136261u;
    for (unsigned i=0;i<3;++i) {
        const auto bytes=i<2?55u:40u;
        bodyArt=(bodyArt^bytes)*16777619u;
        bodyArt=(bodyArt^mnm_lsw_frame_hash(body.data()+36+i*55,bytes))*16777619u;
    }
    word(packet,MNM_LSW_TERRAIN_ART,terrainArt);
    for (unsigned i=0;i<2;++i) {
        const auto row=MNM_LSW_HEADER+i*MNM_LSW_ENTITY_BYTES;
        word(packet,row+MNM_LSW_ENTITY_FAMILY,i);
        word(packet,row+MNM_LSW_ENTITY_SLOT,1);
        word(packet,row+MNM_LSW_ENTITY_ALLOCATION,4+i);
        word(packet,row+MNM_LSW_ENTITY_TYPE,i?5:10);
        word(packet,row+MNM_LSW_ENTITY_HEALTH,10);
        word(packet,row+MNM_LSW_ENTITY_CELL,10);
        word(packet,row+MNM_LSW_ENTITY_CELL+4,10);
        word(packet,row+MNM_LSW_ENTITY_FINE,320);
        word(packet,row+MNM_LSW_ENTITY_FINE+4,320);
        word(packet,row+MNM_LSW_ENTITY_WIDTH,1);
        word(packet,row+MNM_LSW_ENTITY_FRAME_BYTES,55);
        word(packet,row+MNM_LSW_ENTITY_ART,bodyArt);
        word(packet,row+MNM_LSW_ENTITY_FRAMES,3);
        word(packet,row+MNM_LSW_ENTITY_FRAME_HASH,mnm_lsw_frame_hash(body.data()+36,55));
    }
    word(packet,MNM_LSW_HEADER+2*MNM_LSW_ENTITY_BYTES,2);
    const auto decode=[&](std::uint64_t world) {
        return scene::decodeLiveSceneWorld(packet,9,world,cache,std::vector<std::int8_t>(2048,-42));
    };
    auto input=decode(3);
    require(input.viewport.left==0 && input.viewport.bottom==192 &&
            input.traversalViewport.left==32 && input.traversalViewport.bottom==272,
            "Traversal margins became the GPU import clip");
    testSource(root,packet);
    require(input.entities[0].identity.generation==4 && input.entities[1].identity.generation==5 &&
            input.entities[0].identity.family!=input.entities[1].identity.family,
            "Family and allocation identity were lost");
    rejected([&]{decode(4);});
    word(packet,MNM_LSW_ENTITIES,3);
    rejected([&]{decode(3);});
    word(packet,MNM_LSW_ENTITIES,2);
    const auto effectRow=MNM_LSW_HEADER+MNM_LSW_ENTITY_BYTES;
    word(packet,effectRow+MNM_LSW_ENTITY_FRAME_BYTES,0);
    word(packet,effectRow+MNM_LSW_ENTITY_FRAME_HASH,0);
    word(packet,effectRow+MNM_LSW_ENTITY_ART,0);
    word(packet,effectRow+MNM_LSW_ENTITY_FRAMES,0);
    word(packet,effectRow+MNM_LSW_ENTITY_VISUAL,MNM_LSW_DISPLAY_ABSENT);
    const auto dormant=decode(3);
    require(dormant.entities[1].display==scene::LiveSceneDisplay::absent &&
            dormant.entities[1].identity==input.entities[1].identity,
            "Absent display lost the live effect lifetime");

    render::GlBlitter gl;
    const auto legacy=gl.create({384,240,std::vector<std::uint32_t>(384*240,0x001f)},{16,{0xf800,0x07e0,0x001f}});
    const auto capture=gl.allocate(384,240,{16,{0xf800,0x07e0,0x001f}});
    scene::LiveSceneWorldPlayer player(gl,store(root),manifest);
    auto pixels=[&](const scene::LiveSceneWorldInput& source,scene::LiveScenePixelComparison* sample=nullptr) {
        gl.importGpu565(capture,player.draw(source,legacy,sample));
        return gl.read(capture).pixels;
    };
    const auto checkEntityRefusal=[&](scene::LiveSceneWorldInput candidate,
                                      scene::LiveSceneRefusalReason expected) {
        bool refused=false;
        try {
            player.draw(candidate,legacy);
        } catch (const scene::LiveSceneRefusal& error) {
            refused=error.reason==expected && error.entity.identity==candidate.entities.front().identity &&
                error.entity.type==candidate.entities.front().type && error.entity.width==candidate.entities.front().width &&
                error.entity.art==candidate.entities.front().art;
        }
        require(refused,"Live scene entity refusal lost its reason or identity");
    };
    auto candidate=input;
    candidate.entities.front().width=2;
    checkEntityRefusal(candidate,scene::LiveSceneRefusalReason::footprint);
    candidate=input;
    candidate.entities.front().type=11;
    checkEntityRefusal(candidate,scene::LiveSceneRefusalReason::missingProfile);
    candidate=input;
    ++candidate.entities.front().art;
    checkEntityRefusal(candidate,scene::LiveSceneRefusalReason::spriteCatalog);
    candidate=input;
    candidate.entities.front().display=scene::LiveSceneDisplay::unsupported;
    checkEntityRefusal(candidate,scene::LiveSceneRefusalReason::unsupportedVisual);
    scene::LiveScenePixelComparison sample;
    const auto first=pixels(input,&sample);
    require(sample.pixels==256*192 && sample.different>0 && sample.different<=sample.pixels,
            "Live SceneSession comparison did not use the World viewport");
    require(first.back()==0x001f && std::count(first.begin(),first.end(),0xf800)>0,
            "Scene viewport crop lost original outside pixels or live body");
    input.world=4;
    require(pixels(input)==first,"Paused redraw advanced a presentation clock");
    input.world=5;
    ++input.camera.column;
    const auto panned=pixels(input);
    require(panned!=first,"Same-tick camera redraw did not reproject");
    input.world=6;
    input.tick+=7;
    input.entities[0].identity.generation=8;
    require(pixels(input)==panned,"Skipped-tick resync did not preserve current camera");
    rejected([&]{pixels(input);});
    player.retire();
    rejected([&]{pixels(input);});
    ++input.world;
    auto newMap=std::make_shared<scene::LiveTerrain>(*cache);
    ++newMap->generation;
    input.terrain=std::move(newMap);
    require(pixels(input)==panned,"Map retirement did not admit a fresh scene");
    ++input.world;
    input.viewport={0,0,384,240};
    input.traversalViewport={32,16,416,320};
    require(pixels(input).back()!=0x001f,"Full viewport did not replace the full frame");
    ++input.world;
    input.camera.mode=1;
    auto restrict=std::make_shared<scene::LiveTerrain>(*input.terrain);
    ++restrict->generation;
    restrict->catalog.records.front()[0x84]=1;
    for (auto& cell:restrict->geometry.cells) cell.flags8=(cell.flags8&~3u)|2u;
    input.terrain=std::move(restrict);
    input.edits.clear();
    input.player=1;
    const auto masked=pixels(input);
    ++input.world;
    input.player=2;
    const auto unmasked=pixels(input);
    require(std::count(masked.begin(),masked.end(),0x07e0)==0 &&
            std::count(unmasked.begin(),unmasked.end(),0x07e0)>0,
            "The published player did not control live terrain admission");
    gl.destroy(capture);
    gl.destroy(legacy);
    std::cout<<"Live SceneSession snapshot, draw, redraw and resync passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
