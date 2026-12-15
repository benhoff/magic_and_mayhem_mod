#include "live_world_player.hpp"
#include "../apps/scene-session/creature_cell_draw.hpp"
#include "../apps/scene-session/particle_cell_draw.hpp"
#include "resource-fixtures.hpp"
#include "../apps/qt-shell/resident_live_scene.hpp"
#include "../compat/legacy/canvas_world.hpp"
#include "../compat/legacy/world_raster_batch.hpp"
#include "../compat/legacy/world_rolling_handoff.hpp"
#include "../compat/legacy/world_rolling_packet.hpp"
#include "../compat/legacy/world_rolling_session.hpp"
#include "../protocols/include/mnm/canvas_producers_v3.h"
#include "../protocols/include/mnm/live_scene_world_v1.h"
#include "../protocols/include/mnm/world_raster_batch_v3.h"
#include "../protocols/include/mnm/published_light_v1.h"
#include "../protocols/include/mnm/terrain_handoff_ring.h"
#include "../reconstruction/rendering/sprite_queue.hpp"
#include "../reconstruction/rendering/vertical_bar.h"
#include "../runtime/terrain-handoff/live_scene_terrain_deltas.h"
#include <QFile>
#include <QGuiApplication>
#include <QJsonArray>
#include <algorithm>
#include <iostream>

using namespace mnm;
using namespace resource_test;

static void testParticleCellDraws() {
    assets::MapAsset map;
    map.width=map.height=8;
    map.layers=2;
    map.cells.resize(128);
    map.cells[1].flags8=3;
    scene::SceneParticles particles{};
    particles.clip={39,0,80,60};
    particles.objects={
        {{0,0,0},4,4,scene::SceneParticleRaster::fly,true},
        {{32,0,0},4,4,scene::SceneParticleRaster::fly,true},
        {{255,0,0},4,4,scene::SceneParticleRaster::silent,false},
        {{80,0,16},4,4,scene::SceneParticleRaster::fly,true}};
    reconstruction::TerrainCamera camera;
    camera.f11=0;
    camera.f41=0;
    camera.f51=80;
    camera.f55=60;
    camera.diagonal=1;
    const auto rows=scene::planParticleCellDraws(particles,map,camera,2);
    require(rows.size()==2 && rows[0].slot==2 && rows[0].x==39 && rows[0].y==14 &&
        rows[0].depth==512 && rows[1].slot==0 && rows[1].x==40 && rows[1].y==14 &&
        rows[1].depth==544,"World particles lost reverse slot order, wrap, clip or visibility");
}

static void testCreatureCellDraws() {
    assets::MapAsset map;
    map.width=map.height=8;
    map.layers=4;
    map.cells.resize(256);
    assets::TerrainCatalog catalog;
    catalog.records.resize(2);
    catalog.records[1][0x94]=3;
    catalog.records[1][0xb0]=8;
    const std::size_t cell=2*64+2*8+7;
    map.cells[cell-64].definition=1;
    map.cells[cell].flags10=0x2001;
    map.cells[cell].references[1]=1;
    scene::SceneSourceSnapshot state;
    state.terrainPlayer=2;
    state.publishedLight=scene::ScenePublishedLight{std::vector<std::int8_t>(128,-31),0,4,false};
    state.creatureCells=scene::SceneCreatureCells{2,1,-20,true,{2,3}};
    scene::SceneEntitySource actor;
    actor.identity={game::Family::creature,1,1};
    actor.owner=2;
    actor.cell={7,2,2};
    actor.fine={226,67,33};
    actor.layers.resize(1);
    actor.layers[0].animation.fixedFrame=0;
    actor.layers[0].animation.fixedFrameOffset=reconstruction::AnimationOffset{-3,-4};
    actor.creatureDraw.emplace();
    actor.creatureDraw->visible=false;
    actor.creatureDraw->residual={1,2};
    actor.creatureDraw->route=game::Point{0,2,3};
    actor.creatureDraw->facing=2;
    actor.creatureDraw->shadowKind=1;
    actor.creatureDraw->shadowBelow=true;
    state.entities.push_back(actor);
    actor.identity.slot=2;
    actor.owner=1;
    actor.creatureDraw->route.reset();
    actor.creatureDraw->visible=false;
    state.entities.push_back(actor);
    actor.identity.slot=3;
    actor.creatureDraw->visible=true;
    actor.width=2;
    state.entities.push_back(actor);
    reconstruction::TerrainCamera camera;
    camera.mode=1;
    camera.cutLevel=4;
    const std::vector<reconstruction::TerrainVisit> visits{{7,2,2,100,120,256,unsigned(cell)}};
    const auto rows=scene::planCreatureCellDraws(state,map,catalog,visits,camera);
    require(rows.size()==4 && rows[0].entity==0 && rows[0].kind==31 &&
        rows[0].x==63 && rows[0].y==103 && rows[0].depth==397 && rows[0].shade==-20 &&
        rows[1].kind==1 && rows[1].y==119 && rows[1].depth==394 &&
        rows[2].entity==2 && rows[2].x==127 && rows[2].y==103 && rows[2].depth==415 &&
        rows[3].kind==1 && rows[3].y==119 && rows[3].depth==412,
        "Creature cell admission, route wrap, secondary order or shadow placement");
    state.shadowClipLayer=3;
    const auto clippedRows=scene::planCreatureCellDraws(state,map,catalog,visits,camera);
    require(clippedRows[0].rasterClipOffset==-15 && clippedRows[0].allowTwoPass &&
        clippedRows[1].rasterClipOffset==-15 && !clippedRows[1].allowTwoPass,
        "Body two-pass split and projected shadow did not preserve negative clip-layer offset");
    state.shadowClipLayer=1;
    const auto clippedBodies=scene::planCreatureCellDraws(state,map,catalog,visits,camera);
    require(clippedBodies[0].rasterClipOffset==17 && clippedBodies[1].rasterClipOffset==17,
        "Ordinary body and projected shadow did not share the recovered lower clip marker");
    auto& style=*state.entities.front().creatureDraw;
    style.secondaryKinds={-1,17};
    const auto gap=scene::planCreatureCellDraws(state,map,catalog,visits,camera);
    require(gap.size()==5 && gap[1].kind==17 && gap[1].depth==399 &&
        gap[1].rasterClipOffset==17 && gap[2].kind==1,
        "Missing first secondary printer must preserve the second priority");
    style.secondaryKinds={20,17};
    style.pointerHit=true;
    const auto waves=scene::planCreatureCellDraws(state,map,catalog,visits,camera);
    require(waves.size()==6 && waves[1].kind==20 && waves[1].depth==398 &&
        waves[2].kind==17 && waves[2].depth==399 && waves[1].x==63 && waves[2].y==103 &&
        waves[0].shade==12 && waves[1].shade==-20 && waves[2].shade==-20,
        "Secondary printer ordering, body anchor or picker isolation");
    style.secondaryKinds={23,-1};
    const auto rowWave=scene::planCreatureCellDraws(state,map,catalog,visits,camera);
    require(rowWave.size()==5 && rowWave[1].kind==23,"Secondary destination-row wave printer 23 must be admitted");
    style.secondaryKinds={35,-1};
    rejected([&]{scene::planCreatureCellDraws(state,map,catalog,visits,camera);});
    style.secondaryKinds={8,-1};
    rejected([&]{scene::planCreatureCellDraws(state,map,catalog,visits,camera);});
    style.secondaryKinds={9,-1};
    rejected([&]{scene::planCreatureCellDraws(state,map,catalog,visits,camera);});
    style.secondaryKinds={-1,-1};
    style.pointerHit=false;
    state.shadowClipLayer.reset();
    auto& secondary=*state.entities[2].creatureDraw;
    state.creatureCells->ownerIcons=scene::SceneOwnerIconRules{1,38,-31,false};
    for (auto& entity:state.entities)
        entity.creatureDraw->ownerIcon=scene::SceneOwnerIconState{{5,8},2,false,false};
    const auto iconRows=scene::planCreatureCellDraws(state,map,catalog,visits,camera);
    require(iconRows.size()==5 && iconRows.back().ownerIconFrame==28 &&
        iconRows.back().x==135 && iconRows.back().y==115 && iconRows.back().depth==421,
        "Owner icon did not use the wide ANI attachment and full cell priority");
    secondary.pointerHit=true;
    const auto hitRows=scene::planCreatureCellDraws(state,map,catalog,visits,camera);
    require(hitRows.size()==5 && hitRows[2].shade==4 && hitRows[2].depth==iconRows[2].depth &&
            hitRows[0].shade==iconRows[0].shade && hitRows[3].shade==iconRows[3].shade &&
            hitRows[4].shade==iconRows[4].shade,
            "Pointer hit must brighten only the quantized body");
    secondary.shadeBias=150;
    require(scene::planCreatureCellDraws(state,map,catalog,visits,camera)[2].shade==127,
            "Pointer hit exceeded maximum body shade");
    secondary.shadeBias=0;
    secondary.pointerHit=false;
    state.entities.front().creatureDraw->pointerHit=true;
    require(scene::planCreatureCellDraws(state,map,catalog,visits,camera)[0].shade==12,
            "Own creature lost its pointer highlight");
    state.entities.front().creatureDraw->pointerHit=false;
    state.creatureCells->ownerIcons->shadeFloor=-30;
    require(scene::planCreatureCellDraws(state,map,catalog,visits,camera).size()==4,
        "Dim creature should not emit an ordinary owner icon");
    secondary.ownerIcon->selected=true;
    state.creatureCells->ownerIcons->force=true;
    secondary.ownerIcon->markerSelector=300;
    auto forced=scene::planCreatureCellDraws(state,map,catalog,visits,camera);
    require(forced.size()==6 && forced.back().ownerIconFrame==0,
        "Forced owner icon missed selected actor or marker frame fallback");
    secondary.ownerIcon->actionThree=true;
    forced=scene::planCreatureCellDraws(state,map,catalog,visits,camera);
    require(forced.size()==5 && !forced.back().ownerIconFrame,
        "Action three should suppress even a forced owner icon");
    state.creatureCells->ownerIcons.reset();
    secondary.facing=6;
    secondary.combatLayer=2;
    const auto combat=scene::planCreatureCellDraws(state,map,catalog,visits,camera);
    require(combat[2].x==rows[2].x && combat[2].y==rows[2].y &&
        combat[2].depth==rows[2].depth-2 && combat[3].depth==rows[3].depth-2,
        "Width-two combat changed the anchor or missed the depth-only correction");
    map.cells[cell].flags8=3;
    require(scene::planCreatureCellDraws(state,map,catalog,visits,camera).empty(),
        "Creature cell ignored player admission");
    state.entities[0].creatureDraw->airborne=1;
    require(scene::planCreatureCellDraws(state,map,catalog,visits,camera).size()==2,
        "Airborne primary should survive player admission without its secondary");
}

static void publish(const std::filesystem::path& path,std::size_t extent,
                    const Bytes& bytes,std::size_t offset=0) {
    QFile file(QString::fromStdString(path.string()));
    require(file.open(QIODevice::ReadWrite) && file.resize(extent) && file.seek(offset) &&
            file.write(reinterpret_cast<const char*>(bytes.data()),bytes.size())==qint64(bytes.size()),
            "Cannot publish live scene fixture");
}
static void testTerrainFootprint() {
    LiveSceneTerrainFootprint footprint{6,5,4,1,1,2,3,1,0};
    Bytes cached(6*5*4*MNM_TH_CELL), live=cached, edits(36*MNM_LSW_EDIT_BYTES);
    for (unsigned cell=0;cell<6*5*4;++cell) {
        word(live,cell*MNM_TH_CELL,cell%2);
        word(live,cell*MNM_TH_CELL+8,0x01230001);
    }
    const std::vector<unsigned> expected{0,1,5,6,7,11,24,25,29,30,31,35,36,37,41,54,55,59};
    unsigned count=0;
    require(live_scene_collect_terrain_deltas(&footprint,live.data(),cached.data(),
            2,edits.data(),36,&count) && count==expected.size(),
            "View-zero sparse capture lost wrapped cells or the inclusive cut");
    for (unsigned i=0;i<count;++i) {
        const auto* row=edits.data()+i*MNM_LSW_EDIT_BYTES;
        require(mnm_thr_word(row)==expected[i] && mnm_thr_word(row+4)==expected[i]%2 &&
                mnm_thr_word(row+8)==0x01230001,"Sparse capture order or cell fields changed");
    }
    count=0;
    require(!live_scene_collect_terrain_deltas(&footprint,live.data(),cached.data(),
            2,edits.data(),17,&count) && count==0,
            "Unbounded sparse capture published a partial count");
    footprint.mode=1;
    require(live_scene_collect_terrain_deltas(&footprint,live.data(),cached.data(),
            2,edits.data(),36,&count) && count==36,
            "View-zero mode one dropped layers above the cut");
    // Full-map footprint and oversized wide-viewport span/diagonal scan all cells
    // across the grid in ascending ordinal order without rejecting small maps.
    const auto fullFp=live_scene_full_map_footprint(6,5,4,1,1);
    Bytes fullEdits(120*MNM_LSW_EDIT_BYTES);
    count=0;
    require(live_scene_collect_terrain_deltas(&fullFp,live.data(),cached.data(),
            2,fullEdits.data(),120,&count) && count==120,
            "Full-map terrain delta scan missed cells");
    for (unsigned i=0;i<count;++i) {
        require(mnm_thr_word(fullEdits.data()+i*MNM_LSW_EDIT_BYTES)==i,
                "Full-map terrain delta order not ascending");
    }
    LiveSceneTerrainFootprint wideFp{6,5,4,1,1,40,80,1,1};
    count=0;
    require(live_scene_collect_terrain_deltas(&wideFp,live.data(),cached.data(),
            2,fullEdits.data(),120,&count) && count==120,
            "Oversized wide-screen terrain delta footprint failed to clamp safely");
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

static void testResidentTerrain(render::GlBlitter& gl,const std::filesystem::path& root,
                                scene::LiveSceneWorldInput input,const scene::SceneManifest& manifest) {
    auto cache=std::make_shared<scene::LiveTerrain>(*input.terrain);
    cache->mapLabel="resident-terrain";
    cache->catalog.records.front()[0x84]=1;
    input.terrain=cache;
    input.edits.clear();
    // An actor the full-scene adapter cannot reproduce is still resident-owned.
    input.entities.front().display=scene::LiveSceneDisplay::unsupported;
    const auto ground=sprite(true);
    std::filesystem::create_directory(root/cache->mapLabel);
    write(root,cache->mapLabel+"/Terrain.spr",ground);
    auto definitions=terrain();
    definitions[16+0x84]=1;
    write(root,cache->mapLabel+"/Terrain.ttd",definitions);
    input.terrainArt=2166136261u;
    for (unsigned i=0;i<3;++i) {
        const auto size=i<2?53u:40u;
        input.terrainArt=(input.terrainArt^size)*16777619u;
        input.terrainArt=(input.terrainArt^mnm_lsw_frame_hash(ground.data()+804+i*53,size))*16777619u;
    }

    const auto terrainArt=input.terrainArt;
    const reconstruction::TerrainViewProjection projection(32,32,input.camera);
    const auto origin=projection.origin();
    const auto visits=reconstruction::traverseOwnedTerrain(32,32,3,input.camera,input.traversalViewport,
        std::vector<std::array<std::uint16_t,2>>(32*32*3));
    const auto first=std::find_if(visits.begin(),visits.end(),[](const auto& visit) {
        return visit.anchorX>=8 && visit.anchorX<300 && visit.anchorY>=8 && visit.anchorY<210;
    });
    require(first!=visits.end(),"Resident terrain fixture has no visible cell");
    {
        auto picking=manifest;
        picking.viewport=input.viewport;
        picking.camera=input.camera;
        picking.assets.front().recipe.image=cache->mapLabel+"/Terrain.spr";
        picking.assets.front().recipe.terrainCatalog=cache->mapLabel+"/Terrain.ttd";
        const std::shared_ptr<const assets::TerrainCatalog> catalog(cache,&cache->catalog);
        scene::SceneSession frozen(gl,store(root),std::move(picking),{},cache->geometry,
            scene::SceneMapInputKind::runtimeFrames,input.surface,catalog);
        frozen.setCamera(input.camera);
        scene::SceneSourceSnapshot snapshot;
        snapshot.tick=input.tick;
        snapshot.dimensions={32,32,3};
        snapshot.traversalViewport=input.traversalViewport;
        snapshot.terrainCatalog=catalog;
        snapshot.committedTerrain={cache,&cache->geometry};
        const auto before=frozen.prepare(std::move(snapshot));
        const auto hit=frozen.pickGround(before,first->anchorX,first->anchorY+1);
        require(hit.ground.has_value(),"Ordinary terrain sprite did not produce a ground pick");
        auto camera=frozen.camera();
        camera.f45+=7;
        frozen.setCamera(camera);
        rejected([&]{frozen.pickGround(before,first->anchorX,first->anchorY+1);});
        const auto after=frozen.recompose();
        const auto moved=frozen.pickGround(after,first->anchorX,first->anchorY+1);
        require(before.epoch==after.epoch && before.mapRevision==after.mapRevision &&
                (!moved.ground || moved.ground->column!=hit.ground->column ||
                 moved.ground->row!=hit.ground->row || moved.ground->layer!=hit.ground->layer),
                "Camera-only recomposition kept the old ground hit");
    }
    const auto art=std::make_shared<Bytes>(ground.begin()+857,ground.begin()+910);
    art->resize(53+512);
    (*art)[57]=0xe0;(*art)[58]=0x07;
    legacy::CanvasProducer terrainDraw{};
    terrainDraw.fields={96+53+512,1,MNM_PRODUCER_RASTER,7,0,384,240,384,
        std::uint32_t(first->anchorX),std::uint32_t(first->anchorY),2,2,380,236,0,2,
        std::uint32_t(-42),1,53+512,53,512,0,0x5003c9,0};
    terrainDraw.oneWayTerrain=legacy::OneWayTerrainPlacement{first->cell,1,
        (2u<<16)|std::uint16_t(-42),{std::uint32_t(origin[0]),std::uint32_t(origin[1])}};
    terrainDraw.ownedPayload=art;
    legacy::CanvasProducer overlay{};
    overlay.fields={98,2,MNM_PRODUCER_COLOUR_RECT,7,0,384,240,384,
        std::uint32_t(first->anchorX)+2,std::uint32_t(first->anchorY)+1,0,0,384,240,0,0,0,0,2,1,1};
    overlay.payload={0,0xf8};
    legacy::CanvasProducerStream baseline{1,{terrainDraw,overlay}};
    baseline.nativeTerrainOneWayDraws=1;
    const auto assets=store(root);
    scene::LiveSceneWorldPlayer player(gl,assets,manifest);

    auto stream=baseline;
    require(stageResidentSceneTerrain(player,input,stream,false)==1 &&
            stream.operations.front().ownedPayload==art,"Shadow changed its source stream");
    ++input.world;
    require(stageResidentSceneTerrain(player,input,stream,true)==1 &&
            stream.operations.front().ownedPayload!=art && stream.operations.front().bytes()==*art &&
            stream.operations[1].payload==overlay.payload,"Resident SceneSession batch lost the checked source or order");

    auto mismatch=baseline;
    auto wrong=terrainDraw;
    wrong.fields[1]=3;
    ++wrong.fields[8];
    mismatch.operations.push_back(wrong);
    ++mismatch.nativeTerrainOneWayDraws;
    ++input.world;
    rejected([&]{stageResidentSceneTerrain(player,input,mismatch,true);});
    require(mismatch.operations.front().ownedPayload==art,"Refused World partly replaced its terrain");

    auto compact=baseline;
    ++input.world;
    input.committedTerrainOnly=true;
    input.terrainArt=0;
    input.entities.clear();
    require(stageResidentSceneTerrain(player,input,compact,true)==1 &&
            compact.operations.front().ownedPayload==art,
            "Committed terrain data must keep the checked immutable sprite/palette lease");
    ++input.world;
    auto altered=baseline;
    auto corrupt=std::make_shared<Bytes>(*art);
    corrupt->at(51)^=1;
    altered.operations.front().ownedPayload=corrupt;
    rejected([&]{stageResidentSceneTerrain(player,input,altered,true);});
    ++input.world;
    require(stageResidentSceneTerrain(player,input,compact,true)==1,
            "A rejected placement prevented the next committed World");

    // Evaluate the same World twice. Only the observed live definition delta
    // supplies the body that the original placement names.
    auto stale=std::make_shared<scene::LiveTerrain>(*cache);
    const auto repairedDefinition=stale->catalog.records.size();
    stale->catalog.records.push_back(stale->catalog.records.front());
    stale->catalog.records.front()[0x84]=0;
    ++stale->revision;
    ++input.world;
    input.terrain=stale;
    scene::LiveSceneWorldPlayer committedPlayer(gl,assets,manifest);
    rejected([&]{stageResidentSceneTerrain(committedPlayer,input,compact,false);});
    auto repaired=input;
    repaired.committedTerrainOnly=false;
    repaired.terrainArt=terrainArt;
    repaired.edits.push_back({std::uint32_t(first->cell),std::uint32_t(repairedDefinition),0});
    require(stageResidentSceneTerrain(player,repaired,compact,false)==1 &&
            compact.operations.front().ownedPayload==art,
            "Same-World live terrain definition did not resolve the committed placement mismatch");

    auto delta=repaired;
    delta.committedTerrainOnly=true;
    delta.terrainDeltaPublication=true;
    delta.terrainArt=0;
    scene::LiveSceneWorldPlayer deltaPlayer(gl,assets,manifest);
    require(stageResidentSceneTerrain(deltaPlayer,delta,compact,true)==1 &&
            compact.operations.front().ownedPayload==art &&
            compact.operations.front().fields==terrainDraw.fields &&
            compact.operations[1].fields==overlay.fields,
            "Sparse committed delta changed the canonical draw descriptors or mixed order");
    auto repeated=baseline;
    auto duplicate=terrainDraw;
    duplicate.fields[1]=3;
    repeated.operations.push_back(duplicate);
    ++repeated.nativeTerrainOneWayDraws;
    ++delta.world;
    rejected([&]{stageResidentSceneTerrain(deltaPlayer,delta,repeated,true);});
    require(repeated.operations.front().fields==terrainDraw.fields &&
            repeated.operations.front().ownedPayload==art &&
            repeated.operations.back().fields==duplicate.fields,
            "A late duplicate placement changed a refused compact World");
    ++delta.world;
    delta.edits.clear();
    rejected([&]{stageResidentSceneTerrain(deltaPlayer,delta,compact,false);});

    const auto render=[&](const auto& batch) {
        const auto target=gl.create({384,240,std::vector<std::uint32_t>(384*240,0x001f)},
                                    {16,{0xf800,0x07e0,0x001f}});
        {
            legacy::CanvasWorld world(gl,assets);
            legacy::CanvasProducer entry{};
            entry.fields={96,0,MNM_PRODUCER_QUEUE_ENTRY,7,0,384,240,384};
            entry.fields[14]=1;
            world.beginResident(entry,target,1);
            for (const auto& command:batch.operations) world.append(command);
            world.completeResident();
            entry.fields[2]=MNM_PRODUCER_QUEUE_RETURN;
            world.end(entry);
        }
        const auto image=gl.read(target);
        gl.destroy(target);
        return image.pixels;
    };
    const auto reference=render(baseline);
    require(render(stream)==reference && render(compact)==reference && reference.back()==0x001f &&
            std::count(reference.begin(),reference.end(),0x07e0)>0 &&
            std::count(reference.begin(),reference.end(),0xf800)>0,
            "Resident terrain substitution changed pixels, interleaved colour or retained history");

    auto creature=*art;
    creature[57]=0;
    creature[58]=0xf8;
    legacy::CanvasProducer bodyDraw=terrainDraw;
    bodyDraw.fields[1]=2;
    bodyDraw.fields[8]=109;
    bodyDraw.fields[9]=56;
    bodyDraw.fields[14]=2;
    bodyDraw.fields[15]=6;
    bodyDraw.fields[22]=MNM_WB_QUARTER_CALL;
    bodyDraw.oneWayTerrain.reset();
    bodyDraw.ordinaryBody=legacy::OrdinaryBodyAssetReference{10,7,3};
    bodyDraw.nativeSourceCrc=1;
    bodyDraw.ownedPayload=std::make_shared<const Bytes>(creature);
    auto mixed=compact;
    mixed.operations.insert(mixed.operations.begin()+1,bodyDraw);
    mixed.operations.back().fields[1]=3;
    const auto terrainDepth=reconstruction::spriteDepthKey({
        int(first->column)*32+16,int(first->row)*32+16,int(first->layer)*16,first->priority},0);
    std::vector<reconstruction::SpriteQueueEntry> tied{{terrainDepth,0},{terrainDepth,1}};
    reconstruction::sortSpriteQueue(tied);
    require(tied[0].payload==0 && tied[1].payload==1,"Mixed tie fixture permutation changed");
    input.creaturePublication=true;
    input.creatureBodies={{2,10,7,3,
        {{game::Family::creature,0,1},{2,3,1},{67,96,19},{1,2},{100,60},{3,-2},1,terrainDepth-205},
        {105,58,terrainDepth},{4,std::uint32_t(-2)},true}};
    const auto originalMixed=mixed;
    const auto shadow=stageResidentSceneCreatures(input,mixed,false);
    require(shadow.draws==1 && shadow.terrainTies==1 &&
            mixed.operations[1].fields==bodyDraw.fields && mixed.operations[1].ownedPayload==bodyDraw.ownedPayload,
            "Creature shadow changed its interleaved draw");
    require(stageResidentSceneCreatures(input,mixed,true).draws==1 &&
            mixed.operations[0].oneWayTerrain && mixed.operations[1].ordinaryBody &&
            mixed.operations[2].fields[2]==MNM_PRODUCER_COLOUR_RECT &&
            render(mixed)==render(originalMixed) && render(mixed)!=reference,
            "Creature substitution changed pixels or mixed operation order");
    input.creatureBodies[0].reference.depth++;
    rejected([&]{stageResidentSceneCreatures(input,mixed,true);});
    input.creatureBodies[0].reference.depth--;
    mixed.operations[1].fields[9]++;
    rejected([&]{stageResidentSceneCreatures(input,mixed,true);});
    mixed.operations[1].fields[9]--;
    ++input.world;
    auto& next=input.creatureBodies[0];
    next.pose.identity.generation++;
    // Local movement and a camera anchor change are both reflected by the next draw.
    next.pose.fine.x+=2;
    next.pose.cellAnchor.x-=9;
    next.reference.x-=7;
    next.reference.y++;
    mixed.operations[1].fields[8]-=7;
    mixed.operations[1].fields[9]++;
    require(stageResidentSceneCreatures(input,mixed,true).draws==1,
            "A reused actor slot or refused body prevented the next valid publication");
}

int main(int argc,char** argv) try {
    {
        using Row=scene::LiveSceneQueueWitness::Row;
        const Row terrain{10,20,30,33}, sameAnchor{11,20,30,33}, shadow{9,20,30,1},
            hidden{10,20,30,-2};
        const auto counts=scene::compareLiveSceneQueueMembership(
            {terrain,terrain,shadow,sameAnchor},{shadow,terrain,hidden});
        const auto& ground=counts.at(33);
        require(ground.plannedRows==3 && ground.referenceRows==1 &&
            ground.matchingPlacements==1 && ground.matchingRows==1 &&
            ground.matchingOrdinals==1 && counts.at(1).matchingOrdinals==0 &&
            counts.at(1).matchingRows==1 && counts.at(1).matchingKindOrdinals==1 &&
            counts.at(-2).matchingRows==0,
            "Queue membership reused duplicates or conflated a kind or order change");
        const auto depth=scene::compareLiveSceneQueueMembership({terrain},{sameAnchor}).at(33);
        require(depth.matchingPlacements==1 && depth.matchingRows==0 && depth.matchingOrdinals==0,
            "Queue membership hid a depth change at the same anchor");
        const auto lane=scene::compareLiveSceneQueueMembership({terrain,sameAnchor},{sameAnchor,terrain}).at(33);
        require(lane.matchingRows==2 && lane.matchingKindOrdinals==0,
            "Queue membership hid order differences within a dispatch kind");
    }
    QGuiApplication app(argc,argv);
    testTerrainFootprint();
    testParticleCellDraws();
    testCreatureCellDraws();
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
    {
        auto cellPacket=packet;
        const auto edit=MNM_LSW_HEADER+2*MNM_LSW_ENTITY_BYTES;
        const auto metadata=edit+MNM_LSW_CELL_EDIT_BYTES;
        const auto actorState=metadata+MNM_LSW_CELL_CREATURE_HEADER;
        const auto witnessAt=actorState+MNM_LSW_CC_ROW_BYTES;
        cellPacket.resize(witnessAt+MNM_LSW_SHADOW_HEADER+2*MNM_LSW_SHADOW_ROW);
        word(cellPacket,8,MNM_LSW_CELL_CREATURE_SHADOW_VERSION);
        word(cellPacket,MNM_LSW_BYTES_AT,cellPacket.size());
        word(cellPacket,edit,10*32+10);
        word(cellPacket,edit+8,0x00010000);
        word(cellPacket,edit+12,1);
        word(cellPacket,metadata+4*MNM_LSW_CC_COUNT,1);
        word(cellPacket,actorState+4*MNM_LSW_CC_FLAGS,MNM_LSW_CC_COMBAT);
        word(cellPacket,actorState+4*MNM_LSW_CC_COMBAT_LAYER,0xffffffffu);
        word(cellPacket,actorState+4*MNM_LSW_CC_KIND,31);
        word(cellPacket,actorState+4*MNM_LSW_CC_SHADOW_KIND,1);
        word(cellPacket,actorState+4*MNM_LSW_CC_SLOT,1);
        word(cellPacket,witnessAt+4*MNM_LSW_SHADOW_COUNT,2);
        const auto compareAt=witnessAt+MNM_LSW_SHADOW_HEADER;
        word(cellPacket,compareAt,675);
        word(cellPacket,compareAt+4,128);
        word(cellPacket,compareAt+8,2);
        word(cellPacket,compareAt+12,1);
        word(cellPacket,compareAt+16,678);
        word(cellPacket,compareAt+20,128);
        word(cellPacket,compareAt+28,31);
        const auto decodeCell=[&] {
            return scene::decodeLiveSceneWorld(cellPacket,9,3,cache,std::vector<std::int8_t>(2048,-42));
        };
        auto enriched=decodeCell();
        require(enriched.creatureCells && enriched.edits[0].occupant==1 &&
                enriched.entities[0].creatureDraw->kind==31 &&
                enriched.entities[0].creatureDraw->combatLayer==-1 && enriched.reference->rows.size()==2,
                "Creature snapshot did not preserve source fields and separate witness");
        render::GlBlitter cellGl;
        auto store=std::get<assets::AssetStore>(assets::AssetStore::create(root.string()));
        scene::LiveSceneWorldPlayer cellPlayer(cellGl,std::move(store),manifest);
        const render::Image reference{384,240,std::vector<std::uint32_t>(384*240)};
        const auto plan=cellPlayer.compare(enriched,reference);
        require(plan.queue->creatureRows==2 && plan.queue->membership.at(1).matchingRows==1 &&
                plan.queue->membership.at(31).matchingRows==1,
                "Native SceneSession did not construct the snapshot body and shadow");
        auto icons=cellPacket;
        icons.insert(icons.begin()+witnessAt,MNM_LSW_OI_ROW_BYTES,0);
        icons.insert(icons.begin()+actorState,MNM_LSW_OI_HEADER_BYTES,0);
        const auto extra=actorState+MNM_LSW_OI_HEADER_BYTES+MNM_LSW_CC_ROW_BYTES;
        const auto iconWitness=extra+MNM_LSW_OI_ROW_BYTES;
        icons.resize(icons.size()+MNM_LSW_SHADOW_ROW);
        word(icons,8,MNM_LSW_OWNER_ICON_SHADOW_VERSION);
        word(icons,MNM_LSW_BYTES_AT,icons.size());
        word(icons,actorState+4*MNM_LSW_OI_ART,bodyArt);
        word(icons,actorState+4*MNM_LSW_OI_FRAMES,3);
        word(icons,actorState+4*MNM_LSW_OI_FORCE,1);
        word(icons,extra+4*MNM_LSW_OI_ATTACH_X,std::uint32_t(-4));
        word(icons,extra+4*MNM_LSW_OI_ATTACH_Y,8);
        word(icons,iconWitness+4*MNM_LSW_SHADOW_COUNT,3);
        const auto last=iconWitness+MNM_LSW_SHADOW_HEADER+2*MNM_LSW_SHADOW_ROW;
        word(icons,last,683);
        word(icons,last+4,124);
        word(icons,last+8,8);
        word(icons,last+12,31);
        const auto decodeIcons=[&] {
            return scene::decodeLiveSceneWorld(icons,9,3,cache,std::vector<std::int8_t>(2048,-42));
        };
        auto iconManifest=manifest;
        iconManifest.assets.push_back({{assets::ResourceKind::ui,"owner-markers"},spr()});
        auto iconStore=std::get<assets::AssetStore>(assets::AssetStore::create(root.string()));
        scene::LiveSceneWorldPlayer iconPlayer(cellGl,std::move(iconStore),std::move(iconManifest));
        const auto compared=iconPlayer.compare(decodeIcons(),reference);
        require(compared.queue->ownerIconRows==1 && compared.queue->creatureRows==3 &&
                compared.queue->membership.at(31).matchingRows==2,
                "Owner icon wire state did not produce a distinct native draw");
        auto particles=icons;
        constexpr auto particleBytes=MNM_LSW_PT_HEADER_BYTES+MNM_LSW_PT_RNG_BYTES+2*MNM_LSW_PT_ROW_BYTES;
        particles.insert(particles.begin()+iconWitness,particleBytes,0);
        particles.resize(particles.size()+2*MNM_LSW_SHADOW_ROW);
        const auto particleWitness=iconWitness+particleBytes;
        const auto object=iconWitness+MNM_LSW_PT_HEADER_BYTES+MNM_LSW_PT_RNG_BYTES;
        word(particles,8,MNM_LSW_PARTICLE_SHADOW_VERSION);
        word(particles,MNM_LSW_BYTES_AT,particles.size());
        word(particles,iconWitness+4*MNM_LSW_PT_COUNT,2);
        word(particles,iconWitness+4*MNM_LSW_PT_RIGHT,256);
        word(particles,iconWitness+4*MNM_LSW_PT_BOTTOM,192);
        word(particles,iconWitness+4*MNM_LSW_PT_FLY_ART,bodyArt);
        word(particles,iconWitness+4*MNM_LSW_PT_FLY_FRAMES,3);
        word(particles,iconWitness+4*MNM_LSW_PT_RNG_SECOND,103);
        for (unsigned i=0;i<2;++i) {
            const auto state=object+i*MNM_LSW_PT_ROW_BYTES;
            word(particles,state+4*MNM_LSW_PT_X,336);
            word(particles,state+4*MNM_LSW_PT_Y,336);
            word(particles,state+4*MNM_LSW_PT_WIDTH,4);
            word(particles,state+4*MNM_LSW_PT_HEIGHT,4);
            word(particles,state+4*MNM_LSW_PT_RASTER,i?MNM_LSW_PT_SILENT:MNM_LSW_PT_FLY);
            word(particles,state+4*MNM_LSW_PT_VISIBLE,i?0:1);
            const auto row=particleWitness+MNM_LSW_SHADOW_HEADER+(3+i)*MNM_LSW_SHADOW_ROW;
            word(particles,row,672);
            word(particles,row+4,128);
            word(particles,row+12,8);
        }
        word(particles,particleWitness+4*MNM_LSW_SHADOW_COUNT,5);
        const auto decodeParticles=[&] {
            return scene::decodeLiveSceneWorld(particles,9,3,cache,std::vector<std::int8_t>(2048,-42));
        };
        auto particleManifest=manifest;
        particleManifest.assets.push_back({{assets::ResourceKind::ui,"owner-markers"},spr()});
        particleManifest.assets.push_back({{assets::ResourceKind::ui,"fly-particles"},spr()});
        auto particleStore=std::get<assets::AssetStore>(assets::AssetStore::create(root.string()));
        scene::LiveSceneWorldPlayer particlePlayer(cellGl,std::move(particleStore),std::move(particleManifest));
        const auto comparedParticles=particlePlayer.compare(decodeParticles(),reference);
        require(comparedParticles.queue->membership.at(8).matchingRows==2 &&
                comparedParticles.queue->ownerIconRows==1,
                "World fly and zero-raster particle did not preserve both kind-8 queue rows");
        auto mixed=particles;
        mixed.insert(mixed.begin()+particleWitness,4,0);
        const auto consumerEnd=mixed.size();
        mixed.resize(consumerEnd+5*MNM_LSW_SHADOW_ROW);
        word(mixed,8,MNM_LSW_MIXED_SHADOW_VERSION);
        word(mixed,MNM_LSW_BYTES_AT,mixed.size());
        word(mixed,consumerEnd,0xdead);
        const auto decodeMixed=[&] {
            return scene::decodeLiveSceneWorld(mixed,9,3,cache,std::vector<std::int8_t>(2048,-42));
        };
        auto ordered=decodeMixed();
        require(ordered.mixedCellOrder && ordered.entities[1].effectCellOrder==0 &&
                ordered.reference->rows[0][0]==675 && ordered.reference->presort->at(0)[0]==0xdead,
                "Mixed wire did not keep linked effects and independent queue witnesses");
        ++ordered.world;
        const auto comparedMixed=particlePlayer.compare(ordered,reference);
        require(comparedMixed.queue->presort && comparedMixed.queue->presort->firstDifference==0 &&
                comparedMixed.queue->presort->referenceRows==5 &&
                comparedMixed.queue->presort->referenceRow->at(0)==0xdead,
                "Mixed comparison did not check the independent pre-sort ordinals");
        auto clipPacket=mixed;
        clipPacket.insert(clipPacket.begin()+particleWitness+4,4,0);
        word(clipPacket,8,MNM_LSW_SHADOW_CLIP_WITNESS_VERSION);
        word(clipPacket,MNM_LSW_BYTES_AT,clipPacket.size());
        const auto decodeClip=[&] {
            return scene::decodeLiveSceneWorld(clipPacket,9,3,cache,std::vector<std::int8_t>(2048,-42));
        };
        auto clipped=decodeClip();
        require(clipped.shadowClipLayer==0 && clipped.reference->rows[0][0]==675 &&
                clipped.reference->presort->at(0)[0]==0xdead,
                "Shadow clip source did not preserve the queue witness boundaries");
        auto presentation=clipPacket;
        presentation.resize(particleWitness+8);
        word(presentation,8,MNM_LSW_SHADOW_CLIP_VERSION);
        word(presentation,MNM_LSW_BYTES_AT,presentation.size());
        const auto decodePresentation=[&] {
            return scene::decodeLiveSceneWorld(presentation,9,3,cache,std::vector<std::int8_t>(2048,-42));
        };
        const auto snapshot=decodePresentation();
        require(snapshot.mixedCellOrder && snapshot.shadowClipLayer==0 && !snapshot.reference &&
                snapshot.creatureCells && snapshot.particles && snapshot.entities[1].effectCellOrder==0,
                "Forest presentation snapshot depends on a queue witness");
        auto colourPacket=presentation;
        constexpr auto colourBytes=MNM_LSW_PT_RASTER_ROW_BYTES-MNM_LSW_PT_ROW_BYTES;
        const auto colourRow=object+MNM_LSW_PT_RASTER_ROW_BYTES;
        colourPacket.insert(colourPacket.begin()+particleWitness,colourBytes,0);
        colourPacket.insert(colourPacket.begin()+object+MNM_LSW_PT_ROW_BYTES,colourBytes,0);
        word(colourPacket,8,MNM_LSW_PARTICLE_RASTER_VERSION);
        word(colourPacket,MNM_LSW_BYTES_AT,colourPacket.size());
        word(colourPacket,colourRow+4*MNM_LSW_PT_WIDTH,2);
        word(colourPacket,colourRow+4*MNM_LSW_PT_HEIGHT,2);
        word(colourPacket,colourRow+4*MNM_LSW_PT_RASTER,MNM_LSW_PT_COLOUR_COPY);
        word(colourPacket,colourRow+MNM_LSW_PT_ROW_BYTES,0x07e0f800);
        word(colourPacket,colourRow+MNM_LSW_PT_ROW_BYTES+4,0xffff001f);
        const auto decodeColours=[&] {
            return scene::decodeLiveSceneWorld(colourPacket,9,3,cache,std::vector<std::int8_t>(2048,-42));
        };
        auto coloured=decodeColours();
        coloured.world=++ordered.world;
        particlePlayer.compare(coloured,reference,[&](const auto& plan,const auto&,const auto&) {
            const auto colour=std::find_if(plan.queue.begin(),plan.queue.end(),[](const auto& row) {
                return row.particleSlot==1;
            });
            require(colour!=plan.queue.end() && colour->kind==8 && colour->rasterize &&
                    colour->draw.colourRectangle && colour->draw.composite.mode==render::CompositeMode::copy &&
                    colour->draw.colourRectangle->pixels.pixels==std::vector<std::uint32_t>{0xf800,0x07e0,0x001f,0xffff},
                    "World colour particle lost its ordered RGB565 plane");
        });
        word(colourPacket,colourRow+4*MNM_LSW_PT_WIDTH,3);
        rejected([&]{decodeColours();});
        word(colourPacket,colourRow+4*MNM_LSW_PT_WIDTH,1);
        rejected([&]{decodeColours();});
        word(colourPacket,colourRow+MNM_LSW_PT_ROW_BYTES+4,0);
        require(decodeColours().particles->objects[1].rasterWords[1]==0x07e0,
                "World colour particle rejected a canonical narrow plane");
        word(colourPacket,colourRow+4*MNM_LSW_PT_RASTER,MNM_LSW_PT_ADDITIVE);
        word(colourPacket,colourRow+MNM_LSW_PT_ROW_BYTES+4,0xffff001f);
        rejected([&]{decodeColours();});
        word(colourPacket,colourRow+MNM_LSW_PT_ROW_BYTES+4,0x001f);
        auto added=decodeColours();
        added.world=++ordered.world;
        particlePlayer.compare(added,reference,[&](const auto& plan,const auto&,const auto&) {
            const auto particle=std::find_if(plan.queue.begin(),plan.queue.end(),[](const auto& row) {
                return row.particleSlot==1;
            });
            require(particle!=plan.queue.end() && particle->kind==8 && particle->rasterize &&
                    particle->draw.additive && !particle->draw.colourRectangle &&
                    particle->draw.additive->channels==std::array<std::uint16_t,3>{0xf800,0x07e0,0x001f},
                    "World additive particle lost its low-16-bit channel increments");
        });
        const auto paletteFlags=actorState+MNM_LSW_OI_HEADER_BYTES+4*MNM_LSW_CC_FLAGS;
        word(colourPacket,paletteFlags,MNM_LSW_CC_COMBAT|MNM_LSW_CC_BLUE_PALETTE);
        rejected([&]{decodeColours();});
        word(colourPacket,8,MNM_LSW_CREATURE_PALETTE_VERSION);
        const auto tinted=decodeColours();
        require(tinted.entities.front().creatureDraw->bluePalette && !tinted.reference &&
                tinted.particles->objects[1].rasterWords==added.particles->objects[1].rasterWords,
                "World creature tint changed the particle plane or depends on a draw witness");
        word(colourPacket,paletteFlags,MNM_LSW_CC_COMBAT);
        require(!decodeColours().entities.front().creatureDraw->bluePalette,
                "World creature tint persisted into a normal palette snapshot");
        word(colourPacket,colourRow+4*MNM_LSW_PT_RASTER,MNM_LSW_PT_QUARTER_DESTINATION);
        rejected([&]{decodeColours();}); // Version 18 has no blend tags.
        word(colourPacket,8,MNM_LSW_PARTICLE_BLEND_VERSION);
        rejected([&]{decodeColours();}); // The 1×2 plane still has a third word.
        word(colourPacket,colourRow+4*MNM_LSW_PT_WIDTH,2);
        word(colourPacket,colourRow+MNM_LSW_PT_ROW_BYTES+4,0xffff001f);
        word(colourPacket,paletteFlags,MNM_LSW_CC_COMBAT|MNM_LSW_CC_BLUE_PALETTE);
        for (const auto& blend:{
                std::pair{MNM_LSW_PT_QUARTER_DESTINATION,render::CompositeMode::quarterDestination},
                std::pair{MNM_LSW_PT_HALF,render::CompositeMode::half},
                std::pair{MNM_LSW_PT_QUARTER_SOURCE,render::CompositeMode::quarterSource}}) {
            word(colourPacket,colourRow+4*MNM_LSW_PT_RASTER,blend.first);
            auto blended=decodeColours();
            require(blended.entities.front().creatureDraw->bluePalette && !blended.reference,
                    "World particle blend lost the version 18 creature palette");
            blended.entities.front().creatureDraw->bluePalette=false; // Fixture has no tinted art.
            blended.world=++ordered.world;
            particlePlayer.compare(blended,reference,[&](const auto& plan,const auto&,const auto&) {
                const auto particle=std::find_if(plan.queue.begin(),plan.queue.end(),[](const auto& row) {
                    return row.particleSlot==1;
                });
                require(particle!=plan.queue.end() && particle->kind==8 && particle->rasterize &&
                        particle->draw.colourRectangle && particle->draw.composite.mode==blend.second &&
                        particle->draw.colourRectangle->pixels.pixels==
                            std::vector<std::uint32_t>{0xf800,0x07e0,0x001f,0xffff},
                        "World particle lost its blend mode or ordered RGB565 plane");
            });
        }
        require(!decodeColours().entities.front().creatureDraw->pointerHit,"Legacy packet implied a hit");
        const auto hitAt=colourPacket.size();
        colourPacket.resize(hitAt+4);
        word(colourPacket,MNM_LSW_BYTES_AT,colourPacket.size());
        rejected([&]{decodeColours();}); // Version 19 has no slot suffix.
        word(colourPacket,8,MNM_LSW_CREATURE_HIT_VERSION);
        for (auto invalid:{1u,3u,MNM_LSW_ACTORS+1,~0u}) {
            word(colourPacket,hitAt,invalid);
            rejected([&]{decodeColours();});
        }
        word(colourPacket,hitAt,2);
        const auto picked=decodeColours();
        require(picked.entities.front().creatureDraw->pointerHit &&
                picked.entities.front().creatureDraw->bluePalette && !picked.reference,
                "Picked slot lost its underlying tint or needed a queue witness");
        word(colourPacket,hitAt,0);
        require(!decodeColours().entities.front().creatureDraw->pointerHit,"Stale hit after pointer moved");
        auto items=colourPacket;
        const auto itemAt=hitAt+MNM_LSW_ARTIFACT_HEADER;
        const auto second=itemAt+MNM_LSW_ARTIFACT_ROW;
        const auto itemHit=second+MNM_LSW_ARTIFACT_ROW;
        items.resize(itemHit+8);
        word(items,MNM_LSW_BYTES_AT,items.size());
        word(items,paletteFlags,MNM_LSW_CC_COMBAT);
        word(items,hitAt,2);
        word(items,hitAt+4,unsigned(-43));
        for (auto at:{itemAt,second}) {
            word(items,at+4*MNM_LSW_AF_SLOT,at==itemAt?7:2);
            word(items,at+4*MNM_LSW_AF_CELL,10*32+10);
            word(items,at+4*MNM_LSW_AF_KIND,31);
            word(items,at+4*MNM_LSW_AF_LIFT,3);
            word(items,at+4*MNM_LSW_AF_X,at==itemAt?700:4);
            word(items,at+4*MNM_LSW_AF_Y,9);
            word(items,at+4*MNM_LSW_AF_BYTES,55);
            word(items,at+4*MNM_LSW_AF_HASH,mnm_lsw_frame_hash(body.data()+36,55));
            word(items,at+4*MNM_LSW_AF_ART,bodyArt);
            word(items,at+4*MNM_LSW_AF_FRAMES,3);
        }
        const auto decodeItems=[&] {
            return scene::decodeLiveSceneWorld(items,9,3,cache,std::vector<std::int8_t>(2048,-42));
        };
        rejected([&]{decodeItems();}); // V20 does not carry artifacts.
        word(items,8,MNM_LSW_ARTIFACT_VERSION);
        word(items,itemHit,3);
        auto artifactWorld=decodeItems();
        require(artifactWorld.artifacts.size()==2 && artifactWorld.artifacts[1].pose.pointerHit &&
                !artifactWorld.artifacts[0].pose.pointerHit && !artifactWorld.reference,
                "Artifact hit or chain order was not preserved");
        artifactWorld.world=++ordered.world;
        particlePlayer.compare(artifactWorld,reference,[&](const auto& plan,const auto&,const auto&) {
            const auto& rows=plan.presortRows;
            const auto first=std::find_if(rows.begin(),rows.end(),[](const auto& r) {return r[1]==828;});
            require(first!=rows.end() && first+1!=rows.end() && first->at(0)==674 &&
                    first->at(2)==6 && (first+1)->at(1)==132,
                    "Artifact chain lost its offscreen row, depth, lift or link order");
            require(std::any_of(plan.queue.begin(),plan.queue.end(),[](const auto& r) {
                return r.key==674 && r.draw.anchorX==132 && r.shade==-10;
            }),"Picked artifact light adjustment");
        });
        artifactWorld.world=++ordered.world;
        artifactWorld.artifactLightThreshold=-42;
        particlePlayer.compare(artifactWorld,reference,[&](const auto& plan,const auto&,const auto&) {
            require(std::none_of(plan.queue.begin(),plan.queue.end(),[](const auto& r) {
                return r.key==674 && (r.draw.anchorX==132 || r.draw.anchorX==828);
            }),"Artifact light threshold must be exclusive");
        });
        for (const auto& [at,value]:std::initializer_list<std::pair<std::size_t,unsigned>>{
                 {hitAt,MNM_LSW_ARTIFACTS+1},{itemAt,2},{second+4*MNM_LSW_AF_CELL,1},
                 {itemAt+4*MNM_LSW_AF_LIFT,16},{itemAt+4*MNM_LSW_AF_FRAME,3},
                 {itemHit,1},{itemHit,~0u},{itemHit+4,~0u}}) {
            auto saved=items;
            word(items,at,value);
            rejected([&]{decodeItems();});
            items=std::move(saved);
        }
        require(artifactWorld.entities.front().creatureDraw->secondaryKinds==std::array<int,2>{-1,-1},
                "Version 21 must not infer secondary printers");
        const auto legacyItems=items;
        word(items,8,MNM_LSW_CREATURE_WAVE_VERSION);
        rejected([&]{decodeItems();});
        items.insert(items.begin()+iconWitness,MNM_LSW_CC_SECONDARY_BYTES,0xff);
        word(items,MNM_LSW_BYTES_AT,items.size());
        word(items,MNM_LSW_TICK,8);
        word(items,iconWitness,20);
        word(items,iconWitness+4,17);
        auto waveWorld=decodeItems();
        require(waveWorld.entities.front().creatureDraw->secondaryKinds==std::array<int,2>{20,17} &&
                waveWorld.artifacts.size()==2 && waveWorld.artifacts[1].pose.pointerHit,
                "Version 22 lost creature selectors or shifted later sections");
        waveWorld.world=++ordered.world;
        particlePlayer.compare(waveWorld,reference,[&](const auto& plan,const auto&,const auto&) {
            int count=0;
            for (const auto& row:plan.queue) {
                const auto& c=row.draw.composite;
                if (c.mode!=render::CompositeMode::displace) continue;
                const bool first=row.kind==20;
                require((first || row.kind==17) && row.key==(first?679:680) &&
                        row.draw.wholeOpaqueRunClipping && c.retainOutsideDisplacement &&
                        c.rowPeriod==(first?12u:6u) && c.rowOffsets==(first?
                            std::array<int,16>{6,4,2,1,6,8,10,11,12,11,10,8,6,4,2,1}:
                            std::array<int,16>{5,5,6,5,3,4,5,5,6,5,3,4,5,5,6,5}),
                        "Forest tick-eight creature wave parameters");
                ++count;
            }
            require(count==2,"Both independent creature waves must reach the queue");
        });
        // Frame origin X is one. At anchor zero the first column is clipped.
        auto& edge=*waveWorld.entities.front().creatureDraw;
        edge.residual.x-=64;
        edge.residual.y+=64;
        edge.secondaryKinds={-1,17};
        waveWorld.tick=9;
        waveWorld.world=++ordered.world;
        particlePlayer.compare(waveWorld,reference,[&](const auto& plan,const auto&,const auto&) {
            const auto wave=std::find_if(plan.queue.begin(),plan.queue.end(),[](const auto& row) {
                return row.draw.composite.mode==render::CompositeMode::displace;
            });
            require(wave!=plan.queue.end() && wave->draw.anchorX==0 && wave->key==680 &&
                    wave->draw.composite.rowPeriod==16 && wave->draw.wholeOpaqueRunClipping &&
                    wave->draw.composite.rowOffsets==std::array<int,16>{1,2,3,4,5,6,7,8,7,6,5,4,3,2,1,0},
                    "Clipped creature wave lost the triangular phase or second slot");
        });
        require(!waveWorld.terrainTint,"Version 22 must leave terrain tint to the profile");
        word(items,8,MNM_LSW_TERRAIN_TINT_VERSION);
        rejected([&]{decodeItems();});
        const auto tintAt=hitAt+MNM_LSW_CC_SECONDARY_BYTES;
        items.insert(items.begin()+tintAt,MNM_LSW_TINT_BYTES,0);
        word(items,MNM_LSW_BYTES_AT,items.size());
        const auto coefficient=[&](unsigned i,std::uint64_t bits) {
            word(items,tintAt+8*i,std::uint32_t(bits));
            word(items,tintAt+8*i+4,std::uint32_t(bits>>32));
        };
        coefficient(0,0xbfb999999999999aULL); // -0.1
        coefficient(1,0x3fb999999999999aULL); //  0.1
        coefficient(2,0x3fe3333333333333ULL); //  0.6
        const auto tintedWorld=decodeItems();
        require(tintedWorld.terrainTint==std::array<double,3>{-0.1,0.1,0.6} &&
                tintedWorld.artifacts.size()==2 && tintedWorld.artifacts.back().pose.pointerHit &&
                tintedWorld.entities.front().creatureDraw->secondaryKinds==std::array<int,2>{20,17},
                "Version 23 terrain tint or adjacent fields");
        for (const auto invalid:{0x7ff0000000000000ULL,0x7ff8000000000000ULL,0x4090000000000000ULL}) {
            coefficient(2,invalid);
            rejected([&]{decodeItems();});
        }
        coefficient(2,0x3fe3333333333333ULL);
        require(tintedWorld.effectBlendEnabled && !tintedWorld.entities.at(1).effectDraw,
                "Version 23 must keep default effect blend and omit v24 effect draw state");
        // Version 24 extensible TLV section stream sits between artifact rows and the two trailing pointer hits.
        word(items,8,MNM_LSW_EXTENSIBLE_VERSION);
        rejected([&]{decodeItems();});
        const auto extAt=items.size()-8;
        const auto makeExt=[&](const std::vector<std::tuple<std::uint32_t,std::uint32_t,Bytes>>& sections) {
            auto pkt=items;
            Bytes block(MNM_LSW_EXT_COUNT_BYTES,0);
            word(block,0,std::uint32_t(sections.size()));
            for (const auto& [tag,flags,payload]:sections) {
                const auto hdr=block.size();
                block.resize(hdr+MNM_LSW_EXT_HEADER_BYTES);
                word(block,hdr+4*MNM_LSW_EXT_TAG,tag);
                word(block,hdr+4*MNM_LSW_EXT_SIZE,std::uint32_t(payload.size()));
                word(block,hdr+4*MNM_LSW_EXT_FLAGS,flags);
                block.insert(block.end(),payload.begin(),payload.end());
            }
            pkt.insert(pkt.begin()+extAt,block.begin(),block.end());
            word(pkt,MNM_LSW_BYTES_AT,pkt.size());
            return pkt;
        };
        const auto makeEffectPayload=[&](std::uint32_t globalFlags,std::uint32_t kind,std::uint32_t efFlags) {
            Bytes payload(MNM_LSW_EFFECT_DRAW_HEADER+MNM_LSW_EFFECT_DRAW_ROW,0);
            word(payload,0,globalFlags);
            word(payload,MNM_LSW_EFFECT_DRAW_HEADER+4*MNM_LSW_EF_KIND,kind);
            word(payload,MNM_LSW_EFFECT_DRAW_HEADER+4*MNM_LSW_EF_FLAGS,efFlags);
            return payload;
        };
        const auto decodeExt=[&](const Bytes& pkt) {
            return scene::decodeLiveSceneWorld(pkt,9,3,cache,std::vector<std::int8_t>(2048,-42));
        };
        // Tag 1 + Tag 2 (SM09 creature visual) + unknown optional tag 99 (skipped cleanly).
        const auto makeCreatureVisualPayload=[&](std::uint32_t globalFlags,std::uint32_t cvFlags,
                int task,std::array<int,2> attach2,std::array<std::array<int,2>,4> corners,
                std::array<std::uint32_t,3> bar) {
            Bytes payload(MNM_LSW_CREATURE_VISUAL_HEADER+MNM_LSW_CREATURE_VISUAL_ROW,0);
            word(payload,0,globalFlags);
            const auto rowAt=MNM_LSW_CREATURE_VISUAL_HEADER;
            word(payload,rowAt+4*MNM_LSW_CV_FLAGS,cvFlags);
            word(payload,rowAt+4*MNM_LSW_CV_TASK,std::uint32_t(task));
            word(payload,rowAt+4*MNM_LSW_CV_ATTACH2_X,std::uint32_t(attach2[0]));
            word(payload,rowAt+4*MNM_LSW_CV_ATTACH2_Y,std::uint32_t(attach2[1]));
            for (unsigned k=0;k<4;++k) {
                word(payload,rowAt+4*(MNM_LSW_CV_C0_X+2*k),std::uint32_t(corners[k][0]));
                word(payload,rowAt+4*(MNM_LSW_CV_C0_Y+2*k),std::uint32_t(corners[k][1]));
            }
            word(payload,rowAt+4*MNM_LSW_CV_BAR_W,bar[0]);
            word(payload,rowAt+4*MNM_LSW_CV_BAR_H,bar[1]);
            word(payload,rowAt+4*MNM_LSW_CV_BAR_FILL,bar[2]);
            return payload;
        };
        const std::array<std::array<int,2>,4> sampleCorners{{{-10,-20},{12,-18},{14,6},{-8,8}}};
        const auto extOff=decodeExt(makeExt({
            {MNM_LSW_EXT_EFFECT_DRAW,MNM_LSW_EXT_REQUIRED,
             makeEffectPayload(0,3,MNM_LSW_EF_VISIBLE|MNM_LSW_EF_ALWAYS_VISIBLE|MNM_LSW_EF_HEIGHT_CLIPPED)},
            {MNM_LSW_EXT_CREATURE_VISUAL,MNM_LSW_EXT_REQUIRED,
             makeCreatureVisualPayload(MNM_LSW_CV_SUPPRESS_AFTERIMAGES,
                MNM_LSW_CV_HASTE|MNM_LSW_CV_FLAG8C|MNM_LSW_CV_TARGETED|MNM_LSW_CV_ALLIED|
                MNM_LSW_CV_HAS_BAR|MNM_LSW_CV_HAS_ATTACH2,2,{5,-7},sampleCorners,{5,16,9})},
            {99u,0u,Bytes{1,2,3,4,5}}
        }));
        require(!extOff.effectBlendEnabled && !extOff.entities.at(0).effectDraw &&
                extOff.entities.at(1).effectDraw &&
                extOff.entities.at(1).effectDraw->kind==3 &&
                !extOff.entities.at(1).effectDraw->lit &&
                extOff.entities.at(1).effectDraw->visible &&
                extOff.entities.at(1).effectDraw->alwaysVisible &&
                extOff.entities.at(1).effectDraw->heightClipped &&
                extOff.creatureCells && extOff.creatureCells->suppressAfterimages &&
                extOff.entities.at(0).creatureDraw && extOff.entities.at(0).creatureDraw->visual &&
                extOff.entities.at(0).creatureDraw->visual->haste &&
                extOff.entities.at(0).creatureDraw->visual->flag8c &&
                extOff.entities.at(0).creatureDraw->visual->targeted &&
                extOff.entities.at(0).creatureDraw->visual->allied &&
                extOff.entities.at(0).creatureDraw->visual->task==2 &&
                extOff.entities.at(0).creatureDraw->visual->secondaryAttachment &&
                extOff.entities.at(0).creatureDraw->visual->secondaryAttachment->x==5 &&
                extOff.entities.at(0).creatureDraw->visual->secondaryAttachment->y==-7 &&
                extOff.entities.at(0).creatureDraw->visual->corners[1].x==12 &&
                extOff.entities.at(0).creatureDraw->visual->corners[1].y==-18 &&
                extOff.entities.at(0).creatureDraw->visual->healthBar &&
                extOff.entities.at(0).creatureDraw->visual->healthBar->width==5 &&
                extOff.entities.at(0).creatureDraw->visual->healthBar->height==16 &&
                extOff.entities.at(0).creatureDraw->visual->healthBar->fill==9 &&
                extOff.terrainTint==std::array<double,3>{-0.1,0.1,0.6} &&
                extOff.artifacts.size()==2 && extOff.artifacts.back().pose.pointerHit &&
                extOff.entities.front().creatureDraw->secondaryKinds==std::array<int,2>{20,17},
                "Extensible v24 TLV effect draw, SM09 creature visual, optional skip, or adjacent fields");
        // Tag 2 validation failures: unknown global/row flags, bad bar fill, bad payload length.
        rejected([&]{decodeExt(makeExt({{MNM_LSW_EXT_CREATURE_VISUAL,MNM_LSW_EXT_REQUIRED,
            makeCreatureVisualPayload(2,0,-1,{0,0},sampleCorners,{0,0,0})}}));});
        rejected([&]{decodeExt(makeExt({{MNM_LSW_EXT_CREATURE_VISUAL,MNM_LSW_EXT_REQUIRED,
            makeCreatureVisualPayload(0,MNM_LSW_CV_ALL_FLAGS+1,-1,{0,0},sampleCorners,{0,0,0})}}));});
        rejected([&]{decodeExt(makeExt({{MNM_LSW_EXT_CREATURE_VISUAL,MNM_LSW_EXT_REQUIRED,
            makeCreatureVisualPayload(0,MNM_LSW_CV_HAS_BAR,-1,{0,0},sampleCorners,{5,10,9})}}));});
        rejected([&]{decodeExt(makeExt({{MNM_LSW_EXT_CREATURE_VISUAL,MNM_LSW_EXT_REQUIRED,Bytes{0,0,0,0}}}));});
        // Tag 1 enabled + all four camera views (0..3) accepted, view 4 rejected.
        auto extOnPkt=makeExt({
            {MNM_LSW_EXT_EFFECT_DRAW,MNM_LSW_EXT_REQUIRED,
             makeEffectPayload(MNM_LSW_EFFECT_BLEND_ENABLED,2,MNM_LSW_EF_LIT|MNM_LSW_EF_VISIBLE)}
        });
        for (unsigned v=0;v<4;++v) {
            word(extOnPkt,MNM_LSW_CAMERA,v);
            const auto decoded=decodeExt(extOnPkt);
            require(decoded.camera.view==v && decoded.effectBlendEnabled &&
                    decoded.entities.at(1).effectDraw && decoded.entities.at(1).effectDraw->kind==2 &&
                    decoded.entities.at(1).effectDraw->lit && decoded.entities.at(1).effectDraw->visible &&
                    !decoded.entities.at(1).effectDraw->alwaysVisible &&
                    !decoded.entities.at(1).effectDraw->heightClipped,
                    "Extensible v24 camera view 0..3 or enabled effect draw state");
        }
        word(extOnPkt,MNM_LSW_CAMERA,4);
        rejected([&]{decodeExt(extOnPkt);});
        // Reject unknown required tag, duplicate tag, unknown section flag, bad payload size, bad effect flags.
        rejected([&]{decodeExt(makeExt({{99u,MNM_LSW_EXT_REQUIRED,Bytes{1,2}}}));});
        rejected([&]{decodeExt(makeExt({
            {MNM_LSW_EXT_EFFECT_DRAW,MNM_LSW_EXT_REQUIRED,makeEffectPayload(1,2,3)},
            {MNM_LSW_EXT_EFFECT_DRAW,0,makeEffectPayload(1,2,3)}
        }));});
        rejected([&]{decodeExt(makeExt({{99u,2u,Bytes{}}}));});
        rejected([&]{decodeExt(makeExt({{MNM_LSW_EXT_EFFECT_DRAW,MNM_LSW_EXT_REQUIRED,Bytes{0,0,0,0}}}));});
        rejected([&]{decodeExt(makeExt({{MNM_LSW_EXT_EFFECT_DRAW,MNM_LSW_EXT_REQUIRED,makeEffectPayload(2,2,3)}}));});
        rejected([&]{decodeExt(makeExt({{MNM_LSW_EXT_EFFECT_DRAW,MNM_LSW_EXT_REQUIRED,
            makeEffectPayload(1,2,MNM_LSW_EF_ALL_FLAGS+1)}}));});
        // Tags 3, 4, 5, 6 TLV decode roundtrip & rejection checks.
        {
            Bytes tag3(MNM_LSW_CREATURE_EXT_HEADER+MNM_LSW_CREATURE_EXT_ROW);
            word(tag3,0,0);
            word(tag3,MNM_LSW_CREATURE_EXT_HEADER+4*MNM_LSW_CE_PALETTE,5u);
            word(tag3,MNM_LSW_CREATURE_EXT_HEADER+4*MNM_LSW_CE_WATER_SINK,12u);
            word(tag3,MNM_LSW_CREATURE_EXT_HEADER+4*MNM_LSW_CE_FLAGS,
                 MNM_LSW_CE_LEVITATE_JITTER|MNM_LSW_CE_RESET_SECONDARY_SHADE|MNM_LSW_CE_ALIVE_OR_RAISE_DEAD);
            word(tag3,MNM_LSW_CREATURE_EXT_HEADER+4*MNM_LSW_CE_HISTORY_FRAME,7u);

            Bytes tag4(MNM_LSW_PARTICLE_EXT_HEADER);
            word(tag4,4*MNM_LSW_PE_CURE_ART,0x11111111u);
            word(tag4,4*MNM_LSW_PE_CURE_FRAMES,4u);
            word(tag4,4*MNM_LSW_PE_SUBVERT_ART,0x22222222u);
            word(tag4,4*MNM_LSW_PE_SUBVERT_FRAMES,6u);
            word(tag4,4*MNM_LSW_PE_COUNT,0u);

            Bytes tag5(MNM_LSW_TRAILS_HEADER+MNM_LSW_TRAILS_ROW);
            word(tag5,4*MNM_LSW_TR_ART,0x33333333u);
            word(tag5,4*MNM_LSW_TR_FRAMES,4u);
            word(tag5,4*MNM_LSW_TR_COUNT,1u);
            word(tag5,MNM_LSW_TRAILS_HEADER+4*MNM_LSW_TR_X0,10u);
            word(tag5,MNM_LSW_TRAILS_HEADER+4*MNM_LSW_TR_Y0,20u);
            word(tag5,MNM_LSW_TRAILS_HEADER+4*MNM_LSW_TR_Z0,30u);
            word(tag5,MNM_LSW_TRAILS_HEADER+4*MNM_LSW_TR_X1,40u);
            word(tag5,MNM_LSW_TRAILS_HEADER+4*MNM_LSW_TR_Y1,50u);
            word(tag5,MNM_LSW_TRAILS_HEADER+4*MNM_LSW_TR_Z1,60u);
            word(tag5,MNM_LSW_TRAILS_HEADER+4*MNM_LSW_TR_FRAME,2u);
            word(tag5,MNM_LSW_TRAILS_HEADER+4*MNM_LSW_TR_SHADE,std::uint32_t(-16));
            word(tag5,MNM_LSW_TRAILS_HEADER+4*MNM_LSW_TR_PALETTE,0u);

            Bytes tag6(MNM_LSW_SCENE_CONTROLS_BYTES);
            word(tag6,4*MNM_LSW_SC_FLAGS,MNM_LSW_SC_BOX_SELECT|MNM_LSW_SC_HIGH_RES);
            word(tag6,4*MNM_LSW_SC_CLIP_PAD_X,16u);
            word(tag6,4*MNM_LSW_SC_CLIP_PAD_Y,8u);
            word(tag6,4*MNM_LSW_SC_BOX_LEFT,10u);
            word(tag6,4*MNM_LSW_SC_BOX_TOP,12u);
            word(tag6,4*MNM_LSW_SC_BOX_RIGHT,120u);
            word(tag6,4*MNM_LSW_SC_BOX_BOTTOM,90u);

            const auto extAll=decodeExt(makeExt({
                {MNM_LSW_EXT_CREATURE_EXT,MNM_LSW_EXT_REQUIRED,tag3},
                {MNM_LSW_EXT_PARTICLE_EXT,MNM_LSW_EXT_REQUIRED,tag4},
                {MNM_LSW_EXT_TRAILS,MNM_LSW_EXT_REQUIRED,tag5},
                {MNM_LSW_EXT_SCENE_CONTROLS,MNM_LSW_EXT_REQUIRED,tag6},
            }));
            const auto& ce=*extAll.entities.at(0).creatureDraw;
            require(ce.paletteIndex==5 && ce.waterSinkDelta==12 && ce.levitateJitter &&
                    ce.resetSecondaryShade && ce.aliveOrRaiseDead && ce.historyFrameOverride==7u,
                    "Tag 3 CREATURE_EXT decode mismatch");
            require(extAll.particles && extAll.particles->cure.art==0x11111111u &&
                    extAll.particles->cure.frames==4 && extAll.particles->subvert.art==0x22222222u &&
                    extAll.particles->subvert.frames==6,
                    "Tag 4 PARTICLE_EXT bank decode mismatch");
            require(extAll.trails && extAll.trails->art==0x33333333u && extAll.trails->frames==4 &&
                    extAll.trails->segments.size()==1 && extAll.trails->segments[0].frame==2 &&
                    extAll.trails->segments[0].shade==-16 && extAll.trails->segments[0].end.z==60,
                    "Tag 5 TRAILS decode mismatch");
            require(extAll.runVisibility.has_value() && !*extAll.runVisibility &&
                    extAll.clipPadX==16 && extAll.clipPadY==8 && extAll.highRes &&
                    extAll.boxSelectRect && extAll.boxSelectRect->left==10 && extAll.boxSelectRect->bottom==90,
                    "Tag 6 SCENE_CONTROLS decode mismatch");

            auto badTag3=tag3;
            word(badTag3,MNM_LSW_CREATURE_EXT_HEADER+4*MNM_LSW_CE_PALETTE,7u);
            rejected([&]{decodeExt(makeExt({{MNM_LSW_EXT_CREATURE_EXT,MNM_LSW_EXT_REQUIRED,badTag3}}));});
            auto badTag5=tag5;
            word(badTag5,MNM_LSW_TRAILS_HEADER+4*MNM_LSW_TR_FRAME,4u);
            rejected([&]{decodeExt(makeExt({{MNM_LSW_EXT_TRAILS,MNM_LSW_EXT_REQUIRED,badTag5}}));});
            auto badTag6=tag6;
            word(badTag6,4*MNM_LSW_SC_FLAGS,MNM_LSW_SC_ALL_FLAGS+1);
            rejected([&]{decodeExt(makeExt({{MNM_LSW_EXT_SCENE_CONTROLS,MNM_LSW_EXT_REQUIRED,badTag6}}));});
        }
        items=legacyItems;
        items.pop_back();
        word(items,MNM_LSW_BYTES_AT,items.size());
        rejected([&]{decodeItems();});
        colourPacket.resize(hitAt);
        word(colourPacket,MNM_LSW_BYTES_AT,colourPacket.size());
        rejected([&]{decodeColours();});
        word(colourPacket,8,MNM_LSW_PARTICLE_BLEND_VERSION);
        word(colourPacket,colourRow+4*MNM_LSW_PT_RASTER,MNM_LSW_PT_QUARTER_SOURCE+1);
        rejected([&]{decodeColours();});
        presentation.push_back(0);
        word(presentation,MNM_LSW_BYTES_AT,presentation.size());
        rejected([&]{decodePresentation();});
        const auto checkClip=[&](scene::LiveSceneWorldInput input,bool shouldClip) {
            input.world=++ordered.world;
            particlePlayer.compare(input,reference,[&](const auto& plan,const auto& resources,const auto&) {
                const auto shadow=std::find_if(plan.queue.begin(),plan.queue.end(),[](const auto& row) {
                    return row.kind==1 && row.actor && row.actor->family==game::Family::creature;
                });
                require(shadow!=plan.queue.end() && shadow->draw.viewport,"Projected shadow fixture");
                const auto& sprite=std::get<assets::Sprite>(resources.resident(shadow->draw.resource).image);
                const auto& art=sprite.frames.at(shadow->draw.frame);
                const auto offset=input.entities.front().fine.z-16*int(input.shadowClipLayer.value_or(0));
                const auto edge=shadow->draw.anchorY+int(art.height)-art.originY+offset;
                const auto bottom=shadow->draw.viewport->bottom;
                if (bottom!=(shouldClip?edge:input.viewport.bottom))
                    throw std::runtime_error("Shadow clip fixture: actual "+std::to_string(bottom)+
                        ", frame edge "+std::to_string(edge)+", offset "+std::to_string(offset)+", expected "+
                        std::to_string(shouldClip?edge:input.viewport.bottom));
            });
        };
        checkClip(clipped,true);
        word(clipPacket,particleWitness+4,2);
        checkClip(decodeClip(),false);
        word(clipPacket,particleWitness+4,0xffffffffu);
        checkClip(decodeClip(),false);
        word(clipPacket,particleWitness+4,32);
        rejected([&]{decodeClip();});
        mixed.pop_back();
        word(mixed,MNM_LSW_BYTES_AT,mixed.size());
        rejected([&]{decodeMixed();});
        mixed.push_back(0);
        word(mixed,MNM_LSW_BYTES_AT,mixed.size());
        word(mixed,particleWitness,MNM_LSW_EFFECTS);
        rejected([&]{decodeMixed();});
        word(particles,iconWitness+4*MNM_LSW_PT_COUNT,MNM_LSW_PT_MAX+1);
        rejected([&]{decodeParticles();});
        word(icons,extra+4*MNM_LSW_OI_FLAGS,8);
        rejected([&]{decodeIcons();});
        word(cellPacket,actorState+4*MNM_LSW_CC_SLOT,2);
        rejected([&]{decodeCell();});
    }
    const auto decode=[&](std::uint64_t world) {
        return scene::decodeLiveSceneWorld(packet,9,world,cache,std::vector<std::int8_t>(2048,-42));
    };
    auto input=decode(3);
    require(input.viewport.left==0 && input.viewport.bottom==192 &&
            input.traversalViewport.left==32 && input.traversalViewport.bottom==272,
            "Traversal margins became the GPU import clip");
    auto shadowPacket=packet;
    const auto witness=shadowPacket.size();
    shadowPacket.resize(witness+MNM_LSW_SHADOW_HEADER+2*MNM_LSW_SHADOW_ROW);
    word(shadowPacket,8,MNM_LSW_SHADOW_VERSION);
    word(shadowPacket,MNM_LSW_BYTES_AT,shadowPacket.size());
    word(shadowPacket,witness+4*MNM_LSW_SHADOW_COUNT,2);
    word(shadowPacket,witness+4*MNM_LSW_SHADOW_MOUSE_X,0x80000000u);
    word(shadowPacket,witness+4*MNM_LSW_SHADOW_PICK_X,0xffffffffu);
    word(shadowPacket,witness+4*MNM_LSW_SHADOW_PICK_DEPTH,std::uint32_t(-2048));
    const auto row=witness+MNM_LSW_SHADOW_HEADER;
    word(shadowPacket,row+12,std::uint32_t(-2));
    const auto decodeShadow=[&] {
        return scene::decodeLiveSceneWorld(shadowPacket,9,3,cache,std::vector<std::int8_t>(2048,-42));
    };
    const auto shadow=decodeShadow();
    require(!shadow.committedTerrainOnly && shadow.reference && shadow.reference->rows.size()==2 &&
            shadow.reference->rows[0][3]==-2 && shadow.entities[1].identity==input.entities[1].identity,
            "Queue witness displaced the semantic scene state");
    word(shadowPacket,witness+4*MNM_LSW_SHADOW_COUNT,MNM_LSW_SHADOW_ROWS+1);
    rejected([&]{decodeShadow();});
    testSource(root,packet);
    auto compactPacket=packet;
    compactPacket.resize(MNM_LSW_HEADER);
    word(compactPacket,8,MNM_LSW_TERRAIN_VERSION);
    word(compactPacket,MNM_LSW_BYTES_AT,compactPacket.size());
    word(compactPacket,MNM_LSW_ENTITIES,0);
    word(compactPacket,MNM_LSW_EDITS,0);
    word(compactPacket,MNM_LSW_TERRAIN_ART,0);
    const auto compactInput=[&]{return scene::decodeLiveSceneWorld(compactPacket,9,3,cache,
        std::vector<std::int8_t>(2048,-42));};
    require(compactInput().committedTerrainOnly && compactInput().entities.empty() &&
            compactInput().edits.empty(),"Fixed terrain publication lost its version or extent");
    compactPacket.resize(MNM_LSW_HEADER+MNM_LSW_EDIT_BYTES);
    word(compactPacket,MNM_LSW_BYTES_AT,compactPacket.size());
    word(compactPacket,MNM_LSW_EDITS,1);
    word(compactPacket,MNM_LSW_HEADER,2);
    word(compactPacket,MNM_LSW_HEADER+8,0x40000080);
    rejected([&]{compactInput();});
    word(compactPacket,8,MNM_LSW_TERRAIN_DELTA_VERSION);
    const auto sparse=compactInput();
    require(sparse.committedTerrainOnly && sparse.terrainDeltaPublication &&
            !sparse.creaturePublication && sparse.edits.size()==1 &&
            sparse.edits.front().cell==2 && sparse.edits.front().flags==0x40000080,
            "Sparse terrain publication lost its cell");
    word(compactPacket,MNM_LSW_HEADER,32*32*3);
    rejected([&]{compactInput();});
    compactPacket.resize(MNM_LSW_HEADER);
    word(compactPacket,MNM_LSW_EDITS,0);
    word(compactPacket,8,MNM_LSW_TERRAIN_VERSION);
    word(compactPacket,MNM_LSW_BYTES_AT,compactPacket.size());
    word(compactPacket,MNM_LSW_TERRAIN_ART,1);
    rejected([&]{compactInput();});
    auto creatures=compactPacket;
    creatures.resize(MNM_LSW_HEADER+MNM_LSW_CREATURE_BYTES);
    word(creatures,8,MNM_LSW_CREATURE_VERSION);
    word(creatures,MNM_LSW_TERRAIN_ART,0);
    word(creatures,MNM_LSW_BYTES_AT,creatures.size());
    word(creatures,MNM_LSW_ENTITIES,1);
    const auto poseWord=[&](unsigned field,unsigned n) {word(creatures,MNM_LSW_HEADER+4*field,n);};
    poseWord(MNM_LSC_SEQUENCE,42);
    poseWord(MNM_LSC_SLOT,17);
    poseWord(MNM_LSC_ALLOCATION,6);
    poseWord(MNM_LSC_FAMILY,10);
    poseWord(MNM_LSC_KIND,4);
    poseWord(MNM_LSC_TERRAIN_TIE,1);
    const auto bodyInput=[&]{return scene::decodeLiveSceneWorld(creatures,9,3,cache,
        std::vector<std::int8_t>(2048,-42));};
    const auto sampled=bodyInput();
    require(sampled.committedTerrainOnly && sampled.creaturePublication && sampled.entities.empty() &&
            sampled.creatureBodies.size()==1 && sampled.creatureBodies.front().sequence==42 &&
            sampled.creatureBodies.front().pose.identity.generation==6 &&
            sampled.creatureBodies.front().terrainTie,"Compact creature publication lost its identity or ordinal");
    auto deltaCreatures=creatures;
    deltaCreatures.insert(deltaCreatures.begin()+MNM_LSW_HEADER,MNM_LSW_EDIT_BYTES,0);
    word(deltaCreatures,8,MNM_LSW_CREATURE_DELTA_VERSION);
    word(deltaCreatures,MNM_LSW_BYTES_AT,deltaCreatures.size());
    word(deltaCreatures,MNM_LSW_EDITS,1);
    word(deltaCreatures,MNM_LSW_HEADER,9);
    const auto withDeltas=scene::decodeLiveSceneWorld(deltaCreatures,9,3,cache,
        std::vector<std::int8_t>(2048,-42));
    require(withDeltas.terrainDeltaPublication && withDeltas.creaturePublication &&
            withDeltas.edits.front().cell==9 && withDeltas.creatureBodies.front().sequence==42,
            "Delta prefix displaced the creature record");
    poseWord(MNM_LSC_ALLOCATION,0);
    rejected([&]{bodyInput();});
    poseWord(MNM_LSC_ALLOCATION,6);
    poseWord(MNM_LSC_SEQUENCE,0);
    rejected([&]{bodyInput();});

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
    testResidentTerrain(gl,root,input,manifest);
    for (const auto [type,kind]:std::array{std::pair{2u,2},std::pair{5u,31},std::pair{8u,2},std::pair{13u,2},std::pair{19u,4}}) {
        auto effectManifest=manifest;
        auto& profile=effectManifest.types.back();
        profile.type=type;
        profile.layers.front().kind=kind;
        profile.layers.front().priority=7;
        profile.layers.front().lit=(type!=2 && type!=13);
        profile.layers.front().composite.mode=kind==4?render::CompositeMode::half:render::CompositeMode::copy;
        auto effectInput=input;
        effectInput.entities.erase(effectInput.entities.begin());
        auto& projectile=effectInput.entities.front();
        projectile.type=type;
        std::uint32_t secondHash=0;
        if (kind==2) {
            // Four adjacent indexed frames with independent SPR origins.
            const auto indexed=sprite(true);
            constexpr unsigned table=24+768, base=table+16;
            Bytes packed(indexed.begin(),indexed.begin()+table);
            packed.resize(base);
            projectile.art=2166136261u;
            projectile.frames=4;
            projectile.bytes=53;
            for (unsigned i=0;i<4;++i) {
                word(packed,table+i*4,i*53);
                packed.insert(packed.end(),indexed.begin()+table+12,indexed.begin()+table+12+53);
                word(packed,base+i*53+12,i);
                const auto hash=mnm_lsw_frame_hash(packed.data()+base+i*53,53);
                if (!i) projectile.hash=hash;
                if (i==1) secondHash=hash;
                projectile.art=((projectile.art^53u)*16777619u^hash)*16777619u;
            }
            word(packed,4,packed.size());
            word(packed,12,4);
            write(root,"packed.spr",packed);
            effectManifest.assets.back().recipe.image="packed.spr";
        }
        projectile.cell={0,9,1};
        projectile.fine={18,303,19};
        projectile.offset={-4,6};
        effectInput.camera.column=1;
        effectInput.camera.f15=80;
        auto emptyTerrain=std::make_shared<scene::LiveTerrain>(*cache);
        auto& definition=emptyTerrain->catalog.records.front();
        for (const auto field : {0x84,0xd0,0xe0})
            std::fill_n(definition.begin()+field,4,0);
        effectInput.terrain=std::move(emptyTerrain);
        effectInput.reference=scene::LiveSceneQueueWitness{{{type==8?1364:1367,127,35,kind}},
            -256,-256,{-1,0,0},-2048};
        scene::LiveSceneWorldPlayer effects(gl,store(root),effectManifest);
        const auto admitted=effects.compare(effectInput,gl.read(legacy),[&](const auto& plan,const auto&,const auto&) {
            if (profile.layers.front().kind!=2) return;
            require(plan.queue.size()==1,"Packed effect must sort as one row");
            const auto& row=plan.queue.front();
            require(row.shade==(projectile.type==8?-42:0),"Packed effect lit/unlit shade mismatch");
            using Mode=render::CompositeMode;
            const std::array modes{Mode::copy,Mode::quarterDestination,Mode::half,Mode::quarterSource};
            unsigned pass=0;
            row.forEachRaster([&](const auto& draw) {
                require(draw.frame==pass && draw.composite.mode==modes.at(pass) &&
                        draw.anchorX==127 && draw.anchorY==35,"Packed effect pass order or anchor");
                ++pass;
            });
            require(pass==4,"Packed effect omitted continuation frames");
        });
        require(admitted.queue && admitted.queue->effectRows==1 &&
                !admitted.queue->differingRows,
                "View-zero effect lost its wrapped cell anchor, signed residual or blend kind");
        if (kind==2) {
            auto incomplete=effectInput;
            auto& last=incomplete.entities.front();
            last.frame=1;
            last.hash=secondHash;
            scene::LiveSceneWorldPlayer truncated(gl,store(root),effectManifest);
            rejected([&]{truncated.compare(incomplete,gl.read(legacy));});
            if (type==8) {
                ++effectInput.world;
                projectile.fine={0,288,16};
                effectInput.reference->rows={{{1428,124,22,kind}}};
                const auto boundary=effects.compare(effectInput,gl.read(legacy));
                require(boundary.queue && !boundary.queue->differingRows,
                        "Type 8 boundary must advance depth without moving the raster anchor");
            }
        }
        ++effectInput.world;
        effectInput.camera.column=15;
        effectInput.reference->rows.clear();
        const auto clipped=effects.compare(effectInput,gl.read(legacy));
        require(clipped.queue && !clipped.queue->effectRows && !clipped.queue->differingRows,
                "View-zero effect drew without a visit to its owning cell");
    }
    // Version 24 descriptor-driven binding (no hardcoded types table), runtime effect printers,
    // blend toggle, shading, 0x4f8960 visibility/chain-break, 4-view (0..3) geometry, and realm-neutral paths.
    {
        auto v24Manifest=manifest;
        v24Manifest.paletteModes={0};
        // Empty types table: descriptor-backed creatures and effects must bind purely by catalog hash.
        v24Manifest.types.clear();
        v24Manifest.assets.back().recipe.image="packed.spr";
        const auto indexed=sprite(true);
        constexpr unsigned table=24+768, base=table+16;
        Bytes packed(indexed.begin(),indexed.begin()+table);
        packed.resize(base);
        std::uint32_t packedArt=2166136261u, firstHash=0;
        for (unsigned i=0;i<4;++i) {
            word(packed,table+i*4,i*53);
            packed.insert(packed.end(),indexed.begin()+table+12,indexed.begin()+table+12+53);
            word(packed,base+i*53+12,i);
            const auto hash=mnm_lsw_frame_hash(packed.data()+base+i*53,53);
            if (!i) firstHash=hash;
            packedArt=((packedArt^53u)*16777619u^hash)*16777619u;
        }
        word(packed,4,packed.size());
        word(packed,12,4);
        write(root,"packed.spr",packed);
        // Also verify non-Forest Windows backslash realm path normalization.
        std::filesystem::create_directories(root/"Realms/Greek/TestRealm");
        write(root,"Realms/Greek/TestRealm/Terrain.spr",ground);
        write(root,"Realms/Greek/TestRealm/Terrain.ttd",definitions);

        auto baseV24=input;
        baseV24.entities.erase(baseV24.entities.begin());
        baseV24.mixedCellOrder=true;
        baseV24.creatureCells=scene::SceneCreatureCells{0,0,-127,true,{}};
        baseV24.camera.column=1;
        baseV24.camera.f15=80;
        auto emptyTerrain=std::make_shared<scene::LiveTerrain>(*cache);
        emptyTerrain->mapLabel="Realms\\Greek\\TestRealm";
        auto& def=emptyTerrain->catalog.records.front();
        for (const auto field : {0x84,0xd0,0xe0}) std::fill_n(def.begin()+field,4,0);
        baseV24.terrain=std::move(emptyTerrain);

        auto& ef=baseV24.entities.front();
        ef.type=77;
        ef.art=packedArt;
        ef.frames=4;
        ef.frame=0;
        ef.bytes=53;
        ef.hash=firstHash;
        ef.cell={0,9,1};
        ef.fine={18,303,19};
        ef.offset={-4,6};
        ef.effectCellOrder=0;

        using Mode=render::CompositeMode;
        struct V24Case { std::uint32_t kind; bool blend; bool lit; unsigned passes; Mode mode0; Mode mode1; };
        const std::array cases{
            V24Case{0,true,true,1,Mode::copy,Mode::copy},
            V24Case{31,true,false,1,Mode::copy,Mode::copy},
            V24Case{3,true,false,1,Mode::quarterSource,Mode::copy},
            V24Case{4,true,true,1,Mode::half,Mode::copy},
            V24Case{5,true,false,1,Mode::quarterDestination,Mode::copy},
            V24Case{2,true,false,4,Mode::copy,Mode::quarterDestination},
            V24Case{2,false,true,2,Mode::copy,Mode::copy},
        };
        scene::LiveSceneWorldPlayer v24Player(gl,store(root),v24Manifest);
        for (const auto& tc:cases) {
            ++baseV24.world;
            baseV24.effectBlendEnabled=tc.blend;
            ef.effectDraw=scene::SceneEffectDrawState{tc.kind,tc.lit,true,false,false};
            v24Player.compare(baseV24,gl.read(legacy),[&](const auto& plan,const auto&,const auto&) {
                require(plan.queue.size()==1,"V24 effect must emit one sorted row");
                const auto& row=plan.queue.front();
                require(row.kind==int(tc.kind) && row.shade==(tc.lit?-42:0),
                        "V24 effect wire kind or lit shade did not override profile");
                unsigned pass=0;
                row.forEachRaster([&](const auto& draw) {
                    if (pass==0) require(draw.composite.mode==tc.mode0,"V24 effect pass-0 blend mode");
                    if (pass==1) require(draw.composite.mode==tc.mode1,"V24 effect pass-1 blend mode");
                    require(draw.frame==pass && draw.anchorX==127 && draw.anchorY==35,"V24 effect frame or anchor");
                    ++pass;
                });
                require(pass==tc.passes,"V24 effect continuation count mismatch");
            });
        }
        // Unsupported v24 printer kind refuses cleanly with unsupportedVisual.
        {
            auto badKind=baseV24;
            ++badKind.world;
            badKind.entities.front().effectDraw=scene::SceneEffectDrawState{35,true,true,false,false};
            bool refused=false;
            try {
                v24Player.compare(badKind,gl.read(legacy));
            } catch (const scene::LiveSceneRefusal& error) {
                refused=error.reason==scene::LiveSceneRefusalReason::unsupportedVisual;
            }
            require(refused,"Unsupported v24 effect printer must refuse as unsupportedVisual");
        }
        // 0x4f8960 visibility, alwaysVisible, spectator-first, absent-first, and height-clip chain break.
        const auto countEffectRows=[&](scene::LiveSceneWorldInput caseInput) {
            caseInput.world=++baseV24.world;
            std::size_t count=0;
            v24Player.compare(caseInput,gl.read(legacy),[&](const auto& plan,const auto&,const auto&) {
                count=plan.queue.size();
            });
            return count;
        };
        // visible=false skipped.
        ef.effectDraw=scene::SceneEffectDrawState{31,false,false,true,false};
        require(countEffectRows(baseV24)==0,"V24 invisible effect must be skipped");
        // Dark cell (-20 < -42 + 15 is false) skipped unless alwaysVisible.
        baseV24.creatureCells->ownShadeFloor=-20;
        ef.effectDraw=scene::SceneEffectDrawState{31,false,true,false,false};
        require(countEffectRows(baseV24)==0,"V24 dark-cell effect without alwaysVisible must be skipped");
        ef.effectDraw=scene::SceneEffectDrawState{31,false,true,true,false};
        require(countEffectRows(baseV24)==1,"V24 dark-cell effect with alwaysVisible must draw");
        // Spectator mode (player == -1) admits only the first effect in the cell chain even when !visible.
        baseV24.creatureCells->player=-1;
        auto chainInput=baseV24;
        chainInput.entities.front().effectDraw=scene::SceneEffectDrawState{31,false,false,false,false};
        auto secondEf=chainInput.entities.front();
        secondEf.identity.slot=10;
        secondEf.identity.generation=99;
        secondEf.effectCellOrder=1;
        chainInput.entities.push_back(secondEf);
        require(countEffectRows(chainInput)==1,"V24 spectator must admit only first chain entry");
        // Absent-display first effect still consumes first-entry slot in spectator mode.
        chainInput.entities[0].display=scene::LiveSceneDisplay::absent;
        chainInput.entities[0].frame=0;
        chainInput.entities[0].bytes=0;
        chainInput.entities[0].hash=0;
        chainInput.entities[0].art=0;
        chainInput.entities[0].frames=0;
        chainInput.entities[0].offset={0,0};
        require(countEffectRows(chainInput)==0,"V24 absent first entry must advance first-flag in spectator mode");
        // Height-clipped first effect breaks out of the rest of the cell's chain even if second is visible.
        baseV24.creatureCells->player=0;
        baseV24.creatureCells->ownShadeFloor=-127;
        chainInput.creatureCells=baseV24.creatureCells;
        chainInput.entities[0].effectDraw=scene::SceneEffectDrawState{31,false,false,false,true};
        chainInput.entities[1].effectDraw=scene::SceneEffectDrawState{31,false,true,true,false};
        require(countEffectRows(chainInput)==0,"V24 height-clipped effect must break out of cell chain");

        // All four camera views (0..3) with tableless creature + effect + artifact + particle rendering.
        auto multiView=baseV24;
        multiView.camera.column=10;
        multiView.camera.row=10;
        multiView.camera.f11=128;
        multiView.camera.f15=128;
        multiView.camera.span=6;
        multiView.camera.diagonal=3;
        auto mvTerrain=std::make_shared<scene::LiveTerrain>(*multiView.terrain);
        const auto mvCell=(1u*mvTerrain->geometry.height+10u)*mvTerrain->geometry.width+10u;
        mvTerrain->geometry.cells.at(mvCell).references[1]=std::uint16_t(input.entities.front().identity.slot);
        mvTerrain->geometry.cells.at(mvCell).flags10|=1u;
        multiView.terrain=mvTerrain;
        auto mvCreature=input.entities.front();
        mvCreature.cell={10,10,1};
        mvCreature.fine={10*32+8,10*32+12,16};
        scene::SceneCreatureDrawState cdraw{};
        cdraw.facing=1;
        cdraw.kind=31;
        cdraw.shadowKind=1;
        cdraw.visible=true;
        cdraw.route=game::Point{11,10,1};
        cdraw.combatLayer=1;
        mvCreature.creatureDraw=cdraw;
        auto mvEffect=baseV24.entities.front();
        mvEffect.type=8;
        mvEffect.cell={10,10,1};
        mvEffect.fine={10*32,10*32,16};
        mvEffect.effectCellOrder=0;
        mvEffect.effectDraw=scene::SceneEffectDrawState{31,false,true,true,false};
        multiView.entities={mvCreature,mvEffect};
        multiView.artifacts={{
            {0u,std::uint32_t(mvCell),0u,31u,2u,{0,0},false,{}},
            mvEffect.bytes,mvEffect.hash,mvEffect.art,mvEffect.frames
        }};
        scene::SceneParticles mvParticles{};
        mvParticles.clip={0,0,256,192};
        mvParticles.objects.push_back({{10*32+16,10*32+16,20},1,1,scene::SceneParticleRaster::colourCopy,false,{0xf800,0,0,0}});
        multiView.particles=mvParticles;
        for (unsigned view=0;view<4;++view) {
            multiView.world=++baseV24.world;
            multiView.camera.view=view;
            multiView.creatureCells->artView=view;
            std::size_t creatureRows=0, effectRows=0, artifactRows=0, particleRows=0;
            int effectKey=0;
            v24Player.compare(multiView,gl.read(legacy),[&](const auto& plan,const auto&,const auto&) {
                for (const auto& row:plan.queue) {
                    if (row.actor && row.actor->family==game::Family::creature) ++creatureRows;
                    else if (row.actor && row.actor->family==game::Family::missileEffect) {
                        ++effectRows;
                        effectKey=row.key;
                    } else if (row.kind==8) ++particleRows;
                    else ++artifactRows;
                }
            });
            // Verify type-8 exact-boundary depth advance matches 0x4f8960 for every view 0..3.
            const int ex=10+((view==0 || view==3)?1:0);
            const int ey=10+(view<2?1:0);
            const int expectedType8Base=reconstruction::spriteDepthKey({ex*32+16,ey*32+16,16,7},view);
            // Visit priority is a multiple of 32*width / 32*height (or 0); verify low-bit alignment & non-empty rows.
            require(creatureRows==2 && effectRows==1 && artifactRows==1 && particleRows==1 &&
                    ((effectKey-expectedType8Base)%32)==0,
                    "Multi-view 0..3 tableless creature/effect/artifact/particle plan mismatch");
        }
        // SM09 SceneSession::compose rendering: selection corners, task icon, target markers,
        // vertical health bar pixels (0x58f890), and session-owned afterimage visual history ring.
        {
            const auto indexedMarker=sprite(true);
            constexpr unsigned mTable=24+768, mFrames=40, mBase=mTable+mFrames*4;
            Bytes markers(indexedMarker.begin(),indexedMarker.begin()+mTable);
            markers.resize(mBase);
            std::uint32_t markerArt=2166136261u;
            for (unsigned i=0;i<mFrames;++i) {
                word(markers,mTable+i*4,i*53);
                markers.insert(markers.end(),indexedMarker.begin()+mTable+12,indexedMarker.begin()+mTable+12+53);
                const auto hash=mnm_lsw_frame_hash(markers.data()+mBase+i*53,53);
                markerArt=((markerArt^53u)*16777619u^hash)*16777619u;
            }
            word(markers,4,markers.size());
            word(markers,12,mFrames);
            write(root,"sm09-markers.spr",markers);

            auto sm09Manifest=v24Manifest;
            sm09Manifest.assets.push_back({{assets::ResourceKind::ui,"owner-markers"},spr("sm09-markers.spr")});
            scene::LiveSceneWorldPlayer sm09Player(gl,store(root),sm09Manifest);

            auto sm09=multiView;
            sm09.camera.view=0;
            sm09.artifacts.clear();
            sm09.particles.reset();
            sm09.entities.resize(1);
            sm09.creatureCells->artView=0;
            sm09.creatureCells->player=0;
            sm09.creatureCells->ownerIcons=scene::SceneOwnerIconRules{markerArt,mFrames,-127,false};
            sm09.creatureCells->suppressAfterimages=false;
            auto& cr=sm09.entities.front();
            cr.owner=0;
            cr.width=1;
            cr.fine={10*32+8,10*32+12,16};
            cr.creatureDraw->route.reset();
            cr.creatureDraw->combatLayer.reset();
            cr.creatureDraw->shadowKind=-1;
            cr.creatureDraw->ownerIcon=scene::SceneOwnerIconState{{0,0},0u,true,false};
            scene::SceneCreatureVisualState vis{};
            vis.haste=true;
            vis.targeted=true;
            vis.selected=true;
            vis.task=2; // frame 18
            vis.secondaryAttachment=reconstruction::AnimationOffset{3,-4};
            vis.corners={{{-12,-14},{14,-12},{12,8},{-10,10}}};
            vis.healthBar=scene::SceneVerticalBar{5,12,6};
            cr.creatureDraw->visual=vis;

            // Tick 10: 1 body + 1 afterimage (kind 5) + 4 target markers (4..7) + 4 selection corners (0..3) + 1 task (18) + 1 post-queue bar.
            sm09.world=++baseV24.world;
            sm09.tick=10;
            int barX=0, barY=0;
            sm09Player.compare(sm09,gl.read(legacy),[&](const auto& plan,const auto&,const auto& rendered) {
                std::vector<std::size_t> markerFrames;
                std::vector<int> afterKinds;
                std::size_t barCount=0;
                for (const auto& row:plan.queue) {
                    if (row.draw.colourRectangle) {
                        ++barCount;
                        barX=row.draw.anchorX;
                        barY=row.draw.anchorY;
                        require(row.draw.colourRectangle->pixels.width==5 &&
                                row.draw.colourRectangle->pixels.height==12,
                                "SM09 vertical bar dimensions");
                        // Verify actual rendered OpenGL pixels match mnm_vertical_bar_pixel.
                        for (unsigned by=0;by<12;++by) {
                            for (unsigned bx=0;bx<5;++bx) {
                                const auto px=barX+int(bx), py=barY+int(by);
                                if (px>=sm09.viewport.left && px<sm09.viewport.right &&
                                    py>=sm09.viewport.top && py<sm09.viewport.bottom) {
                                    const auto want=mnm_vertical_bar_pixel(5,12,6,0,bx,by);
                                    const auto got=rendered.pixels[std::size_t(py)*rendered.width+std::size_t(px)];
                                    require(got==want,"SM09 vertical bar rendered RGB565 pixel mismatch");
                                }
                            }
                        }
                    } else if (row.draw.resource.kind==assets::ResourceKind::ui) {
                        require(row.shade==0 && row.kind==31,"SM09 corner/task marker shade or kind");
                        markerFrames.push_back(row.draw.frame);
                    } else if (row.draw.composite.mode!=render::CompositeMode::copy) {
                        afterKinds.push_back(row.kind);
                    }
                }
                require(barCount==1 && afterKinds==std::vector<int>{5} &&
                        markerFrames==std::vector<std::size_t>({4,5,6,7,0,1,18,2,3}),
                        "SM09 tick-10 target markers, selection corners, task icon, bar, or afterimage mismatch");
            });

            // Repeat tick 10 (different World, same tick): must NOT double-rotate visual history ring!
            sm09.world=++baseV24.world;
            cr.fine={10*32+16,10*32+12,16};
            sm09Player.compare(sm09,gl.read(legacy),[&](const auto& plan,const auto&,const auto&) {
                std::size_t afterCount=0;
                for (const auto& row:plan.queue)
                    if (!row.draw.colourRectangle && row.draw.resource.kind==assets::ResourceKind::creature &&
                        row.draw.composite.mode!=render::CompositeMode::copy)
                        ++afterCount;
                require(afterCount==1,"SM09 repeat presentation on same tick double-rotated visual history");
            });

            // Tick 11 -> 2 afterimages (kinds 5, 4); Tick 12 -> 3 afterimages (kinds 5, 4, 3).
            sm09.world=++baseV24.world;
            sm09.tick=11;
            sm09Player.compare(sm09,gl.read(legacy),[&](const auto& plan,const auto&,const auto&) {
                std::vector<int> afterKinds;
                for (const auto& row:plan.queue)
                    if (!row.draw.colourRectangle && row.draw.resource.kind==assets::ResourceKind::creature &&
                        row.draw.composite.mode!=render::CompositeMode::copy)
                        afterKinds.push_back(row.kind);
                require(afterKinds==std::vector<int>({5,4}),"SM09 tick-11 two-entry afterimage ring mismatch");
            });

            sm09.world=++baseV24.world;
            sm09.tick=12;
            sm09Player.compare(sm09,gl.read(legacy),[&](const auto& plan,const auto&,const auto&) {
                std::vector<int> afterKinds;
                for (const auto& row:plan.queue)
                    if (!row.draw.colourRectangle && row.draw.resource.kind==assets::ResourceKind::creature &&
                        row.draw.composite.mode!=render::CompositeMode::copy)
                        afterKinds.push_back(row.kind);
                require(afterKinds==std::vector<int>({5,4,3}),"SM09 tick-12 three-entry afterimage ring mismatch");
            });

            // flag8c forces kind 3 for all 3 afterimages; allied foreign owner uses base 34; suppress clears all.
            sm09.world=++baseV24.world;
            sm09.tick=13;
            cr.owner=1;
            cr.creatureDraw->visual->targeted=false;
            cr.creatureDraw->visual->allied=true;
            cr.creatureDraw->visual->flag8c=true;
            cr.creatureDraw->visual->task=-1;
            sm09Player.compare(sm09,gl.read(legacy),[&](const auto& plan,const auto&,const auto&) {
                std::vector<int> afterKinds;
                std::vector<std::size_t> markerFrames;
                for (const auto& row:plan.queue) {
                    if (row.draw.colourRectangle) continue;
                    if (row.draw.resource.kind==assets::ResourceKind::ui) markerFrames.push_back(row.draw.frame);
                    else if (row.draw.composite.mode!=render::CompositeMode::copy)
                        afterKinds.push_back(row.kind);
                }
                std::sort(markerFrames.begin(),markerFrames.end());
                require(afterKinds==std::vector<int>({3,3,3}) &&
                        markerFrames==std::vector<std::size_t>({34,35,36,37}),
                        "SM09 flag8c afterimage kind or allied selection corners mismatch");
            });

            sm09.world=++baseV24.world;
            sm09.tick=14;
            sm09.creatureCells->suppressAfterimages=true;
            sm09Player.compare(sm09,gl.read(legacy),[&](const auto& plan,const auto&,const auto&) {
                std::size_t afterCount=0;
                for (const auto& row:plan.queue)
                    if (!row.draw.colourRectangle && row.draw.resource.kind==assets::ResourceKind::creature &&
                        row.draw.composite.mode!=render::CompositeMode::copy)
                        ++afterCount;
                require(afterCount==0,"SM09 suppressAfterimages failed to suppress afterimages");
            });

            // New generation resets history ring cleanly to 1 entry.
            sm09.world=++baseV24.world;
            sm09.tick=15;
            sm09.creatureCells->suppressAfterimages=false;
            cr.creatureDraw->visual->flag8c=false;
            ++cr.identity.generation;
            sm09Player.compare(sm09,gl.read(legacy),[&](const auto& plan,const auto&,const auto&) {
                std::vector<int> afterKinds;
                for (const auto& row:plan.queue)
                    if (!row.draw.colourRectangle && row.draw.resource.kind==assets::ResourceKind::creature &&
                        row.draw.composite.mode!=render::CompositeMode::copy)
                        afterKinds.push_back(row.kind);
                require(afterKinds==std::vector<int>({5}),"SM09 generation change did not reset visual history");
            });

            // Completeness checks: full 7-node creature palette chain (0..6), all sprite
            // printers (2, 6, 7, 10..14, 15..30), two-pass underwater split + water-sink
            // + clipPadX, Levitate RNG lockstep, box-selection, effects 0x17 & 0x21,
            // artifact kind 2, Cure/Subvert/fading-gib/large particles, kind-9 trails,
            // runVisibility gate, and GPU-to-GPU retainedCanvas adoption.
            {
                auto gibBytes=markers;
                // Distinct valid SPR originX so fading-gib hash lookup matches uniquely.
                word(gibBytes,mBase+12,2u);
                std::uint32_t gibArt=2166136261u;
                for (unsigned i=0;i<mFrames;++i) {
                    const auto h=mnm_lsw_frame_hash(gibBytes.data()+mBase+i*53,53);
                    gibArt=((gibArt^53u)*16777619u^h)*16777619u;
                }
                write(root,"gib-test.spr",gibBytes);

                auto fullManifest=sm09Manifest;
                fullManifest.creatureFullPaletteChain=true;
                fullManifest.creatureRedBoost=true;
                fullManifest.creatureBlueTint=true;
                fullManifest.blueTerrainPalette=reconstruction::BlueTerrainPaletteConfig{40,60,2.2,{-0.3,0.1,0.7}};
                fullManifest.assets.push_back({{assets::ResourceKind::ui,"fly-particles"},spr("sm09-markers.spr")});
                fullManifest.assets.push_back({{assets::ResourceKind::ui,"cure-particles"},spr("sm09-markers.spr")});
                fullManifest.assets.push_back({{assets::ResourceKind::ui,"subvert-particles"},spr("sm09-markers.spr")});
                fullManifest.assets.push_back({{assets::ResourceKind::ui,"trail-lines"},spr("sm09-markers.spr")});
                fullManifest.assets.push_back({{assets::ResourceKind::ui,"gib-test"},spr("gib-test.spr")});
                scene::LiveSceneWorldPlayer fullPlayer(gl,store(root),fullManifest);

                // 1. Creature palettes 0..6, two-pass bottom-split, water-sink, clipPadX,
                //    box-selection (+32 without enemy red palette), Levitate jitter, +0x855 history frame,
                //    +0x821 secondary shade reset, and all secondary printers (6,7,10,11,12..14,15..30).
                auto comp=sm09;
                comp.creatureCells->ownerIcons.reset();
                comp.entities.resize(1);
                auto& unit=comp.entities.front();
                unit.owner=1; // enemy
                unit.creatureDraw->visual.reset();
                unit.creatureDraw->ownerIcon.reset();
                unit.creatureDraw->pointerHit=true;
                unit.creatureDraw->aliveOrRaiseDead=true;
                unit.creatureDraw->shadeDamage=-20;
                unit.creatureDraw->resetSecondaryShade=true;
                unit.creatureDraw->historyFrameOverride=1u;
                comp.boxSelectRect=reconstruction::TerrainViewport{0,0,256,192};
                comp.clipPadX=8;
                comp.highRes=true;
                comp.shadowClipLayer=1u;
                comp.runVisibility=false;
                for (unsigned pal=0;pal<=6;++pal) {
                    comp.world=++baseV24.world;
                    comp.tick=20+pal;
                    unit.creatureDraw->paletteIndex=pal;
                    unit.creatureDraw->waterSinkDelta=(pal==4)?1:-30000;
                    unit.creatureDraw->secondaryKinds={int(pal==0?6:pal==1?7:pal==2?10:pal==3?11:pal==4?12:pal==5?14:25),-1};
                    fullPlayer.compare(comp,gl.read(legacy),[&](const auto& plan,const auto&,const auto&) {
                        std::size_t bodyEntries=0, twoPassContinuations=0, secEntries=0;
                        for (const auto& entry:plan.queue) {
                            if (entry.actor && entry.actor->family==game::Family::creature) {
                                if (entry.kind==31) {
                                    ++bodyEntries;
                                    twoPassContinuations+=entry.continuations.size();
                                } else {
                                    ++secEntries;
                                }
                            }
                        }
                        require(bodyEntries==1 && secEntries==1 && twoPassContinuations>=1,
                                "Extended creature palette, printer, or two-pass underwater split missing");
                    });
                }

                // 2. Effects 0x17 (terrain block) & 0x21 (totem marker), artifact kind 2,
                //    Cure/Subvert/fading-gib/large colour & additive particles, and kind-9 trails.
                comp.world=++baseV24.world;
                comp.tick=30;
                comp.boxSelectRect.reset();
                comp.clipPadX=0;
                comp.shadowClipLayer.reset();
                unit.creatureDraw->paletteIndex=0;
                unit.creatureDraw->waterSinkDelta=-30000;
                unit.creatureDraw->secondaryKinds={-1,-1};
                unit.creatureDraw->levitateJitter=true;

                // Effect 0x17 (terrain block) & 0x21 (totem marker)
                const auto& terrainBytes=ground;
                const auto terrainSprite=std::get<assets::Sprite>(assets::decodeSprite(terrainBytes));
                const auto& tf0=terrainSprite.frames.at(0);
                scene::LiveSceneEntity eff17{};
                eff17.identity={game::Family::missileEffect,5,1};
                eff17.type=0x17u;
                eff17.owner=0;
                eff17.width=1;
                eff17.cell={10,10,1};
                eff17.fine={10*32+16,10*32+16,16};
                eff17.display=scene::LiveSceneDisplay::frame;
                eff17.frame=0;
                eff17.frames=comp.terrainFrames;
                eff17.art=comp.terrainArt;
                eff17.bytes=tf0.encodedSize;
                eff17.hash=mnm_lsw_frame_hash(terrainBytes.data()+tf0.sourceOffset,tf0.encodedSize);
                eff17.effectCellOrder=0;
                eff17.effectDraw=scene::SceneEffectDrawState{0,true,true,true,false};

                scene::LiveSceneEntity eff21{};
                eff21.identity={game::Family::missileEffect,6,1};
                eff21.type=0x21u;
                eff21.owner=0;
                eff21.width=1;
                eff21.cell={10,10,1};
                eff21.fine={10*32+16,10*32+16,16};
                eff21.display=scene::LiveSceneDisplay::frame;
                eff21.frame=26;
                eff21.frames=mFrames;
                eff21.art=markerArt;
                eff21.bytes=53;
                eff21.hash=mnm_lsw_frame_hash(markers.data()+mBase+26*53,53);
                eff21.offset={2,-30};
                eff21.effectCellOrder=1;
                eff21.effectDraw=scene::SceneEffectDrawState{0,false,true,true,false};
                comp.entities={unit,eff17,eff21};

                // Extended particles: Cure, Subvert, Fading Gib (all 4 phases), 4x3 colour, 3x4 additive.
                scene::SceneParticles extP{};
                extP.clip={0,0,256,192};
                extP.flies.randomWords.fill(0x12345678u);
                extP.cure={markerArt,mFrames,{}};
                extP.subvert={markerArt,mFrames,{}};
                const auto gibHash=mnm_lsw_frame_hash(gibBytes.data()+mBase,53);
                extP.objects.push_back({{10*32+16,10*32+16,20},4,4,scene::SceneParticleRaster::cure,true});
                extP.objects.push_back({{10*32+16,10*32+16,20},4,4,scene::SceneParticleRaster::subvert,true});
                for (std::uint32_t phase:{90u,60u,40u,10u}) {
                    scene::SceneParticleSource g{{10*32+16,10*32+16,20},4,4,scene::SceneParticleRaster::fadingGib,true};
                    g.gib=scene::SceneParticleGib{gibArt,mFrames,0u,53u,gibHash,0,0,phase,{}};
                    extP.objects.push_back(std::move(g));
                }
                {
                    scene::SceneParticleSource c{{10*32+16,10*32+16,20},4,3,scene::SceneParticleRaster::extendedColour,true};
                    c.extendedMode=0;
                    c.extendedPixels.assign(12,0x07e0u);
                    extP.objects.push_back(std::move(c));
                }
                {
                    scene::SceneParticleSource a{{10*32+16,10*32+16,20},3,4,scene::SceneParticleRaster::extendedAdditive,true,{4,8,4,0}};
                    extP.objects.push_back(std::move(a));
                }
                comp.particles=std::move(extP);

                // Kind-9 trail segment crossing voxel boundary.
                scene::SceneTrails tr{};
                tr.art=markerArt;
                tr.frames=mFrames;
                tr.segments.push_back({{10*32+4,10*32+4,20},{11*32+8,10*32+12,20},0u,0,0});
                comp.trails=std::move(tr);

                fullPlayer.compare(comp,gl.read(legacy),[&](const auto& plan,const auto&,const auto&) {
                    std::size_t trailEntries=0, trailStamps=0, eff17Count=0, eff21Count=0, partCount=0;
                    for (const auto& entry:plan.queue) {
                        if (entry.kind==9) {
                            ++trailEntries;
                            trailStamps+=1+entry.continuations.size();
                        } else if (entry.kind==8) {
                            ++partCount;
                        } else if (entry.actor && entry.actor->family==game::Family::missileEffect) {
                            if (entry.actor->slot==5) ++eff17Count;
                            if (entry.actor->slot==6) ++eff21Count;
                        }
                    }
                    require(eff17Count==1 && eff21Count==1 && partCount==8 && trailEntries>=1 && trailStamps>=2,
                            "Effects 0x17/0x21, extended particles, or kind-9 trails missing from plan");
                });

                // Verify Cure/Subvert conditional 1-vs-2-draw RNG advancement (0x549730/0x549ba0):
                // - When ((r & 0x7fffffff) % 100) <= 50: consumes 1 draw and skips rasterization.
                // - When ((r & 0x7fffffff) % 100) > 50: consumes 2 draws (gate + frame pick).
                // Confirmed by checking which RNG word a trailing Fly particle consumes.
                for (const bool shouldDraw : {false, true}) {
                    auto rngTest = comp;
                    rngTest.world = ++baseV24.world;
                    rngTest.tick = shouldDraw ? 32u : 31u;
                    rngTest.entities.clear();
                    rngTest.edits.clear();
                    rngTest.creatureCells.reset();
                    rngTest.trails.reset();
                    scene::SceneParticles p{};
                    p.clip = {0, 0, 256, 192};
                    p.flies.art = markerArt;
                    p.flies.frames = mFrames;
                    p.flies.randomFirst = 0;
                    p.flies.randomSecond = 103;
                    // Seed R250 so draw #1 is 50 (skip) or 51 (draw), draw #2 is 3, draw #3 is 7.
                    p.flies.randomWords.fill(0u);
                    p.flies.randomWords[0] = shouldDraw ? 51u : 50u;
                    p.flies.randomWords[1] = 3u;
                    p.flies.randomWords[2] = 7u;
                    p.cure = {markerArt, mFrames, {}};
                    // Reverse slot order: slot 1 sorts first (Cure), slot 0 sorts second (Fly at deeper layer).
                    p.objects.push_back({{10*32+16, 10*32+16, 36}, 4, 4, scene::SceneParticleRaster::fly, true});
                    p.objects.push_back({{10*32+16, 10*32+16, 20}, 4, 4, scene::SceneParticleRaster::cure, true});
                    rngTest.particles = std::move(p);
                    fullPlayer.compare(rngTest, gl.read(legacy), [&](const auto& plan, const auto&, const auto&) {
                        std::vector<const scene::SceneFrameEntry*> k8;
                        for (const auto& e : plan.queue)
                            if (e.kind == 8) k8.push_back(&e);
                        require(k8.size() == 2, "Expected Cure + Fly kind-8 rows in RNG parity test");
                        require(k8[0]->rasterize == shouldDraw,
                                "Cure <=50 skip / >50 draw gate did not match 0x549730");
                        if (shouldDraw) {
                            require(k8[0]->draw.frame == (3u % mFrames),
                                    "Cure >50 path did not use 2nd RNG draw for frame selection");
                        }
                        const auto expectedFlyFrame = (shouldDraw ? 7u : 3u) % mFrames;
                        require(k8[1]->rasterize && k8[1]->draw.frame == expectedFlyFrame,
                                "Trailing Fly frame proved wrong Cure RNG draw count (must be 1 on skip, 2 on draw)");
                    });
                }

                // 3. GPU-to-GPU retainedCanvas adoption: verify uncovered viewport pixels
                //    retain the supplied prior GPU surface (0x1234) instead of clearing to 0x2124,
                //    with zero extra readbacks during drawScene.
                const auto priorSurf=gl.create({384,240,std::vector<std::uint32_t>(384*240,0x1234u)},
                                               {16,{0xf800,0x07e0,0x001f}});
                const auto priorFrame=gl.presentGpu(priorSurf);
                comp.world=++baseV24.world;
                comp.tick=33;
                comp.entities.clear();
                comp.edits.clear();
                comp.creatureCells.reset();
                comp.particles.reset();
                comp.trails.reset();
                const auto readsBefore=gl.stats().nativeReadbacks;
                const auto retainedOut=fullPlayer.drawScene(comp,&priorFrame);
                require(gl.stats().nativeReadbacks==readsBefore,
                        "GPU retainedCanvas adoption performed an unexpected CPU readback");
                gl.importGpu565(capture,retainedOut);
                const auto retainedImg=gl.read(capture);
                require(std::count(retainedImg.pixels.begin(),retainedImg.pixels.end(),0x1234u)>0 &&
                        std::count(retainedImg.pixels.begin(),retainedImg.pixels.end(),0x2124u)==0,
                        "retainedCanvas did not preserve prior GPU pixels in uncovered viewport areas");
                gl.destroy(priorSurf);
            }
        }
    }
    scene::LiveSceneWorldPlayer player(gl,store(root),manifest);
    auto pixels=[&](const scene::LiveSceneWorldInput& source,scene::LiveSceneComparison* sample=nullptr,
                    bool compareComposition=false) {
        gl.importGpu565(capture,player.draw(source,legacy,sample,compareComposition));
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
    scene::LiveSceneComparison sample;
    const auto first=pixels(shadow,&sample);
    require(sample.pixels==256*192 && sample.different>0 && sample.different<=sample.pixels,
            "Live SceneSession comparison did not use the World viewport");
    require(sample.queue && sample.queue->creatureRows==1 && sample.queue->effectRows==1 &&
            sample.queue->referenceRows==2 && sample.queue->referenceHidden==1 &&
            sample.queue->referenceTies==1 && sample.queue->differingTieRows>0 &&
            sample.queue->firstDifference==0 && sample.queue->groundMatches,
            "Mixed comparison lost a semantic layer, ordinal, visibility or ground result");
    {
        render::GlBlitter shadowRenderer;
        scene::LiveSceneWorldPlayer independent(shadowRenderer,store(root),manifest);
        const auto residentResources=gl.stats().surfaces;
        const auto observed=independent.compare(shadow,gl.read(legacy));
        require(observed.queue && observed.queue->groundMatches &&
                observed.pixels==sample.pixels && observed.different==sample.different &&
                gl.stats().surfaces==residentResources && shadowRenderer.stats().nativeReadbacks==1,
                "Shadow comparison changed resident GPU allocations or its pixel comparison");
    }
    require(first.back()==0x001f && std::count(first.begin(),first.end(),0xf800)>0,
            "Scene viewport crop lost original outside pixels or live body");
    input.world=4;
    scene::LiveSceneComparison composition;
    require(pixels(input,&composition,true)==first,"Paused redraw advanced a presentation clock");
    require(composition.pixels==sample.pixels && composition.different==sample.different &&
            composition.outsidePixels==384*240-256*192 && !composition.differentOutside && !composition.queue,
            "Comparison of the actual viewport composite lost HUD pixels or required a queue witness");
    {
        render::GlBlitter candidateRenderer;
        scene::LiveSceneWorldPlayer independent(candidateRenderer,store(root),manifest);
        const auto residentResources=gl.stats().surfaces;
        const auto referenceReads=gl.stats().nativeReadbacks;
        scene::LiveSceneComparison separate;
        const auto frame=independent.drawComposed(input,[&]{return gl.read(legacy);},separate);
        require(frame.valid() && separate.pixels==composition.pixels &&
                separate.different==composition.different && separate.outsidePixels==composition.outsidePixels &&
                !separate.differentOutside && gl.stats().surfaces==residentResources &&
                gl.stats().nativeReadbacks==referenceReads+1 && candidateRenderer.stats().nativeReadbacks==1,
                "Independent candidate composition changed resident allocations or the pixel gate");
    }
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

    // Verify ResidentLiveScene opt-in pixel-diff vs default host-side bypass
    // and WorldRollingSession::consumeResident bypass + fallback continuity.
    {
        const auto savedPresent=qEnvironmentVariable(MNM_LSW_FOREST_PRESENT);
        const auto savedCompare=qEnvironmentVariable(MNM_LSW_COMPARE_FRAMES);
        const auto savedPe32=qEnvironmentVariable(MNM_LSW_PE32_DRAW_BYPASS);
        const bool hadPresent=qEnvironmentVariableIsSet(MNM_LSW_FOREST_PRESENT);
        const bool hadCompare=qEnvironmentVariableIsSet(MNM_LSW_COMPARE_FRAMES);
        const bool hadPe32=qEnvironmentVariableIsSet(MNM_LSW_PE32_DRAW_BYPASS);
        const auto restoreEnv=[&] {
            if (hadPresent) qputenv(MNM_LSW_FOREST_PRESENT,savedPresent.toUtf8());
            else qunsetenv(MNM_LSW_FOREST_PRESENT);
            if (hadCompare) qputenv(MNM_LSW_COMPARE_FRAMES,savedCompare.toUtf8());
            else qunsetenv(MNM_LSW_COMPARE_FRAMES);
            if (hadPe32) qputenv(MNM_LSW_PE32_DRAW_BYPASS,savedPe32.toUtf8());
            else qunsetenv(MNM_LSW_PE32_DRAW_BYPASS);
        };
        try {
            const auto manifestPath=root/"host-bypass-manifest.json";
            {
                QFile mf(QString::fromStdString(manifestPath.string()));
                require(mf.open(QIODevice::WriteOnly|QIODevice::Truncate),"Cannot write host bypass manifest");
                mf.write(R"({
  "version": 1,
  "terrain": {"kind": "terrain", "name": "world"},
  "assets": [
    {"id": {"kind": "terrain", "name": "world"}, "image": "Realms/Greek/TestRealm/Terrain.spr", "terrainCatalog": "Realms/Greek/TestRealm/Terrain.ttd"},
    {"id": {"kind": "creature", "name": "body"}, "image": "body.spr", "animation": "body.ani"},
    {"id": {"kind": "ui", "name": "owner-markers"}, "image": "sm09-markers.spr"}
  ],
  "types": []
})");
            }
            const auto bypassChannelPath=root/"host-bypass-world.bin";
            const auto idxGround=sprite(true);
            const auto bypassArt=std::make_shared<Bytes>(idxGround.begin()+857,idxGround.begin()+910);
            std::fill(bypassArt->begin()+28,bypassArt->begin()+32,0);
            bypassArt->resize(53+512);
            (*bypassArt)[57]=0xe0; (*bypassArt)[58]=0x07;
            const auto makeRollingStream=[&](std::uint32_t canvas,std::uint32_t w,std::uint32_t h,
                                             std::uint16_t fillColour,bool defineCanvas) {
                legacy::CanvasProducerStream stream;
                stream.version=3;
                std::uint32_t opSeq=1;
                if (defineCanvas) {
                    legacy::CanvasProducer create{};
                    create.fields={96,opSeq++,MNM_PRODUCER_CREATE,canvas,0,w,h,w,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0};
                    stream.operations.push_back(std::move(create));
                    legacy::CanvasProducer initFill{};
                    initFill.fields={96,opSeq++,MNM_PRODUCER_FILL,canvas,0,w,h,w,0,0,0,0,w,h,0,0,0,0,0,0,0,0,0,0};
                    stream.operations.push_back(std::move(initFill));
                }
                legacy::CanvasProducer enter{};
                enter.fields={96,opSeq++,MNM_PRODUCER_QUEUE_ENTRY,canvas,0,w,h,w,0,0,0,0,0,0,1,0,0,0,0,0,0,0,0,0};
                stream.operations.push_back(std::move(enter));
                legacy::CanvasProducer raster{};
                raster.fields={96+53+512,opSeq++,MNM_PRODUCER_RASTER,canvas,0,w,h,w,
                    64,64,0,0,w,h,0,2,0,1,53+512,53,512,0,0x5003c9,0};
                raster.ownedPayload=bypassArt;
                stream.operations.push_back(std::move(raster));
                legacy::CanvasProducer rect{};
                rect.fields={96+8,opSeq++,MNM_PRODUCER_COLOUR_RECT,canvas,0,w,h,w,
                    8,8,0,0,w,h,0,0,0,0,8,2,2,0,0,0};
                rect.payload={std::uint8_t(fillColour&0xff),std::uint8_t(fillColour>>8),
                              std::uint8_t(fillColour&0xff),std::uint8_t(fillColour>>8),
                              std::uint8_t(fillColour&0xff),std::uint8_t(fillColour>>8),
                              std::uint8_t(fillColour&0xff),std::uint8_t(fillColour>>8)};
                stream.operations.push_back(std::move(rect));
                legacy::CanvasProducer check{};
                check.fields={96,opSeq++,MNM_PRODUCER_CHECKPOINT,canvas,0,w,h,w,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0};
                stream.operations.push_back(std::move(check));
                legacy::CanvasProducer ret{};
                ret.fields={96,opSeq++,MNM_PRODUCER_QUEUE_RETURN,canvas,0,w,h,w,0,0,0,0,0,0,1,0,0,0,0,0,0,0,0,0};
                stream.operations.push_back(std::move(ret));
                return stream;
            };

            // 1. Default forest_present without MNM_LIVE_SCENE_COMPARE_FRAMES (and with "0") enables host bypass with 0 readbacks.
            qputenv(MNM_LSW_FOREST_PRESENT,"1");
            qunsetenv(MNM_LSW_COMPARE_FRAMES);
            {
                ResidentLiveScene live(bypassChannelPath.string(),0x42424242ull,root.string(),manifestPath.string());
                require(live.hostBypassActive(),"Host bypass must be active when MNM_LIVE_SCENE_COMPARE_FRAMES is unset");
                auto bypassInput=std::make_shared<scene::LiveSceneWorldInput>(input);
                bypassInput->world=1;
                bypassInput->camera.mode=0;
                bypassInput->camera.view=2;
                bypassInput->viewport={0,0,384,240};
                bypassInput->traversalViewport={32,16,416,320};
                auto bypassTerrain=std::make_shared<scene::LiveTerrain>(*cache);
                bypassTerrain->mapLabel="Realms\\Greek\\TestRealm";
                bypassInput->terrain=bypassTerrain;
                bypassInput->entities.clear();

                legacy::WorldRollingSession rolling(gl,store(root),false,true,true,true);
                const auto readsBefore=gl.stats().nativeReadbacks;
                // World 1: bypassed by SceneSession — 0 legacy draws, 0 readbacks.
                const auto s1=makeRollingStream(1,384,240,0x001fu,true);
                const auto f1=rolling.consumeResident(1,s1,nullptr,[&](render::SurfaceId surface) {
                    return live.drawBypass(gl,bypassInput,surface);
                });
                live.viewportImported(1);
                require(f1.valid() && rolling.completed()==1 && rolling.bypassedWorlds()==1 &&
                        rolling.profile().visibleDraws==0 && rolling.worldReadbacks()==0 &&
                        gl.stats().nativeReadbacks==readsBefore && live.comparisonReadbacks()==0,
                        ("Host-side bypass ran compatibility draws or performed GPU readbacks: "+
                         live.report()["last_refusal"].toString().toStdString()).c_str());

                // World 2: fallback when SceneSession refuses (null input) — compatibility draws execute cleanly.
                const auto s2=makeRollingStream(1,384,240,0x001fu,false);
                const auto f2=rolling.consumeResident(2,s2,nullptr,[&](render::SurfaceId surface) {
                    return live.drawBypass(gl,nullptr,surface);
                });
                live.viewportImported(2);
                require(f2.valid() && rolling.completed()==2 && rolling.bypassedWorlds()==1 &&
                        rolling.profile().visibleDraws>0 && gl.stats().nativeReadbacks==readsBefore,
                        "Host-side bypass refusal did not fall back cleanly to compatibility World draws");

                // World 3: bypass resumes cleanly after fallback with 0 readbacks.
                auto bypassInput3=std::make_shared<scene::LiveSceneWorldInput>(*bypassInput);
                bypassInput3->world=3;
                bypassInput3->tick+=1;
                const auto s3=makeRollingStream(1,384,240,0x001fu,false);
                const auto f3=rolling.consumeResident(3,s3,nullptr,[&](render::SurfaceId surface) {
                    return live.drawBypass(gl,bypassInput3,surface);
                });
                live.viewportImported(3);
                require(f3.valid() && rolling.completed()==3 && rolling.bypassedWorlds()==2 &&
                        rolling.profile().visibleDraws==0 && gl.stats().nativeReadbacks==readsBefore,
                        "Host-side bypass did not resume cleanly after compatibility fallback");

                const auto rep=live.report();
                const auto fp=rep["forest_presentation"].toObject();
                const auto pc=rep["pixel_comparison"].toObject();
                require(fp["host_bypass"].toBool() && !fp["diagnostic_pixel_diff"].toBool() &&
                        fp["host_bypass_worlds"].toString()=="2" && fp["native_imports"].toString()=="2" &&
                        fp["compatibility_imports"].toString()=="1" && fp["resumed_imports"].toString()=="1" &&
                        fp["candidate_readbacks"].toString()=="0" && pc["frames"].toInt()==0 &&
                        pc["readbacks"].toString()=="0" &&
                        fp["views"].toArray()[2].toString()=="2" &&
                        fp["realms"].toObject()["Realms/Greek/TestRealm"].toString()=="2",
                        "Host-side bypass report fields mismatch");
                live.retire();
            }

            // Explicit MNM_LIVE_SCENE_COMPARE_FRAMES=0 also keeps host bypass active.
            qputenv(MNM_LSW_COMPARE_FRAMES,"0");
            {
                const auto zeroChannelPath=root/"host-bypass-zero.bin";
                ResidentLiveScene live(zeroChannelPath.string(),0x42424243ull,root.string(),manifestPath.string());
                require(live.hostBypassActive(),"MNM_LIVE_SCENE_COMPARE_FRAMES=0 must keep host bypass active");
                live.retire();
            }

            // Opt-in MNM_LIVE_SCENE_COMPARE_FRAMES=4 disables host bypass and enables diagnostic pixel-diff.
            qputenv(MNM_LSW_COMPARE_FRAMES,"4");
            qunsetenv(MNM_LSW_PE32_DRAW_BYPASS);
            {
                const auto diffChannelPath=root/"host-bypass-diff.bin";
                ResidentLiveScene live(diffChannelPath.string(),0x42424244ull,root.string(),manifestPath.string());
                require(!live.hostBypassActive(),"Opt-in MNM_LIVE_SCENE_COMPARE_FRAMES must disable host bypass");
                const auto fp=live.report()["forest_presentation"].toObject();
                require(!fp["host_bypass"].toBool() && fp["diagnostic_pixel_diff"].toBool() &&
                        !fp["pe32_draw_bypass"].toBool(),
                        "Opt-in diagnostic pixel-diff report flags mismatch");
                live.retire();
            }

            // PE32 draw-consumer bypass contract: zero-raster batch (h[13]=2, h[14]=0, r[20]=3)
            // requires host bypass, rejects diagnostic pixel-diff combination, rejects malformed
            // counts, and refuses fallback to an empty compatibility World.
            qputenv(MNM_LSW_PE32_DRAW_BYPASS,"1");
            rejected([&] {
                const auto badPath=root/"pe32-bypass-diff-bad.bin";
                ResidentLiveScene bad(badPath.string(),0x42424245ull,root.string(),manifestPath.string());
            });
            qunsetenv(MNM_LSW_COMPARE_FRAMES);
            {
                const auto pe32ChannelPath=root/"pe32-bypass-world.bin";
                ResidentLiveScene live(pe32ChannelPath.string(),0x42424246ull,root.string(),manifestPath.string());
                const auto fp=live.report()["forest_presentation"].toObject();
                require(live.hostBypassActive() && fp["pe32_draw_bypass"].toBool(),
                        "PE32 draw-consumer bypass flag did not activate under host bypass");

                auto makeEmptyBatchRequest=[&](unsigned h13,unsigned h14,unsigned seq) {
                    std::vector<std::uint8_t> req(64+h14*16,0);
                    std::memcpy(req.data(),MNM_WORLD_BATCH_REQUEST,8);
                    word(req,8,5);
                    word(req,12,64);
                    word(req,16,1);
                    word(req,20,1);
                    word(req,24,seq);
                    word(req,28,1);
                    word(req,32,800);
                    word(req,36,600);
                    word(req,40,800);
                    word(req,44,h14*16);
                    word(req,48,2166136261u);
                    word(req,52,h13);
                    word(req,56,h14);
                    word(req,60,h14);
                    return req;
                };
                auto makePe32BypassSource=[&](bool includeRaster,unsigned retMode) {
                    legacy::CanvasProducerStream s;
                    s.version=3;
                    std::uint32_t opSeq=1;
                    legacy::CanvasProducer create{};
                    create.fields={96,opSeq++,MNM_PRODUCER_CREATE,1,0,800,600,800,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0};
                    s.operations.push_back(std::move(create));
                    legacy::CanvasProducer fill{};
                    fill.fields={96,opSeq++,MNM_PRODUCER_FILL,1,0,800,600,800,0,0,0,0,800,600,0,0,0,0,0,0,0,0,0,0};
                    s.operations.push_back(std::move(fill));
                    legacy::CanvasProducer enter{};
                    enter.fields={96,opSeq++,MNM_PRODUCER_QUEUE_ENTRY,1,0,800,600,800,0,0,0,0,0,0,1,0,0,0,0,0,0,0,0,0};
                    s.operations.push_back(std::move(enter));
                    if (includeRaster) {
                        legacy::CanvasProducer raster{};
                        raster.fields={96+53+512,opSeq++,MNM_PRODUCER_RASTER,1,0,800,600,800,
                            64,64,0,0,800,600,0,2,0,1,53+512,53,512,0,0x5003c9,0};
                        raster.ownedPayload=bypassArt;
                        s.operations.push_back(std::move(raster));
                    }
                    if (retMode) {
                        legacy::CanvasProducer check{};
                        check.fields={96,opSeq++,MNM_PRODUCER_CHECKPOINT,1,0,800,600,800,0,0,0,0,0,0,1,4,0,0,0,0,0,0,0,0};
                        s.operations.push_back(std::move(check));
                        legacy::CanvasProducer ret{};
                        ret.fields={96,opSeq++,MNM_PRODUCER_QUEUE_RETURN,1,0,800,600,800,0,0,0,0,0,0,1,0,0,1,0,0,retMode,0,0,0};
                        s.operations.push_back(std::move(ret));
                    }
                    return s;
                };
                // Negative wire checks: non-bypass 0 rasters refused; bypass canonicalV3 refused; bypass with raster refused.
                rejected([&]{
                    auto req=makeEmptyBatchRequest(1,0,3);
                    legacy::validateWorldRasterBatch(req,1,1,3,1,800,600,0,{},legacy::WorldBatchSourcePolicy::ownedV5);
                });
                rejected([&]{
                    auto req=makeEmptyBatchRequest(MNM_WORLD_BATCH_SCENE_BYPASS,0,3);
                    word(req,8,3);
                    legacy::validateWorldRasterBatch(req,1,1,3,1,800,600,0,{},legacy::WorldBatchSourcePolicy::canonicalV3);
                });
                rejected([&]{
                    auto badStream=makePe32BypassSource(true,MNM_WORLD_RETURN_SCENE_BYPASS);
                    legacy::validateRollingQueue(badStream);
                });
                // Positive handoff + return + WorldRollingSession::consumeResident bypass (0 rasters, 0 readbacks).
                auto req=makeEmptyBatchRequest(MNM_WORLD_BATCH_SCENE_BYPASS,0,3);
                auto handoff=legacy::prepareOwnedRollingHandoff(makePe32BypassSource(false,0),req,true);
                require(handoff.batch.header[13]==MNM_WORLD_BATCH_SCENE_BYPASS && handoff.batch.header[14]==0 &&
                        handoff.stream.operations.back().fields[20]==MNM_WORLD_RETURN_SCENE_BYPASS,
                        "PE32 draw-consumer bypass handoff header/return mismatch");
                legacy::CanvasProducer actualCheck{};
                actualCheck.fields={96,handoff.checkpointSequence,10,1,0,800,600,800,0,0,0,0,0,0,handoff.checkpointOracle,4,1,0,0,0,0,0,0,0};
                legacy::CanvasProducer actualRet{};
                actualRet.fields={96,handoff.checkpointSequence+1,12,1,0,800,600,800,0,0,0,0,0,0,1,0,0,1,0,0,MNM_WORLD_RETURN_SCENE_BYPASS,0,0,0};
                legacy::verifyRollingHandoffReturn(handoff,actualCheck,actualRet,true);
                actualRet.fields[20]=2;
                rejected([&]{legacy::verifyRollingHandoffReturn(handoff,actualCheck,actualRet,true);});

                // WorldRollingSession accepts PE32-bypassed World when hostBypass draws it, and refuses when hostBypass returns {}.
                auto pe32Input=std::make_shared<scene::LiveSceneWorldInput>(input);
                pe32Input->world=1;
                pe32Input->surface={800,600};
                pe32Input->viewport={0,0,800,600};
                pe32Input->traversalViewport={32,16,832,680};
                pe32Input->camera.mode=0;
                pe32Input->camera.view=0;
                auto pe32Terrain=std::make_shared<scene::LiveTerrain>(*cache);
                pe32Terrain->mapLabel="Realms\\Greek\\TestRealm";
                pe32Input->terrain=pe32Terrain;
                pe32Input->entities.clear();

                legacy::WorldRollingSession rollingOk(gl,store(root),false,true,true,true);
                const auto readsBefore=gl.stats().nativeReadbacks;
                const auto pf=rollingOk.consumeResident(1,handoff.stream,nullptr,[&](render::SurfaceId surface) {
                    return live.drawBypass(gl,pe32Input,surface);
                });
                require(pf.valid() && rollingOk.completed()==1 && rollingOk.bypassedWorlds()==1 &&
                        rollingOk.profile().visibleDraws==0 && gl.stats().nativeReadbacks==readsBefore,
                        "PE32-bypassed zero-raster World failed in WorldRollingSession::consumeResident");

                legacy::WorldRollingSession rollingRefuse(gl,store(root),false,true,true,true);
                rejected([&]{
                    rollingRefuse.consumeResident(1,handoff.stream,nullptr,[&](render::SurfaceId) {
                        return render::GpuFrame{};
                    });
                });
                live.retire();
            }

            // SM14 PE32 full original-drawing bypass contract (producer+sort+sweep+consumer:
            // h[13]=3, h[14]=0, r[20]=4): requires MNM_LIVE_SCENE_PE32_DRAW_BYPASS=1,
            // MNM_LIVE_SCENE_FOREST_PRESENT=1, and host bypass (COMPARE_FRAMES unset or 0).
            qunsetenv(MNM_LSW_PE32_DRAW_BYPASS);
            qputenv(MNM_LSW_PE32_PRODUCER_BYPASS,"1");
            rejected([&] {
                const auto badPath=root/"pe32-prod-no-draw-bad.bin";
                ResidentLiveScene bad(badPath.string(),0x42424247ull,root.string(),manifestPath.string());
            });
            qputenv(MNM_LSW_PE32_DRAW_BYPASS,"1");
            qputenv(MNM_LSW_COMPARE_FRAMES,"4");
            rejected([&] {
                const auto badPath=root/"pe32-prod-diff-bad.bin";
                ResidentLiveScene bad(badPath.string(),0x42424248ull,root.string(),manifestPath.string());
            });
            qunsetenv(MNM_LSW_COMPARE_FRAMES);
            {
                const auto prodChannelPath=root/"pe32-producer-bypass-world.bin";
                ResidentLiveScene live(prodChannelPath.string(),0x42424249ull,root.string(),manifestPath.string());
                const auto fp=live.report()["forest_presentation"].toObject();
                require(live.hostBypassActive() && fp["pe32_draw_bypass"].toBool() &&
                        fp["pe32_producer_bypass"].toBool(),
                        "SM14 PE32 producer bypass flag did not activate under host+draw bypass");

                std::vector<std::uint8_t> fullReq(64,0);
                std::memcpy(fullReq.data(),MNM_WORLD_BATCH_REQUEST,8);
                word(fullReq,8,5); word(fullReq,12,64); word(fullReq,16,1); word(fullReq,20,1);
                word(fullReq,24,3); word(fullReq,28,1); word(fullReq,32,800); word(fullReq,36,600);
                word(fullReq,40,800); word(fullReq,44,0); word(fullReq,48,2166136261u);
                word(fullReq,52,MNM_WORLD_BATCH_FULL_SCENE_BYPASS);
                word(fullReq,56,0); word(fullReq,60,0);

                // Negative wire checks: canonicalV3 refused; raster present refused; wrong return mode refused.
                rejected([&]{
                    auto badReq=fullReq; word(badReq,8,3);
                    legacy::validateWorldRasterBatch(badReq,1,1,3,1,800,600,0,{},legacy::WorldBatchSourcePolicy::canonicalV3);
                });
                legacy::CanvasProducerStream src{};
                src.version=3;
                legacy::CanvasProducer op{};
                op.fields={96,1,MNM_PRODUCER_CREATE,1,0,800,600,800,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0};
                src.operations.push_back(op);
                op.fields={96,2,MNM_PRODUCER_FILL,1,0,800,600,800,0,0,0,0,800,600,0,0,0,0,0,0,0,0,0,0};
                src.operations.push_back(op);
                op.fields={96,3,MNM_PRODUCER_QUEUE_ENTRY,1,0,800,600,800,0,0,0,0,0,0,1,0,0,0,0,0,0,0,0,0};
                src.operations.push_back(op);

                auto handoff=legacy::prepareOwnedRollingHandoff(std::move(src),fullReq,true);
                require(handoff.batch.header[13]==MNM_WORLD_BATCH_FULL_SCENE_BYPASS &&
                        handoff.batch.header[14]==0 &&
                        handoff.stream.operations.back().fields[20]==MNM_WORLD_RETURN_FULL_SCENE_BYPASS,
                        "SM14 full scene bypass handoff header/return mismatch");
                legacy::CanvasProducer actualCheck{};
                actualCheck.fields={96,handoff.checkpointSequence,10,1,0,800,600,800,0,0,0,0,0,0,handoff.checkpointOracle,4,1,0,0,0,0,0,0,0};
                legacy::CanvasProducer actualRet{};
                actualRet.fields={96,handoff.checkpointSequence+1,12,1,0,800,600,800,0,0,0,0,0,0,1,0,0,1,0,0,MNM_WORLD_RETURN_FULL_SCENE_BYPASS,0,0,0};
                legacy::verifyRollingHandoffReturn(handoff,actualCheck,actualRet,true);
                actualRet.fields[20]=MNM_WORLD_RETURN_SCENE_BYPASS;
                rejected([&]{legacy::verifyRollingHandoffReturn(handoff,actualCheck,actualRet,true);});

                auto fullInput=std::make_shared<scene::LiveSceneWorldInput>(input);
                fullInput->world=1; fullInput->surface={800,600}; fullInput->viewport={0,0,800,600};
                fullInput->traversalViewport={32,16,832,680}; fullInput->camera.mode=0; fullInput->camera.view=0;
                auto fullTerrain=std::make_shared<scene::LiveTerrain>(*cache);
                fullTerrain->mapLabel="Realms\\Greek\\TestRealm";
                fullInput->terrain=fullTerrain; fullInput->entities.clear();

                legacy::WorldRollingSession rollingFull(gl,store(root),false,true,true,true);
                const auto readsBefore=gl.stats().nativeReadbacks;
                const auto pf=rollingFull.consumeResident(1,handoff.stream,nullptr,[&](render::SurfaceId surface) {
                    return live.drawBypass(gl,fullInput,surface);
                });
                require(pf.valid() && rollingFull.completed()==1 && rollingFull.bypassedWorlds()==1 &&
                        rollingFull.profile().visibleDraws==0 && gl.stats().nativeReadbacks==readsBefore,
                        "SM14 full-bypass zero-raster World failed in WorldRollingSession::consumeResident");
                legacy::WorldRollingSession rollingFullRefuse(gl,store(root),false,true,true,true);
                rejected([&]{
                    rollingFullRefuse.consumeResident(1,handoff.stream,nullptr,[&](render::SurfaceId) {
                        return render::GpuFrame{};
                    });
                });
                live.retire();
            }
            qunsetenv(MNM_LSW_PE32_PRODUCER_BYPASS);
            qunsetenv(MNM_LSW_PE32_DRAW_BYPASS);

            // Pixel-exactness check: optimized LiveSceneWorldPlayer (indexedAtlas + batching +
            // zero-copy terrain/edit reuse + bind/camera cache) must match MNM_LIVE_SCENE_OPT_BASELINE=1
            // bit-for-bit across multi-frame sequences with terrain edits and camera changes.
            {
                const auto savedBaseline=qEnvironmentVariable("MNM_LIVE_SCENE_OPT_BASELINE");
                const bool hadBaseline=qEnvironmentVariableIsSet("MNM_LIVE_SCENE_OPT_BASELINE");
                const auto restoreBaseline=[&]{
                    if (hadBaseline) qputenv("MNM_LIVE_SCENE_OPT_BASELINE",savedBaseline.toUtf8());
                    else qunsetenv("MNM_LIVE_SCENE_OPT_BASELINE");
                };
                try {
                    auto runMultiFrame=[&](bool baseline,scene::LiveSceneDrawProfile& outProf) {
                        if (baseline) qputenv("MNM_LIVE_SCENE_OPT_BASELINE","1");
                        else qunsetenv("MNM_LIVE_SCENE_OPT_BASELINE");
                        render::GlBlitter localGl;
                        scene::LiveSceneWorldPlayer p(localGl,store(root),manifest);
                        std::vector<render::Image> frames;
                        auto seq=input;
                        auto seqTerrain=std::make_shared<scene::LiveTerrain>(*cache);
                        seqTerrain->mapLabel="Realms\\Greek\\TestRealm";
                        seq.terrain=seqTerrain;
                        seq.surface={800,600};
                        seq.viewport={0,0,800,600};
                        seq.traversalViewport={32,16,832,680};
                        seq.camera.mode=0;
                        seq.camera.view=0;
                        const auto readSurf=localGl.allocate(800,600,{16,{0xf800,0x07e0,0x001f}});
                        for (unsigned step=0;step<4;++step) {
                            seq.world=100+step;
                            seq.tick=10+step;
                            seq.edits.clear();
                            if (step==1 || step==2) {
                                scene::LiveSceneWorldInput::Edit ed{};
                                ed.cell=0;
                                ed.definition=seqTerrain->geometry.cells[0].definition;
                                ed.flags=std::uint32_t(seqTerrain->geometry.cells[0].flags8)|
                                    (std::uint32_t(seqTerrain->geometry.cells[0].flags10)<<16);
                                seq.edits.push_back(ed);
                            }
                            if (step==3) seq.camera.view=1;
                            auto gpu=p.drawScene(seq);
                            localGl.importGpu565(readSurf,gpu);
                            frames.push_back(localGl.read(readSurf));
                        }
                        outProf=p.drawProfile();
                        p.retire();
                        localGl.destroy(readSurf);
                        return frames;
                    };
                    scene::LiveSceneDrawProfile baseProf{}, optProf{};
                    const auto baseFrames=runMultiFrame(true,baseProf);
                    const auto optFrames=runMultiFrame(false,optProf);
                    require(baseFrames.size()==4 && optFrames.size()==4 &&
                            !baseProf.optimized && optProf.optimized &&
                            optProf.frames==4 && optProf.cache.uploads>0 &&
                            optProf.cache.hits>0 && optProf.cache.evictions==0,
                            "Optimized LiveSceneWorldPlayer drawProfile/atlas accounting mismatch");
                    for (std::size_t i=0;i<4;++i) {
                        require(baseFrames[i].width==optFrames[i].width &&
                                baseFrames[i].height==optFrames[i].height &&
                                baseFrames[i].pixels==optFrames[i].pixels,
                                "Optimized LiveSceneWorldPlayer differed from baseline RGB565 pixels");
                    }
                    // Direct SceneSession flatDrawsOnly + move-render parity and fail-closed checks.
                    {
                        auto flatCache=std::make_shared<scene::LiveTerrain>(*cache);
                        flatCache->catalog.records.front()[0x84]=1;
                        auto flatManifest=manifest;
                        flatManifest.viewport={0,0,384,240};
                        flatManifest.camera=input.camera;
                        flatManifest.autoFocus=false;
                        flatManifest.useLighting=false;
                        flatManifest.visibility=true;
                        flatManifest.assets.front().recipe.image="terrain/Terrain.spr";
                        flatManifest.assets.front().recipe.terrainCatalog="terrain/Terrain.ttd";
                        const std::shared_ptr<const assets::TerrainCatalog> cat(flatCache,&flatCache->catalog);
                        render::GlBlitter flatGl;
                        scene::SceneSession queuedSession(flatGl,store(root),flatManifest,{},
                            flatCache->geometry,scene::SceneMapInputKind::runtimeFrames,
                            std::array<int,2>{384,240},cat);
                        scene::SceneSession flatSession(flatGl,store(root),flatManifest,{},
                            flatCache->geometry,scene::SceneMapInputKind::runtimeFrames,
                            std::array<int,2>{384,240},cat);
                        queuedSession.setCamera(input.camera);
                        flatSession.setCamera(input.camera);
                        for (unsigned step=0;step<2;++step) {
                            scene::SceneSourceSnapshot snap;
                            snap.epoch=1;
                            snap.revision=1+step;
                            snap.tick=10+step;
                            snap.dimensions={32,32,3};
                            snap.traversalViewport=input.traversalViewport;
                            snap.terrainCatalog=cat;
                            snap.committedTerrain={flatCache,&flatCache->geometry};
                            auto snapCopy=snap;
                            auto qPlan=queuedSession.prepare(std::move(snap));
                            require(!qPlan.hasFlatDraws() && !qPlan.queue.empty() && qPlan.draws.empty(),
                                    "Default SceneFramePlan did not retain queue storage");
                            if (step==0) queuedSession.render(qPlan,{},true);
                            else queuedSession.render(std::move(qPlan),{},true);
                            const auto qImg=queuedSession.read();

                            scene::SceneFrameOptions flatOpts{};
                            flatOpts.flatDrawsOnly=true;
                            auto fPlan=flatSession.prepare(std::move(snapCopy),flatOpts);
                            require(fPlan.hasFlatDraws() && fPlan.queue.empty() && !fPlan.draws.empty(),
                                    "flatDrawsOnly SceneFramePlan did not populate flat draws without queue");
                            // capturePickDraws=true must fail closed on both const-ref and rvalue overloads.
                            rejected([&]{flatSession.render(fPlan,{},true);});
                            rejected([&]{
                                auto rejectedPlan=fPlan;
                                flatSession.render(std::move(rejectedPlan),{},true);
                            });
                            flatSession.render(std::move(fPlan),{},false);
                            const auto fImg=flatSession.read();
                            require(qImg.width==fImg.width && qImg.height==fImg.height &&
                                    qImg.pixels==fImg.pixels,
                                    "flatDrawsOnly + move-render differed from standard queued SceneSession pixels");
                        }
                        queuedSession.retire();
                        flatSession.retire();
                    }
                    restoreBaseline();
                } catch (...) {
                    restoreBaseline();
                    throw;
                }
            }
            restoreEnv();
        } catch (...) {
            restoreEnv();
            throw;
        }
    }
    gl.destroy(capture);
    gl.destroy(legacy);
    // Verify expanded native camera window & 4K ceiling (3840x2160) on small maps.
    {
        auto uhdInput=scene::decodeLiveSceneWorld(packet,9,3,cache,std::vector<std::int8_t>(2048,-42));
        scene::expandLiveSceneCameraWindow(uhdInput,{3840,2160});
        require(uhdInput.surface==std::array<int,2>{3840,2160} &&
                uhdInput.viewport.right==3840 && uhdInput.viewport.bottom==2160 &&
                uhdInput.traversalViewport.left==32 && uhdInput.traversalViewport.top==16 &&
                uhdInput.traversalViewport.right==3872 && uhdInput.traversalViewport.bottom==2240 &&
                uhdInput.camera.span==32 && uhdInput.camera.diagonal==16 &&
                uhdInput.camera.f51==3840 && uhdInput.camera.f55==2160,
                "Expanded 4K camera window/traversalViewport mismatch on 32x32 map");
        // Verify wide-screen packet (>800x600, up to 4096x4096) auto-expands in decodeLiveSceneWorld.
        auto widePkt=packet;
        word(widePkt,MNM_LSW_SURFACE,3840);
        word(widePkt,MNM_LSW_SURFACE+4,2160);
        word(widePkt,MNM_LSW_VIEWPORT,32);
        word(widePkt,MNM_LSW_VIEWPORT+4,16);
        word(widePkt,MNM_LSW_VIEWPORT+8,3872);
        word(widePkt,MNM_LSW_VIEWPORT+12,2240);
        word(widePkt,MNM_LSW_CAMERA+4,20);  // old 640x480 span
        word(widePkt,MNM_LSW_CAMERA+8,10);  // old 640x480 diagonal
        const auto decodedWide=scene::decodeLiveSceneWorld(widePkt,9,3,cache,std::vector<std::int8_t>(2048,-42));
        require(decodedWide.surface==std::array<int,2>{3840,2160} &&
                decodedWide.camera.span==32 && decodedWide.camera.diagonal==16,
                "decodeLiveSceneWorld failed to auto-expand 4K camera window");
        // Verify >4096 is still rejected.
        auto tooWide=widePkt;
        word(tooWide,MNM_LSW_SURFACE,4097);
        bool refused4097=false;
        try {
            (void)scene::decodeLiveSceneWorld(tooWide,9,3,cache,std::vector<std::int8_t>(2048,-42));
        } catch (const std::invalid_argument&) {
            refused4097=true;
        }
        require(refused4097,"decodeLiveSceneWorld accepted >4096 surface");
        // Verify LiveSceneWorldPlayer::setTargetViewport renders at expanded 1280x960 and 3840x2160.
        scene::LiveSceneWorldPlayer widePlayer(gl,store(root),manifest);
        widePlayer.setTargetViewport(std::array<int,2>{1280,960});
        auto wideBase=scene::decodeLiveSceneWorld(packet,9,3,cache,std::vector<std::int8_t>(2048,-42));
        auto wideTerrain=std::make_shared<scene::LiveTerrain>(*cache);
        wideTerrain->mapLabel="Realms\\Greek\\TestRealm";
        wideBase.terrain=wideTerrain;
        wideBase.entities.clear();
        wideBase.world=203;
        const auto wideGpu=widePlayer.drawScene(wideBase);
        require(wideGpu.valid() && wideGpu.size()==QSize(1280,960),
                "LiveSceneWorldPlayer::setTargetViewport did not render expanded 1280x960 frame");
        widePlayer.setTargetViewport(std::array<int,2>{3840,2160});
        wideBase.world=204;
        wideBase.tick+=1;
        const auto uhdGpu=widePlayer.drawScene(wideBase);
        require(uhdGpu.valid() && uhdGpu.size()==QSize(3840,2160),
                "LiveSceneWorldPlayer::setTargetViewport did not render expanded 3840x2160 frame");
        widePlayer.retire();
    }
    std::cout<<"Live SceneSession snapshot, draw, redraw and resync passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
