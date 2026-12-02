#include "owner_campaign_interaction.hpp"
#include "owner_campaign_numeric.hpp"

#include <algorithm>
#include <new>

namespace mnm::reconstruction::combat {
namespace {
using Id = CampaignTaskId;
using namespace campaign_detail;

constexpr unsigned idle = 0, active = 1, finished = 2;

int add(int a, int b) {
  return signedWord(std::uint32_t(a) + std::uint32_t(b));
}

int subtract(int a, int b) {
  return signedWord(std::uint32_t(a) - std::uint32_t(b));
}

void resetInteraction(CampaignInteractionRecord &record) {
  record.state = idle;
  record.remainingStartDelay = record.startDelay;
  record.remainingDelay = record.nextDelay;
  record.remainingSecondaryDelay = record.nextSecondaryDelay;
  record.activeCounter = 0;
}

const CampaignInteractionCandidate &winner(const CampaignInteractionTask &task) {
  if (!task.winner)
    throw std::invalid_argument("campaign interaction requires a saved winner");
  return *task.winner;
}

int towardActor(int target, int actor, int extent) {
  const bool ahead = target < actor ? std::uint32_t(actor) - std::uint32_t(target) < unsigned(extent)
                                   : std::uint32_t(target) - std::uint32_t(actor) >= unsigned(extent);
  return wrap(add(target, ahead ? 1 : -1), extent);
}

bool admits(const CampaignInteractionBook &book, const CampaignInteractionRecord &record, Id actor) {
  if (!record.enabled || record.state != idle || record.trigger != 1)
    return false;
  const auto binding = std::find_if(book.bindings.begin(), book.bindings.end(), [&](const auto &entry) {
    return entry.enabled && entry.name == record.actorName;
  });
  return binding != book.bindings.end() && binding->actor == actor;
}

std::optional<Cell> interactionDestination(const CampaignInteractionRecord &record,
    const CampaignInteractionActor &actor, const CampaignInteractionCandidateServices &s) {
  if (record.goal == CampaignInteractionGoal::none)
    return {};
  if (record.goal == CampaignInteractionGoal::actor) {
    const auto target = s.actorTarget(record.goalKey);
    if (!target)
      return {};
    const auto p = s.actor(*target).position;
    return Cell{towardActor(p.x, actor.position.x, s.dimensions.x),
                towardActor(p.y, actor.position.y, s.dimensions.y), p.z};
  }
  if (record.goal != CampaignInteractionGoal::coordinate &&
      record.goal != CampaignInteractionGoal::namedCell && record.goal != CampaignInteractionGoal::message)
    return {};
  const auto point = s.pointTarget(record.goal, record.goalKey);
  return point ? std::optional<Cell>{wrapped(*point, s.dimensions)} : std::nullopt;
}

CampaignCandidatePath searchInteraction(CampaignInteractionScan &scan, Id actor, int start, int goal,
    int &budget, const CampaignInteractionCandidateServices &s) {
  auto &probe = scan.probe;
  const bool reset = !probe.started;
  if (reset)
    probe.remaining = scan.cap;
  const int grant = std::min(budget, probe.remaining);
  constexpr double scale = 0x1.99999ap-3;
  const int expansions = truncate(grant / scale);
  auto result = s.search(actor, start, goal, expansions, reset, probe.search);
  if (result.unspent > expansions)
    throw std::invalid_argument("interaction path returned more expansions than granted");
  const int refund = result.unspent > 0 ? truncate(std::max(1.0, result.unspent * scale))
                                       : result.unspent;
  probe.remaining = add(subtract(probe.remaining, grant), refund);
  budget = add(subtract(budget, grant), refund);
  probe.started = true;
  return result;
}

std::optional<Cell> updateActorGoal(CampaignInteractionCandidate &selected,
    const CampaignInteractionRecord &record, const CampaignInteractionExecutionServices &s) {
  if (record.goal != CampaignInteractionGoal::actor)
    return {};
  const auto actor = s.actorTarget(record.goalKey);
  if (!actor)
    return {};
  return s.adjustStand(selected.actor, wrapped(s.actor(*actor).position, s.dimensions));
}

void useInteractionItem(const CampaignInteractionCandidate &selected,
    const CampaignInteractionRecord &record, const CampaignInteractionExecutionServices &s) {
  // The original tries only the first active matching inventory record.
  for (unsigned slot = 0; slot < 42; ++slot) {
    const auto item = s.item(slot);
    if (!item || item->kind != record.itemKind)
      continue;
    const Cell position = s.actor(selected.actor).position;
    if (!record.targetItem) {
      if (const auto tile = s.effectTile(position)) {
        s.use(selected.actor, {}, *tile, *item);
        s.consumeItem(slot);
      }
    } else if (record.goal == CampaignInteractionGoal::actor) {
      if (const auto target = s.actorTarget(record.goalKey); target && s.effectWorldAvailable()) {
        s.use(selected.actor, target, position, *item);
        s.consumeItem(slot);
      }
    }
    return;
  }
}

void continueMoving(CampaignInteractionCandidate &selected, const CampaignInteractionExecutionServices &s) {
  const auto actor = s.actor(selected.actor);
  if (actor.motion == 1) {
    if (s.movementDistance(actor.position, selected.destination) < 6)
      selected.destination = wrapped(actor.position, s.dimensions);
  } else {
    if (actor.queued == selected.destination)
      return;
    if (wizardKind(actor.kind) && !actor.wizardTransformed) {
      const auto competing = s.competingKind(selected.actor);
      if (competing && *competing != 59)
        return;
    }
    if (actor.movementLocked)
      return;
  }
  s.move(selected.actor, selected.destination);
}

bool continueInteraction(CampaignInteractionTask &task, CampaignInteractionBook &book,
    int tick, bool periodic, const CampaignInteractionExecutionServices &s) {
  const auto &selected = winner(task);
  auto &record = book.records.at(selected.interaction);
  if (record.requiresIdle) {
    const auto actor = s.actor(selected.actor);
    if (actor.busy || actor.actionLocked) {
      expireCampaignInteractionTask(task, book);
      return false;
    }
  }
  if (record.state == finished)
    return false;

  if (periodic) {
    for (Id id : s.members(task.source)) {
      if (id == selected.actor)
        continue;
      const auto actor = s.actor(id);
      if ((!wizardKind(actor.kind) && actor.busy) || actor.movementLocked)
        continue;
      const auto leader = s.actor(selected.actor);
      if (s.distanceSquared(wrapped(actor.queued, s.dimensions), wrapped(leader.position, s.dimensions)) > 25 &&
          !actor.canInteract)
        s.move(id, leader.position);
    }
  }
  task.lastTick = tick;
  return true;
}
} // namespace

std::unique_ptr<CampaignInteractionTask> makeCampaignInteractionEvaluator() {
  return std::unique_ptr<CampaignInteractionTask>(new (std::nothrow) CampaignInteractionTask);
}

void prepareCampaignInteractionTask(CampaignInteractionTask &task, const CampaignTaskSource &source,
                                    const CampaignInteractionPreparationServices &s) {
  task.source = source.id;
  task.eligible = false;
  if (s.disabled || source.brain || source.hasParent)
    return;
  for (Id id : s.members(task.source))
    if (s.actor(id).canInteract)
      task.eligible = true;
  if (task.eligible) {
    task.fresh = true;
    task.cursor = s.begin(task.source);
  }
}

std::optional<float> nextCampaignInteractionCandidate(CampaignInteractionTask &task, CampaignInteractionScan &scan,
    int &budget, const CampaignInteractionBook &book, const CampaignInteractionCandidateServices &s) {
  if (!task.eligible || budget < 0)
    return {};
  if (task.fresh) {
    scan = {};
    scan.members = s.members(task.source, task.cursor);
    task.fresh = false;
  }
  for (; scan.member < scan.members.size(); ++scan.member, scan.interaction = 0) {
    const Id id = scan.members[scan.member];
    if (!s.actor(id).canInteract)
      continue;
    for (; scan.interaction < book.records.size(); ++scan.interaction) {
      const Id key = Id(scan.interaction);
      const auto &record = book.records[scan.interaction];
      const auto actor = s.actor(id);
      if (!admits(book, record, id) || record.goal == CampaignInteractionGoal::none || !s.matches(key, id) ||
          (record.requiresIdle && (actor.busy || actor.actionLocked)))
        continue;
      auto goal = interactionDestination(record, actor, s);
      if (!goal)
        continue;
      if (!s.passable(id, *goal))
        *goal = s.adjustStand(id, *goal);
      const int destination = s.regionAt(id, *goal);
      if (destination < 0 || actor.region < 0)
        continue;

      const auto path = searchInteraction(scan, id, actor.region, destination, budget, s);
      if (budget <= 0)
        return {};
      scan.probe = {};
      if (!path.reached || path.unspent <= 0) {
        scan.cap = 100;
        continue;
      }
      if (!actor.travelSpeed)
        throw std::invalid_argument("campaign interaction zero travel speed");
      const auto travel = (((std::uint32_t(path.cost) >> 2) * 9 << 8) >> 1) / actor.travelSpeed;
      task.candidate = CampaignInteractionCandidate{*goal, signedWord(travel + 75), id, key, actor.source};
      ++scan.interaction;
      scan.cap = 150;
      task.delay = 0;
      return record.score > -1.f ? record.score : 0.f;
    }
  }
  return {};
}

void saveCampaignInteractionWinner(CampaignInteractionTask &task) {
  task.winner = task.candidate;
}

int installCampaignInteractionLifetime(CampaignInteractionTask &task, CampaignInteractionBook &book,
                                       const CampaignInteractionExecutionServices &s) {
  const auto &selected = winner(task);
  if (s.members(selected.actorSource).empty()) {
    task.lastTick = -1;
    return 1;
  }
  auto &record = book.records.at(selected.interaction);
  if (record.markActor)
    s.mark(selected.actor);
  if (!record.startDelay)
    s.move(selected.actor, selected.destination);
  if (s.shouldRememberDestination(selected.actor) || s.actor(selected.actor).hasRememberedDestination)
    s.rememberDestination(selected.actor, selected.destination);
  record.state = active;
  record.remainingStartDelay = 0;
  record.remainingDelay = 0;
  int delay = record.nextDelay;
  if (!delay && record.deferredCompletion)
    delay = 40;
  task.delay = 0;
  if (record.startDelay) {
    delay = add(delay, record.startDelay);
    task.delay = subtract(0, record.startDelay);
    s.stop(selected.actor);
  }
  const auto actor = s.actor(selected.actor);
  const int motion = actor.action == 2 && actor.motionSpeed > 0 ? 0x1200 / actor.motionSpeed : 0;
  task.lastTick = -1;
  return std::max(1, add(add(selected.duration, motion), add(50, delay)));
}

bool executeCampaignInteractionTask(CampaignInteractionTask &task, int tick, unsigned worldTick,
    CampaignInteractionBook &book, const CampaignInteractionExecutionServices &s) {
  auto &selected = task.winner.value();
  if (s.members(selected.actorSource).empty())
    return false;
  auto &record = book.records.at(selected.interaction);
  const bool periodic = worldTick % 20 == 0;
  const int elapsed = task.lastTick == -1 ? 1 : std::max(1, subtract(tick, task.lastTick));
  if (task.delay < 0) {
    task.delay = add(task.delay, elapsed);
    if (task.delay >= 0) {
      s.move(selected.actor, selected.destination);
      task.delay = 0;
    }
  } else if (task.delay > 0) {
    task.delay = subtract(task.delay, elapsed);
    if (task.delay <= 0) {
      task.delay = 0;
      if (record.state == active)
        completeCampaignInteraction(book, selected.interaction);
      return false;
    }
  } else {
    const auto actor = s.actor(selected.actor);
    bool arrived = actor.position == selected.destination && actor.action != 2;
    if (!arrived && periodic) {
      if (const auto point = updateActorGoal(selected, record, s)) {
        if (s.movementDistance(actor.position, *point) < 10) {
          arrived = true;
          if (s.actor(selected.actor).motion != 8)
            s.stop(selected.actor);
        } else if (s.movementDistance(selected.destination, *point) >= 10) {
          selected.destination = *point;
          s.move(selected.actor, selected.destination);
        }
      }
    }
    if (!arrived && !record.targetItem) {
      if (periodic)
        continueMoving(selected, s);
    } else {
      if (record.state != finished && (record.useItem || record.targetItem))
        useInteractionItem(selected, record, s);
      task.delay = add(record.nextDelay, 1);
      if (!task.delay && record.deferredCompletion)
        task.delay = 40;
      if (!record.deferredCompletion && record.state == active)
        completeCampaignInteraction(book, selected.interaction);
    }
  }
  return continueInteraction(task, book, tick, periodic, s);
}

void expireCampaignInteractionTask(const CampaignInteractionTask &task, CampaignInteractionBook &book) {
  auto &record = book.records.at(winner(task).interaction);
  if (record.state != finished)
    resetInteraction(record);
}

void completeCampaignInteraction(CampaignInteractionBook &book, Id id) {
  auto &record = book.records.at(id);
  if (record.remainingDelay || record.remainingSecondaryDelay) {
    record.state = active;
    return;
  }
  if (record.repeats && record.repeats != -1)
    record.repeats = subtract(record.repeats, 1);
  if (record.repeats == -1 || record.repeats > 0) {
    resetInteraction(record);
    return;
  }
  record.state = finished;
  if (record.notifyOnCompletion)
    book.pendingNotification = std::any_of(book.records.begin(), book.records.end(), [](const auto &entry) {
      return entry.enabled && entry.state != finished &&
             (entry.pendingEvent || (entry.trigger == 2 && entry.pendingAction));
    });
}
} // namespace mnm::reconstruction::combat
