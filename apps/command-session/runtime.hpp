#pragma once
#include "../../game/simulation/creature_rules_session.hpp"
#include "../../reconstruction/creature-ai/transfer_commands_owned.hpp"
#include "../../reconstruction/creature-ai/command_behaviors_owned.hpp"
#include "../../reconstruction/creature-ai/command_actions_owned.hpp"
#include "../../reconstruction/creature-ai/command_action_bodies.hpp"
#include "native_state.hpp"
#include <atomic>
namespace mnm::command_session {
namespace model = reconstruction::combat;
inline std::uint64_t nextContinuationAuxSessionId() {
  static std::atomic<std::uint64_t> counter{1u};
  return counter.fetch_add(1u, std::memory_order_relaxed);
}
struct Continuation {
  model::AutonomousWorld world;
  std::vector<model::CreatureExecution> execution;
  model::CommandBehaviorBindings bindings;
  std::vector<std::uint32_t> generations;
  model::CreatureScheduler scheduler;
  model::SchedulerEnvironment environment;
  std::uint32_t seed = 1;
  game::Bytes backend;
  // v2 continuation; empty for profiles retaining explicitly supplied bodies.
  std::vector<model::CreatureMaintenance> maintenance;
  std::vector<model::MovementBehaviorState> movement;
  // v3: full original behavior descriptors and action-body continuation.
  bool originalBehaviorBindings = false;
  model::CommandActionBodyState actions;
  NativeProviderState native;
  // Non-serialized runtime session identity preserved across live_->clone() steps.
  std::uint64_t auxSessionId = nextContinuationAuxSessionId();
};
// Providers operate only on this operation's staged continuation. They must not
// publish external effects; publish returned events only after session success.
struct Hooks {
  bool originalBehaviorBindings = false;
  std::function<model::ExecutionServices(unsigned)> execution, queue;
  std::function<model::BehaviorExecutionServices(unsigned)> idle;
  std::function<model::FollowServices(unsigned)> follow;
  std::function<void(model::AutonomousCreature &, unsigned)> body;
  std::function<void(model::AutonomousCreature &, unsigned,
                     model::OwnedCreatureCommands &)> commandBodies;
  std::function<void(model::AutonomousCreature &, unsigned,
                     model::OwnedCreatureCommands &)> actionTransition;
  std::function<void(model::AutonomousCreature &, model::OwnedCreatureCommands &)> actionTick;
  std::function<void(model::AutonomousCreature &)> supplied;
  std::function<void(model::OwnedCreatureCommands &, const game::CreatureIntent &)> cast;
  std::function<void(model::OwnedCreatureCommands &, const game::CreatureIntent &)> useItem;
  std::function<void(unsigned)> release;
  std::function<void(model::AutonomousCreature &, bool)> peer;
  std::function<std::vector<game::CreatureRuleEvent>(
      Continuation &, model::OwnedCreatureCommands &, game::TickInput)> advance;
  // Optional transient hook invoked inside NativeContext::frame() after per-creature
  // maintenance (movement completion) and before scheduleCreatures (route dispatch),
  // matching Chaos.exe 0x005121c0 mid-tick TriggerLocation firing.
  std::function<void(std::function<void()>)> setPostMaintain;
};
using HookFactory = std::function<Hooks(Continuation &)>;
game::Bytes encode(const Continuation &, unsigned version = 0);
Continuation decode(const game::Bytes &);
void validate(const Continuation &);
class Runtime;
struct LiveContinuation final : game::LiveRuleState {
  Continuation continuation;
  const Runtime *cachedHooksRuntime = nullptr;
  std::uint64_t cachedHooksAuxSessionId = 0u;
  Hooks cachedHooks;
  explicit LiveContinuation(Continuation c) : continuation(std::move(c)) {}
  std::unique_ptr<game::LiveRuleState> clone() const override {
    // Detach the transient geometry cache during copy so cloning never bumps
    // its refcount and triggers 40,000-cell rebuilds in reserve().
    auto savedCache = std::move(continuation.native.geometryCache);
    auto copy = std::make_unique<LiveContinuation>(continuation);
    continuation.native.geometryCache = std::move(savedCache);
    return copy;
  }
  bool copyFrom(const game::LiveRuleState &source) override {
    const auto *typed = dynamic_cast<const LiveContinuation *>(&source);
    if (!typed)
      return false;
    auto dstCache = std::move(continuation.native.geometryCache);
    if (dstCache)
      dstCache->valid = false;
    auto srcCache = std::move(typed->continuation.native.geometryCache);
    continuation = typed->continuation;
    typed->continuation.native.geometryCache = std::move(srcCache);
    continuation.native.geometryCache = std::move(dstCache);
    return true;
  }
  void transferTransientCachesTo(game::LiveRuleState &target) const override {
    if (auto *typed = dynamic_cast<LiveContinuation *>(&target)) {
      if (continuation.native.geometryCache) {
        typed->continuation.native.geometryCache =
            std::move(continuation.native.geometryCache);
      }
    }
  }
};
const Continuation *liveContinuation(const game::CreatureRuleSession &);
std::shared_ptr<const Continuation> sharedContinuation(const game::CreatureRuleSession &);
class Runtime final : public game::CreatureRuleRuntime {
  Continuation initial_;
  game::Bytes profile_;
  HookFactory hooks_;
  // Only the provider knows the format of its opaque backend bytes.
  std::function<void(const Continuation &)> validateBackend_;
  // Optional hooks for external per-session state (e.g. Pe32DualOwnerBrain)
  // captured lazily on snapshot export and restored on CMD1 cold reload.
  std::function<std::vector<std::uint8_t>(const Continuation &)> captureDualBrain_;
  std::function<void(Continuation &, const std::vector<std::uint8_t> &)> restoreDualBrain_;
  Continuation read(const game::State &) const;
  void project(game::State &, const Continuation &) const;
  void publish(game::State &, Continuation &) const;
  std::vector<game::CreatureRuleEvent> stepContinuation(Continuation &, const Hooks &,
                                                        game::TickInput) const;
  void commandContinuation(Continuation &, const Hooks &, const game::CreatureIntent &) const;
  friend class LiveSession;
public:
  Runtime(Continuation initial, game::Bytes profile, HookFactory,
          std::function<void(const Continuation &)> validateBackend = {},
          std::function<std::vector<std::uint8_t>(const Continuation &)> captureDualBrain = {},
          std::function<void(Continuation &, const std::vector<std::uint8_t> &)> restoreDualBrain = {});
  void initialize(game::State &, std::uint32_t seed) const override;
  void validate(const game::State &) const override;
  std::vector<game::CreatureRuleEvent> step(game::State &, game::TickInput) const override;
  void command(game::State &, const game::CreatureIntent &) const override;
  std::unique_ptr<game::LiveRuleState> hydrate(const game::State &) const override;
  void materialize(const game::LiveRuleState &, game::Bytes &) const override;
  std::vector<game::CreatureRuleEvent> stepLive(
      game::State &, game::LiveRuleState &, game::TickInput) const override;
  void commandLive(
      game::State &, game::LiveRuleState &, const game::CreatureIntent &) const override;
};

// In-memory simulation session backed by Runtime. Keeps Continuation and bound
// Hooks resident across ticks (zero per-tick CMD1 encode/decode or full-map
// geometry mirror copies) while exporting byte-identical game::State snapshots
// on demand.
class LiveSession {
  std::shared_ptr<const Runtime> runtime_;
  game::State shell_;
  std::unique_ptr<Continuation> state_;
  Hooks hooks_;
  unsigned batchDepth_ = 0;
  bool batchMutated_ = false;
  std::uint64_t mutationRevision_ = 1u;
  LiveSession(std::shared_ptr<const Runtime>, game::State, std::unique_ptr<Continuation>);
public:
  LiveSession(std::shared_ptr<const Runtime>, std::uint32_t seed = 1);
  static LiveSession fromState(const game::State &, std::shared_ptr<const Runtime>);
  const Continuation &continuation() const { return *state_; }
  std::uint32_t tick() const { return shell_.tick; }
  std::uint32_t sequence() const { return shell_.sequence; }
  std::uint64_t mutationRevision() const { return mutationRevision_; }
  const std::vector<game::Slot> &slots() const { return shell_.slots; }
  std::vector<game::CreatureRuleEvent> step(game::TickInput = {});
  void command(const game::CreatureIntent &);
  // Transactionally mutates the resident Continuation with full validation and
  // rollback on failure (used by S7b campaign mission actions).
  void mutate(const std::function<void(Continuation &)> &edit);
  // Transactional mutation with canonical OwnedCreatureCommands bound to the
  // live continuation (for scenario/AI scripted orders outside player-only admission).
  void mutateWithCommands(
      const std::function<void(Continuation &, model::OwnedCreatureCommands &)> &edit);
  // Batches multiple mutate()/mutateWithCommands() edits under a single backup
  // and post-batch validate/project pass (avoids O(N) full-map copies per tick).
  void batchMutate(const std::function<void()> &fn);
  // Registers a transient callback invoked mid-step after creature maintenance and
  // before route scheduling; cleared automatically if hooks are rebuilt.
  void setPostMaintainHook(std::function<void()> hook);
  game::State exportState() const;
};
} // namespace mnm::command_session
