#include "campaign_location_save.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace mnm::sandbox {
namespace {
namespace model = reconstruction::combat;
using Words = std::array<std::uint32_t, 11>;
constexpr std::array<std::uint8_t, 8> tag{'M', 'N', 'M', 'L', 'O', 'C', '0', '1'};

void require(bool condition, const char* message) {
    if (!condition) throw std::invalid_argument(message);
}

bool oneShot(const model::CampaignInteractionRecord& record) {
    return record.enabled && record.trigger == 1 &&
           record.goal == model::CampaignInteractionGoal::coordinate &&
           !record.actorName.empty() && std::isfinite(record.score) &&
           !record.itemKind && !record.requiresIdle && !record.markActor &&
           !record.useItem && !record.targetItem && !record.startDelay &&
           !record.nextDelay && !record.nextSecondaryDelay && !record.repeats &&
           !record.remainingStartDelay && !record.remainingDelay &&
           !record.remainingSecondaryDelay && !record.activeCounter &&
           !record.deferredCompletion && !record.notifyOnCompletion &&
           !record.pendingEvent && !record.pendingAction;
}

bool sameOrder(const model::CampaignInteractionCandidate& a,
               const model::CampaignInteractionCandidate& b) {
    return a.actor == b.actor && a.interaction == b.interaction &&
           a.actorSource == b.actorSource && a.destination == b.destination &&
           a.duration == b.duration;
}

game::Point localDestination(const CampaignLocationBinding& bound) {
    const auto p = bound.order.destination;
    const auto origin = bound.cropOrigin;
    require(origin.x >= 0 && origin.y >= 0 && origin.z >= 0 &&
            p.x >= origin.x && p.y >= origin.y && p.z >= origin.z,
            "campaign location destination lies outside the bound crop");
    return {p.x-origin.x, p.y-origin.y, p.z-origin.z};
}

void validate(const CampaignLocationBinding& bound, const game::World& world, game::Handle actor) {
    const auto& state = world.state();
    require(bound.campaign.battle && bound.campaign.battle->attempt &&
            bound.campaign.battle->attempt == bound.campaign.transition &&
            state.map == bound.campaign.battle->map && state.campaign.empty(),
            "campaign location attempt does not own this World");
    require(oneShot(bound.script) && !bound.script.state &&
            bound.order.duration > 0 && bound.installedAt >= 0 &&
            std::uint64_t(bound.installedAt) + state.tick <= std::numeric_limits<int>::max(),
            "unsupported campaign location script or clock");
    const auto* entity = world.find(actor);
    require(entity && !entity->cleaned && entity->family == game::Family::creature &&
            entity->type == bound.creatureType && entity->motion &&
            entity->motion->action == game::Action::moving &&
            entity->motion->destination == localDestination(bound) &&
            !entity->motion->goal && state.pending.empty(),
            "campaign location mover or active route does not match");
}

int lastVisit(const CampaignLocationBinding& bound, const game::World& world) {
    return bound.installedAt + int(world.state().tick);
}

Words continuationWords(const CampaignLocationBinding& bound, const game::World& world,
                        game::Handle actor) {
    const auto& order = bound.order;
    return {actor.slot, actor.generation, order.actor, order.interaction, order.actorSource,
            std::uint32_t(order.destination.x), std::uint32_t(order.destination.y),
            std::uint32_t(order.destination.z), std::uint32_t(order.duration),
            std::uint32_t(lastVisit(bound, world)), 1};
}

game::Bytes encode(const Words& words) {
    game::Bytes data(tag.begin(), tag.end());
    for (const auto word : words)
        for (unsigned i = 0; i < 4; ++i)
            data.push_back(std::uint8_t(word >> (8 * i)));
    return data;
}

Words decode(const game::Bytes& data) {
    Words words{};
    require(data.size() == tag.size() + words.size() * 4 &&
            std::equal(tag.begin(), tag.end(), data.begin()),
            "unsupported campaign location continuation");
    auto at = tag.size();
    for (auto& word : words)
        for (unsigned i = 0; i < 4; ++i)
            word |= std::uint32_t(data[at++]) << (8 * i);
    return words;
}
} // namespace

game::CommitResult saveCampaignLocation(
    const std::filesystem::path& path, const CampaignLocationBinding& bound,
    const game::MovementSession& movement, game::Handle actor,
    const model::CampaignInteractionTask& task, const model::CampaignInteractionRecord& record,
    bool overwrite) {
    const auto& world = movement.world();
    validate(bound, world, actor);
    require(oneShot(record) && record.state == 1 && record.actorName == bound.script.actorName &&
            record.goalKey == bound.script.goalKey && record.score == bound.script.score &&
            task.eligible && !task.fresh && task.source == bound.order.actorSource &&
            task.cursor == task.source && !task.delay && task.lastTick == lastVisit(bound, world) &&
            task.candidate && task.winner && sameOrder(*task.candidate, bound.order) &&
            sameOrder(*task.winner, bound.order),
            "campaign location task does not match the active one-shot order");

    game::CampaignCheckpoint checkpoint{world.state(), bound.campaign};
    require(checkpoint.world.systems.empty(), "campaign location World has another subsystem");
    checkpoint.world.systems = encode(continuationWords(bound, world, actor));
    return game::writeCampaignSnapshot(path, checkpoint, bound.campaign.identity, overwrite, world.limits());
}

RestoredCampaignLocation loadCampaignLocation(
    const std::filesystem::path& path, const CampaignLocationBinding& bound,
    std::shared_ptr<const game::Navigation> navigation) {
    auto checkpoint = game::readCampaignSnapshot(path, bound.campaign.identity);
    require(game::encodeCampaign(checkpoint.campaign) == game::encodeCampaign(bound.campaign),
            "campaign location checkpoint differs from the bound attempt");
    const auto words = decode(checkpoint.world.systems);
    const game::Handle actor{words[0], words[1]};
    checkpoint.world.systems.clear();
    game::World world(0);
    world.restore(std::move(checkpoint.world));
    validate(bound, world, actor);
    require(words == continuationWords(bound, world, actor),
            "campaign location continuation does not match its order or clock");

    model::CampaignInteractionTask task;
    task.source = task.cursor = bound.order.actorSource;
    task.eligible = true;
    task.candidate = task.winner = bound.order;
    task.lastTick = int(words[9]);
    auto record = bound.script;
    record.state = words[10];
    return {game::MovementSession(std::move(world), std::move(navigation)), actor, task, record};
}

} // namespace mnm::sandbox
