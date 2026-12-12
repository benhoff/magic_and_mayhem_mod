#include "greenhenge_session.hpp"
#include "frozen_navigation.hpp"
#include "greenhenge_binding.hpp"

#include <algorithm>
#include <limits>
#include <stdexcept>

namespace mnm::sandbox {
namespace {
namespace model = reconstruction::combat;
constexpr game::Point originalCornelius{27, 33, 6};
constexpr game::Point laneStart{24, 33, 6};
constexpr game::Point playerFootprint{1, 1, 4};

game::World corneliusWorld(game::Point position, unsigned tick) {
    if (position.x < laneStart.x || position.x > originalCornelius.x ||
        position.y != laneStart.y || position.z != laneStart.z)
        throw std::invalid_argument("Cornelius checkpoint lies outside the Greenhenge lane");
    game::World world(1);
    auto state = world.state();
    state.map = "greenhenge-cornelius-lane";
    state.navigation = game::NavigationBinding{{80, 80, 23}, 0x435031434f524e01ULL};
    state.tick = state.sequence = tick;
    state.phase20 = tick % 20;
    state.phase90 = tick % 90;
    world.restore(std::move(state));
    game::Entity cornelius;
    cornelius.x = position.x;
    cornelius.y = position.y;
    cornelius.z = position.z;
    cornelius.motion.emplace();
    cornelius.motion->origin = cornelius.motion->destination = position;
    world.spawn(std::move(cornelius));
    return world;
}

CampaignLocationBinding binding(const GreenhengePlannerInput& input) {
    // The previously accepted checkpoint contract validates the independently
    // selected order. A direct Load can check it without running the planner.
    model::CampaignInteractionRecord script;
    script.enabled = true;
    script.trigger = 1;
    script.goal = model::CampaignInteractionGoal::coordinate;
    script.actorName = "Regus";
    script.score = input.score;
    return greenhengeRegusBinding(std::move(script), {{23, 29, 6}, 141, 1, 7, 1},
                                 {8, 23, 0}, 7, 2);
}

std::shared_ptr<const game::Navigation> navigation(const std::vector<std::byte>& crop, bool installed) {
    constexpr std::uint64_t retained = 0x6460fd6140362f9aULL;
    constexpr std::uint64_t assembled = 0x9ee9e933f9589ffeULL;
    // Only renderer cache bits and two legacy actor references differ in the
    // verified crop. Keep the established stationary-occupancy checkpoint binding.
    return loadEquivalentFrozenNavigationBytes(crop, installed ? assembled : retained, retained);
}

game::MovementSession start(const CampaignLocationBinding& bound,
                            std::shared_ptr<const game::Navigation> navigation) {
    game::World world(1);
    auto state = world.state();
    state.map = bound.campaign.battle->map;
    state.navigation = navigation->binding();
    world.restore(std::move(state));
    return {std::move(world), std::move(navigation)};
}
} // namespace

GreenhengeSession::GreenhengeSession(const std::vector<std::byte>& frozen, GreenhengePlannerInput planner,
                                     bool installedCrop)
    : binding_(binding(planner)), planner_(std::make_shared<GreenhengePlannerInput>(std::move(planner))),
      navigation_(navigation(frozen, installedCrop)), movement_(start(binding_, navigation_)),
      corneliusWorld_(corneliusWorld(laneStart, 0)) {
    if (!(planner_->goal == binding_.order.destination))
        throw std::invalid_argument("Greenhenge marker differs from the bound campaign event");
    const auto goal = planner_->goal;
    navigation_->validateSpawnPosition({goal.x - origin().x, goal.y - origin().y, goal.z});
    game::Entity regus;
    regus.type = binding_.creatureType;
    regus.x = 13 - origin().x;
    regus.y = 29 - origin().y;
    regus.z = 7;
    navigation_->validateSpawnPosition({regus.x, regus.y, regus.z});
    actor_ = movement_.spawn(regus, true, true, true);
    book_.records.resize(binding_.order.interaction + 1);
    book_.records.back() = binding_.script;
    book_.records.back().enabled = false;
    book_.bindings.push_back({true, binding_.script.actorName, binding_.order.actor});
}

bool GreenhengeSession::canSave() const {
    return !finished() && movement_.world().find(actor_)->motion->action == game::Action::moving;
}

bool GreenhengeSession::finished() const {
    return book_.records.back().state == 2;
}

model::CampaignInteractionActor GreenhengeSession::observe() const {
    const auto& e = *movement_.world().find(actor_);
    model::CampaignInteractionActor actor;
    actor.kind = e.type;
    actor.position = {e.x + origin().x, e.y + origin().y, e.z};
    actor.travelSpeed = planner_->speed;
    actor.source = binding_.order.actorSource;
    actor.canInteract = true;
    const auto& motion = *e.motion;
    actor.queued = {motion.destination.x + origin().x, motion.destination.y + origin().y,
                    motion.destination.z};
    if (motion.action == game::Action::arrived)
        actor.action = actor.motion = 1;
    else if (motion.action == game::Action::moving)
        actor.action = actor.motion = 2;
    return actor;
}

model::CampaignInteractionExecutionServices GreenhengeSession::execution() {
    model::CampaignInteractionExecutionServices services;
    services.dimensions = {80, 80, 23};
    services.members = [&](model::CampaignTaskId source) {
        return source == binding_.order.actorSource ? std::vector{binding_.order.actor}
                                                     : std::vector<model::CampaignTaskId>{};
    };
    services.actor = [&](model::CampaignTaskId) { return observe(); };
    services.shouldRememberDestination = [](model::CampaignTaskId) { return false; };
    services.move = [](model::CampaignTaskId, model::Cell) {
        throw std::logic_error("Greenhenge tried to reissue the installed Move");
    };
    return services;
}

void GreenhengeSession::install() {
    activationTick_ = int(tick());
    book_.records.back().enabled = true;
    auto services = execution();
    services.move = [&](model::CampaignTaskId actor, model::Cell target) {
        if (movesIssued_ || actor != binding_.order.actor || !(target == binding_.order.destination))
            throw std::logic_error("Greenhenge tried to repeat or change the selected Move");
        movement_.move(actor_, {target.x - origin().x, target.y - origin().y, target.z});
        ++movesIssued_;
    };
    const model::CampaignTaskSource source{binding_.order.actorSource, 0, false, false, {}};
    regionalPlan_ = installGreenhengeOrder(*planner_, task_, book_, source, observe(), services, int(tick()));
    const auto& order = *task_.winner;
    if (movesIssued_ != 1 || order.actor != binding_.order.actor ||
        order.actorSource != binding_.order.actorSource || order.interaction != binding_.order.interaction ||
        !(order.destination == binding_.order.destination) || order.duration != binding_.order.duration)
        throw std::runtime_error("Greenhenge selected a different campaign order");
    visit();
}

void GreenhengeSession::visit() {
    const auto services = execution();
    const auto active = model::executeCampaignInteractionTask(task_, int(tick()), tick(), book_, services);
    const auto arrived = movement_.world().find(actor_)->motion->action == game::Action::arrived;
    if (active == arrived || finished() != arrived)
        throw std::logic_error("Greenhenge task completion differs from native World arrival");
}

game::Point GreenhengeSession::corneliusPosition() const {
    const auto& actor = corneliusWorld_.state().slots.front().entity.value();
    return {actor.x, actor.y, actor.z};
}

void GreenhengeSession::stepCornelius(int direction) {
    auto destination = corneliusPosition();
    const auto x = std::clamp(destination.x + direction, laneStart.x, originalCornelius.x);
    const bool moves = x != destination.x;
    destination.x = x;
    corneliusWorld_.step({}, [&](game::Phase phase, const game::State& world,
                                 std::vector<game::Command>& commands) {
        if (phase != game::Phase::maintenance || !moves)
            return;
        game::CreatureMotion motion;
        motion.origin = motion.destination = destination;
        commands.push_back({game::Operation::motion, {0, world.slots.front().generation},
                            {}, {}, game::MotionUpdate{destination, motion}});
    });
}

bool GreenhengeSession::atTrigger() const {
    const auto p = corneliusPosition();
    const auto& low = planner_->triggerLow;
    const auto& high = planner_->triggerHigh;
    // No-CD 0x56b790 searches the occupied footprint cells. This bound
    // lane and its normalized EVT area have no wrapped axes.
    return p.x <= high.x && p.x + playerFootprint.x > low.x &&
           p.y <= high.y && p.y + playerFootprint.y > low.y &&
           p.z <= high.z && p.z + playerFootprint.z > low.z;
}

void GreenhengeSession::step(int corneliusDirection) {
    if (finished())
        return;
    if (corneliusDirection < -1 || corneliusDirection > 1 ||
        tick() >= unsigned(std::numeric_limits<int>::max()))
        throw std::invalid_argument("Greenhenge control or clock outside native bounds");
    auto next = *this;
    next.stepCornelius(corneliusDirection);
    if (!hasOrder()) {
        if (next.atTrigger())
            next.install();
    } else {
        next.movement_.step();
        const auto& motion = *next.movement_.world().find(actor_)->motion;
        if (motion.action != game::Action::moving && motion.action != game::Action::arrived)
            throw std::runtime_error("Regus could not continue the installed Move");
        next.visit();
    }
    *this = std::move(next);
}

game::CommitResult GreenhengeSession::save(const std::filesystem::path& path, bool overwrite) const {
    return saveCampaignLocation(path, binding_, movement_, actor_, task_, book_.records.back(), overwrite,
                                CampaignLocationActivation{activationTick_, corneliusPosition()});
}

void GreenhengeSession::load(const std::filesystem::path& path) {
    auto restored = loadCampaignLocation(path, binding_, navigation_);
    const auto activation = restored.activation.value_or(
        CampaignLocationActivation{binding_.installedAt, originalCornelius});
    auto player = corneliusWorld(activation.dependentPosition, unsigned(restored.task.lastTick));
    corneliusWorld_ = std::move(player);
    activationTick_ = activation.tick;
    movement_ = std::move(restored.movement);
    actor_ = restored.actor;
    task_ = std::move(restored.task);
    book_.records.back() = std::move(restored.record);
    movesIssued_ = 0;
    regionalPlan_ = {};
}

} // namespace mnm::sandbox
