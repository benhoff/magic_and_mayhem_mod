#pragma once
#include "world.hpp"
#include <array>
#include <memory>
namespace mnm::game {
enum class CreatureOrderKind { move, attack, coordinateAttack, follow, clear, cast, useItem };
struct CreatureIntent {
  Handle actor;
  CreatureOrderKind kind = CreatureOrderKind::move;
  Point position;
  std::optional<Handle> target;
  bool queued = false, repeat = false;
  unsigned spell = 0;
};
struct CreatureRuleEvent {
  Handle actor;
  std::string kind;
  std::optional<Handle> target;
  std::int32_t value = 0;
};
// Opaque in-memory continuation owned by CreatureRuleSession between ticks.
// Enables zero-serialization stepping while preserving copy/rollback semantics
// and lazy materialization of State::systems on snapshot/save.
struct LiveRuleState {
  virtual ~LiveRuleState() = default;
  virtual std::unique_ptr<LiveRuleState> clone() const = 0;
  // Copies state from `source` into `*this`, reusing existing heap buffers
  // where possible. Returning false falls back to `source.clone()`.
  virtual bool copyFrom(const LiveRuleState &) { return false; }
  // Moves transient derived caches (never observable through const state or
  // serialization) to `target` before stepping `target`.
  virtual void transferTransientCachesTo(LiveRuleState &) const {}
};
// Rules own a versioned, portable State.systems continuation. The game service
// owns admission, entity generations and atomic publication, independently of
// Qt, reconstructed builds, asset paths and legacy runtime adapters.
class CreatureRuleRuntime {
public:
  virtual ~CreatureRuleRuntime() = default;
  virtual void initialize(State &, std::uint32_t seed) const = 0;
  virtual void validate(const State &) const = 0;
  virtual std::vector<CreatureRuleEvent> step(State &, TickInput) const = 0;
  virtual void command(State &, const CreatureIntent &) const = 0;

  // Optional live in-memory hooks. Returning nullptr from hydrate() retains
  // the baseline per-tick State::systems serialization path.
  virtual std::unique_ptr<LiveRuleState> hydrate(const State &) const { return {}; }
  virtual void materialize(const LiveRuleState &, Bytes &) const {}
  virtual std::vector<CreatureRuleEvent> stepLive(State &, LiveRuleState &, TickInput) const;
  virtual void commandLive(State &, LiveRuleState &, const CreatureIntent &) const;
};
class CreatureRuleSession {
  mutable World world_;
  std::shared_ptr<const CreatureRuleRuntime> rules_;
  std::shared_ptr<LiveRuleState> live_;
  std::array<std::shared_ptr<LiveRuleState>, 2> scratchPool_;
  mutable bool systemsMaterialized_ = true;

  std::shared_ptr<LiveRuleState> acquireStagingLive();
  void recyclePreviousLive(std::shared_ptr<LiveRuleState> &&previous);

public:
  CreatureRuleSession(std::shared_ptr<const CreatureRuleRuntime>, Bytes profile,
                      std::uint32_t seed = 1, std::uint32_t capacity = 64);
  CreatureRuleSession(World, std::shared_ptr<const CreatureRuleRuntime>);
  // Materializes State::systems lazily if a live in-memory continuation is active.
  const World &world() const;
  // Lightweight view for entity/tick/campaign inspection without encoding State::systems.
  const World &worldView() const { return world_; }
  const LiveRuleState *liveState() const { return live_.get(); }
  std::shared_ptr<const LiveRuleState> sharedLiveState() const { return live_; }
  std::vector<CreatureRuleEvent> step(TickInput = {});
  void command(const CreatureIntent &);
};
} // namespace mnm::game
