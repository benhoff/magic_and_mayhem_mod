#pragma once
#include "world.hpp"
#include <filesystem>
#include <memory>

namespace mnm::game {
bool contains(Point,const NavigationBinding&);
bool active(Action);
void validateMotion(const Entity&,const NavigationBinding&);
void validateCommand(const Command&);
enum class PlanStatus {reachable, unreachable, budgetExhausted};
struct RoutePlan {
    PlanStatus status=PlanStatus::unreachable;
    std::vector<RoutePoint> route;
    std::uint32_t expansions=0; // Actual planner work, used by native shared-budget policy.
};
struct TileStep {
    RoutePoint waypoint;
    std::uint32_t cost;
};
using TileSteps = std::function<std::optional<TileStep>(Point,Point)>;
// Native simulation consumes owned coordinates/results, never reconstruction
// objects, raw game pointers or build-specific addresses.
class Navigation {
public:
    virtual ~Navigation()=default;
    virtual NavigationBinding binding() const=0;
    virtual std::optional<AnimationBinding> animationBinding() const {return {}; }
    virtual std::uint32_t creatureType() const=0;
    virtual RoutePlan plan(const Entity&,Point,std::uint32_t budget) const=0;
    virtual bool accepts(const Entity&,const RoutePoint&) const=0;
    virtual bool supportsStationaryOccupants() const {return false;}
    virtual std::uint32_t maxMovingCreatures() const {return 1;}
    virtual Point creatureFootprint() const {return {1,1,1};}
    // Immutable per-type resources; Entity::type is already checkpoint-owned.
    // Legacy navigation retains strict single-profile admission.
    virtual Point actorFootprint(const Entity&) const;
    virtual std::uint32_t wizardType() const {return creatureType();}
    virtual void validateOccupants(const State&) const {}
    virtual RoutePlan planInWorld(const State&,Handle,Point,std::uint32_t budget) const;
    virtual bool acceptsInWorld(const State&,Handle,const RoutePoint&) const;
    // The callback owns a read-only, occupancy-free view for this creature
    // profile. A provider with changing inputs must publish a new revision.
    virtual std::uint64_t tileTerrainRevision() const {return binding().fingerprint;}
    virtual TileSteps tileSteps(const Entity&) const;
    virtual void validateSpawnPosition(Point) const;
    virtual Point finePosition(const Entity&) const;
    // Optional driver; services without recovered sample evidence refuse it.
    virtual std::optional<DisplayPose> initialDisplayPose() const {return {}; }
    virtual void validateDisplayPose(const DisplayPose&) const;
    virtual void validateSegmentHistory(const Entity&,const SegmentHistory&) const;
    virtual FineMotion prepareFineMotion(const Entity&,const RoutePoint&) const;
    virtual bool advanceFineMotion(const Entity&,const RoutePoint&,FineMotion&) const;
    virtual void validateFineMotion(const Entity&,const RoutePoint&,const FineMotion&) const;
};
class MovementPlanner {
public:
    virtual ~MovementPlanner()=default;
    virtual RoutePlan advance(const State&,const Navigation&,Handle,std::uint32_t,MovePlanning&) const=0;
    virtual void validate(const State&,const Navigation&) const=0;
    virtual void prune(const State&,const Navigation&) const=0;
};
using NavigationResolver=std::function<std::shared_ptr<const Navigation>(const State&)>;
using MapResolver=std::function<std::shared_ptr<const Navigation>(const std::string&)>;
class MovementSession {
    World world_;
    std::shared_ptr<const Navigation> navigation_;
    std::shared_ptr<const MovementPlanner> planner_;
    void validateBinding(const State&,const Navigation&) const;
public:
    MovementSession(World,std::shared_ptr<const Navigation>,std::shared_ptr<const MovementPlanner> = {});
    const World& world() const {return world_;}
    Handle spawn(Entity,bool sampleMotion=false,bool continuousMotion=false,bool terrainMotion=false,bool initialDisplay=false);
    Handle spawnCreature(Point); // Explicit bound-profile terrain/ANI native placement.
    bool canSpawnCreature() const;
    Handle spawnBlocker(Entity); // Stationary same-profile creature; owns no motion driver.
    void enqueue(Command);
    void move(Handle,Point,std::optional<Handle> goal={});
    void stop(Handle h) {enqueue({Operation::stop,h,{}});}
    std::uint32_t cancelQueuedMoves(Handle h) {return world_.cancelQueuedMoves(h);}
    TickReport step(TickInput={});
    Point finePosition(const Entity& e) const {return e.motion && e.motion->fine?e.motion->fine->fine:navigation_->finePosition(e);}
    // Load map + validate routes before committing either resource or world.
    void restore(const std::filesystem::path&,const MapResolver&);
    void restoreResources(const std::filesystem::path&,const NavigationResolver&);
};
}
