#include "bot_navigation.hpp"

#include <functional>
#include <queue>
#include <sstream>

namespace mnm::completion_bot {

using namespace mnm::assets;

std::string missionStateDigest(const enc::CampaignMissionSession &sess) {
  const auto &c = sess.continuation();
  std::uint64_t cellHash = 14695981039346656037ull;
  for (const auto &cell : c.native.cells) {
    cellHash ^= static_cast<std::uint64_t>(cell.kind) |
                (static_cast<std::uint64_t>(cell.flags) << 16) |
                (static_cast<std::uint64_t>(cell.occupant) << 32) |
                (static_cast<std::uint64_t>(cell.links) << 48);
    cellHash *= 10995981039346656037ull;
  }
  std::ostringstream oss;
  oss << "t=" << c.native.tick << "|ch=" << std::hex << cellHash << std::dec
      << "|xp=" << sess.totalExperience()
      << "|out=" << static_cast<int>(sess.outcome())
      << "|ev=" << sess.runner().completedEventCount()
      << "|act=" << sess.actors().size()
      << "|prt=" << sess.portals().size()
      << "|gi=" << sess.gainedItems().size()
      << "|dr=" << sess.doors().doors().size();
  for (const auto &a : c.world.creatures) {
    if (a.ai.active) {
      oss << "|c" << a.ai.slot << ":" << a.ai.type << ":" << a.ai.owner << ":"
          << a.ai.health << "@" << a.ai.position.x << "," << a.ai.position.y << ","
          << a.ai.position.z;
    }
  }
  return oss.str();
}

std::optional<cs::model::Cell> findStandInBox(const enc::CampaignMissionSession &session,
                                              unsigned actorSlot,
                                              const game::ScenarioAreaBox &box,
                                              bool allowAir,
                                              bool preferCenter) {
  auto &cont = const_cast<cs::Continuation &>(session.continuation());
  const auto dims = cont.world.dimensions;
  if (actorSlot >= cont.world.creatures.size())
    return std::nullopt;
  const auto &actor = cont.world.creatures[actorSlot];
  cs::NativeCreatureGeometry geom(cont, session.profile().native);
  const auto wizPos = actor.ai.position;
  const auto bc = box.center(dims.x, dims.y);
  const cs::model::Cell refPos = preferCenter ? cs::model::Cell{bc.x, bc.y, bc.z} : wizPos;
  const bool strictZ = session.runner().config().strictAreaZ;

  std::optional<cs::model::Cell> best;
  int bestDist = INT32_MAX;

  auto tryPt = [&](int x, int y, int z) {
    if (x < 0 || x >= dims.x || y < 0 || y >= dims.y || z < 0 || z >= dims.z)
      return;
    const cs::model::Cell pt{x, y, z};
    const game::Point gp{x, y, z};
    if (!box.contains(gp, strictZ))
      return;
    if (!geom.legal(actor, pt))
      return;
    if (!allowAir && !geom.ground(actor, pt))
      return;
    const int d = dist3D(refPos, pt, dims);
    if (d < bestDist) {
      bestDist = d;
      best = pt;
    }
  };

  std::vector<int> xs;
  if (box.minPoint.x <= box.maxPoint.x) {
    for (int x = box.minPoint.x; x <= box.maxPoint.x && xs.size() < 24u; ++x)
      xs.push_back(x);
  } else {
    for (int x = box.minPoint.x; x < dims.x && xs.size() < 12u; ++x)
      xs.push_back(x);
    for (int x = 0; x <= box.maxPoint.x && xs.size() < 24u; ++x)
      xs.push_back(x);
  }
  std::vector<int> ys;
  if (box.minPoint.y <= box.maxPoint.y) {
    for (int y = box.minPoint.y; y <= box.maxPoint.y && ys.size() < 24u; ++y)
      ys.push_back(y);
  } else {
    for (int y = box.minPoint.y; y < dims.y && ys.size() < 12u; ++y)
      ys.push_back(y);
    for (int y = 0; y <= box.maxPoint.y && ys.size() < 24u; ++y)
      ys.push_back(y);
  }
  const int zLo = std::max(0, strictZ ? box.minPoint.z : std::max(0, box.minPoint.z - 2));
  const int zHi = std::min(dims.z - 1, strictZ ? box.maxPoint.z : std::min(dims.z - 1, box.maxPoint.z + 2));

  for (int z = zLo; z <= zHi; ++z) {
    for (int y : ys) {
      for (int x : xs)
        tryPt(x, y, z);
    }
  }
  if (best)
    return best;

  const auto center = box.center(dims.x, dims.y);
  for (int r = 0; r <= 3; ++r) {
    for (int dz = -2; dz <= 2; ++dz) {
      for (int dy = -r; dy <= r; ++dy) {
        for (int dx = -r; dx <= r; ++dx) {
          if (std::max(std::abs(dx), std::abs(dy)) != r)
            continue;
          const int x = center.x + dx;
          const int y = center.y + dy;
          const int z = center.z + dz;
          if (x < 0 || x >= dims.x || y < 0 || y >= dims.y || z < 0 || z >= dims.z)
            continue;
          const cs::model::Cell pt{x, y, z};
          if (geom.legal(actor, pt) && (allowAir || geom.ground(actor, pt)))
            return pt;
        }
      }
    }
  }
  return std::nullopt;
}

std::vector<cs::model::Cell> findWalkablePath(const enc::CampaignMissionSession &session,
                                              unsigned actorSlot,
                                              cs::model::Cell start,
                                              cs::model::Cell goal,
                                              int maxVisited,
                                              bool *reachedGoalOut,
                                              bool ignoreCreatures) {
  if (reachedGoalOut)
    *reachedGoalOut = false;
  std::vector<cs::model::Cell> result;
  auto &cont = const_cast<cs::Continuation &>(session.continuation());
  const auto dims = cont.world.dimensions;
  if (actorSlot >= cont.world.creatures.size() || dims.x <= 0 || dims.y <= 0 || dims.z <= 0)
    return result;
  if (start.x < 0 || start.x >= dims.x || start.y < 0 || start.y >= dims.y ||
      start.z < 1 || start.z >= dims.z - 1)
    return result;
  const auto &actor = cont.world.creatures[actorSlot];
  cs::NativeCreatureGeometry geom(cont, session.profile().native);
  const auto moveHelpers = geom.movement();
  const auto moveParams = reconstruction::creature_movement_parameters(geom.actor(actorSlot));
  const int waterLevel = int(session.profile().waterLevel);
  const bool allowWater = (start.z <= waterLevel || goal.z <= waterLevel);

  const int xy = dims.x * dims.y;
  const int total = xy * dims.z;
  auto idxOf = [&](int x, int y, int z) -> int { return (z * dims.y + y) * dims.x + x; };
  auto distGoal = [&](int x, int y, int z) -> int {
    int dx = std::abs(x - goal.x);
    if (dx > dims.x / 2)
      dx = dims.x - dx;
    int dy = std::abs(y - goal.y);
    if (dy > dims.y / 2)
      dy = dims.y - dy;
    return std::max(dx, dy) + 2 * std::abs(z - goal.z);
  };

  auto passableGround = [&](const cs::model::Cell &nCell) -> bool {
    if (ignoreCreatures) {
      const reconstruction::Coordinates q{nCell.x, nCell.y, nCell.z};
      return moveHelpers.check(reconstruction::MovementCheck::check_46b0, q, moveParams) &&
             moveHelpers.record(q, moveParams) != 0u;
    }
    return geom.legal(actor, nCell) && geom.ground(actor, nCell);
  };

  thread_local std::vector<int> parent;
  thread_local std::vector<std::uint32_t> stamp;
  thread_local std::uint32_t curStamp = 0u;
  thread_local std::vector<int> q;
  if (parent.size() < std::size_t(total)) {
    parent.resize(std::size_t(total));
    stamp.assign(std::size_t(total), 0u);
    curStamp = 0u;
  }
  if (++curStamp == 0u) {
    std::fill(stamp.begin(), stamp.end(), 0u);
    curStamp = 1u;
  }
  q.clear();
  const int startIdx = idxOf(start.x, start.y, start.z);
  stamp[std::size_t(startIdx)] = curStamp;
  parent[std::size_t(startIdx)] = -1;
  q.push_back(startIdx);
  std::size_t qHead = 0u;
  int bestIdx = startIdx;
  int bestH = distGoal(start.x, start.y, start.z);
  bool reached = (bestH <= 1);

  int visited = 0;
  while (qHead < q.size() && visited < maxVisited && !reached) {
    const int cur = q[qHead++];
    ++visited;
    const int cz = cur / xy;
    const int rem = cur % xy;
    const int cy = rem / dims.x;
    const int cx = rem % dims.x;
    for (int dy = -1; dy <= 1; ++dy) {
      const int ny = (cy + dy + dims.y) % dims.y;
      for (int dx = -1; dx <= 1; ++dx) {
        if (dx == 0 && dy == 0)
          continue;
        const int nx = (cx + dx + dims.x) % dims.x;
        for (int dz : {0, 1, -1}) {
          const int nz = cz + dz;
          if (nz < 1 || nz >= dims.z - 1)
            continue;
          if (!allowWater && nz <= waterLevel)
            continue;
          const int nIdx = idxOf(nx, ny, nz);
          if (stamp[std::size_t(nIdx)] == curStamp)
            continue;
          const cs::model::Cell nCell{nx, ny, nz};
          if (!passableGround(nCell))
            continue;
          stamp[std::size_t(nIdx)] = curStamp;
          parent[std::size_t(nIdx)] = cur;
          const int nh = distGoal(nx, ny, nz);
          if (nh < bestH) {
            bestH = nh;
            bestIdx = nIdx;
            if (nh <= 1) {
              reached = true;
              break;
            }
          }
          q.push_back(nIdx);
          break;
        }
        if (reached)
          break;
      }
      if (reached)
        break;
    }
  }
  if (reachedGoalOut)
    *reachedGoalOut = reached;
  if (bestIdx == startIdx)
    return result;
  for (int v = bestIdx; v >= 0 && v != startIdx; v = parent[std::size_t(v)])
    result.push_back(cs::model::Cell{(v % xy) % dims.x, (v % xy) / dims.x, v / xy});
  std::reverse(result.begin(), result.end());
  return result;
}

std::optional<cs::model::Cell> findWalkableWaypointToward(const enc::CampaignMissionSession &session,
                                                          unsigned actorSlot,
                                                          cs::model::Cell start,
                                                          cs::model::Cell goal,
                                                          int stepDist,
                                                          int maxVisited,
                                                          bool *reachedGoalOut,
                                                          bool ignoreCreatures) {
  auto path = findWalkablePath(session, actorSlot, start, goal, maxVisited, reachedGoalOut, ignoreCreatures);
  if (path.empty())
    return std::nullopt;
  const std::size_t pick =
      std::min<std::size_t>(path.size() - 1u, std::size_t(std::max(1, stepDist - 1)));
  return path[pick];
}

std::optional<cs::model::Cell> findLegalStandNearCell(const enc::CampaignMissionSession &session,
                                                      unsigned actorSlot,
                                                      cs::model::Cell center,
                                                      int maxRadius,
                                                      bool allowAir,
                                                      int minRadius) {
  auto &cont = const_cast<cs::Continuation &>(session.continuation());
  const auto dims = cont.world.dimensions;
  if (actorSlot >= cont.world.creatures.size())
    return std::nullopt;
  const auto &actor = cont.world.creatures[actorSlot];
  cs::NativeCreatureGeometry geom(cont, session.profile().native);

  for (int r = minRadius; r <= maxRadius; ++r) {
    for (int dz = 0; dz <= 3; ++dz) {
      for (int sgn : {1, -1}) {
        if (dz == 0 && sgn == -1)
          continue;
        const int z = center.z + sgn * dz;
        if (z < 1 || z >= dims.z - 1)
          continue;
        for (int dy = -r; dy <= r; ++dy) {
          for (int dx = -r; dx <= r; ++dx) {
            if (std::max(std::abs(dx), std::abs(dy)) != r)
              continue;
            const int x = ((center.x + dx) % dims.x + dims.x) % dims.x;
            const int y = ((center.y + dy) % dims.y + dims.y) % dims.y;
            const cs::model::Cell pt{x, y, z};
            if (geom.legal(actor, pt) && (allowAir || geom.ground(actor, pt)))
              return pt;
          }
        }
      }
    }
  }
  return std::nullopt;
}

bool hasOpenSkyAbove(const enc::CampaignMissionSession &session,
                     cs::model::Cell cell,
                     int minClearance) {
  (void)minClearance;
  const auto &c = session.continuation();
  const auto dims = c.world.dimensions;
  if (c.native.cells.empty() || cell.x < 0 || cell.x >= dims.x || cell.y < 0 || cell.y >= dims.y)
    return true;
  // Check ALL the way to the top of the 3D map (e.g. Stonehenge / temple / castle roofs
  // sit at z=7..12 above a z=1..2 floor, so checking only +4 layers misses high roofs!).
  for (int z = cell.z + 1; z < dims.z; ++z) {
    const std::size_t idx =
        (std::size_t(z) * std::size_t(dims.y) + std::size_t(cell.y)) * std::size_t(dims.x) +
        std::size_t(cell.x);
    if (idx < c.native.cells.size() && c.native.cells[idx].kind != 0u)
      return false;
  }
  return true;
}

std::optional<cs::model::Cell> findOpenSkyTakeoffCell(const enc::CampaignMissionSession &session,
                                                      unsigned actorSlot,
                                                      cs::model::Cell start,
                                                      int maxRadius) {
  auto &cont = const_cast<cs::Continuation &>(session.continuation());
  const auto dims = cont.world.dimensions;
  if (actorSlot >= cont.world.creatures.size() || dims.x <= 0 || dims.y <= 0 || dims.z <= 0)
    return std::nullopt;
  auto hasOpenSky3x3 = [&](cs::model::Cell pt) -> bool {
    for (int oy = -1; oy <= 1; ++oy) {
      const int ny = ((pt.y + oy) % dims.y + dims.y) % dims.y;
      for (int ox = -1; ox <= 1; ++ox) {
        const int nx = ((pt.x + ox) % dims.x + dims.x) % dims.x;
        if (!hasOpenSkyAbove(session, {nx, ny, pt.z}, 4))
          return false;
      }
    }
    return true;
  };
  if (hasOpenSky3x3(start))
    return start;

  const auto &actor = cont.world.creatures[actorSlot];
  cs::NativeCreatureGeometry geom(cont, session.profile().native);
  const auto moveHelpers = geom.movement();
  const auto moveParams = reconstruction::creature_movement_parameters(geom.actor(actorSlot));
  const int waterLevel = int(session.profile().waterLevel);
  const bool allowWater = (start.z <= waterLevel);
  const int effectiveRadius = std::max(maxRadius, 32);
  const int xy = dims.x * dims.y;
  const int total = xy * dims.z;
  auto idxOf = [&](int x, int y, int z) -> int { return (z * dims.y + y) * dims.x + x; };

  thread_local std::vector<int> dist;
  thread_local std::vector<std::uint32_t> stamp;
  thread_local std::uint32_t curStamp = 0u;
  thread_local std::vector<int> q;
  if (dist.size() < std::size_t(total)) {
    dist.resize(std::size_t(total));
    stamp.assign(std::size_t(total), 0u);
    curStamp = 0u;
  }
  if (++curStamp == 0u) {
    std::fill(stamp.begin(), stamp.end(), 0u);
    curStamp = 1u;
  }
  q.clear();
  const int sIdx = idxOf(start.x, start.y, start.z);
  if (sIdx < 0 || sIdx >= total)
    return std::nullopt;
  stamp[std::size_t(sIdx)] = curStamp;
  dist[std::size_t(sIdx)] = 0;
  q.push_back(sIdx);
  std::size_t qHead = 0u;

  while (qHead < q.size()) {
    const int cur = q[qHead++];
    const int cd = dist[std::size_t(cur)];
    if (cd >= effectiveRadius)
      continue;
    const int cz = cur / xy;
    const int rem = cur % xy;
    const int cy = rem / dims.x;
    const int cx = rem % dims.x;
    const cs::model::Cell curCell{cx, cy, cz};
    for (int dy = -1; dy <= 1; ++dy) {
      const int ny = (cy + dy + dims.y) % dims.y;
      for (int dx = -1; dx <= 1; ++dx) {
        if (dx == 0 && dy == 0)
          continue;
        const int nx = (cx + dx + dims.x) % dims.x;
        for (int dz : {0, 1, -1}) {
          const int nz = cz + dz;
          if (nz < 1 || nz >= dims.z - 1)
            continue;
          if (!allowWater && nz <= waterLevel)
            continue;
          const int nIdx = idxOf(nx, ny, nz);
          if (stamp[std::size_t(nIdx)] == curStamp)
            continue;
          const cs::model::Cell nCell{nx, ny, nz};
          const reconstruction::Coordinates nq{nx, ny, nz};
          unsigned cat = 0u;
          if (!moveHelpers.check(reconstruction::MovementCheck::check_46b0, nq, moveParams) ||
              moveHelpers.record(nq, moveParams) == 0u ||
              !geom.terrainMove(actor, curCell, nCell, cat))
            continue;
          stamp[std::size_t(nIdx)] = curStamp;
          dist[std::size_t(nIdx)] = cd + 1;
          if (hasOpenSky3x3(nCell))
            return nCell;
          q.push_back(nIdx);
          break;
        }
      }
    }
  }
  return std::nullopt;
}

namespace {

void expandCriticalSeeds(const ScenarioScript &script,
                         std::int32_t difficulty,
                         std::string_view playerName,
                         const game::ScenarioRunner *runner,
                         const std::vector<std::uint32_t> &seeds,
                         std::set<std::uint32_t> &target,
                         std::set<std::uint32_t> *newlyAdded = nullptr) {
  const std::string playerLow = toLower(playerName);
  std::map<std::uint32_t, const ScenarioEvent *> byId;
  std::map<std::string, std::vector<std::uint32_t>> deploysByChar;
  std::map<std::string, std::vector<std::uint32_t>> commandsByChar;
  std::map<std::string, std::vector<std::uint32_t>> hostileDipByArmy;
  std::map<std::int32_t, std::vector<std::uint32_t>> deploysByArt;
  for (const auto &ev : script.events) {
    if (!ev.valid || !isDifficultyAllowed(ev, difficulty))
      continue;
    byId[ev.id] = &ev;
    if (ev.deployment.deployedCharacter && !ev.deployment.deployedCharacter->empty())
      deploysByChar[toLower(*ev.deployment.deployedCharacter)].push_back(ev.id);
    if (ev.type == ScenarioEventType::command && ev.command.commandCharacter &&
        !ev.command.commandCharacter->empty()) {
      commandsByChar[toLower(*ev.command.commandCharacter)].push_back(ev.id);
    }
    if (ev.type == ScenarioEventType::diplomacy &&
        ev.diplomacy.diplomacyArmy && !ev.diplomacy.diplomacyArmy->empty() &&
        ev.diplomacy.hostileArmy && toLower(*ev.diplomacy.hostileArmy) == playerLow) {
      hostileDipByArmy[toLower(*ev.diplomacy.diplomacyArmy)].push_back(ev.id);
    }
    if (ev.deployment.deployedArtefact && *ev.deployment.deployedArtefact > 0)
      deploysByArt[*ev.deployment.deployedArtefact].push_back(ev.id);
    for (std::int32_t a : ev.deployment.artefacts) {
      if (a > 0)
        deploysByArt[a].push_back(ev.id);
    }
  }

  std::queue<std::uint32_t> q;
  auto push = [&](std::uint32_t id) {
    if (id != 0u && byId.count(id) && target.insert(id).second) {
      q.push(id);
      if (newlyAdded)
        newlyAdded->insert(id);
    }
  };
  for (std::uint32_t id : seeds)
    push(id);
  while (!q.empty()) {
    const std::uint32_t cur = q.front();
    q.pop();
    if (runner && runner->isCompleted(cur))
      continue;
    const auto it = byId.find(cur);
    if (it == byId.end())
      continue;
    const auto *ev = it->second;
    const bool isOrGate = !ev->allComplete.value_or(false) && ev->completeIds.size() >= 2u;
    auto isDeadCharDep = [&](std::uint32_t depId) -> bool {
      const auto dit = byId.find(depId);
      if (dit == byId.end() || !dit->second->conditions.dependentCharacterStatus)
        return false;
      const std::string st = toLower(*dit->second->conditions.dependentCharacterStatus);
      return st == "dead_in_battle" || st == "not_alive_in_battle" || st == "dead";
    };
    bool hasNonKillOrBranch = false;
    if (isOrGate && ev->type == ScenarioEventType::diplomacy) {
      for (std::uint32_t dep : ev->completeIds) {
        if (dep != 0u && byId.count(dep) && !isDeadCharDep(dep)) {
          hasNonKillOrBranch = true;
          break;
        }
      }
    }
    std::function<bool(std::uint32_t, int)> isBranchCommitted = [&](std::uint32_t id, int depth) -> bool {
      if (!runner || id == 0u || depth > 8)
        return false;
      if (runner->isCompleted(id))
        return true;
      const auto dit = byId.find(id);
      if (dit == byId.end())
        return false;
      const auto *dev = dit->second;
      if (dev->completeIds.empty())
        return false;
      const auto &dc = dev->conditions;
      if (dc.triggerLocation || dc.dependentLocation || dc.dependentArtefact ||
          dc.dependentArtefactStatus || dc.dependentCharacter || dc.rangeCharacter)
        return false;
      const bool allReq = dev->allComplete.value_or(false);
      if (allReq) {
        for (std::uint32_t cdep : dev->completeIds) {
          if (cdep != 0u && !isBranchCommitted(cdep, depth + 1))
            return false;
        }
        return true;
      }
      for (std::uint32_t cdep : dev->completeIds) {
        if (cdep != 0u && isBranchCommitted(cdep, depth + 1))
          return true;
      }
      return false;
    };
    bool orGateAlreadySatisfied = false;
    if (isOrGate && runner) {
      for (std::uint32_t dep : ev->completeIds) {
        if (dep != 0u && isBranchCommitted(dep, 0)) {
          orGateAlreadySatisfied = true;
          break;
        }
      }
    }
    if (!orGateAlreadySatisfied) {
      for (std::uint32_t dep : ev->completeIds) {
        if (isOrGate && hasNonKillOrBranch && isDeadCharDep(dep))
          continue;
        push(dep);
      }
    }
    auto pushDeploysForChar = [&](const std::optional<std::string> &nameOpt) {
      if (!nameOpt || nameOpt->empty())
        return;
      const std::string ch = toLower(*nameOpt);
      if (ch == playerLow)
        return;
      if (const auto dit = deploysByChar.find(ch); dit != deploysByChar.end()) {
        for (std::uint32_t did : dit->second)
          push(did);
      }
    };
    pushDeploysForChar(ev->conditions.rangeCharacter);
    pushDeploysForChar(ev->conditions.rangeFromCharacter);
    if (ev->conditions.dependentCharacter && !ev->conditions.dependentCharacter->empty()) {
      const std::string ch = toLower(*ev->conditions.dependentCharacter);
      if (ch != playerLow) {
        if (const auto dit = deploysByChar.find(ch); dit != deploysByChar.end()) {
          for (std::uint32_t did : dit->second)
            push(did);
        }
        if (const auto hit = hostileDipByArmy.find(ch);
            hit != hostileDipByArmy.end() &&
            !(runner && runner->diplomacy().areHostile(playerName, *ev->conditions.dependentCharacter))) {
          auto dipChainNeedsKill = [&](std::uint32_t rootId) -> bool {
            std::set<std::uint32_t> vis;
            std::function<bool(std::uint32_t)> dfs = [&](std::uint32_t id) -> bool {
              if (!vis.insert(id).second)
                return false;
              const auto it2 = byId.find(id);
              if (it2 == byId.end())
                return false;
              if (isDeadCharDep(id))
                return true;
              const auto *e2 = it2->second;
              if (e2->completeIds.empty())
                return false;
              const bool reqAll = e2->allComplete.value_or(false);
              if (reqAll) {
                for (std::uint32_t d2 : e2->completeIds) {
                  if (d2 != 0u && dfs(d2))
                    return true;
                }
                return false;
              }
              for (std::uint32_t d2 : e2->completeIds) {
                if (d2 != 0u && byId.count(d2) && !dfs(d2))
                  return false;
              }
              return true;
            };
            return dfs(rootId);
          };
          bool hasNonKillDip = false;
          if (hit->second.size() >= 2u) {
            for (std::uint32_t hid : hit->second) {
              if (!dipChainNeedsKill(hid)) {
                hasNonKillDip = true;
                break;
              }
            }
          }
          for (std::uint32_t hid : hit->second) {
            if (hasNonKillDip && dipChainNeedsKill(hid))
              continue;
            push(hid);
          }
        }
        const bool needsMovement =
            (ev->conditions.dependentLocation && !ev->conditions.dependentLocation->empty()) ||
            (ev->conditions.dependentCharacterStatus &&
             toLower(*ev->conditions.dependentCharacterStatus) == "exited_from_battle");
        if (needsMovement) {
          if (const auto cit = commandsByChar.find(ch); cit != commandsByChar.end()) {
            for (std::uint32_t cid : cit->second)
              push(cid);
          }
        }
      }
    }
    if (ev->conditions.dependentArtefact && *ev->conditions.dependentArtefact > 0) {
      if (const auto ait = deploysByArt.find(*ev->conditions.dependentArtefact);
          ait != deploysByArt.end()) {
        for (std::uint32_t aid : ait->second)
          push(aid);
      }
    }
    if (ev->command.charactersArtefact && *ev->command.charactersArtefact > 0) {
      if (const auto ait = deploysByArt.find(*ev->command.charactersArtefact);
          ait != deploysByArt.end()) {
        for (std::uint32_t aid : ait->second)
          push(aid);
      }
    }
    if (ev->type == ScenarioEventType::trap && ev->trap.terrainEvent &&
        iequals(*ev->trap.terrainEvent, "creation") && ev->trap.trapTargetLocation) {
      for (const auto &oe : script.events) {
        if (oe.valid && isDifficultyAllowed(oe, difficulty) &&
            oe.type == ScenarioEventType::trap && oe.trap.terrainEvent &&
            iequals(*oe.trap.terrainEvent, "collapse") && oe.trap.trapTargetLocation &&
            iequals(*oe.trap.trapTargetLocation, *ev->trap.trapTargetLocation)) {
          push(oe.id);
        }
      }
    }
  }
}

} // namespace

CriticalEventSets computePortalCriticalEvents(const ScenarioScript &script,
                                              std::int32_t difficulty,
                                              std::string_view playerName,
                                              const game::ScenarioRunner *runner) {
  const std::string playerLow = toLower(playerName);
  CriticalEventSets out;
  std::vector<std::uint32_t> portalSeeds;
  std::vector<std::uint32_t> gateSeeds;
  for (const auto &ev : script.events) {
    if (!ev.valid || !isDifficultyAllowed(ev, difficulty))
      continue;
    if (ev.type == ScenarioEventType::portal) {
      portalSeeds.push_back(ev.id);
    } else if (ev.type == ScenarioEventType::dialogue &&
               ev.conditions.dependentCharacter &&
               toLower(*ev.conditions.dependentCharacter) == playerLow &&
               ev.conditions.dependentCharacterStatus &&
               toLower(*ev.conditions.dependentCharacterStatus) == "exited_from_battle") {
      for (std::uint32_t inc : ev.incompleteIds) {
        gateSeeds.push_back(inc);
        portalSeeds.push_back(inc);
      }
    }
  }
  expandCriticalSeeds(script, difficulty, playerName, runner, portalSeeds, out.critical);
  expandCriticalSeeds(script, difficulty, playerName, runner, gateSeeds, out.exitGate);
  return out;
}

std::size_t augmentCriticalEventsForTerrainUnlock(const ScenarioScript &script,
                                                  std::int32_t difficulty,
                                                  std::string_view playerName,
                                                  const game::ScenarioRunner &runner,
                                                  std::set<std::uint32_t> &critical,
                                                  std::set<std::uint32_t> &addedOut) {
  std::vector<std::uint32_t> unlockSeeds;
  for (const auto &ev : script.events) {
    if (!ev.valid || !isDifficultyAllowed(ev, difficulty) || runner.isCompleted(ev.id))
      continue;
    if (ev.type != ScenarioEventType::trap || ev.trap.trapSpell.has_value())
      continue;
    if (!ev.trap.terrainEvent)
      continue;
    const std::string te = toLower(*ev.trap.terrainEvent);
    if (te == "destruction" || te == "collapse") {
      // Skip traps explicitly named as killing traps / collapsing roofs onto player
      const std::string tloc = ev.trap.trapTargetLocation ? toLower(*ev.trap.trapTargetLocation) : "";
      if (tloc.find("lava") != std::string::npos)
        continue;
      if (critical.count(ev.id) == 0u)
        unlockSeeds.push_back(ev.id);
    }
  }
  if (unlockSeeds.empty())
    return 0u;
  const std::size_t before = critical.size();
  expandCriticalSeeds(script, difficulty, playerName, &runner, unlockSeeds, critical, &addedOut);
  return critical.size() - before;
}

} // namespace mnm::completion_bot
