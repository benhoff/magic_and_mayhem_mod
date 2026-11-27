#include "movement.hpp"
#include "occupancy.hpp"
#include "persistence/snapshot.hpp"
#include <algorithm>
#include <cstdlib>
#include <stdexcept>

namespace mnm::game {
bool contains(Point p,const NavigationBinding& b) {
    return p.x>=0 && p.y>=0 && p.z>=0 && p.x<b.dimensions.x && p.y<b.dimensions.y && p.z<b.dimensions.z;
}
Point Navigation::finePosition(const Entity& e) const {
    if(e.motion && e.motion->terrainMotion) throw std::invalid_argument("terrain height driver unavailable");
    return {e.x*32,e.y*32,e.z*16};
}
Point Navigation::actorFootprint(const Entity& e) const {
    if(e.type!=creatureType()) throw std::invalid_argument("creature profile mismatch");
    return creatureFootprint();
}
void Navigation::validateSpawnPosition(Point) const {throw std::invalid_argument("creature placement driver unavailable");}
void Navigation::validateDisplayPose(const DisplayPose&) const {throw std::invalid_argument("display pose driver unavailable");}
void Navigation::validateSegmentHistory(const Entity&,const SegmentHistory&) const {throw std::invalid_argument("segment setup driver unavailable");}
FineMotion Navigation::prepareFineMotion(const Entity&,const RoutePoint&) const {throw std::invalid_argument("sample motion driver unavailable");}
bool Navigation::advanceFineMotion(const Entity&,const RoutePoint&,FineMotion&) const {throw std::invalid_argument("sample motion driver unavailable");}
void Navigation::validateFineMotion(const Entity&,const RoutePoint&,const FineMotion&) const {throw std::invalid_argument("sample motion driver unavailable");}
TileSteps Navigation::tileSteps(const Entity&) const {throw std::invalid_argument("native tile terrain provider unavailable");}
namespace {
const Entity& actor(const State& state,Handle h) {
    const auto& slot=state.slots.at(h.slot);
    if(slot.generation!=h.generation || !slot.entity) throw std::invalid_argument("stale navigation actor");
    return *slot.entity;
}
}
RoutePlan Navigation::planInWorld(const State& state,Handle h,Point target,std::uint32_t budget) const {
    return plan(actor(state,h),target,budget);
}
bool Navigation::acceptsInWorld(const State& state,Handle h,const RoutePoint& waypoint) const {
    return accepts(actor(state,h),waypoint);
}
bool active(Action a) {return a==Action::planning || a==Action::moving;}
void validateCommand(const Command& c) {
    if(static_cast<std::uint32_t>(c.operation)>5 ||
       (c.operation!=Operation::target && c.operation!=Operation::move && c.target) ||
       ((c.operation==Operation::move)!=bool(c.destination)) ||
       ((c.operation==Operation::motion)!=bool(c.update)))
        throw std::invalid_argument("invalid command encoding");
}
void validateMotion(const Entity& e,const NavigationBinding& binding) {
    if(!e.motion) return;
    const auto& m=*e.motion;
    const Point position{e.x,e.y,e.z};
    if(e.family!=Family::creature || !contains(position,binding) || !contains(m.origin,binding) || !contains(m.destination,binding) ||
       static_cast<std::uint32_t>(m.action)>6 || m.budget<2 || m.budget>4096 || m.route.size()>16 || m.next>m.route.size() ||
       (e.cleaned && active(m.action))) throw std::invalid_argument("invalid creature movement state");
    if(m.planning && ((m.planning->work && m.action!=Action::planning) ||
       (!m.planning->work && m.planning->terrainRevision)))
        throw std::invalid_argument("invalid resumable planning state");
    if((m.action==Action::moving && (m.route.empty() || m.next==m.route.size())) ||
       (m.action!=Action::moving && m.action!=Action::arrived && (!m.route.empty() || m.next)) ||
       (m.action==Action::arrived && (position!=m.destination || m.next!=m.route.size())))
        throw std::invalid_argument("invalid movement progress");
    if((m.continuousMotion && !m.sampleMotion) || (m.terrainMotion && !m.continuousMotion) || (!m.continuousMotion && (m.previous || m.segmentTicks)) ||
       m.segmentTicks>100000 || (!m.fine && m.segmentTicks) ||
       (m.continuousMotion && ((m.fine && !m.segmentTicks) || (m.next && !m.previous)))) throw std::invalid_argument("invalid segment continuation policy");
    if(m.pose && (!m.continuousMotion || e.cleaned || m.pose->sequence>=4096 || m.pose->displayed>=65536))
        throw std::invalid_argument("invalid retained display pose");
    auto cursor=[&](const FineMotion& f) {
        if(f.animation && (!m.continuousMotion || f.animation->sequence>=4096 || f.animation->pc>65536 ||
           (f.animation->displayed && *f.animation->displayed>=65536) ||
           f.animation->elapsed>f.animation->delay || f.animation->breakFlag>1 ||
           (!f.animation->active && f.animation->displayed))) throw std::invalid_argument("invalid animation cursor");
    };
    if(m.fine) cursor(*m.fine);
    if(m.previous) cursor(m.previous->motion);
    const auto heightValid=[&](const FineMotion& f,bool completed) {
        if(!m.terrainMotion) return completed?
            f.heightDelta==0 && f.heightOrigin==position.z*16 && f.fine.z==position.z*16:
            std::llabs(std::int64_t(f.heightDelta))<=16 && f.heightOrigin==position.z*16 && f.fine.z==f.heightOrigin+f.heightDelta*f.progress/192;
        if(std::llabs(std::int64_t(f.heightDelta))>32 || f.heightOrigin<-16 || f.heightOrigin>binding.dimensions.z*16+16) return false;
        const auto interpolated=f.heightOrigin+std::clamp(f.heightDelta*f.progress/192,-16,16);
        // A carried segment may admit no substep yet and retain the snapped origin.
        // Resource binding replays the ongoing segment to distinguish these cases.
        return f.fine.z==interpolated || (!completed && f.fine.z==f.heightOrigin);
    };
    if(m.previous) {
        const auto& h=*m.previous;const auto& f=h.motion;
        if(!m.terrainMotion && h.origin!=Point{}) throw std::invalid_argument("legacy history has terrain origin state");
        if(m.terrainMotion && !contains(h.origin,binding)) throw std::invalid_argument("invalid previous segment origin");
        if(m.terrainMotion && m.next && h.origin!=(m.next>1?m.route.at(m.next-2).position:m.origin))
            throw std::invalid_argument("previous segment origin disagrees with consumed route");
        if(m.next && (h.direction!=m.route.at(m.next-1).direction || h.vertical!=m.route.at(m.next-1).verticalDelta || h.category!=m.route.at(m.next-1).category))
            throw std::invalid_argument("previous segment disagrees with consumed route point");
        if(h.direction<0 || h.direction>7 || (m.terrainMotion?(h.vertical<-1 || h.vertical>1 || (h.category!=0 && h.category!=4)):(h.vertical!=0 || h.category!=0)) || f.progress<192 || f.progress>=384 ||
           f.rate<0 || f.rate>1000000 || f.duration<1 || f.duration>1000000 || f.accumulator<0 || f.accumulator>2000000 ||
           f.frame>48 || f.animationFrame>=(f.animation?50U:12U) || f.initialFrame>=48 || std::llabs(std::int64_t(f.initialResidualX))>1000000 || std::llabs(std::int64_t(f.initialResidualY))>1000000 || std::llabs(std::int64_t(f.travelX))>f.progress || std::llabs(std::int64_t(f.travelY))>f.progress ||
           !heightValid(f,true) ||
           std::llabs(std::int64_t(f.fine.x))>binding.dimensions.x*32+64 ||
           std::llabs(std::int64_t(f.fine.y))>binding.dimensions.y*32+64 ||
           std::llabs(std::int64_t(f.residualX))>1000000 || std::llabs(std::int64_t(f.residualY))>1000000)
            throw std::invalid_argument("invalid previous segment");
    }
    if(m.fine) {
        const auto& f=*m.fine;
        if(!m.continuousMotion && (f.animationFrame || f.initialFrame || f.initialResidualX || f.initialResidualY)) throw std::invalid_argument("legacy driver has continuous cursor state");
        if(!m.sampleMotion || m.action!=Action::moving || f.rate<(m.continuousMotion?0:1) || f.rate>1000000 ||
           f.duration<1 || f.duration>1000000 || f.accumulator<0 || f.accumulator>2000000 ||
           f.progress<0 || f.progress>=192 || f.frame>=(m.continuousMotion?48U:12U) ||
           (m.continuousMotion && (f.animationFrame>=(f.animation?50U:12U) || f.initialFrame>=48 || std::llabs(std::int64_t(f.initialResidualX))>1000000 || std::llabs(std::int64_t(f.initialResidualY))>1000000)) ||
           std::llabs(std::int64_t(f.travelX))>f.progress || std::llabs(std::int64_t(f.travelY))>f.progress ||
           !heightValid(f,false) ||
           (!m.continuousMotion && (f.fine.x!=position.x*32+f.travelX/6 || f.fine.y!=position.y*32+f.travelY/6)) ||
           (m.continuousMotion && (std::llabs(std::int64_t(f.fine.x)-position.x*32)>64 || std::llabs(std::int64_t(f.fine.y)-position.y*32)>64)) ||
           std::llabs(std::int64_t(f.residualX))>(m.continuousMotion?1000000:64) || std::llabs(std::int64_t(f.residualY))>(m.continuousMotion?1000000:64))
            throw std::invalid_argument("invalid fine motion continuation");
    }
    Point previous=m.origin;
    for(const auto& waypoint:m.route) {
        const auto p=waypoint.position;
        const auto near=[](std::int32_t a,std::int32_t b,std::int32_t dimension) {
            auto delta=std::llabs(std::int64_t(a)-b);return delta<=1 || delta==dimension-1;
        };
        if(!contains(p,binding) || p==previous || !near(p.x,previous.x,binding.dimensions.x) ||
           !near(p.y,previous.y,binding.dimensions.y) || std::llabs(std::int64_t(p.z)-previous.z)>1 ||
           waypoint.direction<0 || waypoint.direction>7 || waypoint.verticalDelta<-1 || waypoint.verticalDelta>1 ||
           waypoint.category<0 || waypoint.category>5) throw std::invalid_argument("invalid movement waypoint");
        previous=p;
    }
    if(position!=(m.next?m.route[m.next-1].position:m.origin)) throw std::invalid_argument("position disagrees with route progress");
}
void MovementSession::validateBinding(const State& state,const Navigation& navigation) const {
    if(!state.navigation || !(*state.navigation==navigation.binding()) || state.map.empty())
        throw std::invalid_argument("movement map identity mismatch");
    if(!(state.animation==navigation.animationBinding())) throw std::invalid_argument("movement animation resource mismatch");
    navigation.validateOccupants(state);
    unsigned creatures=0;
    for(const auto& slot:state.slots) if(slot.entity && slot.entity->motion) {
        const auto& e=*slot.entity;
        if(bool(e.motion->planning)!=bool(planner_))
            throw std::invalid_argument("movement checkpoint planner mismatch");
        (void)navigation.actorFootprint(e);
        if(++creatures>navigation.maxMovingCreatures()) throw std::invalid_argument("movement slice exceeds the bound captured profile/count");
        validateMotion(e,*state.navigation);
        if(e.motion->terrainMotion) (void)navigation.finePosition(e);
        if(e.motion->pose) navigation.validateDisplayPose(*e.motion->pose);
        if(e.motion->previous) navigation.validateSegmentHistory(e,*e.motion->previous);
        if(e.motion->sampleMotion) {
            if(e.motion->fine) navigation.validateFineMotion(e,e.motion->route.at(e.motion->next),*e.motion->fine);
            else if(e.motion->action==Action::moving) (void)navigation.prepareFineMotion(e,e.motion->route.at(e.motion->next));
        }
        auto probe=e;
        if(probe.motion.value().continuousMotion) {probe.motion->previous.reset();probe.motion->fine.reset();probe.motion->segmentTicks=0;}
        // Validate every saved edge, including already consumed edges, on rebound inputs.
        probe.x=e.motion->origin.x;probe.y=e.motion->origin.y;probe.z=e.motion->origin.z;
        for(const auto& waypoint:e.motion->route) {
            if(!navigation.accepts(probe,waypoint)) throw std::invalid_argument("saved route rejected by rebound map");
            if(e.motion->sampleMotion) (void)navigation.prepareFineMotion(probe,waypoint);
            probe.x=waypoint.position.x;probe.y=waypoint.position.y;probe.z=waypoint.position.z;
        }
    }
    for(const auto& c:state.pending) if(c.operation==Operation::motion) throw std::invalid_argument("internal motion update cannot be pending at checkpoint boundary");
    if(planner_) planner_->validate(state,navigation);
}
MovementSession::MovementSession(World world,std::shared_ptr<const Navigation> navigation,
    std::shared_ptr<const MovementPlanner> planner):world_(std::move(world)),navigation_(std::move(navigation)),planner_(std::move(planner)) {
    if(!navigation_) throw std::invalid_argument("navigation resource required");
    validateBinding(world_.state(),*navigation_);
}
Handle MovementSession::spawn(Entity entity,bool sampleMotion,bool continuousMotion,bool terrainMotion,bool initialDisplay) {
    if(entity.family==Family::creature) {
        entity.motion=CreatureMotion{};entity.motion->sampleMotion=sampleMotion;entity.motion->continuousMotion=continuousMotion;entity.motion->terrainMotion=terrainMotion;entity.motion->origin=entity.motion->destination={entity.x,entity.y,entity.z};
        if(planner_) {
            entity.motion->planning.emplace();
            (void)navigation_->tileSteps(entity);
        }
        (void)navigation_->actorFootprint(entity);
        unsigned creatures=0;for(const auto& slot:world_.state().slots) if(slot.entity && slot.entity->motion) ++creatures;
        if(creatures>=navigation_->maxMovingCreatures()) throw std::invalid_argument("moving creature limit reached");
    } else if(entity.motion) throw std::invalid_argument("motion requires creature family");
    if(initialDisplay) {
        if(entity.family!=Family::creature || entity.cleaned || !continuousMotion || !world_.state().animation)
            throw std::invalid_argument("initial display requires ordinary bound ANI creature motion");
        entity.motion->pose=navigation_->initialDisplayPose();
        if(!entity.motion->pose) throw std::invalid_argument("initial ANI bitmap unavailable");
        navigation_->validateDisplayPose(*entity.motion->pose);
    }
    validateMotion(entity,navigation_->binding());if(terrainMotion) (void)navigation_->finePosition(entity);
    auto candidate=world_;auto h=candidate.spawn(std::move(entity));navigation_->validateOccupants(candidate.state());world_=std::move(candidate);return h;
}
bool MovementSession::canSpawnCreature() const {
    const auto& s=world_.state();unsigned count=0;bool free=false;
    for(const auto& slot:s.slots) {if(slot.entity && slot.entity->motion) ++count;else if(!slot.entity && slot.generation) free=true;}
    return bool(s.animation) && free && count<navigation_->maxMovingCreatures();
}
Handle MovementSession::spawnCreature(Point p) {
    if(!canSpawnCreature()) throw std::invalid_argument("Scene creature limit reached");
    navigation_->validateSpawnPosition(p);
    Entity e;e.type=navigation_->creatureType();e.x=p.x;e.y=p.y;e.z=p.z;
    return spawn(std::move(e),true,true,true,true);
}
Handle MovementSession::spawnBlocker(Entity entity) {
    if(!navigation_->supportsStationaryOccupants() || entity.family!=Family::creature || entity.motion || entity.cleaned)
        throw std::invalid_argument("stationary occupant profile unavailable");
    (void)navigation_->actorFootprint(entity);
    auto candidate=world_;auto h=candidate.spawn(std::move(entity));navigation_->validateOccupants(candidate.state());world_=std::move(candidate);return h;
}
void MovementSession::enqueue(Command command) {
    if(command.operation==Operation::motion) throw std::invalid_argument("motion updates belong to tick system");
    if(command.destination && !contains(*command.destination,navigation_->binding())) throw std::invalid_argument("move destination outside map");
    world_.enqueue(std::move(command));
}
void MovementSession::move(Handle subject,Point destination,std::optional<Handle> goal) {
    Command c{Operation::move,subject,goal};c.destination=destination;enqueue(std::move(c));
}
TickReport MovementSession::step(TickInput input) {
    if(!world_.state().systems.empty()) throw std::invalid_argument("Movement-only session cannot advance owned subsystem state; use its simulation session");
    std::uint32_t searchExpansions=0,movementWaits=0;
    auto report=world_.step(input,[this,input,&searchExpansions,&movementWaits](Phase phase,const State& state,std::vector<Command>& commands) {
        if(phase!=Phase::maintenance && phase!=Phase::decisions) return;
        if(!state.navigation || !(*state.navigation==navigation_->binding())) throw std::invalid_argument("movement resource changed");
        navigation_->validateOccupants(state);
        const bool multi=navigation_->maxMovingCreatures()>1;
        const bool budgeted=multi || bool(planner_);
        if(planner_ && phase==Phase::decisions) planner_->prune(state,*navigation_);
        std::optional<MovementReservations> reservations;
        if(budgeted && phase==Phase::maintenance) reservations.emplace(state,navigation_->binding().dimensions,[this](const Entity& e){return navigation_->actorFootprint(e);});
        auto scheduled=state;std::vector<std::uint32_t> actors;
        for(std::uint32_t i=0;i<state.slots.size();++i) if(state.slots[i].entity && state.slots[i].entity->motion && !state.slots[i].entity->cleaned) actors.push_back(i);
        if(multi && phase==Phase::decisions && !actors.empty())
            std::rotate(actors.begin(),actors.begin()+(std::uint32_t(state.tick-1)%actors.size()),actors.end());
        auto available=state.expansionBudget;
        for(const auto i:actors) {
            const auto& e=*scheduled.slots[i].entity;auto motion=*e.motion;Point position{e.x,e.y,e.z};bool changed=false;
            if(phase==Phase::maintenance && motion.action==Action::moving) {
                const auto waypoint=motion.route.at(motion.next);
                if(reservations && navigation_->accepts(e,waypoint) &&
                   (!navigation_->acceptsInWorld(scheduled,{i,state.slots[i].generation},waypoint) ||
                    !reservations->tryReserve({i,state.slots[i].generation},position,waypoint.position))) {
                    ++movementWaits;continue; // Keep route/fine state; retry at the next maintenance tick.
                }
                if(!navigation_->acceptsInWorld(scheduled,{i,state.slots[i].generation},waypoint)) {
                    motion.pose=displayedPose(motion);motion.action=Action::blocked;motion.route.clear();motion.next=0;motion.origin=position;motion.fine.reset();motion.previous.reset();motion.segmentTicks=0;
                } else {
                    bool completed=true;
                    if(motion.sampleMotion) {
                        if(!motion.fine) motion.fine=navigation_->prepareFineMotion(e,waypoint);
                        completed=navigation_->advanceFineMotion(e,waypoint,*motion.fine);
                        if(motion.continuousMotion) ++motion.segmentTicks;
                    }
                    if(completed) {
                        if(motion.continuousMotion) motion.previous=SegmentHistory{*motion.fine,waypoint.direction,waypoint.verticalDelta,waypoint.category,motion.terrainMotion?position:Point{}};
                        motion.fine.reset();motion.segmentTicks=0;position=waypoint.position;++motion.next;
                        if(motion.next==motion.route.size()) {
                            if(position==motion.destination) motion.action=Action::arrived;
                            else {motion.action=Action::planning;motion.route.clear();motion.next=0;motion.origin=position;}
                        }
                    }
                }
                changed=true;
            }
            if(phase==Phase::decisions && motion.action==Action::planning && !input.suppressSearch) {
                if(budgeted && available<(planner_?1U:2U)) continue;
                const auto budget=budgeted?std::min(motion.budget,available):motion.budget;
                const Handle identity{i,state.slots[i].generation};
                auto plan=planner_?planner_->advance(scheduled,*navigation_,identity,budget,*motion.planning):
                                   navigation_->planInWorld(scheduled,identity,motion.destination,budget);
                if(budgeted) {
                    if(plan.expansions>budget) throw std::invalid_argument("planner exceeded shared expansion allowance");
                    available-=plan.expansions;searchExpansions+=plan.expansions;
                }
                motion.origin=position;motion.next=0;motion.route=std::move(plan.route);
                if(plan.status==PlanStatus::budgetExhausted) motion.action=budgeted?Action::planning:Action::searchLimited;
                else if(plan.status==PlanStatus::unreachable) motion.action=Action::blocked;
                else motion.action=position==motion.destination?Action::arrived:Action::moving;
                if(motion.action==Action::searchLimited || motion.action==Action::blocked || motion.action==Action::planning) motion.route.clear();
                if(motion.sampleMotion && motion.action==Action::moving) {
                    auto probe=e;
                    if(probe.motion.value().continuousMotion) {probe.motion->previous.reset();probe.motion->fine.reset();probe.motion->segmentTicks=0;}
                    for(const auto& point:motion.route) {
                        (void)navigation_->prepareFineMotion(probe,point);
                        probe.x=point.position.x;probe.y=point.position.y;probe.z=point.position.z;
                    }
                }
                changed=true;
            }
            if(changed) {
                Command c{Operation::motion,{i,state.slots[i].generation},{}};
                c.update=MotionUpdate{position,std::move(motion)};
                auto& staged=*scheduled.slots[i].entity;staged.x=position.x;staged.y=position.y;staged.z=position.z;staged.motion=c.update->motion;
                commands.push_back(std::move(c));
            }
        }
    });
    report.searchExpansions=searchExpansions;report.movementWaits=movementWaits;return report;
}
void MovementSession::restore(const std::filesystem::path& path,const MapResolver& resolver) {
    if(!resolver) throw std::invalid_argument("map resolver required");
    restoreResources(path,[&](const State& state){return resolver(state.map);});
}
void MovementSession::restoreResources(const std::filesystem::path& path,const NavigationResolver& resolver) {
    auto state=readSnapshot(path,world_.limits());
    if(!resolver) throw std::invalid_argument("navigation resolver required");
    auto candidate=resolver(state);if(!candidate) throw std::invalid_argument("missing saved resources");
    validateBinding(state,*candidate);
    world_.restore(std::move(state));navigation_=std::move(candidate);
}
}
