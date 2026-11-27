#include "tile_movement.hpp"

#include "navigation/tile-search/tile_search.hpp"
#include <algorithm>
#include <cstdlib>
#include <map>
#include <mutex>
#include <stdexcept>
#include <utility>

namespace mnm::game {
namespace {

struct Request {
    Handle actor;
    std::uint32_t profile;
    NavigationBinding binding;
    Point from, to;
    std::uint32_t order;
    std::uint64_t revision;

    bool operator==(const Request& other) const {
        return actor==other.actor && profile==other.profile && binding==other.binding &&
            from==other.from && to==other.to && order==other.order && revision==other.revision;
    }
};

const Entity& movingActor(const State& state,Handle actor) {
    const auto& slot=state.slots.at(actor.slot);
    if(slot.generation!=actor.generation || !slot.entity || !slot.entity->motion ||
       !slot.entity->motion->planning || slot.entity->cleaned)
        throw std::invalid_argument("stale tile planner actor");
    return *slot.entity;
}

Request request(const State& state,const Navigation& navigation,Handle actor,const RegionalCorridors* regions) {
    if(!state.navigation) throw std::invalid_argument("tile planner map unavailable");
    const auto& entity=movingActor(state,actor);
    const auto& motion=*entity.motion;
    auto revision=navigation.tileTerrainRevision();
    if(regions) {
        // Bind replay to both terrain and the regional routing policy/view.
        revision=(revision^0xc91281ba6dfba537ULL)*1099511628211ULL;
        revision=(revision^regions->revision())*1099511628211ULL;
    }
    return {actor,entity.type,*state.navigation,{entity.x,entity.y,entity.z},motion.destination,
            motion.planning->order,revision};
}

std::optional<TileStep> tileStep(const TileSteps& steps,Point from,Point to) {
    auto result=steps(from,to);
    if(result && (!result->cost || result->waypoint.position!=to))
        throw std::invalid_argument("invalid tile terrain step");
    return result;
}

std::size_t column(Point p,Point dimensions) {
    return std::size_t(p.y)*dimensions.x+p.x;
}

std::vector<std::uint8_t> corridorColumns(const Request& key,const RegionalCorridors* regions) {
    const auto d=key.binding.dimensions;
    if(!regions || d.x>256 || d.y>256 || !contains(key.from,key.binding) || !contains(key.to,key.binding) ||
       std::max(std::abs(key.to.x-key.from.x),std::abs(key.to.y-key.from.y))<=16) return {};
    auto points=regions->corridor(key.from,key.to);
    if(points.empty()) return {};
    points.push_back(key.to);
    std::vector<std::uint8_t> columns(std::size_t(d.x)*d.y);
    auto from=key.from;
    for(const auto to:points) {
        if(!contains(to,key.binding)) return {};
        constexpr int margin=2;
        const auto left=std::max(0,std::min(from.x,to.x)-margin);
        const auto right=std::min(d.x-1,std::max(from.x,to.x)+margin);
        const auto top=std::max(0,std::min(from.y,to.y)-margin);
        const auto bottom=std::min(d.y-1,std::max(from.y,to.y)+margin);
        for(int y=top;y<=bottom;++y) for(int x=left;x<=right;++x) columns[column({x,y,0},d)]=1;
        from=to;
    }
    if(std::all_of(columns.begin(),columns.end(),[](auto value){return value!=0;})) return {};
    return columns;
}

struct Job {
    Request request;
    TileSteps steps;
    bool restricted;
    bool hasCorridor;
    TileSearch search;
    std::uint32_t work=0;

    TileSearch startSearch(std::vector<std::uint8_t> columns) const {
        const auto d=request.binding.dimensions;
        return TileSearch(d,false,request.from,request.to,[steps=steps,d,columns=std::move(columns)](Point from,Point to) {
            if(!columns.empty() && !columns[column(to,d)]) return 0U;
            const auto tile=tileStep(steps,from,to);
            return tile?tile->cost:0;
        });
    }

    Job(Request key,TileSteps provider,std::vector<std::uint8_t> columns):request(key),steps(std::move(provider)),
        restricted(!columns.empty()),hasCorridor(restricted),search(startSearch(std::move(columns))) {
        if(!steps) throw std::invalid_argument("empty tile terrain provider");
    }

    TileSearchSlice advance(std::uint32_t budget) {
        auto result=search.advance(budget);
        if(restricted && result.status==TileSearchStatus::unreachable) {
            search=startSearch({});
            restricted=false;
            const auto widened=search.advance(budget-result.work);
            return {widened.status,result.work+widened.work};
        }
        return result;
    }

    void replay(std::uint32_t prefix) {
        const auto d=request.binding.dimensions;
        // With consistent A* each expanded cell can enqueue at most 26 edges.
        const auto bound=(hasCorridor?2:1)*(1+26*std::uint64_t(d.x)*d.y*d.z);
        if(prefix>bound) throw std::invalid_argument("tile search checkpoint work outside map bound");
        const auto result=advance(prefix);
        if(result.status!=TileSearchStatus::pending || result.work!=prefix)
            throw std::invalid_argument("tile search checkpoint is past completion");
        work=prefix;
    }

    std::vector<RoutePoint> segment() const {
        const auto path=search.route();
        std::vector<RoutePoint> result;
        result.reserve(std::min<std::size_t>(path.size(),16));
        auto from=request.from;
        for(const auto to:path) {
            if(result.size()==16) break;
            const auto step=tileStep(steps,from,to);
            if(!step) throw std::invalid_argument("tile terrain changed during route construction");
            result.push_back(step->waypoint);
            from=to;
        }
        return result;
    }
};

class TileMovementPlanner final:public MovementPlanner {
    // This cache is derived from committed state. A rejected tick or a restored
    // checkpoint can reuse it only when its key and work count match exactly.
    mutable std::map<std::uint32_t,Job> jobs_;
    mutable std::mutex mutex_;
    std::shared_ptr<const RegionalCorridors> regions_;
public:
    explicit TileMovementPlanner(std::shared_ptr<const RegionalCorridors> regions):regions_(std::move(regions)) {}

    void prune(const State& state,const Navigation& navigation) const override {
        const std::lock_guard lock(mutex_);
        for(auto it=jobs_.begin();it!=jobs_.end();) {
            const auto i=it->first;
            if(i<state.slots.size()) {
                const auto& slot=state.slots[i];
                if(slot.entity && !slot.entity->cleaned && slot.entity->motion) {
                    const auto& m=*slot.entity->motion;
                    if(m.action==Action::planning && m.planning && m.planning->work==it->second.work &&
                       request(state,navigation,{i,slot.generation},regions_.get())==it->second.request) {
                        ++it;
                        continue;
                    }
                }
            }
            it=jobs_.erase(it);
        }
    }

    void validate(const State& state,const Navigation& navigation) const override {
        const std::lock_guard lock(mutex_);
        std::map<std::uint32_t,Job> restored;
        for(std::uint32_t i=0;i<state.slots.size();++i) {
            const auto& slot=state.slots[i];
            if(!slot.entity || slot.entity->cleaned || !slot.entity->motion) continue;
            if(!slot.entity->motion->planning) throw std::invalid_argument("missing tile planner state");
            const auto& progress=*slot.entity->motion->planning;
            auto steps=navigation.tileSteps(*slot.entity);
            if(!progress.work) continue;
            const auto key=request(state,navigation,{i,slot.generation},regions_.get());
            if(progress.terrainRevision!=key.revision)
                throw std::invalid_argument("tile search checkpoint terrain revision mismatch");
            auto& job=restored.try_emplace(i,key,std::move(steps),corridorColumns(key,regions_.get())).first->second;
            job.replay(progress.work);
        }
        jobs_=std::move(restored);
    }

    RoutePlan advance(const State& state,const Navigation& navigation,Handle actor,
        std::uint32_t budget,MovePlanning& next) const override {
        const std::lock_guard lock(mutex_);
        const auto key=request(state,navigation,actor,regions_.get());
        const auto prefix=next.terrainRevision==key.revision?next.work:0;
        auto it=jobs_.find(actor.slot);
        if(it!=jobs_.end() && (!(it->second.request==key) || it->second.work!=prefix)) {
            jobs_.erase(it);
            it=jobs_.end();
        }
        if(it==jobs_.end()) {
            Job fresh(key,navigation.tileSteps(movingActor(state,actor)),corridorColumns(key,regions_.get()));
            if(prefix) fresh.replay(prefix);
            it=jobs_.emplace(actor.slot,std::move(fresh)).first;
        }
        auto& job=it->second;
        try {
            const auto result=job.advance(budget);
            if(result.status==TileSearchStatus::pending) {
                job.work+=result.work;
                next.work=job.work;
                next.terrainRevision=key.revision;
                return {PlanStatus::budgetExhausted,{},result.work};
            }
            auto route=result.status==TileSearchStatus::reached?job.segment():std::vector<RoutePoint>{};
            jobs_.erase(it);
            next.work=0;
            next.terrainRevision=0;
            return {result.status==TileSearchStatus::reached?PlanStatus::reachable:PlanStatus::unreachable,
                    std::move(route),result.work};
        } catch(...) {
            jobs_.erase(it);
            throw;
        }
    }
};
}

std::shared_ptr<const MovementPlanner> makeTileMovementPlanner() {
    return makeTileMovementPlanner({});
}
std::shared_ptr<const MovementPlanner> makeTileMovementPlanner(std::shared_ptr<const RegionalCorridors> regions) {
    return std::make_shared<TileMovementPlanner>(std::move(regions));
}
}
