#include "creature_rules_session.hpp"
#include <stdexcept>
namespace mnm::game {
namespace {
void require(bool condition, const char *reason) {
  if (!condition)
    throw std::invalid_argument(reason);
}
void validateTarget(const World &world, const CreatureIntent &intent) {
  require(world.find(intent.actor) != nullptr,
          "creature command actor is stale");
  if (intent.target)
    require(world.find(*intent.target) != nullptr,
            "creature command target is stale");
  require(unsigned(intent.kind) <= unsigned(CreatureOrderKind::useItem),
          "unknown creature command");
  if (intent.kind == CreatureOrderKind::cast) {
    require(intent.spell != 0, "spell requires a cast command");
  } else if (intent.kind != CreatureOrderKind::useItem) {
    require(intent.spell == 0, "spell requires a cast command");
  }
  if (intent.kind == CreatureOrderKind::attack ||
      intent.kind == CreatureOrderKind::follow)
    require(intent.target.has_value(), "creature command requires a target");
}
} // namespace
std::vector<CreatureRuleEvent> CreatureRuleRuntime::stepLive(State &, LiveRuleState &,
                                                             TickInput) const {
  throw std::logic_error("live rule stepping is not implemented for this runtime");
}
void CreatureRuleRuntime::commandLive(State &, LiveRuleState &, const CreatureIntent &) const {
  throw std::logic_error("live rule commands are not implemented for this runtime");
}
CreatureRuleSession::CreatureRuleSession(
    std::shared_ptr<const CreatureRuleRuntime> rules, Bytes profile,
    std::uint32_t seed, std::uint32_t capacity)
    : world_(capacity), rules_(std::move(rules)) {
  require(bool(rules_), "creature rules are missing");
  auto state = world_.state();
  state.campaign = std::move(profile);
  rules_->initialize(state, seed);
  world_.restore(std::move(state));
  live_ = rules_->hydrate(world_.state());
  if (!live_)
    rules_->validate(world_.state());
  systemsMaterialized_ = true;
}
CreatureRuleSession::CreatureRuleSession(
    World world, std::shared_ptr<const CreatureRuleRuntime> rules)
    : world_(std::move(world)), rules_(std::move(rules)) {
  require(bool(rules_), "creature rules are missing");
  live_ = rules_->hydrate(world_.state());
  if (!live_)
    rules_->validate(world_.state());
  systemsMaterialized_ = true;
}
const World &CreatureRuleSession::world() const {
  if (!systemsMaterialized_ && live_) {
    Bytes encoded;
    rules_->materialize(*live_, encoded);
    Bytes previous = std::move(world_.state_.systems);
    world_.state_.systems = std::move(encoded);
    try {
      World::validate(world_.state_, world_.limits_);
    } catch (...) {
      world_.state_.systems = std::move(previous);
      throw;
    }
    systemsMaterialized_ = true;
  }
  return world_;
}
std::shared_ptr<LiveRuleState> CreatureRuleSession::acquireStagingLive() {
  for (auto &slot : scratchPool_) {
    if (slot && slot.use_count() == 1 && slot->copyFrom(*live_)) {
      auto reused = std::move(slot);
      live_->transferTransientCachesTo(*reused);
      return reused;
    }
  }
  std::shared_ptr<LiveRuleState> fresh = live_->clone();
  live_->transferTransientCachesTo(*fresh);
  return fresh;
}
void CreatureRuleSession::recyclePreviousLive(std::shared_ptr<LiveRuleState> &&previous) {
  if (!previous)
    return;
  for (auto &slot : scratchPool_) {
    if (!slot) {
      slot = std::move(previous);
      return;
    }
  }
  // Prefer keeping a slot that is currently unreferenced externally so it can
  // be reused immediately, or replace the oldest slot whose external holder
  // will drop it before the next tick.
  for (auto &slot : scratchPool_) {
    if (slot.use_count() > 1) {
      slot = std::move(previous);
      return;
    }
  }
  scratchPool_[0] = std::move(previous);
}
std::vector<CreatureRuleEvent> CreatureRuleSession::step(TickInput input) {
  if (!input.admitted)
    return {};
  if (live_) {
    // Detach immutable campaign & stale systems blobs during candidate staging
    // so stepping avoids multi-megabyte byte copies while keeping atomic rollback.
    Bytes savedCampaign = std::move(world_.state_.campaign);
    Bytes savedSystems = std::move(world_.state_.systems);
    struct RestoreGuard {
      World &w;
      Bytes &campaign;
      Bytes &systems;
      bool active = true;
      ~RestoreGuard() {
        if (active) {
          w.state_.campaign = std::move(campaign);
          w.state_.systems = std::move(systems);
        }
      }
    } guard{world_, savedCampaign, savedSystems, true};

    auto candidate = world_;
    candidate.step(input);
    auto nextLive = acquireStagingLive();
    auto events = rules_->stepLive(candidate.state_, *nextLive, input);
    candidate.state_.campaign = std::move(savedCampaign);
    World::validate(candidate.state_, candidate.limits_);
    guard.active = false;
    world_ = std::move(candidate);
    recyclePreviousLive(std::move(live_));
    live_ = std::move(nextLive);
    systemsMaterialized_ = false;
    return events;
  }
  auto candidate = world_;
  candidate.step(input);
  auto state = candidate.state();
  auto events = rules_->step(state, input);
  rules_->validate(state);
  candidate.restore(std::move(state));
  world_ = std::move(candidate);
  return events;
}
void CreatureRuleSession::command(const CreatureIntent &intent) {
  validateTarget(world_, intent);
  if (live_) {
    Bytes savedCampaign = std::move(world_.state_.campaign);
    Bytes savedSystems = std::move(world_.state_.systems);
    struct RestoreGuard {
      World &w;
      Bytes &campaign;
      Bytes &systems;
      bool active = true;
      ~RestoreGuard() {
        if (active) {
          w.state_.campaign = std::move(campaign);
          w.state_.systems = std::move(systems);
        }
      }
    } guard{world_, savedCampaign, savedSystems, true};

    auto candidate = world_;
    auto nextLive = acquireStagingLive();
    rules_->commandLive(candidate.state_, *nextLive, intent);
    candidate.state_.campaign = std::move(savedCampaign);
    World::validate(candidate.state_, candidate.limits_);
    guard.active = false;
    world_ = std::move(candidate);
    recyclePreviousLive(std::move(live_));
    live_ = std::move(nextLive);
    systemsMaterialized_ = false;
    return;
  }
  auto state = world_.state();
  rules_->command(state, intent);
  rules_->validate(state);
  world_.restore(std::move(state));
}
} // namespace mnm::game
