#include "commander.hpp"
#include "../command-session/native_geometry.hpp"
#include "../../game/simulation/pe32_terrain_placement_intel.hpp"
#include <algorithm>
#include <tuple>

namespace mnm::encounter {
namespace {
namespace cs = command_session;
using namespace cs::model;
using Session = game::CreatureRuleSession;
using Kind = game::CreatureOrderKind;

std::shared_ptr<const cs::Continuation> readContinuation(const Session &session) {
  if (auto live = cs::sharedContinuation(session))
    return live;
  return std::make_shared<const cs::Continuation>(cs::decode(session.world().state().systems));
}

bool liveCreatureInSlots(const std::vector<game::Slot> &slots, const cs::Continuation &c,
                         game::Handle h) {
  if (h.slot >= slots.size() || !slots[h.slot].entity || slots[h.slot].generation != h.generation)
    return false;
  if (slots[h.slot].entity->family != game::Family::creature || h.slot >= c.world.creatures.size())
    return false;
  const auto &a = c.world.creatures[h.slot].ai;
  return a.active && a.health;
}

bool live(const Session &session, const cs::Continuation &c, game::Handle h) {
  const auto *entity = session.worldView().find(h);
  if (!entity || entity->family != game::Family::creature)
    return false;
  const auto &a = c.world.creatures.at(h.slot).ai;
  return a.active && a.health;
}

bool live(const cs::LiveSession &session, const cs::Continuation &c, game::Handle h) {
  return liveCreatureInSlots(session.slots(), c, h);
}

template <class SessionT>
bool admitted(const SessionT &session, const cs::Continuation &c,
              const std::vector<game::Handle> &group, bool creaturesOnly,
              bool allowDormantRival = false) {
  const int localOwner =
      (c.world.localOwner >= 0 && c.world.localOwner < 8) ? c.world.localOwner : 0;
  const bool player = c.native.wizards && c.world.human[unsigned(localOwner)];
  if (group.empty() || group.size() > c.world.creatures.size() ||
      ((creaturesOnly || group.size() > 1) && !player))
    return false;
  if (player) {
    for (std::size_t idx = 0; idx < c.native.wizards->controllers.size(); ++idx) {
      const auto &controller = c.native.wizards->controllers[idx];
      const auto &wizard = c.world.creatures.at(controller.actor).ai;
      if (allowDormantRival && wizard.owner != localOwner)
        continue;
      if (!wizard.active || !wizard.health)
        return false;
    }
  }
  for (auto it = group.begin(); it != group.end(); ++it) {
    if (!live(session, c, *it) || std::find(group.begin(), it, *it) != it)
      return false;
    const auto &a = c.world.creatures[it->slot].ai;
    if ((player && a.owner != localOwner) ||
        ((creaturesOnly || group.size() > 1) && !cs::isOrdinaryCombatType(a.type)))
      return false;
  }
  return true;
}

const cs::Continuation &continuationRef(const Session &s, std::shared_ptr<const cs::Continuation> &hold) {
  hold = readContinuation(s);
  return *hold;
}

const cs::Continuation &continuationRef(const cs::LiveSession &s,
                                        std::shared_ptr<const cs::Continuation> &) {
  return s.continuation();
}

bool hasActiveMove(const AutonomousCreature &actor) {
  return actor.ai.behavior == 2 && (actor.ai.motion || actor.routePhase);
}

bool canQueueAttack(const AutonomousCreature &actor,
                    const CreatureExecution &execution) {
  if (!hasActiveMove(actor))
    return false;
  const auto &orders = execution.orders;
  // Extend the two-Move sequence once. The cursor already names its first Move.
  return orders.empty() ||
         (orders.size() == 2 && !execution.queuedFlag &&
          (actor.ai.pending == 0 || actor.ai.pending == 2) &&
          execution.orderCursor == orders.front().serial &&
          orders.front().kind == 2 && orders.back().kind == 2 &&
          !orders.front().repeat && !orders.back().repeat &&
          orders.front().destination == actor.destination);
}

template <class SessionT>
bool moveOne(SessionT &candidate, const cs::Continuation &state, game::Handle handle,
             Cell cell, bool queued, bool patrol) {
  const auto &actor = state.world.creatures.at(handle.slot);
  const auto &previous = state.execution.at(handle.slot);
  if (queued && (!hasActiveMove(actor) || !previous.orders.empty() ||
                 (actor.ai.pending != 0 && actor.ai.pending != 2) || cell == actor.destination))
    return false;
  const game::Point destination{cell.x, cell.y, cell.z};
  candidate.command({handle, Kind::move, destination, {}, queued});
  std::shared_ptr<const cs::Continuation> hold;
  const auto &accepted = continuationRef(candidate, hold);
  const auto &mover = accepted.world.creatures.at(handle.slot);
  const auto &execution = accepted.execution.at(handle.slot);
  if (queued) {
    const auto &orders = execution.orders;
    if (mover.ai.behavior != 2 || !(mover.destination == actor.destination) ||
        orders.size() != 2 || orders.front().kind != 2 ||
        !(orders.front().destination == actor.destination) ||
        execution.orderCursor != orders.front().serial ||
        orders.back().kind != 2 || !(orders.back().destination == cell))
      return false;
  } else {
    if (!(mover.destination == cell) ||
        (mover.ai.pending != 2 && (mover.ai.behavior != 2 || !mover.routePhase)))
      return false;
    // Commit the admitted Move and the cleared queue together.
    if (!execution.orders.empty())
      candidate.command({handle, Kind::clear, {}, {}});
  }
  if (patrol) {
    // Append the return leg, then repeat the first destination. The native
    // queue turns that non-tail duplicate into a cycling pair on arrival.
    if (mover.ai.behavior != 2)
      return false;
    const auto origin = actor.ai.position;
    candidate.command({handle, Kind::move, {origin.x, origin.y, origin.z}, {}, true});
    candidate.command({handle, Kind::move, destination, {}, true});
    std::shared_ptr<const cs::Continuation> hold2;
    const auto &cycling = continuationRef(candidate, hold2);
    const auto &q = cycling.execution.at(handle.slot);
    if (q.orders.size() != 2 || !q.orders.front().repeat ||
        q.orderCursor != q.orders.front().serial || !(q.orders.back().destination == origin))
      return false;
  }
  return true;
}

template <class SessionT>
bool attackOne(SessionT &candidate, const cs::Continuation &state, game::Handle handle,
               game::Handle target, bool queued) {
  const auto &from = state.world.creatures.at(handle.slot);
  const auto &before = state.execution.at(handle.slot);
  if (queued && !canQueueAttack(from, before))
    return false;
  candidate.command({handle, Kind::attack, {}, target, queued});
  std::shared_ptr<const cs::Continuation> hold;
  const auto &accepted = continuationRef(candidate, hold);
  const auto &actor = accepted.world.creatures.at(handle.slot).ai;
  if (queued) {
    const auto &execution = accepted.execution.at(handle.slot);
    const auto &orders = execution.orders;
    const auto &oldOrders = before.orders;
    const auto expectedSize = oldOrders.empty() ? 2 : oldOrders.size() + 1;
    if (actor.behavior != 2 || orders.size() != expectedSize || orders.front().kind != 2 ||
        execution.orderCursor != orders.front().serial ||
        !(accepted.world.creatures.at(handle.slot).destination == from.destination) ||
        orders.back().kind != 3 || orders.back().target != int(target.slot))
      return false;
    if (!std::equal(oldOrders.begin(), oldOrders.end(), orders.begin(),
                    [](const auto &oldOrder, const auto &retained) {
                      return oldOrder.kind == retained.kind && oldOrder.serial == retained.serial &&
                             oldOrder.destination == retained.destination;
                    }))
      return false;
  } else {
    if (actor.target != int(target.slot) || (actor.behavior != 3 && actor.pending != 3))
      return false;
    // Commit the admitted Attack and the cleared queue together.
    if (!accepted.execution.at(handle.slot).orders.empty())
      candidate.command({handle, Kind::clear, {}, {}});
  }
  return true;
}

template <class SessionT, class CloneFn>
bool moveGroupImpl(SessionT &session, CloneFn cloneSession,
                   const cs::NativeCreatureProfile &profile,
                   std::vector<game::Handle> group, game::Point anchor, Formation formation,
                   bool queued, bool patrol, bool allowDormantRival) {
  std::shared_ptr<const cs::Continuation> hold;
  auto state = continuationRef(session, hold);
  if ((queued && patrol) || !admitted(session, state, group, patrol, allowDormantRival))
    return false;
  const auto d = state.world.dimensions;
  const bool line = formation == Formation::line;
  const auto key = [&](game::Handle h) {
    const auto p = state.world.creatures[h.slot].ai.position;
    return std::make_tuple(line ? p.x : p.y, line ? p.y : p.x, h.slot);
  };
  std::sort(group.begin(), group.end(), [&](auto a, auto b) { return key(a) < key(b); });
  cs::NativeCreatureGeometry geometry(state, profile);
  const int count = int(group.size());
  std::vector<int> offsets(group.size(), 0);
  for (unsigned i = 1; i < group.size(); ++i)
    offsets[i] = offsets[i - 1] + int(state.world.creatures[group[i - 1].slot].width);
  if (anchor.x < 0 || anchor.x >= d.x || anchor.y < 0 || anchor.y >= d.y ||
      anchor.z < 0 || anchor.z >= d.z)
    return false;
  if (formation == Formation::spiral) {
    // Exact Chaos.exe 0x00517A50 17-slot spiral group destination spreader.
    std::vector<Cell> stands;
    stands.reserve(group.size());
    int cursor = 0;
    for (unsigned i = 0; i < group.size(); ++i) {
      const Cell cand = spreadGroupDestination(
          state, profile, group[i].slot, {anchor.x, anchor.y, anchor.z},
          cursor, i == 0u);
      stands.push_back(cand);
    }
    auto candidate = cloneSession(session);
    for (unsigned i = 0; i < group.size(); ++i) {
      if (stands[i] == state.world.creatures[group[i].slot].ai.position)
        continue;
      if (!moveOne(candidate, state, group[i], stands[i], queued, patrol))
        return false;
    }
    session = std::move(candidate);
    return true;
  }
  const auto wrapAxis = [](int v, int span) {
    int r = v % span;
    return r < 0 ? r + span : r;
  };
  for (int attempt = 0; attempt < count; ++attempt) {
    const int pivot = (count / 2 + attempt) % count;
    std::vector<Cell> stands;
    for (int i = 0; i < count; ++i) {
      const auto &actor = state.world.creatures[group[i].slot];
      const int delta = offsets[unsigned(i)] - offsets[unsigned(pivot)];
      Cell cell{wrapAxis(anchor.x + (line ? delta : 0), d.x),
                wrapAxis(anchor.y + (line ? 0 : delta), d.y), anchor.z};
      if (cell == actor.ai.position || !geometry.legal(actor, cell) || !geometry.ground(actor, cell))
        break;
      stands.push_back(cell);
    }
    if (stands.size() != group.size())
      continue;
    auto candidate = cloneSession(session);
    for (unsigned i = 0; i < group.size(); ++i)
      if (!moveOne(candidate, state, group[i], stands[i], queued, patrol))
        return false;
    session = std::move(candidate);
    return true;
  }
  return false;
}

template <class SessionT, class CloneFn>
bool targetGroupImpl(SessionT &session, CloneFn cloneSession,
                     const std::vector<game::Handle> &group, game::Handle target,
                     bool queued, bool guard, bool allowDormantRival) {
  std::shared_ptr<const cs::Continuation> hold;
  const auto &state = continuationRef(session, hold);
  if ((guard && queued) || !admitted(session, state, group, guard, allowDormantRival) ||
      !live(session, state, target))
    return false;
  const auto &recipient = state.world.creatures.at(target.slot).ai;
  auto candidate = cloneSession(session);
  for (auto handle : group) {
    const auto &a = state.world.creatures.at(handle.slot).ai;
    if (target == handle || bool(state.world.relation.at(a.owner).at(recipient.owner)) != guard)
      return false;
    if (guard) {
      if (recipient.owner != a.owner || state.execution.at(target.slot).follow >= 0)
        return false;
      candidate.command({handle, Kind::clear, {}, {}});
      candidate.command({handle, Kind::follow, {}, target});
      std::shared_ptr<const cs::Continuation> hold2;
      const auto &after = continuationRef(candidate, hold2);
      if (after.execution.at(handle.slot).follow != int(target.slot))
        return false;
    } else if (!attackOne(candidate, state, handle, target, queued))
      return false;
  }
  session = std::move(candidate);
  return true;
}
} // namespace

Cell spreadGroupDestination(cs::Continuation &state,
                            const cs::NativeCreatureProfile &profile,
                            unsigned actorSlot, Cell anchor,
                            int &spiralCursor, bool resetSpiral) {
  const auto d = state.world.dimensions;
  if (actorSlot >= state.world.creatures.size() ||
      d.x <= 0 || d.y <= 0 || d.z <= 0 ||
      anchor.x < 0 || anchor.x >= d.x ||
      anchor.y < 0 || anchor.y >= d.y ||
      anchor.z < 0 || anchor.z >= d.z) {
    return anchor;
  }
  const auto &actor = state.world.creatures[actorSlot];
  cs::NativeCreatureGeometry geometry(state, profile);
  const auto res = game::pe32SpreadGroupDestination(
      {anchor.x, anchor.y, anchor.z}, spiralCursor, resetSpiral,
      d.x, d.y, d.z,
      [&](game::Pe32IntVec3 q) {
        return geometry.legal(actor, {q.x, q.y, q.z});
      },
      [&](game::Pe32IntVec3 q) {
        return geometry.ground(actor, {q.x, q.y, q.z});
      },
      [&](game::Pe32IntVec3 from, game::Pe32IntVec3 to) {
        return geometry.line(actor, {from.x, from.y, from.z},
                             {to.x, to.y, to.z});
      });
  spiralCursor = res.nextCursor;
  return {res.destination.x, res.destination.y, res.destination.z};
}

bool moveGroup(Session &session, const cs::NativeCreatureProfile &profile,
               std::vector<game::Handle> group, game::Point anchor, Formation formation,
               bool queued, bool patrol) {
  return moveGroupImpl(session, [](const Session &s) { return s; }, profile, std::move(group),
                       anchor, formation, queued, patrol, false);
}

bool targetGroup(Session &session, const std::vector<game::Handle> &group,
                 game::Handle target, bool queued, bool guard) {
  return targetGroupImpl(session, [](const Session &s) { return s; }, group, target, queued, guard,
                         false);
}

bool moveGroup(cs::LiveSession &session, std::shared_ptr<const cs::Runtime> runtime,
               const cs::NativeCreatureProfile &profile, std::vector<game::Handle> group,
               game::Point anchor, Formation formation, bool queued, bool patrol,
               bool allowDormantRival) {
  return moveGroupImpl(
      session,
      [&](const cs::LiveSession &s) { return cs::LiveSession::fromState(s.exportState(), runtime); },
      profile, std::move(group), anchor, formation, queued, patrol, allowDormantRival);
}

bool targetGroup(cs::LiveSession &session, std::shared_ptr<const cs::Runtime> runtime,
                 const std::vector<game::Handle> &group, game::Handle target, bool queued,
                 bool guard, bool allowDormantRival) {
  return targetGroupImpl(
      session,
      [&](const cs::LiveSession &s) { return cs::LiveSession::fromState(s.exportState(), runtime); },
      group, target, queued, guard, allowDormantRival);
}
} // namespace mnm::encounter
