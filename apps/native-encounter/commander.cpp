#include "commander.hpp"
#include "../command-session/native_geometry.hpp"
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

bool live(const Session &session, const cs::Continuation &c, game::Handle h) {
  const auto *entity = session.worldView().find(h);
  if (!entity || entity->family != game::Family::creature)
    return false;
  const auto &a = c.world.creatures.at(h.slot).ai;
  return a.active && a.health;
}

bool admitted(const Session &session, const cs::Continuation &c,
              const std::vector<game::Handle> &group, bool creaturesOnly) {
  const bool player = c.native.wizards && c.world.human[0];
  if (group.empty() || group.size() > c.world.creatures.size() ||
      ((creaturesOnly || group.size() > 1) && !player))
    return false;
  if (player)
    for (const auto &controller : c.native.wizards->controllers) {
      const auto &wizard = c.world.creatures.at(controller.actor).ai;
      if (!wizard.active || !wizard.health)
        return false;
    }
  for (auto it = group.begin(); it != group.end(); ++it) {
    if (!live(session, c, *it) || std::find(group.begin(), it, *it) != it)
      return false;
    const auto &a = c.world.creatures[it->slot].ai;
    if ((player && a.owner != 0) || ((creaturesOnly || group.size() > 1) && !cs::isOrdinaryCombatType(a.type)))
      return false;
  }
  return true;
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

bool moveOne(Session &candidate, const cs::Continuation &state, game::Handle handle,
             Cell cell, bool queued, bool patrol) {
  const auto &actor = state.world.creatures.at(handle.slot);
  const auto &previous = state.execution.at(handle.slot);
  if (queued && (!hasActiveMove(actor) || !previous.orders.empty() ||
                 (actor.ai.pending != 0 && actor.ai.pending != 2) || cell == actor.destination))
    return false;
  const game::Point destination{cell.x, cell.y, cell.z};
  candidate.command({handle, Kind::move, destination, {}, queued});
  const auto acceptedPtr = readContinuation(candidate);
  const auto &accepted = *acceptedPtr;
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
    const auto cyclingPtr = readContinuation(candidate);
    const auto &q = cyclingPtr->execution.at(handle.slot);
    if (q.orders.size() != 2 || !q.orders.front().repeat ||
        q.orderCursor != q.orders.front().serial || !(q.orders.back().destination == origin))
      return false;
  }
  return true;
}

bool attackOne(Session &candidate, const cs::Continuation &state, game::Handle handle,
               game::Handle target, bool queued) {
  const auto &from = state.world.creatures.at(handle.slot);
  const auto &before = state.execution.at(handle.slot);
  if (queued && !canQueueAttack(from, before))
    return false;
  candidate.command({handle, Kind::attack, {}, target, queued});
  const auto acceptedPtr = readContinuation(candidate);
  const auto &accepted = *acceptedPtr;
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
} // namespace

bool moveGroup(Session &session, const cs::NativeCreatureProfile &profile,
               std::vector<game::Handle> group, game::Point anchor, Formation formation,
               bool queued, bool patrol) {
  auto statePtr = readContinuation(session);
  auto state = *statePtr;
  if ((queued && patrol) || !admitted(session, state, group, patrol))
    return false;
  const auto d = state.world.dimensions;
  const bool line = formation == Formation::line;
  // Sort along the formation axis to avoid crossing orders. Every candidate
  // contains the picked cell. Try centering first, then either end near edges.
  const auto key = [&](game::Handle h) {
    const auto p = state.world.creatures[h.slot].ai.position;
    return std::make_tuple(line ? p.x : p.y, line ? p.y : p.x, h.slot);
  };
  std::sort(group.begin(), group.end(), [&](auto a, auto b) { return key(a) < key(b); });
  cs::NativeCreatureGeometry geometry(state, profile);
  const int count = int(group.size());
  // Pack mixed footprints along the formation axis by each unit's actual width.
  std::vector<int> offsets(group.size(), 0);
  for (unsigned i = 1; i < group.size(); ++i)
    offsets[i] = offsets[i - 1] + int(state.world.creatures[group[i - 1].slot].width);
  if (anchor.x < 0 || anchor.x >= d.x || anchor.y < 0 || anchor.y >= d.y ||
      anchor.z < 0 || anchor.z >= d.z)
    return false;
  for (int attempt = 0; attempt < count; ++attempt) {
    const int pivot = (count / 2 + attempt) % count;
    std::vector<Cell> stands;
    for (int i = 0; i < count; ++i) {
      const auto &actor = state.world.creatures[group[i].slot];
      const int delta = offsets[unsigned(i)] - offsets[unsigned(pivot)];
      Cell cell{anchor.x + (line ? delta : 0), anchor.y + (line ? 0 : delta), anchor.z};
      if (cell.x < 0 || cell.x >= d.x || cell.y < 0 || cell.y >= d.y ||
          cell == actor.ai.position || !geometry.legal(actor, cell) || !geometry.ground(actor, cell))
        break;
      stands.push_back(cell);
    }
    if (stands.size() != group.size())
      continue;
    auto candidate = session;
    for (unsigned i = 0; i < group.size(); ++i)
      if (!moveOne(candidate, state, group[i], stands[i], queued, patrol))
        return false;
    session = std::move(candidate);
    return true;
  }
  return false;
}

bool targetGroup(Session &session, const std::vector<game::Handle> &group,
                 game::Handle target, bool queued, bool guard) {
  const auto statePtr = readContinuation(session);
  const auto &state = *statePtr;
  if ((guard && queued) || !admitted(session, state, group, guard) || !live(session, state, target))
    return false;
  const auto &recipient = state.world.creatures.at(target.slot).ai;
  auto candidate = session;
  for (auto handle : group) {
    const auto &a = state.world.creatures.at(handle.slot).ai;
    if (target == handle || bool(state.world.relation.at(a.owner).at(recipient.owner)) != guard)
      return false;
    if (guard) {
      if (recipient.owner != a.owner || state.execution.at(target.slot).follow >= 0)
        return false;
      candidate.command({handle, Kind::clear, {}, {}});
      candidate.command({handle, Kind::follow, {}, target});
      const auto afterPtr = readContinuation(candidate);
      if (afterPtr->execution.at(handle.slot).follow != int(target.slot))
        return false;
    } else if (!attackOne(candidate, state, handle, target, queued))
      return false;
  }
  session = std::move(candidate);
  return true;
}
} // namespace mnm::encounter
