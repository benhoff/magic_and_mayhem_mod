#include "resident_live_scene.hpp"
#include "host_pick_coordinator.hpp"
#include "resident_raster_comparison.hpp"
#include "../scene-session/live_world_player.hpp"
#include <QFile>
#include <QJsonArray>
#include <QScopeGuard>
#include "../../compat/legacy/canvas_producers.hpp"
#include "../../protocols/include/mnm/world_terrain_sources_v2.h"
#include "../../protocols/include/mnm/live_scene_world_v1.h"
#include <algorithm>
#include <chrono>
#include <limits>
#include <optional>
#include <tuple>
#include <unordered_map>

namespace {
using mnm::scene::LiveSceneRefusalReason;

class TerrainPlacementRefusal : public std::invalid_argument {
public:
    explicit TerrainPlacementRefusal(const std::string& message,QJsonObject witness={})
        :std::invalid_argument(message),witness(std::move(witness)) {}
    QJsonObject witness;
};

unsigned comparisonBudget(bool forestPresent) {
    constexpr auto name=MNM_LSW_COMPARE_FRAMES;
    if (!qEnvironmentVariableIsSet(name)) return 0;
    const auto text=qEnvironmentVariable(name);
    if (text.isEmpty() || text=="0") return 0;
    bool valid=false;
    const auto count=text.toInt(&valid);
    // Forest diagnostic diff is opt-in via MNM_LIVE_SCENE_COMPARE_FRAMES=1..96.
    const unsigned limit=forestPresent?96u:MNM_LSW_SHADOW_FRAMES;
    if (!valid || count<1 || unsigned(count)>limit)
        throw std::invalid_argument("Live SceneSession comparison requires 1 to "+std::to_string(limit)+" frames");
    return unsigned(count);
}

bool pe32DrawBypassEnabled() {
    const auto value=qEnvironmentVariable(MNM_LSW_PE32_DRAW_BYPASS);
    if (value.isEmpty() || value=="0") return false;
    if (value=="1") return true;
    throw std::invalid_argument("Live SceneSession PE32 draw bypass requires 0 or 1");
}
bool pe32ProducerBypassEnabled() {
    const auto value=qEnvironmentVariable(MNM_LSW_PE32_PRODUCER_BYPASS);
    if (value.isEmpty() || value=="0") return false;
    if (value=="1") return true;
    throw std::invalid_argument("Live SceneSession PE32 producer bypass requires 0 or 1");
}
bool shadowComparison() {
    const auto value=qEnvironmentVariable(MNM_LSW_SHADOW);
    if (value.isEmpty() || value=="0") return false;
    if (value=="1") return true;
    throw std::invalid_argument("Live SceneSession shadow comparison requires 0 or 1");
}
mnm::assets::AssetStore assetStore(const std::string& game) {
    auto result=mnm::assets::AssetStore::create(game);
    if (const auto* error=std::get_if<mnm::assets::Error>(&result))
        throw std::invalid_argument(error->detail);
    return std::get<mnm::assets::AssetStore>(std::move(result));
}
mnm::scene::SceneManifest sceneManifest(const std::string& path,const mnm::assets::AssetStore& store) {
    QFile file(QString::fromStdString(path));
    if (!file.open(QIODevice::ReadOnly) || file.size()>1024*1024)
        throw std::invalid_argument("Invalid live scene manifest extent");
    const auto bytes=file.read(1024*1024+1);
    return mnm::scene::decodeSceneManifest({bytes.begin(),bytes.end()},store);
}
using TerrainClock = std::chrono::steady_clock;

double elapsedMs(TerrainClock::time_point from) {
    return std::chrono::duration<double,std::milli>(TerrainClock::now()-from).count();
}

enum class CompactTerrainCheck { singlePass, reference, bypass };
CompactTerrainCheck compactTerrainCheck() {
    const auto value=qEnvironmentVariable("MNM_LIVE_SCENE_TERRAIN_CHECK");
    if (value.isEmpty()) return CompactTerrainCheck::singlePass;
    if (value=="reference") return CompactTerrainCheck::reference;
    if (value=="bypass") return CompactTerrainCheck::bypass;
    throw std::invalid_argument("Live scene terrain check requires reference or bypass");
}

struct TerrainPlacementPlan {
    static constexpr auto end=std::numeric_limits<std::uint32_t>::max();
    mnm::scene::LiveTerrainBodyPlan terrain;
    std::vector<std::uint32_t> head, next;
    std::array<std::int32_t,2> origin;
    TerrainPlacementPlan(mnm::scene::LiveSceneWorldPlayer& player,
                         const mnm::scene::LiveSceneWorldInput& input)
        :terrain(player.prepareTerrain(input)), head(input.terrain->geometry.cells.size(),end),
         next(terrain.bodies.size()),
         origin(mnm::reconstruction::TerrainViewProjection(input.terrain->geometry.width,
                                   input.terrain->geometry.height,input.camera).origin()) {
        for (std::size_t i=0; i<next.size(); ++i) {
            auto& first=head.at(terrain.bodies[i].cell);
            next[i]=first;
            first=std::uint32_t(i);
        }
    }
};

bool sameTerrainPlanInput(const mnm::scene::LiveSceneWorldInput& before,
                          const mnm::scene::LiveSceneWorldInput& after) {
    // Tick and World identify publications. This plan uses only their
    // admitted immutable inputs and has no local animation state.
    const auto camera=[](const auto& c) {
        return std::tie(c.view,c.span,c.diagonal,c.cutLevel,c.mode,c.column,c.row,
            c.f11,c.f15,c.f41,c.f45,c.f49,c.f4d,c.f51,c.f55,c.wrapColumnPriority,
            c.wrapRowPriority,c.specialLayer);
    };
    const auto viewport=[](const auto& v) {return std::tie(v.left,v.top,v.right,v.bottom);};
    return before.world<after.world && before.terrain==after.terrain &&
        before.terrainFrames==after.terrainFrames && before.terrainArt==after.terrainArt &&
        before.surface==after.surface && viewport(before.viewport)==viewport(after.viewport) &&
        viewport(before.traversalViewport)==viewport(after.traversalViewport) &&
        camera(before.camera)==camera(after.camera) && before.player==after.player &&
        before.light.layerRamp==after.light.layerRamp && before.light.quantum==after.light.quantum &&
        before.light.forceVisible==after.light.forceVisible &&
        std::equal(before.edits.begin(),before.edits.end(),after.edits.begin(),after.edits.end(),
            [](const auto& a,const auto& b) {
                return std::tie(a.cell,a.definition,a.flags)==std::tie(b.cell,b.definition,b.flags);
            }) && before.light.samples==after.light.samples;
}

std::size_t verifyTerrainPlacements(mnm::scene::LiveSceneWorldPlayer& player,
        const mnm::scene::LiveSceneWorldInput& input,mnm::legacy::CanvasProducerStream& stream,
        const TerrainPlacementPlan& plan,bool stage) {
    const auto& origin=plan.origin;
    std::vector<bool> used(plan.next.size());
    struct Replacement {
        mnm::legacy::CanvasProducer* operation;
        std::uint32_t x,y;
        std::shared_ptr<const mnm::assets::Bytes> payload;
    };
    std::vector<Replacement> replacements;
    if (stage) replacements.reserve(stream.nativeTerrainOneWayDraws);
    std::size_t draws=0;
    struct CheckedSource {
        std::size_t frame;
        std::shared_ptr<const mnm::assets::Bytes> payload;
    };
    std::unordered_map<const mnm::assets::Bytes*,CheckedSource> sources;
    for (auto& operation:stream.operations) {
        if (!operation.oneWayTerrain) continue;
        const auto& placement=*operation.oneWayTerrain;
        const auto& r=operation.fields;
        const auto refuse=[&](const char* detail,QJsonObject witness={}) {
            witness.insert("world",QString::number(input.world));
            witness.insert("tick",qint64(input.tick));
            witness.insert("map",qint64(input.terrain->generation));
            witness.insert("terrain_revision",qint64(input.terrain->revision));
            witness.insert("operation",qint64(r[1]));
            witness.insert("cell",qint64(placement.cell));
            throw TerrainPlacementRefusal(std::string(detail)+" at World "+std::to_string(input.world)+
                ", operation "+std::to_string(r[1])+", cell "+std::to_string(placement.cell),std::move(witness));
        };
        if (r[5]!=std::uint32_t(input.surface[0]) || r[6]!=std::uint32_t(input.surface[1]))
            refuse("Scene terrain destination extent differs");
        const auto sceneX=r[8]-placement.translation[0]+std::uint32_t(origin[0]);
        const auto sceneY=r[9]-placement.translation[1]+std::uint32_t(origin[1]);
        const auto end=TerrainPlacementPlan::end;
        const auto first=placement.cell<plan.head.size()?plan.head[placement.cell]:end;
        auto match=end;
        for (auto row=first;row!=end;row=plan.next[row]) {
            const auto& entry=plan.terrain.bodies[row].draw;
            if (used[row] || entry.frame!=placement.frame || std::uint32_t(entry.anchorX)!=sceneX ||
                std::uint32_t(entry.anchorY)!=sceneY || std::uint16_t(entry.shade)!=(placement.style&0xffff))
                continue;
            if (match!=end) refuse("Ambiguous Scene terrain placement");
            match=row;
        }
        if (match==end) {
            QJsonArray planned;
            for (auto row=first;row!=end && planned.size()<8;row=plan.next[row]) {
                if (used[row]) continue;
                const auto& entry=plan.terrain.bodies[row].draw;
                planned.append(QJsonObject{{"frame",qint64(entry.frame)},
                    {"x_bits",qint64(std::uint32_t(entry.anchorX))},
                    {"y_bits",qint64(std::uint32_t(entry.anchorY))},{"shade",entry.shade}});
            }
            refuse("Scene terrain frame, anchor or shade differs",{
                {"frame",qint64(placement.frame)},{"x_bits",qint64(sceneX)},{"y_bits",qint64(sceneY)},
                {"shade",int(std::int16_t(placement.style&0xffff))},{"planned",planned}});
        }
        used[match]=true;
        const auto& draw=plan.terrain.bodies[match].draw;
        const auto& original=operation.bytes();
        std::shared_ptr<const mnm::assets::Bytes> payload;
        const auto checked=sources.find(&original);
        if (input.committedTerrainOnly && (!operation.ownedPayload || !operation.payload.empty()))
            refuse("Committed scene terrain requires a stable resident source lease");
        if (checked!=sources.end() && checked->second.frame!=draw.frame)
            refuse("Scene terrain source changed frame identity");
        if (checked==sources.end() || !input.committedTerrainOnly) {
            const auto [frame,size]=player.terrainFrame(draw.frame);
            if (size<32 || size!=r[19] || r[20]!=MNM_TS_PALETTE ||
                original.size()!=size+MNM_TS_PALETTE ||
                !std::equal(frame,frame+28,original.begin()) ||
                !std::all_of(original.begin()+28,original.begin()+32,[](auto value){return value==0;}) ||
                !std::equal(frame+32,frame+size,original.begin()+32))
                refuse("Scene terrain normalized sprite bytes differ");
            if (stage && input.committedTerrainOnly) {
                // Every byte is now proved equal to the SceneSession art and
                // the resident palette. Keep the immutable renderer lease.
                payload=operation.ownedPayload;
            } else if (stage && checked==sources.end()) {
                auto bytes=std::make_shared<mnm::assets::Bytes>(frame,frame+size);
                std::fill(bytes->begin()+28,bytes->begin()+32,0);
                bytes->insert(bytes->end(),original.begin()+r[19],original.end());
                payload=std::move(bytes);
            }
        }
        if (checked==sources.end())
            sources.emplace(&original,CheckedSource{draw.frame,payload});
        else
            payload=checked->second.payload;
        ++draws;
        if (stage) replacements.push_back({&operation,
            std::uint32_t(draw.anchorX)-std::uint32_t(origin[0])+placement.translation[0],
            std::uint32_t(draw.anchorY)-std::uint32_t(origin[1])+placement.translation[1],
            std::move(payload)});
    }
    if (draws!=stream.nativeTerrainOneWayDraws)
        throw TerrainPlacementRefusal("Scene terrain placement count differs");
    for (auto& replacement:replacements) {
        auto& operation=*replacement.operation;
        operation.fields[8]=replacement.x;
        operation.fields[9]=replacement.y;
        operation.ownedPayload=std::move(replacement.payload);
    }
    return draws;
}
} // namespace

std::size_t stageResidentSceneTerrain(mnm::scene::LiveSceneWorldPlayer& player,
        const mnm::scene::LiveSceneWorldInput& input,mnm::legacy::CanvasProducerStream& stream,
        bool commit) {
    if (!stream.nativeTerrainOneWayDraws) return 0;
    const TerrainPlacementPlan plan(player,input);
    return verifyTerrainPlacements(player,input,stream,plan,commit && !input.committedTerrainOnly);
}

ResidentCreatureBatchResult stageResidentSceneCreatures(const mnm::scene::LiveSceneWorldInput& input,
        mnm::legacy::CanvasProducerStream& stream,bool commit) {
    if (!input.creaturePublication || !input.committedTerrainOnly || !input.terrain || input.camera.view)
        throw std::invalid_argument("Creature batch requires a committed view-zero publication");
    const auto& map=input.terrain->geometry;
    const mnm::game::Point dimensions{int(map.width),int(map.height),int(map.layers)};
    struct Replacement {
        mnm::legacy::CanvasProducer* operation;
        std::uint32_t x,y;
    };
    std::vector<Replacement> replacements;
    replacements.reserve(input.creatureBodies.size());
    ResidentCreatureBatchResult result;
    std::uint32_t previous=0;
    for (const auto& body:input.creatureBodies) {
        const auto refuse=[&](const char* reason) {
            throw std::invalid_argument(std::string(reason)+" at World "+std::to_string(input.world)+
                ", operation "+std::to_string(body.sequence)+", actor "+std::to_string(body.pose.identity.slot));
        };
        if (body.sequence<=previous || body.sequence>stream.operations.size())
            refuse("Scene creature operation sequence differs");
        previous=body.sequence;
        auto& operation=stream.operations[body.sequence-1];
        const auto& r=operation.fields;
        const auto& art=operation.ordinaryBody;
        if (r[1]!=body.sequence || r[5]!=std::uint32_t(input.surface[0]) ||
            r[6]!=std::uint32_t(input.surface[1]) || !art ||
            art->family!=body.family || art->frame!=body.frame || art->kind!=body.kind ||
            !operation.ownedPayload || !operation.nativeSourceCrc)
            refuse("Scene creature source reference differs");
        const auto placement=mnm::scene::SceneSession::projectCreatureBody(body.pose,dimensions);
        if (placement.x!=body.reference.x || placement.y!=body.reference.y ||
            placement.depth!=body.reference.depth)
            refuse("Scene creature queue placement differs");
        const auto x=std::uint32_t(placement.x)+body.rasterDelta[0];
        const auto y=std::uint32_t(placement.y)+body.rasterDelta[1];
        if (x!=r[8] || y!=r[9])
            refuse("Scene creature raster anchor differs");
        replacements.push_back({&operation,x,y});
        result.terrainTies+=body.terrainTie;
    }
    // The decoder owns canonical bytes for the checked family and frame. The
    // raster supplies its existing palette, clip, blend and operation slot.
    if (commit) for (const auto& replacement:replacements) {
        replacement.operation->fields[8]=replacement.x;
        replacement.operation->fields[9]=replacement.y;
    }
    result.draws=replacements.size();
    return result;
}

ResidentLiveScene::CreatureBatch ResidentLiveScene::creatureBatchMode() {
    const auto value=qEnvironmentVariable(MNM_LSW_CREATURE_BATCH);
    if (value.isEmpty() || value=="0") return CreatureBatch::disabled;
    if (value=="shadow") return CreatureBatch::shadow;
    if (value=="1") return CreatureBatch::replace;
    throw std::invalid_argument("Live scene creature batch mode requires 0, shadow or 1");
}

ResidentLiveScene::TerrainBatch ResidentLiveScene::terrainBatchMode() {
    const auto value=qEnvironmentVariable(MNM_LSW_TERRAIN_BATCH);
    if (value.isEmpty() || value=="0") return TerrainBatch::disabled;
    if (value=="shadow") return TerrainBatch::shadow;
    if (value=="1" || value=="committed") return TerrainBatch::replace;
    if (value=="full") return TerrainBatch::fullCapture;
    throw std::invalid_argument("Live scene terrain batch mode requires 0, shadow, full, committed or 1");
}

bool ResidentLiveScene::forestPresentationEnabled() {
    const auto value=qEnvironmentVariable(MNM_LSW_FOREST_PRESENT);
    if (value.isEmpty() || value=="0") return false;
    if (value=="1") return true;
    throw std::invalid_argument("Forest SceneSession presentation requires 0 or 1");
}

class ResidentLiveScene::Impl {
public:
    Impl(const std::string& channel,std::uint64_t nonce,const std::string& game,const std::string& manifest)
        :store(assetStore(game)),profile(sceneManifest(manifest,store)),
         source(channel,nonce,shadow,cellCreatures,ownerIcons,particles,mixed,shadowClip,forestPresent) {
        if (shadow && (!compareBudget || qEnvironmentVariable(MNM_LSW_COMPARE_FRAMES)!=QString::number(compareBudget) ||
                       terrainBatch!=TerrainBatch::disabled ||
                       creatureBatch!=CreatureBatch::disabled))
            throw std::invalid_argument("Live SceneSession shadow requires a comparison budget and the full snapshot");
        if (forestPresent && (shadow || terrainBatch!=TerrainBatch::disabled ||
                              creatureBatch!=CreatureBatch::disabled))
            throw std::invalid_argument("Forest SceneSession presentation requires an independent full snapshot");
        if (pe32DrawBypass && (!forestPresent || compareBudget>0))
            throw std::invalid_argument("PE32 draw-consumer bypass requires MNM_LIVE_SCENE_FOREST_PRESENT=1 and host bypass (COMPARE_FRAMES unset or 0)");
        if (pe32ProducerBypass && (!pe32DrawBypass || !forestPresent || compareBudget>0))
            throw std::invalid_argument("PE32 producer bypass requires MNM_LIVE_SCENE_PE32_DRAW_BYPASS=1, MNM_LIVE_SCENE_FOREST_PRESENT=1 and host bypass (COMPARE_FRAMES unset or 0)");
        if (cellCreatures && !shadow && !forestPresent)
            throw std::invalid_argument("Live scene cell creature capture requires shadow comparison");
        if (forestPresent && compareBudget==0 && qEnvironmentVariable(MNM_HOST_PICK_ENABLE)!="0") {
            hostPick=std::make_shared<HostPickCoordinator>();
            hostPick->open(QString::fromStdString(channel)+QStringLiteral(MNM_HOST_PICK_SUFFIX));
        }
    }
    const bool shadow=shadowComparison();
    const bool forestPresent=forestPresentationEnabled();
    const bool pe32DrawBypass=pe32DrawBypassEnabled();
    const bool pe32ProducerBypass=pe32ProducerBypassEnabled();
    const bool shadowClip=forestPresent || qEnvironmentVariable(MNM_LSW_CELL_CREATURES)=="5";
    const bool mixed=shadowClip || qEnvironmentVariable(MNM_LSW_CELL_CREATURES)=="4";
    const int rasterTick=qEnvironmentVariableIntValue("MNM_LIVE_SCENE_RASTER_TICK");
    const bool particles=mixed || qEnvironmentVariable(MNM_LSW_CELL_CREATURES)=="3";
    const bool ownerIcons=particles || qEnvironmentVariable(MNM_LSW_CELL_CREATURES)=="2";
    const bool cellCreatures=ownerIcons || qEnvironmentVariable(MNM_LSW_CELL_CREATURES)=="1";
    const unsigned compareBudget=comparisonBudget(forestPresent);
    mnm::assets::AssetStore store;
    mnm::scene::SceneManifest profile;
    mnm::scene::LiveSceneWorldSource source;
    std::shared_ptr<HostPickCoordinator> hostPick;
    std::unique_ptr<mnm::render::GlBlitter> candidateRenderer;
    std::unique_ptr<mnm::scene::LiveSceneWorldPlayer> player;
    std::unique_ptr<mnm::scene::LiveSceneWorldPlayer> committedShadow;
    mnm::render::GlBlitter* bypassGl=nullptr;
    mnm::render::SurfaceId bypassCandidate=0, bypassCombined=0;
    std::array<int,2> bypassExtent{};
    mnm::render::GlBlitter* preWorldGl=nullptr;
    mnm::render::SurfaceId preWorldSurface=0;
    std::array<int,2> preWorldExtent{};
    mnm::render::GpuFrame preWorldFrame;
    void releaseBypassSurfaces() noexcept {
        if (bypassGl) {
            if (bypassCandidate) bypassGl->destroy(std::exchange(bypassCandidate,0));
            if (bypassCombined) bypassGl->destroy(std::exchange(bypassCombined,0));
            bypassExtent={};
            bypassGl=nullptr;
        }
        preWorldFrame={};
        if (preWorldGl) {
            if (preWorldSurface) preWorldGl->destroy(std::exchange(preWorldSurface,0));
            preWorldExtent={};
            preWorldGl=nullptr;
        }
    }
    ~Impl() { if (hostPick) hostPick->close(); releaseBypassSurfaces(); }
    std::uint32_t map=0;
    std::uint64_t snapshots=0, frames=0, fallbacks=0, streak=0, longestStreak=0;
    struct PresentationSelection {
        bool native=false, bypassed=false;
        std::uint32_t tick=0,map=0;
        std::uint64_t pixels=0,different=0,outsidePixels=0,differentOutside=0;
        QJsonObject diffDetail;
    } presentation;
    bool previousCompatibility=false;
    std::uint64_t nativeImports=0, compatibilityImports=0, resumedImports=0, hostBypassWorlds=0;
    std::uint64_t lastNativeWorld=0, nativeMapChanges=0;
    std::uint32_t lastNativeMap=0;
    mnm::scene::LiveSceneDrawProfile archivedDrawProfile{};
    void archivePlayerProfile() {
        if (!player) return;
        const auto p=player->drawProfile();
        archivedDrawProfile.optimized=p.optimized;
        archivedDrawProfile.frames+=p.frames;
        archivedDrawProfile.prepareMs+=p.prepareMs;
        archivedDrawProfile.renderMs+=p.renderMs;
        archivedDrawProfile.presentMs+=p.presentMs;
        archivedDrawProfile.cache.hits+=p.cache.hits;
        archivedDrawProfile.cache.uploads+=p.cache.uploads;
        archivedDrawProfile.cache.evictions+=p.cache.evictions;
        archivedDrawProfile.cache.frames=p.cache.frames;
        archivedDrawProfile.cache.surfaces=p.cache.surfaces;
        archivedDrawProfile.cache.pixels=p.cache.pixels;
    }
    std::array<std::uint64_t,4> nativeViewFrames{};
    std::map<std::string,std::uint64_t> nativeRealmFrames;
    std::uint64_t sm09SelectedFrames=0, sm09HealthBarFrames=0, sm09TargetMarkerFrames=0,
                  sm09TaskIconFrames=0, sm09AfterimageFlagFrames=0;
    QJsonArray presentationSamples, reloadSamples, mismatchSamples;
    std::uint32_t firstSampledMap=0, reloadSampledMap=0;
    std::array<std::uint64_t,std::size_t(LiveSceneRefusalReason::count)> refusalCounts{};
    const TerrainBatch terrainBatch=terrainBatchMode();
    const CreatureBatch creatureBatch=creatureBatchMode();
    std::uint64_t creaturePublications=0, creatureTaggedDraws=0, creatureComparedWorlds=0;
    std::uint64_t creatureAppliedDraws=0, creatureTerrainTies=0, creatureRefusedWorlds=0;
    QString creatureRefusal;

    void prepareCreatures(const std::shared_ptr<const mnm::scene::LiveSceneWorldInput>& input,
                          mnm::legacy::CanvasProducerStream& stream) {
        if (creatureBatch==CreatureBatch::disabled || !input || !input->creaturePublication) return;
        ++creaturePublications;
        if (input->creatureBodies.empty()) return;
        creatureTaggedDraws+=input->creatureBodies.size();
        try {
            const bool commit=creatureBatch==CreatureBatch::replace;
            const auto result=stageResidentSceneCreatures(*input,stream,commit);
            ++creatureComparedWorlds;
            creatureTerrainTies+=result.terrainTies;
            if (commit) creatureAppliedDraws+=result.draws;
        } catch (const std::invalid_argument& error) {
            ++creatureRefusedWorlds;
            creatureRefusal=QString::fromUtf8(error.what());
        } catch (const std::out_of_range& error) {
            ++creatureRefusedWorlds;
            creatureRefusal=QString::fromUtf8(error.what());
        }
    }
    std::uint64_t terrainComparedWorlds=0, terrainAppliedWorlds=0, terrainAppliedDraws=0, compactWorlds=0;
    std::optional<std::array<int,2>> targetSurface;
    std::optional<mnm::reconstruction::TerrainViewport> targetViewport;
    std::uint64_t nativeViewportWorlds=0;
    const CompactTerrainCheck terrainCheck=compactTerrainCheck();
    std::shared_ptr<const mnm::scene::LiveSceneWorldInput> plannedInput;
    std::optional<TerrainPlacementPlan> compactPlan;
    std::uint64_t terrainPlanBuilds=0, terrainPlanReuses=0, terrainCheckBypasses=0;
    const bool traceTerrain=qEnvironmentVariableIntValue("MNM_NATIVE_FRAME_TRACE")==1;
    struct TerrainTiming {
        std::uint64_t world=0;
        double planMs=0, checkMs=0, drawMs=0;
        TerrainClock::time_point ready;
        bool reused=false, matched=false;
    };
    TerrainTiming terrainTiming;
    QJsonArray terrainTimings;
    std::uint64_t terrainTimingsDropped=0;

    std::uint64_t terrainDeltaWorlds=0, terrainDeltaRows=0, scenePublicationBytes=0;
    unsigned comparedFrames=0, differentFrames=0;
    unsigned shadowWitnesses=0;
    QJsonArray shadowComparisons;
    QJsonObject rasterTraceReport;
    std::uint64_t lastComparedWorld=0;
    std::uint64_t compareReads=0, candidateReads=0, comparedPixels=0, differentPixels=0;
    QString refusal;
    QJsonObject refusedEntity, terrainPlacementRefusal, lastStaleTerrain, lastUnresolvedTerrain;
    std::uint64_t terrainBothMatch=0, terrainFixedByLiveEdits=0, terrainLiveOnlyMismatch=0,
                  terrainBothMismatch=0, terrainCommittedOnlyMismatch=0, terrainQualificationUnavailable=0;

    void qualifyTerrain(mnm::render::GlBlitter& gl,const mnm::scene::LiveSceneWorldInput& input,
                        mnm::legacy::CanvasProducerStream& stream,bool liveMatched) {
        if (!committedShadow)
            committedShadow=std::make_unique<mnm::scene::LiveSceneWorldPlayer>(gl,store,profile);
        auto committed=input;
        committed.committedTerrainOnly=true;
        committed.terrainArt=0;
        committed.edits.clear();
        committed.entities.clear();
        try {
            stageResidentSceneTerrain(*committedShadow,committed,stream,false);
            if (liveMatched) ++terrainBothMatch;
            else ++terrainLiveOnlyMismatch;
        } catch (const TerrainPlacementRefusal& error) {
            // Both evaluations use the same World, light, camera and original
            // placements. Only the rich plan consumes the live cell edits.
            if (liveMatched && !input.edits.empty() && error.witness.contains("planned")) {
                ++terrainFixedByLiveEdits;
                lastStaleTerrain=error.witness;
            } else {
                if (liveMatched) ++terrainCommittedOnlyMismatch;
                else ++terrainBothMismatch;
                lastUnresolvedTerrain=error.witness;
            }
        } catch (const mnm::render::GraphicsFailure&) {
            throw;
        } catch (const std::exception&) {
            committedShadow.reset();
            ++terrainQualificationUnavailable;
        }
    }

    void noteSceneObservation(const mnm::scene::LiveSceneWorldInput& input) {
        if (input.camera.view<4) ++nativeViewFrames[input.camera.view];
        if (input.terrain && !input.terrain->mapLabel.empty()) {
            auto realm=input.terrain->mapLabel;
            std::replace(realm.begin(),realm.end(),'\\','/');
            ++nativeRealmFrames[realm];
        }
        const bool suppress=input.creatureCells && input.creatureCells->suppressAfterimages;
        bool hasSelected=false, hasBar=false, hasTarget=false, hasTask=false, hasAfterimage=false;
        for (const auto& entity:input.entities) {
            if (entity.identity.family!=mnm::game::Family::creature ||
                !entity.creatureDraw || !entity.creatureDraw->visual) continue;
            const auto& vis=*entity.creatureDraw->visual;
            const bool selected=vis.selected ||
                (entity.creatureDraw->ownerIcon && entity.creatureDraw->ownerIcon->selected);
            if (vis.secondaryAttachment && vis.targeted) hasTarget=true;
            if (vis.secondaryAttachment && selected) {
                hasSelected=true;
                if (vis.healthBar) hasBar=true;
                if (vis.task>=0) hasTask=true;
            }
            if (!suppress && (vis.haste || vis.flag8c)) hasAfterimage=true;
        }
        sm09SelectedFrames+=hasSelected;
        sm09HealthBarFrames+=hasBar;
        sm09TargetMarkerFrames+=hasTarget;
        sm09TaskIconFrames+=hasTask;
        sm09AfterimageFlagFrames+=hasAfterimage;
    }

    void recordRefusal(LiveSceneRefusalReason reason,const char* detail,QJsonObject entity={}) {
        ++fallbacks;
        ++refusalCounts.at(std::size_t(reason));
        streak=0;
        refusal=QString::fromUtf8(detail);
        refusedEntity=std::move(entity);
    }
};
ResidentLiveScene::ResidentLiveScene(const std::string& channel,std::uint64_t nonce,
                                    const std::string& game,const std::string& manifest)
    :impl_(std::make_unique<Impl>(channel,nonce,game,manifest)) {}
ResidentLiveScene::~ResidentLiveScene()=default;
bool ResidentLiveScene::hostBypassActive() const {
    return impl_->forestPresent && impl_->compareBudget==0;
}
std::shared_ptr<HostPickCoordinator> ResidentLiveScene::hostPick() const {
    return impl_->hostPick;
}
std::shared_ptr<const mnm::scene::LiveSceneWorldInput> ResidentLiveScene::capture(std::uint64_t world) {
    return impl_->source.capture(world);
}
bool ResidentLiveScene::rasterTrace(
        const std::shared_ptr<const mnm::scene::LiveSceneWorldInput>& input) const {
    return impl_->shadow && impl_->mixed && impl_->rasterTick>0 && input &&
        input->tick==unsigned(impl_->rasterTick) && impl_->rasterTraceReport.isEmpty();
}

mnm::render::GpuFrame ResidentLiveScene::drawBypass(mnm::render::GlBlitter& gl,
        const std::shared_ptr<const mnm::scene::LiveSceneWorldInput>& input,
        mnm::render::SurfaceId residentSurface,
        QOpenGLContext* shareContext,QOffscreenSurface* offscreen) {
    auto& state=*impl_;
    state.presentation={};
    if (!input) {
        retire();
        state.recordRefusal(LiveSceneRefusalReason::publication,"Pre-traversal scene publication unavailable");
        return {};
    }
    ++state.snapshots;
    state.presentation.tick=input->tick;
    state.presentation.map=input->terrain->generation;
    if (input->terrain->mapLabel.empty() ||
        input->surface[0]<=0 || input->surface[1]<=0 ||
        input->surface[0]>4096 || input->surface[1]>4096) {
        retire();
        state.recordRefusal(LiveSceneRefusalReason::forestScope,"Outside live presentation realm or surface scope");
        return {};
    }
    try {
        if (shareContext && offscreen && !state.candidateRenderer)
            state.candidateRenderer=std::make_unique<mnm::render::GlBlitter>(shareContext,offscreen);
        auto& targetGl=state.candidateRenderer?*state.candidateRenderer:gl;
        if (!state.player) {
            state.player=std::make_unique<mnm::scene::LiveSceneWorldPlayer>(targetGl,state.store,state.profile);
            state.player->setTargetViewport(state.targetSurface,state.targetViewport);
        }
        mnm::render::GpuFrame prior;
        const auto effectiveSurface=state.targetSurface.value_or(input->surface);
        const auto [width,height]=effectiveSurface;
        const auto v=state.targetSurface
            ? state.targetViewport.value_or(mnm::reconstruction::TerrainViewport{0,0,width,height})
            : input->viewport;
        const bool partial=v.left!=0 || v.top!=0 || v.right!=width || v.bottom!=height;
        const bool nativeFullViewport=state.targetSurface.has_value() && !partial;
        if (!nativeFullViewport && residentSurface && gl.dimensions(residentSurface)==QSize(width,height)) {
            capturePreWorldCanvas(gl,residentSurface);
            prior=state.preWorldFrame;
            state.preWorldFrame={};
        }
        mnm::render::GpuFrame frame;
        const auto hostOverride=state.hostPick?state.hostPick->currentOverride():mnm::scene::LiveSceneHostPickOverride{};
        targetGl.batch([&]{frame=state.player->drawScene(*input,prior.valid()?&prior:nullptr,
            hostOverride.active?&hostOverride:nullptr);});
        if (state.hostPick) state.hostPick->updateSnapshot(state.player->lastPickSnapshot());
        if (partial) {
            if (!residentSurface || gl.dimensions(residentSurface)!=QSize(width,height))
                throw std::invalid_argument("Live scene completed World destination");
            if (state.bypassGl && (state.bypassGl!=&gl || state.bypassExtent!=effectiveSurface))
                state.releaseBypassSurfaces();
            if (!state.bypassCandidate) {
                state.bypassGl=&gl;
                state.bypassExtent=effectiveSurface;
                state.bypassCandidate=gl.allocate(width,height,{16,{0xf800,0x07e0,0x001f}});
                state.bypassCombined=gl.allocate(width,height,{16,{0xf800,0x07e0,0x001f}});
            }
            gl.importGpu565(state.bypassCandidate,frame);
            gl.restoreSurface(residentSurface,state.bypassCombined);
            gl.copy(state.bypassCandidate,state.bypassCombined,{v.left,v.top,v.right,v.bottom},v.left,v.top);
            gl.copy(state.bypassCandidate,residentSurface,{v.left,v.top,v.right,v.bottom},v.left,v.top);
            frame=gl.presentGpu(state.bypassCombined);
        } else if (!nativeFullViewport && residentSurface && gl.dimensions(residentSurface)==QSize(width,height)) {
            gl.importGpu565(residentSurface,frame);
            frame=gl.presentGpu(residentSurface);
        }
        if (nativeFullViewport) ++state.nativeViewportWorlds;
        state.presentation.native=true;
        state.presentation.bypassed=true;
        state.noteSceneObservation(*input);
        state.map=input->terrain->generation;
        ++state.frames;
        ++state.hostBypassWorlds;
        state.longestStreak=std::max(state.longestStreak,++state.streak);
        return frame;
    } catch (const mnm::render::GraphicsFailure&) {
        throw;
    } catch (const mnm::scene::LiveSceneRefusal& error) {
        const auto& entity=error.entity;
        state.recordRefusal(error.reason,error.what(),{
            {"world",QString::number(input->world)},
            {"map",qint64(input->terrain->generation)},
            {"tick",qint64(input->tick)},
            {"family",entity.identity.family==mnm::game::Family::creature?"creature":"effect"},
            {"type",qint64(entity.type)},
            {"owner",entity.owner},
            {"slot",qint64(entity.identity.slot)},
            {"allocation",qint64(entity.identity.generation)},
            {"width",qint64(entity.width)},
            {"frame",qint64(entity.frame)},
            {"sprite_revision",QString::number(entity.art,16)}
        });
    } catch (const std::exception& error) {
        state.recordRefusal(LiveSceneRefusalReason::render,error.what());
    }
    state.player.reset();
    state.map=0;
    return {};
}

void ResidentLiveScene::capturePreWorldCanvas(mnm::render::GlBlitter& gl,
        mnm::render::SurfaceId residentSurface) {
    auto& state=*impl_;
    state.preWorldFrame={};
    if (!residentSurface || state.shadow) return;
    const auto dim=gl.dimensions(residentSurface);
    if (dim.width()<=0 || dim.height()<=0 || dim.width()>4096 || dim.height()>4096) return;
    const std::array<int,2> extent{dim.width(),dim.height()};
    if (state.preWorldGl && (state.preWorldGl!=&gl || state.preWorldExtent!=extent)) {
        if (state.preWorldSurface) state.preWorldGl->destroy(std::exchange(state.preWorldSurface,0));
        state.preWorldExtent={};
        state.preWorldGl=nullptr;
    }
    if (!state.preWorldSurface) {
        state.preWorldGl=&gl;
        state.preWorldExtent=extent;
        state.preWorldSurface=gl.allocate(extent[0],extent[1],{16,{0xf800,0x07e0,0x001f}});
    }
    gl.restoreSurface(residentSurface,state.preWorldSurface);
    state.preWorldFrame=gl.presentGpu(state.preWorldSurface);
}

void ResidentLiveScene::setTargetViewport(std::optional<std::array<int,2>> surface,
        std::optional<std::array<int,4>> viewport) {
    auto& state=*impl_;
    state.targetSurface=surface;
    if (surface && viewport) {
        state.targetViewport=mnm::reconstruction::TerrainViewport{
            (*viewport)[0],(*viewport)[1],(*viewport)[2],(*viewport)[3]};
    } else {
        state.targetViewport.reset();
    }
    if (state.player)
        state.player->setTargetViewport(state.targetSurface,state.targetViewport);
}

mnm::render::GpuFrame ResidentLiveScene::draw(mnm::render::GlBlitter& gl,
        const std::shared_ptr<const mnm::scene::LiveSceneWorldInput>& input,
        const mnm::render::GpuFrame& legacy,mnm::render::SurfaceId legacySurface,
        QOpenGLContext* shareContext,QOffscreenSurface* offscreen,const mnm::legacy::CanvasProducerStream& stream,
        const mnm::render::Image* rasterEntry) {
    auto& state=*impl_;
    state.presentation={};
    if (rasterEntry) ++state.compareReads;
    if (!input) {
        retire();
        state.recordRefusal(LiveSceneRefusalReason::publication,"Pre-traversal scene publication unavailable");
        return legacy;
    }
    ++state.snapshots;
    if (state.forestPresent) {
        state.presentation.tick=input->tick;
        state.presentation.map=input->terrain->generation;
        if (input->terrain->mapLabel.empty() ||
            input->surface[0]<=0 || input->surface[1]<=0 ||
            input->surface[0]>4096 || input->surface[1]>4096) {
            retire();
            state.recordRefusal(LiveSceneRefusalReason::forestScope,"Outside live presentation realm or surface scope");
            return legacy;
        }
    }
    const auto clearPreWorld=qScopeGuard([&]{state.preWorldFrame={};});
    if (state.shadow && !input->reference) return legacy;
    std::optional<mnm::render::Image> reference;
    const auto readReference=[&] {
        const auto before=gl.stats().nativeReadbacks;
        const auto reads=qScopeGuard([&]{
            state.compareReads+=gl.stats().nativeReadbacks-before;
        });
        return gl.read(legacySurface);
    };
    if (state.shadow) {
        ++state.shadowWitnesses;
        reference=readReference();
    }
    try {
        const bool diagnosticCompare=state.forestPresent && state.compareBudget>0;
        if ((state.shadow || diagnosticCompare) && !state.candidateRenderer)
            state.candidateRenderer=std::make_unique<mnm::render::GlBlitter>(
                diagnosticCompare?shareContext:nullptr,offscreen);
        if (!state.player)
            state.player=std::make_unique<mnm::scene::LiveSceneWorldPlayer>(
                state.candidateRenderer?*state.candidateRenderer:gl,state.store,state.profile);
        mnm::scene::LiveSceneComparison comparison;
        const bool compare=diagnosticCompare ||
            (!state.forestPresent && state.comparedFrames<state.compareBudget &&
             state.compareReads+2<=2*state.compareBudget);
        auto frame=legacy;
        if (state.shadow || compare) {
            if (state.candidateRenderer) {
                const auto before=state.candidateRenderer->stats().nativeReadbacks;
                const auto reads=qScopeGuard([&]{
                    state.candidateReads+=state.candidateRenderer->stats().nativeReadbacks-before;
                });
                mnm::scene::LiveSceneWorldPlayer::RasterObserver observer;
                if (rasterEntry) observer=[&](const auto& plan,const auto& resources,const auto& image) {
                    const auto& v=input->viewport;
                    try {
                        state.rasterTraceReport=compareResidentRaster(stream,plan,resources,*rasterEntry,
                            *reference,image,{v.left,v.top,v.right,v.bottom});
                    } catch (const std::invalid_argument& error) {
                        state.rasterTraceReport={{"refusal",QString::fromStdString(error.what())}};
                    }
                    state.rasterTraceReport.insert("world",QString::number(input->world));
                    state.rasterTraceReport.insert("tick",qint64(input->tick));
                };
                if (diagnosticCompare) {
                    const auto* prior=(state.preWorldFrame.valid() &&
                        state.preWorldFrame.size()==QSize(input->surface[0],input->surface[1]))
                        ?&state.preWorldFrame:nullptr;
                    frame=state.player->drawComposed(*input,readReference,comparison,{},prior);
                    if ((comparison.different || comparison.differentOutside) && comparison.firstDiff) {
                        const auto& d=*comparison.firstDiff;
                        state.presentation.diffDetail=QJsonObject{
                            {"first_x",d.x},{"first_y",d.y},
                            {"candidate_rgb565",QString::number(d.candidate,16)},
                            {"reference_rgb565",QString::number(d.reference,16)},
                            {"bbox",QJsonArray{d.minX,d.minY,d.maxX,d.maxY}},
                            {"view",int(input->camera.view)}};
                    }
                } else
                    comparison=state.player->compare(*input,*reference,observer);
            } else {
                const auto before=gl.stats().nativeReadbacks;
                const auto reads=qScopeGuard([&]{state.compareReads+=gl.stats().nativeReadbacks-before;});
                const auto* prior=(state.preWorldFrame.valid() &&
                    state.preWorldFrame.size()==QSize(input->surface[0],input->surface[1]))
                    ?&state.preWorldFrame:nullptr;
                frame=state.player->draw(*input,legacySurface,&comparison,false,prior);
            }
            ++state.comparedFrames;
            state.lastComparedWorld=input->world;
            state.differentFrames+=comparison.different!=0;
            state.comparedPixels+=comparison.pixels;
            state.differentPixels+=comparison.different;
            if (diagnosticCompare) {
                state.presentation.pixels=comparison.pixels;
                state.presentation.different=comparison.different;
                state.presentation.outsidePixels=comparison.outsidePixels;
                state.presentation.differentOutside=comparison.differentOutside;
                if (comparison.different || comparison.differentOutside) {
                    state.recordRefusal(LiveSceneRefusalReason::pixelMismatch,
                        "Forest SceneSession frame differs from the compatibility frame");
                    retire();
                    return legacy;
                }
                state.presentation.native=true;
                state.noteSceneObservation(*input);
            }
            if (comparison.queue) {
                const auto& queue=*comparison.queue;
                QJsonArray membership;
                for (const auto& [kind,counts]:queue.membership)
                    membership.append(QJsonObject{{"kind",kind},
                        {"planned_rows",qint64(counts.plannedRows)}, {"original_rows",qint64(counts.referenceRows)},
                        {"matching_placements",qint64(counts.matchingPlacements)}, {"matching_rows",qint64(counts.matchingRows)},
                        {"matching_ordinals",qint64(counts.matchingOrdinals)},
                        {"matching_kind_ordinals",qint64(counts.matchingKindOrdinals)}});
                QJsonObject sample{
                    {"world",QString::number(input->world)}, {"tick",qint64(input->tick)},
                    {"camera",QJsonArray{input->camera.column,input->camera.row}},
                    {"planned_rows",qint64(queue.plannedRows)}, {"original_rows",qint64(queue.referenceRows)},
                    {"differing_rows",qint64(queue.differingRows)}, {"terrain_rows",qint64(queue.terrainRows)},
                    {"creature_rows",qint64(queue.creatureRows)}, {"effect_rows",qint64(queue.effectRows)},
                    {"owner_icon_rows",qint64(queue.ownerIconRows)},
                    {"planned_hidden",qint64(queue.plannedHidden)}, {"original_hidden",qint64(queue.referenceHidden)},
                    {"original_adjacent_ties",qint64(queue.referenceTies)},
                    {"differing_tie_rows",qint64(queue.differingTieRows)},
                    {"queue_membership",membership},
                    {"pointer",QJsonArray{input->reference->mouseX,input->reference->mouseY}},
                    {"ground_matches",queue.groundMatches},
                    {"planned_ground",QJsonArray{queue.plannedGround.x,queue.plannedGround.y,
                        queue.plannedGround.z,queue.plannedDepth}},
                    {"original_ground",QJsonArray{queue.referenceGround.x,queue.referenceGround.y,
                        queue.referenceGround.z,queue.referenceDepth}},
                    {"pixels",qint64(comparison.pixels)}, {"different_pixels",qint64(comparison.different)}};
                const auto row=[](const auto& value) -> QJsonValue {
                    return value?QJsonValue(QJsonArray{(*value)[0],(*value)[1],(*value)[2],(*value)[3]})
                                :QJsonValue(QJsonValue::Null);
                };
                if (queue.presort) {
                    const auto& pre=*queue.presort;
                    QJsonObject presort{{"planned_rows",qint64(pre.plannedRows)},
                        {"original_rows",qint64(pre.referenceRows)},{"differing_rows",qint64(pre.differingRows)}};
                    if (pre.firstDifference) {
                        presort.insert("first_difference",qint64(*pre.firstDifference));
                        presort.insert("planned_row",row(pre.plannedRow));
                        presort.insert("original_row",row(pre.referenceRow));
                    }
                    sample.insert("presort",presort);
                }
                if (queue.firstDifference) {
                    sample.insert("first_difference",qint64(*queue.firstDifference));
                    sample.insert("planned_row",row(queue.plannedRow));
                    sample.insert("original_row",row(queue.referenceRow));
                }
                state.shadowComparisons.append(sample);
            }
        } else {
            const auto* prior=(state.preWorldFrame.valid() &&
                state.preWorldFrame.size()==QSize(input->surface[0],input->surface[1]))
                ?&state.preWorldFrame:nullptr;
            frame=state.player->draw(*input,legacySurface,nullptr,false,prior);
            if (state.forestPresent) {
                state.presentation.native=true;
                state.noteSceneObservation(*input);
            }
        }
        state.map=input->terrain->generation;
        ++state.frames;
        state.longestStreak=std::max(state.longestStreak,++state.streak);
        return frame;
    } catch (const mnm::render::GraphicsFailure& error) {
        if (!state.shadow) throw;
        state.recordRefusal(LiveSceneRefusalReason::render,error.what());
    } catch (const mnm::scene::LiveSceneRefusal& error) {
        const auto& entity=error.entity;
        state.recordRefusal(error.reason,error.what(),{
            {"world",QString::number(input->world)},
            {"map",qint64(input->terrain->generation)},
            {"tick",qint64(input->tick)},
            {"family",entity.identity.family==mnm::game::Family::creature?"creature":"effect"},
            {"type",qint64(entity.type)},
            {"owner",entity.owner},
            {"slot",qint64(entity.identity.slot)},
            {"allocation",qint64(entity.identity.generation)},
            {"width",qint64(entity.width)},
            {"frame",qint64(entity.frame)},
            {"sprite_revision",QString::number(entity.art,16)}
        });
    } catch (const std::exception& error) {
        state.recordRefusal(LiveSceneRefusalReason::render,error.what());
    }
    if (state.forestPresent) {
        state.player.reset();
        state.map=0;
    } else {
        retire();
    }
    return legacy;
}
void ResidentLiveScene::prepareTerrain(mnm::render::GlBlitter& gl,
        const std::shared_ptr<const mnm::scene::LiveSceneWorldInput>& input,
        mnm::legacy::CanvasProducerStream& stream) {
    auto& state=*impl_;
    if (state.traceTerrain) state.terrainTiming={};
    state.prepareCreatures(input,stream);
    if (input) {
        state.scenePublicationBytes+=input->wireBytes;
        if (input->terrainDeltaPublication) {
            ++state.terrainDeltaWorlds;
            state.terrainDeltaRows+=input->edits.size();
        }
    }
    if (!stream.nativeTerrainOneWayDraws) return;
    const bool compact=state.terrainBatch==TerrainBatch::replace;
    if (!input) {
        if (!compact) retire();
        state.recordRefusal(LiveSceneRefusalReason::publication,"Pre-traversal terrain publication unavailable");
        return;
    }
    if (input->terrainDeltaPublication && state.terrainCheck==CompactTerrainCheck::bypass) {
        ++state.terrainCheckBypasses;
        return;
    }
    ++state.snapshots;
    const bool commit=state.terrainBatch!=TerrainBatch::shadow;
    try {
        if (!state.player)
            state.player=std::make_unique<mnm::scene::LiveSceneWorldPlayer>(gl,state.store,state.profile);
        if (input->committedTerrainOnly!=compact)
            throw std::invalid_argument("Scene terrain publication version differs from the requested mode");
        const bool singlePass=input->terrainDeltaPublication && commit &&
            state.terrainCheck==CompactTerrainCheck::singlePass;
        const auto planStart=state.traceTerrain?TerrainClock::now():TerrainClock::time_point{};
        const TerrainPlacementPlan* plan=nullptr;
        std::optional<TerrainPlacementPlan> transient;
        {
            const auto measured=qScopeGuard([&]{
                if (state.traceTerrain) state.terrainTiming.planMs=elapsedMs(planStart);
            });
            if (singlePass) {
                const bool reused=state.compactPlan && sameTerrainPlanInput(*state.plannedInput,*input);
                if (reused) ++state.terrainPlanReuses;
                else {
                    state.compactPlan.emplace(*state.player,*input);
                    ++state.terrainPlanBuilds;
                }
                state.plannedInput=input;
                if (state.traceTerrain) state.terrainTiming.reused=reused;
                plan=&*state.compactPlan;
            } else {
                transient.emplace(*state.player,*input);
                ++state.terrainPlanBuilds;
                plan=&*transient;
            }
        }
        const auto checkStart=state.traceTerrain?TerrainClock::now():TerrainClock::time_point{};
        const auto draws=[&] {
            const auto measured=qScopeGuard([&]{
                if (state.traceTerrain) state.terrainTiming.checkMs=elapsedMs(checkStart);
            });
            // The owned descriptors already carry the same frame bytes, anchors,
            // palette, clip and mixed order. Successful compact admission uses
            // those canonical draw records directly.
            return verifyTerrainPlacements(*state.player,*input,stream,*plan,commit && !singlePass);
        }();
        if (state.traceTerrain) state.terrainTiming.matched=true;
        state.map=input->terrain->generation;
        ++state.terrainComparedWorlds;
        if (input->committedTerrainOnly) ++state.compactWorlds;
        if (commit) {
            ++state.terrainAppliedWorlds;
            state.terrainAppliedDraws+=draws;
        } else {
            state.qualifyTerrain(gl,*input,stream,true);
        }
    } catch (const mnm::render::GraphicsFailure&) {
        throw;
    } catch (const TerrainPlacementRefusal& error) {
        // The plan was prepared successfully. Keep its owned assets warm for
        // the next committed inputs even if this World used the resident draws.
        state.map=input->terrain->generation;
        if (!commit) state.qualifyTerrain(gl,*input,stream,false);
        else if (!compact) retire();
        state.terrainPlacementRefusal=error.witness;
        state.recordRefusal(LiveSceneRefusalReason::render,error.what());
    } catch (const std::exception& error) {
        retire();
        state.recordRefusal(LiveSceneRefusalReason::render,error.what());
    }
}

void ResidentLiveScene::terrainReady(std::uint64_t world,double renderingMs) {
    auto& state=*impl_;
    if (!state.traceTerrain) return;
    state.terrainTiming.world=world;
    state.terrainTiming.drawMs=renderingMs;
    state.terrainTiming.ready=TerrainClock::now();
}

void ResidentLiveScene::terrainImported(std::uint64_t world) {
    auto& state=*impl_;
    if (!state.traceTerrain) return;
    const auto& row=state.terrainTiming;
    if (row.world!=world) throw std::logic_error("Scene terrain timing import identity");
    constexpr int limit=4096;
    if (state.terrainTimings.size()==limit) ++state.terrainTimingsDropped;
    else state.terrainTimings.append(QJsonArray{QString::number(world),row.planMs,row.checkMs,
        row.drawMs,elapsedMs(row.ready),row.reused,row.matched});
    state.terrainTiming={};
}

void ResidentLiveScene::viewportImported(std::uint64_t world) {
    auto& state=*impl_;
    if (!state.forestPresent) return;
    const auto& p=state.presentation;
    state.nativeImports+=p.native;
    state.compatibilityImports+=!p.native;
    state.resumedImports+=p.native && state.previousCompatibility;
    state.previousCompatibility=!p.native;
    if (p.native) {
        state.nativeMapChanges+=state.lastNativeMap && state.lastNativeMap!=p.map;
        state.lastNativeMap=p.map;
        state.lastNativeWorld=world;
    }
    if (!state.compareBudget) return;
    if (p.map && !state.firstSampledMap) state.firstSampledMap=p.map;
    if (p.map && p.map!=state.firstSampledMap && p.map!=state.reloadSampledMap) {
        state.reloadSampledMap=p.map;
        state.reloadSamples={};
    }
    auto& samples=state.reloadSampledMap?state.reloadSamples:state.presentationSamples;
    if (unsigned(samples.size())<state.compareBudget) {
        QJsonObject sample{{"world",QString::number(world)},
            {"tick",qint64(p.tick)},{"map",qint64(p.map)},{"native",p.native},
            {"pixels",qint64(p.pixels)},{"different_pixels",qint64(p.different)},
            {"outside_pixels",qint64(p.outsidePixels)},{"different_outside_pixels",qint64(p.differentOutside)}};
        if (!p.native) {
            sample.insert("refusal",state.refusal);
            if (!state.refusedEntity.isEmpty()) sample.insert("entity",state.refusedEntity);
            if (!p.diffDetail.isEmpty()) sample.insert("diff_detail",p.diffDetail);
        }
        samples.append(sample);
    }
    if (!p.native && (p.different || p.differentOutside) && state.mismatchSamples.size()<32) {
        QJsonObject sample{{"world",QString::number(world)},
            {"tick",qint64(p.tick)},{"map",qint64(p.map)},
            {"pixels",qint64(p.pixels)},{"different_pixels",qint64(p.different)},
            {"outside_pixels",qint64(p.outsidePixels)},{"different_outside_pixels",qint64(p.differentOutside)},
            {"refusal",state.refusal}};
        if (!p.diffDetail.isEmpty()) sample.insert("diff_detail",p.diffDetail);
        state.mismatchSamples.append(sample);
    }
}

void ResidentLiveScene::pollRetirement() {
    if (impl_->map && impl_->source.mapRetired(impl_->map)) retire();
}
void ResidentLiveScene::retire() {
    impl_->archivePlayerProfile();
    impl_->player.reset();
    impl_->candidateRenderer.reset();
    impl_->committedShadow.reset();
    impl_->releaseBypassSurfaces();
    impl_->compactPlan.reset();
    impl_->plannedInput.reset();
    impl_->map=0;
}
QJsonObject ResidentLiveScene::report() const {
    const auto& state=*impl_;
    QJsonObject reasons;
    for (std::size_t i=0;i<state.refusalCounts.size();++i) {
        if (const auto count=state.refusalCounts[i])
            reasons[mnm::scene::liveSceneRefusalName(LiveSceneRefusalReason(i))]=QString::number(count);
    }
    QJsonObject result{{"snapshots",QString::number(state.snapshots)},
        {"frames",QString::number(state.frames)},{"fallbacks",QString::number(state.fallbacks)},
        {"longest_scene_streak",QString::number(state.longestStreak)},{"fallback_reasons",reasons},
        {"creature_batch",QJsonObject{
            {"publications",QString::number(state.creaturePublications)},
            {"tagged_draws",QString::number(state.creatureTaggedDraws)},
            {"compared_worlds",QString::number(state.creatureComparedWorlds)},
            {"applied_draws",QString::number(state.creatureAppliedDraws)},
            {"terrain_ties",QString::number(state.creatureTerrainTies)},
            {"refused_worlds",QString::number(state.creatureRefusedWorlds)},
            {"last_refusal",state.creatureRefusal}}},
        {"terrain_batch",QJsonObject{
            {"compared_worlds",QString::number(state.terrainComparedWorlds)},
            {"compact_worlds",QString::number(state.compactWorlds)},
            {"delta_publications",QString::number(state.terrainDeltaWorlds)},
            {"delta_rows",QString::number(state.terrainDeltaRows)},
            {"scene_publication_bytes",QString::number(state.scenePublicationBytes)},
            {"applied_worlds",QString::number(state.terrainAppliedWorlds)},
            {"applied_draws",QString::number(state.terrainAppliedDraws)},
            {"plan_builds",QString::number(state.terrainPlanBuilds)},
            {"plan_reuses",QString::number(state.terrainPlanReuses)},
            {"check_bypasses",QString::number(state.terrainCheckBypasses)},
            {"timing",QJsonObject{
                {"columns",QJsonArray{"world","plan_ms","check_ms","draw_ms","ready_to_import_ms","plan_reused","matched"}},
                {"rows",state.terrainTimings},
                {"dropped",QString::number(state.terrainTimingsDropped)}}},
            {"last_placement_refusal",state.terrainPlacementRefusal},
            {"input_qualification",QJsonObject{
                {"both_match",QString::number(state.terrainBothMatch)},
                {"fixed_by_live_edits",QString::number(state.terrainFixedByLiveEdits)},
                {"live_only_mismatch",QString::number(state.terrainLiveOnlyMismatch)},
                {"both_mismatch",QString::number(state.terrainBothMismatch)},
                {"committed_only_mismatch",QString::number(state.terrainCommittedOnlyMismatch)},
                {"unavailable",QString::number(state.terrainQualificationUnavailable)},
                {"last_fixed_by_live_edits",state.lastStaleTerrain},
                {"last_unresolved",state.lastUnresolvedTerrain}}}}},
        {"last_refusal",state.refusal},{"last_refused_entity",state.refusedEntity},
        {"pixel_comparison",QJsonObject{{"budget",int(state.compareBudget)},
            {"frames",int(state.comparedFrames)},{"different_frames",int(state.differentFrames)},
            {"pixels",QString::number(state.comparedPixels)},{"different_pixels",QString::number(state.differentPixels)},
            {"readbacks",QString::number(state.compareReads)},
            {"last_world",QString::number(state.lastComparedWorld)}}}};
    if (state.shadow)
        result.insert("shadow",QJsonObject{{"witnesses",int(state.shadowWitnesses)},
            {"candidate_readbacks",QString::number(state.candidateReads)},
            {"samples",state.shadowComparisons}});
    if (state.forestPresent) {
        QJsonArray views;
        for (auto count:state.nativeViewFrames) views.append(QString::number(count));
        QJsonObject realms;
        for (const auto& [name,count]:state.nativeRealmFrames)
            realms.insert(QString::fromStdString(name),QString::number(count));
        auto dp=state.archivedDrawProfile;
        if (state.player) {
            const auto cur=state.player->drawProfile();
            dp.optimized=cur.optimized;
            dp.frames+=cur.frames;
            dp.prepareMs+=cur.prepareMs;
            dp.renderMs+=cur.renderMs;
            dp.presentMs+=cur.presentMs;
            dp.cache.hits+=cur.cache.hits;
            dp.cache.uploads+=cur.cache.uploads;
            dp.cache.evictions+=cur.cache.evictions;
            dp.cache.frames=cur.cache.frames;
            dp.cache.surfaces=cur.cache.surfaces;
            dp.cache.pixels=cur.cache.pixels;
        }
        const double denom=dp.frames?double(dp.frames):1.0;
        if (state.hostPick)
            result.insert("host_picking",state.hostPick->report());
        result.insert("forest_presentation",QJsonObject{
            {"host_bypass",state.compareBudget==0},
            {"host_bypass_worlds",QString::number(state.hostBypassWorlds)},
            {"native_viewport_worlds",QString::number(state.nativeViewportWorlds)},
            {"target_surface",state.targetSurface?QJsonValue(QJsonArray{(*state.targetSurface)[0],(*state.targetSurface)[1]}):QJsonValue(QJsonValue::Null)},
            {"pe32_draw_bypass",state.pe32DrawBypass},
            {"pe32_producer_bypass",state.pe32ProducerBypass},
            {"diagnostic_pixel_diff",state.compareBudget>0},
            {"draw_profile",QJsonObject{
                {"optimized",dp.optimized},
                {"frames",QString::number(dp.frames)},
                {"prepare_ms_per_world",dp.frames?dp.prepareMs/denom:0.0},
                {"render_ms_per_world",dp.frames?dp.renderMs/denom:0.0},
                {"present_ms_per_world",dp.frames?dp.presentMs/denom:0.0},
                {"cache_hits",QString::number(dp.cache.hits)},
                {"cache_uploads",QString::number(dp.cache.uploads)},
                {"cache_evictions",QString::number(dp.cache.evictions)},
                {"cache_frames",QString::number(dp.cache.frames)},
                {"cache_surfaces",QString::number(dp.cache.surfaces)}}},
            {"native_imports",QString::number(state.nativeImports)},
            {"compatibility_imports",QString::number(state.compatibilityImports)},
            {"resumed_imports",QString::number(state.resumedImports)},
            {"last_native_world",QString::number(state.lastNativeWorld)},
            {"last_native_map",qint64(state.lastNativeMap)},
            {"native_map_changes",QString::number(state.nativeMapChanges)},
            {"candidate_readbacks",QString::number(state.candidateReads)},
            {"views",views},
            {"realms",realms},
            {"sm09_overlays",QJsonObject{
                {"selected_frames",QString::number(state.sm09SelectedFrames)},
                {"health_bar_frames",QString::number(state.sm09HealthBarFrames)},
                {"target_marker_frames",QString::number(state.sm09TargetMarkerFrames)},
                {"task_icon_frames",QString::number(state.sm09TaskIconFrames)},
                {"afterimage_flag_frames",QString::number(state.sm09AfterimageFlagFrames)}}},
            {"samples",state.presentationSamples},{"reload_samples",state.reloadSamples},
            {"mismatch_samples",state.mismatchSamples}});
    }
    if (!state.rasterTraceReport.isEmpty()) result.insert("raster_trace",state.rasterTraceReport);
    return result;
}
std::uint64_t ResidentLiveScene::comparisonReadbacks() const {return impl_->compareReads;}
