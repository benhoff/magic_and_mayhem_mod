#include "greenhenge_session.hpp"
#include "frozen_navigation.hpp"
#include "greenhenge_binding.hpp"

#include <stdexcept>

namespace mnm::sandbox {
namespace {
namespace model = reconstruction::combat;

CampaignLocationBinding binding() {
    // The captured CelticScript2 event 8 candidate at its selected coordinates.
    model::CampaignInteractionRecord script;
    script.enabled = true;
    script.trigger = 1;
    script.goal = model::CampaignInteractionGoal::coordinate;
    script.actorName = "Regus";
    script.score = 1;
    return greenhengeRegusBinding(std::move(script), {{23, 29, 6}, 141, 1, 7, 1},
                                 {8, 23, 0}, 7, 2);
}

std::shared_ptr<const game::Navigation> navigation(const std::vector<std::byte>& frozen) {
    if (frozenNavigationFingerprint(frozen) != 0x6460fd6140362f9aULL)
        throw std::invalid_argument("Terrain differs from the captured Greenhenge crop");
    return loadFrozenNavigationBytes(frozen, {}, true);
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

GreenhengeSession::GreenhengeSession(const std::vector<std::byte>& frozen)
    : binding_(binding()), navigation_(navigation(frozen)), movement_(start(binding_, navigation_)) {
    game::Entity regus;
    regus.type = binding_.creatureType;
    regus.x = 13 - origin().x;
    regus.y = 29 - origin().y;
    regus.z = 7;
    navigation_->validateSpawnPosition({regus.x, regus.y, regus.z});
    actor_ = movement_.spawn(regus, true, true, true);
    task_.source = task_.cursor = binding_.order.actorSource;
    task_.eligible = true;
    task_.candidate = task_.winner = binding_.order;
    book_.records.resize(binding_.order.interaction + 1);
    book_.records.back() = binding_.script;
    visit(true);
}

bool GreenhengeSession::canSave() const {
    return !finished() && movement_.world().find(actor_)->motion->action == game::Action::moving;
}

bool GreenhengeSession::finished() const {
    return book_.records.back().state == 2;
}

void GreenhengeSession::visit(bool installing) {
    model::CampaignInteractionExecutionServices services;
    services.dimensions = {80, 80, 23};
    services.members = [&](model::CampaignTaskId) {
        return std::vector<model::CampaignTaskId>{binding_.order.actor};
    };
    services.actor = [&](model::CampaignTaskId) {
        const auto& e = *movement_.world().find(actor_);
        model::CampaignInteractionActor actor;
        actor.kind = e.type;
        actor.position = {e.x + origin().x, e.y + origin().y, e.z};
        const auto queued = e.motion->destination;
        actor.queued = installing ? binding_.order.destination :
                                    model::Cell{queued.x + origin().x, queued.y + origin().y, queued.z};
        if (!installing)
            actor.action = actor.motion = e.motion->action == game::Action::arrived ? 1 : 2;
        return actor;
    };
    bool mayIssue = installing;
    services.move = [&](model::CampaignTaskId actor, model::Cell target) {
        if (!mayIssue || actor != binding_.order.actor || !(target == binding_.order.destination))
            throw std::logic_error("Greenhenge tried to reissue or change the installed Move");
        mayIssue = false;
        movement_.move(actor_, {target.x - origin().x, target.y - origin().y, target.z});
    };
    services.shouldRememberDestination = [](model::CampaignTaskId) { return false; };
    if (installing) {
        model::installCampaignInteractionLifetime(task_, book_, services);
        if (mayIssue)
            throw std::logic_error("Greenhenge did not issue the initial Move");
    }
    const auto active = model::executeCampaignInteractionTask(task_, int(tick()), tick(), book_, services);
    const auto arrived = movement_.world().find(actor_)->motion->action == game::Action::arrived;
    if (active == arrived || finished() != arrived)
        throw std::logic_error("Greenhenge task completion differs from native World arrival");
}

void GreenhengeSession::step() {
    if (finished())
        return;
    movement_.step();
    const auto& motion = *movement_.world().find(actor_)->motion;
    if (motion.action != game::Action::moving && motion.action != game::Action::arrived)
        throw std::runtime_error("Regus could not continue the installed Move");
    visit();
}

game::CommitResult GreenhengeSession::save(const std::filesystem::path& path, bool overwrite) const {
    return saveCampaignLocation(path, binding_, movement_, actor_, task_, book_.records.back(), overwrite);
}

void GreenhengeSession::load(const std::filesystem::path& path) {
    auto restored = loadCampaignLocation(path, binding_, navigation_);
    movement_ = std::move(restored.movement);
    actor_ = restored.actor;
    task_ = std::move(restored.task);
    book_.records.back() = std::move(restored.record);
}

} // namespace mnm::sandbox
