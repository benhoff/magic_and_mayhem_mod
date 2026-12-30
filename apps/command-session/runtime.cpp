#include "runtime.hpp"
#include "native_wizards.hpp"
#include "../../game/simulation/pe32_pathfinding_scheduler.hpp"
#include <limits>
#include <stdexcept>
namespace mnm::command_session {
namespace {
void need(bool ok, const char *why) {
  if (!ok) throw std::invalid_argument(why);
}
model::OwnedCreatureCommands context(Continuation &s, const Hooks &h) {
  need(bool(h.execution) && bool(h.idle) && bool(h.follow) && bool(h.queue) &&
       (bool(h.body) || bool(h.commandBodies)) && bool(h.supplied) && bool(h.release) && bool(h.peer),
       "native command providers are incomplete");
  auto execution = [factory = h.execution](unsigned slot) {
    auto result = factory(slot);
    auto height = result.terrainHeight;
    result.terrainHeight = [height](model::Cell p) {
      need(bool(height), "native command terrain provider is missing");
      const auto value = height(p);
      const auto aim = std::int64_t(p.z) * 16 + value;
      need(aim >= std::numeric_limits<std::int32_t>::min() &&
           aim <= std::numeric_limits<std::int32_t>::max(),
           "native command terrain aim overflows");
      return value;
    };
    return result;
  };
  model::OwnedCreatureCommands commands{s.world, s.execution, s.bindings,
      execution, h.idle, h.follow, h.queue, h.body, h.supplied, h.release, h.peer};
  need(h.originalBehaviorBindings == s.originalBehaviorBindings,
       "native command behavior descriptor profile differs");
  if (h.commandBodies) commands.installBodies(h.commandBodies,h.originalBehaviorBindings);
  if (h.actionTransition || h.actionTick) commands.installActions(h.actionTransition, h.actionTick);
  return commands;
}
} // namespace
Runtime::Runtime(Continuation initial, game::Bytes profile, HookFactory hooks,
                 std::function<void(const Continuation &)> validateBackend,
                 std::function<std::vector<std::uint8_t>(const Continuation &)> captureDualBrain,
                 std::function<void(Continuation &, const std::vector<std::uint8_t> &)> restoreDualBrain)
    : initial_(std::move(initial)), profile_(std::move(profile)), hooks_(std::move(hooks)),
      validateBackend_(std::move(validateBackend)),
      captureDualBrain_(std::move(captureDualBrain)),
      restoreDualBrain_(std::move(restoreDualBrain)) {
  need(bool(hooks_), "native command providers are missing");
  command_session::validate(initial_);
}
void Runtime::initialize(game::State &s, std::uint32_t seed) const {
  need(s.campaign == profile_, "native command profile differs");
  auto continuation = initial_;
  need(s.slots.size() >= continuation.world.creatures.size(), "native command capacity is too small");
  s.slots.resize(continuation.world.creatures.size());
  continuation.generations.clear();
  for (const auto &slot : s.slots) continuation.generations.push_back(slot.generation);
  continuation.seed = seed;
  if(continuation.native.wizards)continuation.native.wizards->random=model::seedRandom(seed);
  s.map = "native-command-session-v1";
  for (auto &slot : s.slots) slot.entity = game::Entity{};
  publish(s, continuation);
}
Continuation Runtime::read(const game::State &s) const {
  need(s.campaign == profile_ && s.map == "native-command-session-v1", "native command profile differs");
  auto c = decode(s.systems);
  if (c.native.wizards && initial_.native.wizards) {
    c.native.wizards->dynamicSummonPool = initial_.native.wizards->dynamicSummonPool;
    if (c.native.wizards->spellMeta.size() == initial_.native.wizards->spellMeta.size()) {
      for (std::size_t i = 0; i < c.native.wizards->spellMeta.size(); ++i)
        c.native.wizards->spellMeta[i].data1 = initial_.native.wizards->spellMeta[i].data1;
    }
    if (c.native.wizards->strategic.powerPointRegions.empty() &&
        !initial_.native.wizards->strategic.powerPointRegions.empty()) {
      c.native.wizards->strategic.powerPointRegions =
          initial_.native.wizards->strategic.powerPointRegions;
    }
  }
  if (validateBackend_)
    validateBackend_(c);
  need(c.world.creatures.size() == initial_.world.creatures.size() &&
       c.world.dimensions.x == initial_.world.dimensions.x &&
       c.world.dimensions.y == initial_.world.dimensions.y &&
       c.world.dimensions.z == initial_.world.dimensions.z,
       "native command profile geometry differs");
  need(c.world.creatures.size() == s.slots.size(), "native command actor pool differs");
  need(c.maintenance.size() == initial_.maintenance.size() &&
       c.movement.size() == initial_.movement.size(),
       "native command behavior profile differs");
  need(c.originalBehaviorBindings==initial_.originalBehaviorBindings &&
       c.actions.callbacks.size()==initial_.actions.callbacks.size() &&
       c.actions.motion.size()==initial_.actions.motion.size() &&
       c.actions.segments.size()==initial_.actions.segments.size(),
       "native command action profile differs");
  need(c.native.present==initial_.native.present && c.native.profileStamp==initial_.native.profileStamp,
       "native command provider profile differs");
  validateNativeWizardConfiguration(c, initial_);
  for (unsigned i = 0; i < s.slots.size(); ++i) {
    const auto &slot = s.slots[i]; const auto &a = c.world.creatures[i];
    need(slot.generation == c.generations[i] && slot.entity.has_value(), "native command actor generation differs");
    const auto &e = *slot.entity;
    need(e.family == game::Family::creature && !e.cleaned && e.type == a.ai.type &&
         e.owner == unsigned(a.ai.owner) && e.x == a.ai.position.x &&
         e.y == a.ai.position.y && e.z == a.ai.position.z, "native command actor projection differs");
    const auto target = a.ai.target < 0 ? std::optional<game::Handle>{} :
        std::optional<game::Handle>{{unsigned(a.ai.target), c.generations.at(unsigned(a.ai.target))}};
    need(e.target == target, "native command target projection differs");
  }
  return c;
}
void Runtime::validate(const game::State &s) const { (void)read(s); }
void Runtime::project(game::State &s, const Continuation &c) const {
  need(c.world.creatures.size() == s.slots.size(), "native command publication capacity differs");
  for (unsigned i = 0; i < s.slots.size(); ++i) {
    auto &slot = s.slots[i]; const auto &a = c.world.creatures[i];
    const bool dynamicPoolSlot =
        initial_.native.wizards && initial_.native.wizards->dynamicSummonPool &&
        initial_.native.worldSummonGenerations &&
        i < initial_.native.worldSummonGenerations->size() &&
        initial_.native.worldSummonGenerations->at(i) != 0u;
    const bool dynamicPoolReborn =
        initial_.native.wizards && initial_.native.wizards->dynamicSummonPool &&
        c.native.worldSummonGenerations && a.ai.active;
    const bool reborn = c.native.worldSummonGenerations &&
        (c.native.worldSummonGenerations->at(i) || dynamicPoolSlot || dynamicPoolReborn) &&
        slot.generation != UINT32_MAX &&
        c.generations[i] == slot.generation + 1;
    need((slot.generation == c.generations[i] || reborn) && slot.entity.has_value(),
         "native command publication identity differs");
    slot.generation = c.generations[i];
    auto &e = *slot.entity;
    e.family = game::Family::creature; e.type = a.ai.type; e.owner = unsigned(a.ai.owner);
    e.x = a.ai.position.x; e.y = a.ai.position.y; e.z = a.ai.position.z;
    e.target = a.ai.target < 0 ? std::optional<game::Handle>{} :
        std::optional<game::Handle>{{unsigned(a.ai.target), c.generations.at(unsigned(a.ai.target))}};
  }
}
void Runtime::publish(game::State &s, Continuation &c) const {
  std::vector<std::uint8_t> savedDob;
  bool capturedDob = false;
  if (captureDualBrain_) {
    savedDob = std::move(c.native.dualOwnerBrainSnapshot);
    c.native.dualOwnerBrainSnapshot = captureDualBrain_(c);
    capturedDob = true;
  }
  try {
    command_session::validate(c);
    if (validateBackend_)
      validateBackend_(c);
    project(s, c);
    s.systems = encode(c);
  } catch (...) {
    if (capturedDob)
      c.native.dualOwnerBrainSnapshot = std::move(savedDob);
    throw;
  }
  if (capturedDob)
    c.native.dualOwnerBrainSnapshot = std::move(savedDob);
}
std::vector<game::CreatureRuleEvent> Runtime::stepContinuation(
    Continuation &c, const Hooks &h, game::TickInput input) const {
  auto commands = context(c, h);
  need(bool(h.advance), "native command frame provider is missing");
  auto events = h.advance(c, commands, input);
  for (const auto &event : events) {
    need(event.actor.slot < c.generations.size() && event.actor.generation == c.generations[event.actor.slot],
         "native command event actor is stale");
    if (event.target) need(event.target->slot < c.generations.size() &&
        event.target->generation == c.generations[event.target->slot], "native command event target is stale");
  }
  return events;
}
std::vector<game::CreatureRuleEvent> Runtime::step(game::State &s, game::TickInput input) const {
  auto c = read(s);
  if (restoreDualBrain_) {
    restoreDualBrain_(c, c.native.dualOwnerBrainSnapshot);
    c.native.dualOwnerBrainSnapshot.clear();
  }
  auto h = hooks_(c);
  auto events = stepContinuation(c, h, input);
  publish(s, c);
  return events;
}
void Runtime::commandContinuation(Continuation &c, const Hooks &h,
                                  const game::CreatureIntent &intent) const {
  need(intent.actor.slot < c.generations.size() && c.generations[intent.actor.slot] == intent.actor.generation,
       "native command actor is stale");
  if (intent.target) need(intent.target->slot < c.generations.size() &&
      c.generations[intent.target->slot] == intent.target->generation, "native command target is stale");
  if (c.native.worldSummonGenerations) {
    auto available = [&](unsigned slot) {
      const auto &a = c.world.creatures.at(slot).ai;
      return !c.native.worldSummonGenerations->at(slot) || (a.active && a.health);
    };
    const bool allowCorpseTarget =
        intent.kind == game::CreatureOrderKind::cast &&
        intent.target &&
        intent.target->slot < c.world.creatures.size() &&
        ((intent.spell == 52u &&
          c.world.creatures[intent.target->slot].ai.active &&
          (c.world.creatures[intent.target->slot].ai.corpseA != 0u ||
           c.world.creatures[intent.target->slot].ai.corpseB != 0u)) ||
         (c.native.wizards && c.native.wizards->economy.originalRules &&
          (intent.spell == 41u || intent.spell == 60u || intent.spell == 71u ||
           intent.spell == 74u || intent.spell == 80u || intent.spell == 82u ||
           intent.spell == 85u || intent.spell == 87u || intent.spell == 89u ||
           intent.spell == 90u) &&
          c.world.creatures[intent.target->slot].ai.health == 0u));
    need(available(intent.actor.slot) &&
             (!intent.target || available(intent.target->slot) || allowCorpseTarget),
         "native command refers to a dormant summon slot");
  }
  auto commands = context(c, h);
  auto &a = c.world.creatures.at(intent.actor.slot);
  bool anyHuman = false;
  for (bool hFlag : c.world.human)
    anyHuman = anyHuman || hFlag;
  if (c.native.wizards && anyHuman) {
    const bool ownerIsHuman =
        a.ai.owner >= 0 && a.ai.owner < 8 && c.world.human[static_cast<std::size_t>(a.ai.owner)];
    // Exact Chaos.exe NetClient opcode 6/7 (0x00539250 / 0x0053927f):
    // Move/Attack network commands check only actor != null && actor->hp > 0
    // (and target->hp > 0), without gating on local-player owner.
    const bool allowPe32NetCommand =
        c.native.wizards->economy.originalRules &&
        (intent.kind == game::CreatureOrderKind::attack ||
         intent.kind == game::CreatureOrderKind::move);
    need((ownerIsHuman || allowPe32NetCommand) && a.ai.active && a.ai.health,
         "battle actor is not under player control");
    if (intent.kind == game::CreatureOrderKind::follow && intent.target) {
      const auto &ward = c.world.creatures.at(intent.target->slot).ai;
      need(isOrdinaryCombatType(a.ai.type) && intent.actor.slot != intent.target->slot &&
           ward.owner == a.ai.owner && ward.active && ward.health, "guard requires a living ally");
    }
    if (!intent.queued && (intent.kind == game::CreatureOrderKind::move ||
                           intent.kind == game::CreatureOrderKind::attack))
      c.execution.at(intent.actor.slot).follow = -1;
    if (intent.kind == game::CreatureOrderKind::attack && intent.target) {
      const auto &victim = c.world.creatures.at(intent.target->slot).ai;
      const bool allowFriendlyPe32 =
          c.native.wizards && c.native.wizards->economy.originalRules &&
          intent.actor.slot != intent.target->slot;
      need((allowFriendlyPe32 || victim.owner != a.ai.owner) && victim.active && victim.health,
           "battle attack requires a living enemy");
    }
  }
  const model::Cell p{intent.position.x, intent.position.y, intent.position.z};
  if (intent.kind == game::CreatureOrderKind::move ||
      intent.kind == game::CreatureOrderKind::coordinateAttack) {
    const auto d = c.world.dimensions;
    need(p.x >= 0 && p.x < d.x && p.y >= 0 && p.y < d.y &&
         p.z >= 0 && p.z < d.z, "native command position is outside the map");
  }
  const auto target = intent.target ? int(intent.target->slot) : -1;
  if (intent.kind == game::CreatureOrderKind::attack || intent.kind == game::CreatureOrderKind::follow)
    need(intent.target.has_value(), "native command requires a target");
  if (intent.queued) {
    need(intent.kind == game::CreatureOrderKind::move || intent.kind == game::CreatureOrderKind::attack ||
         intent.kind == game::CreatureOrderKind::coordinateAttack, "this native command cannot be queued");
    model::CreatureOrder order;
    order.kind = intent.kind == game::CreatureOrderKind::move ? 2 :
        intent.kind == game::CreatureOrderKind::attack ? 3 : 4;
    order.destination = p; order.target = target; order.repeat = intent.repeat;
    commands.append(a, order);
  } else {
    need(!intent.repeat, "repeat requires a queued native command");
    switch (intent.kind) {
    case game::CreatureOrderKind::cast:
      need(bool(h.cast), "this session cannot cast spells");
      h.cast(commands, intent);
      break;
    case game::CreatureOrderKind::useItem:
      need(bool(h.useItem), "this session cannot use inventory artifacts");
      h.useItem(commands, intent);
      break;
    case game::CreatureOrderKind::move: commands.move(a, p); break;
    case game::CreatureOrderKind::attack: commands.target(a, target); break;
    case game::CreatureOrderKind::coordinateAttack: commands.coordinate(a, p); break;
    case game::CreatureOrderKind::follow: commands.follow(a, target); break;
    case game::CreatureOrderKind::clear: commands.clear(a); break;
    default: throw std::invalid_argument("unknown native command");
    }
  }
}
void Runtime::command(game::State &s, const game::CreatureIntent &intent) const {
  auto c = read(s);
  if (restoreDualBrain_) {
    restoreDualBrain_(c, c.native.dualOwnerBrainSnapshot);
    c.native.dualOwnerBrainSnapshot.clear();
  }
  auto h = hooks_(c);
  commandContinuation(c, h, intent);
  publish(s, c);
}
const Continuation *liveContinuation(const game::CreatureRuleSession &session) {
  const auto *live = dynamic_cast<const LiveContinuation *>(session.liveState());
  return live ? &live->continuation : nullptr;
}
std::shared_ptr<const Continuation> sharedContinuation(const game::CreatureRuleSession &session) {
  auto base = session.sharedLiveState();
  auto live = std::dynamic_pointer_cast<const LiveContinuation>(base);
  if (!live) return {};
  return std::shared_ptr<const Continuation>(std::move(live), &live->continuation);
}
std::unique_ptr<game::LiveRuleState> Runtime::hydrate(const game::State &s) const {
  auto c = read(s);
  if (restoreDualBrain_) {
    restoreDualBrain_(c, c.native.dualOwnerBrainSnapshot);
    c.native.dualOwnerBrainSnapshot.clear();
  }
  return std::make_unique<LiveContinuation>(std::move(c));
}
void Runtime::materialize(const game::LiveRuleState &live, game::Bytes &systems) const {
  const auto *typed = dynamic_cast<const LiveContinuation *>(&live);
  need(typed != nullptr, "native command live continuation type mismatch");
  auto &mut = const_cast<Continuation &>(typed->continuation);
  std::vector<std::uint8_t> savedDob;
  bool capturedDob = false;
  if (captureDualBrain_) {
    savedDob = std::move(mut.native.dualOwnerBrainSnapshot);
    mut.native.dualOwnerBrainSnapshot = captureDualBrain_(mut);
    capturedDob = true;
  }
  try {
    systems = encode(mut);
  } catch (...) {
    if (capturedDob)
      mut.native.dualOwnerBrainSnapshot = std::move(savedDob);
    throw;
  }
  if (capturedDob)
    mut.native.dualOwnerBrainSnapshot = std::move(savedDob);
}
std::vector<game::CreatureRuleEvent> Runtime::stepLive(
    game::State &s, game::LiveRuleState &live, game::TickInput input) const {
  auto *typed = dynamic_cast<LiveContinuation *>(&live);
  need(typed != nullptr, "native command live continuation type mismatch");
  auto &c = typed->continuation;
  if (typed->cachedHooksRuntime != this ||
      typed->cachedHooksAuxSessionId != c.auxSessionId ||
      (c.native.present && !c.native.randomSeeded)) {
    typed->cachedHooksRuntime = nullptr;
    typed->cachedHooks = hooks_(c);
    typed->cachedHooksRuntime = this;
    typed->cachedHooksAuxSessionId = c.auxSessionId;
  }
  const auto &h = typed->cachedHooks;
  auto events = stepContinuation(c, h, input);
  command_session::validate(c);
  if (validateBackend_)
    validateBackend_(c);
  project(s, c);
  return events;
}
void Runtime::commandLive(
    game::State &s, game::LiveRuleState &live, const game::CreatureIntent &intent) const {
  auto *typed = dynamic_cast<LiveContinuation *>(&live);
  need(typed != nullptr, "native command live continuation type mismatch");
  auto &c = typed->continuation;
  if (typed->cachedHooksRuntime != this ||
      typed->cachedHooksAuxSessionId != c.auxSessionId ||
      (c.native.present && !c.native.randomSeeded)) {
    typed->cachedHooksRuntime = nullptr;
    typed->cachedHooks = hooks_(c);
    typed->cachedHooksRuntime = this;
    typed->cachedHooksAuxSessionId = c.auxSessionId;
  }
  const auto &h = typed->cachedHooks;
  commandContinuation(c, h, intent);
  command_session::validate(c);
  if (validateBackend_)
    validateBackend_(c);
  project(s, c);
}

LiveSession::LiveSession(std::shared_ptr<const Runtime> runtime,
                         game::State shell,
                         std::unique_ptr<Continuation> state)
    : runtime_(std::move(runtime)), shell_(std::move(shell)),
      state_(std::move(state)), hooks_(runtime_->hooks_(*state_)) {
  shell_.systems.clear();
}
LiveSession::LiveSession(std::shared_ptr<const Runtime> runtime, std::uint32_t seed) {
  need(bool(runtime), "live session runtime is missing");
  runtime_ = std::move(runtime);
  state_ = std::make_unique<Continuation>(runtime_->initial_);
  state_->auxSessionId = nextContinuationAuxSessionId();
  const auto n = state_->world.creatures.size();
  shell_ = game::World(std::uint32_t(n)).state();
  shell_.campaign = runtime_->profile_;
  shell_.map = "native-command-session-v1";
  state_->generations.clear();
  for (auto &slot : shell_.slots) {
    state_->generations.push_back(slot.generation);
    slot.entity = game::Entity{};
  }
  state_->seed = seed;
  if (state_->native.wizards)
    state_->native.wizards->random = model::seedRandom(seed);
  if (runtime_->restoreDualBrain_) {
    runtime_->restoreDualBrain_(*state_, {});
    state_->native.dualOwnerBrainSnapshot.clear();
  }
  command_session::validate(*state_);
  if (runtime_->validateBackend_)
    runtime_->validateBackend_(*state_);
  runtime_->project(shell_, *state_);
  hooks_ = runtime_->hooks_(*state_);
}
LiveSession LiveSession::fromState(const game::State &saved,
                                   std::shared_ptr<const Runtime> runtime) {
  need(bool(runtime), "live session runtime is missing");
  auto state = std::make_unique<Continuation>(runtime->read(saved));
  if (runtime->restoreDualBrain_) {
    runtime->restoreDualBrain_(*state, state->native.dualOwnerBrainSnapshot);
    state->native.dualOwnerBrainSnapshot.clear();
  }
  auto shell = saved;
  shell.systems.clear();
  return {std::move(runtime), std::move(shell), std::move(state)};
}
std::vector<game::CreatureRuleEvent> LiveSession::step(game::TickInput input) {
  if (!input.admitted)
    return {};
  auto events = runtime_->stepContinuation(*state_, hooks_, input);
  ++shell_.sequence;
  if (!input.alternateMode) {
    ++shell_.tick;
    shell_.expansionBudget =
        game::simulation::pe32SchedTickRouteBudget(input.suppressSearch);
    shell_.phase20 = game::simulation::pe32SchedAdvancePhase20(shell_.phase20);
    shell_.phase90 = game::simulation::pe32SchedAdvancePhase90(shell_.phase90);
  }
  runtime_->project(shell_, *state_);
  ++mutationRevision_;
  return events;
}
void LiveSession::command(const game::CreatureIntent &intent) {
  need(unsigned(intent.kind) <= unsigned(game::CreatureOrderKind::useItem),
       "unknown creature command");
  if (intent.kind == game::CreatureOrderKind::cast) {
    need(intent.spell != 0, "spell requires a cast command");
  } else if (intent.kind != game::CreatureOrderKind::useItem) {
    need(intent.spell == 0, "spell requires a cast command");
  }
  if (intent.kind == game::CreatureOrderKind::attack ||
      intent.kind == game::CreatureOrderKind::follow)
    need(intent.target.has_value(), "creature command requires a target");
  auto savedCache = std::move(state_->native.geometryCache);
  auto backup = std::make_unique<Continuation>(*state_);
  state_->native.geometryCache = std::move(savedCache);
  try {
    runtime_->commandContinuation(*state_, hooks_, intent);
    command_session::validate(*state_);
    if (runtime_->validateBackend_)
      runtime_->validateBackend_(*state_);
    runtime_->project(shell_, *state_);
    ++mutationRevision_;
  } catch (...) {
    *state_ = std::move(*backup);
    hooks_ = runtime_->hooks_(*state_);
    throw;
  }
}
void LiveSession::mutate(const std::function<void(Continuation &)> &edit) {
  need(bool(edit), "live session mutation callback is missing");
  if (batchDepth_ > 0) {
    edit(*state_);
    batchMutated_ = true;
    return;
  }
  auto savedCache = std::move(state_->native.geometryCache);
  auto backup = std::make_unique<Continuation>(*state_);
  state_->native.geometryCache = std::move(savedCache);
  try {
    edit(*state_);
    command_session::validate(*state_);
    if (runtime_->validateBackend_)
      runtime_->validateBackend_(*state_);
    runtime_->project(shell_, *state_);
    hooks_ = runtime_->hooks_(*state_);
    ++mutationRevision_;
  } catch (...) {
    *state_ = std::move(*backup);
    hooks_ = runtime_->hooks_(*state_);
    throw;
  }
}
void LiveSession::mutateWithCommands(
    const std::function<void(Continuation &, model::OwnedCreatureCommands &)> &edit) {
  need(bool(edit), "live session command mutation callback is missing");
  if (batchDepth_ > 0) {
    auto commands = context(*state_, hooks_);
    edit(*state_, commands);
    batchMutated_ = true;
    return;
  }
  auto savedCache = std::move(state_->native.geometryCache);
  auto backup = std::make_unique<Continuation>(*state_);
  state_->native.geometryCache = std::move(savedCache);
  try {
    auto commands = context(*state_, hooks_);
    edit(*state_, commands);
    command_session::validate(*state_);
    if (runtime_->validateBackend_)
      runtime_->validateBackend_(*state_);
    runtime_->project(shell_, *state_);
    hooks_ = runtime_->hooks_(*state_);
    ++mutationRevision_;
  } catch (...) {
    *state_ = std::move(*backup);
    hooks_ = runtime_->hooks_(*state_);
    throw;
  }
}
void LiveSession::batchMutate(const std::function<void()> &fn) {
  need(bool(fn), "live session batch mutation callback is missing");
  if (batchDepth_ > 0) {
    ++batchDepth_;
    try {
      fn();
    } catch (...) {
      --batchDepth_;
      throw;
    }
    --batchDepth_;
    return;
  }
  auto savedCache = std::move(state_->native.geometryCache);
  auto backup = std::make_unique<Continuation>(*state_);
  state_->native.geometryCache = std::move(savedCache);
  batchDepth_ = 1;
  batchMutated_ = false;
  try {
    fn();
    batchDepth_ = 0;
    if (batchMutated_) {
      batchMutated_ = false;
      command_session::validate(*state_);
      if (runtime_->validateBackend_)
        runtime_->validateBackend_(*state_);
      runtime_->project(shell_, *state_);
      hooks_ = runtime_->hooks_(*state_);
      ++mutationRevision_;
    }
  } catch (...) {
    batchDepth_ = 0;
    batchMutated_ = false;
    *state_ = std::move(*backup);
    hooks_ = runtime_->hooks_(*state_);
    throw;
  }
}
void LiveSession::setPostMaintainHook(std::function<void()> hook) {
  if (!hooks_.setPostMaintain)
    return;
  if (!hook) {
    hooks_.setPostMaintain({});
    return;
  }
  hooks_.setPostMaintain([this, fn = std::move(hook)]() {
    ++batchDepth_;
    try {
      fn();
    } catch (...) {
      --batchDepth_;
      throw;
    }
    --batchDepth_;
  });
}
game::State LiveSession::exportState() const {
  auto out = shell_;
  runtime_->publish(out, *state_);
  return out;
}
} // namespace mnm::command_session
