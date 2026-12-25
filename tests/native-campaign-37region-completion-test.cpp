#include "../apps/command-session/native_geometry.hpp"
#include "../apps/native-encounter/campaign_mission.hpp"
#include "../apps/native-encounter/encounter.hpp"
#include "../apps/native-encounter/spell_catalog.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <execinfo.h>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <map>
#include <optional>
#include <queue>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

namespace cs = mnm::command_session;
namespace enc = mnm::encounter;
namespace fs = std::filesystem;
namespace game = mnm::game;
using namespace mnm::assets;

std::string toLower(std::string_view sv) {
  std::string out(sv);
  std::transform(out.begin(), out.end(), out.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return out;
}

bool iequals(std::string_view a, std::string_view b) {
  return toLower(a) == toLower(b);
}

struct RegionSpec {
  std::string realm;
  std::int32_t regionId;
  std::int32_t globalId;
};

std::vector<RegionSpec> all37Regions() {
  std::vector<RegionSpec> out;
  std::int32_t gid = 1;
  for (std::int32_t r = 1; r <= 9; ++r)
    out.push_back({"Celtic", r, gid++});
  for (std::int32_t r = 1; r <= 12; ++r)
    out.push_back({"Greek", r, gid++});
  for (std::int32_t r = 1; r <= 16; ++r)
    out.push_back({"Medieval", r, gid++});
  return out;
}

bool isDifficultyAllowed(const ScenarioEvent &ev, std::int32_t difficulty) {
  if (ev.minimumDifficulty && difficulty < *ev.minimumDifficulty)
    return false;
  if (ev.maximumDifficulty && difficulty > *ev.maximumDifficulty)
    return false;
  return true;
}

bool isLiving(const cs::model::AutonomousCreature &a) {
  return a.ai.active && a.ai.health > 0u;
}

int chebDistXY(cs::model::Cell a, cs::model::Cell b, cs::model::Extent dims) {
  int dx = std::abs(a.x - b.x);
  int dy = std::abs(a.y - b.y);
  if (dims.x > 0)
    dx = std::min(dx, dims.x - dx);
  if (dims.y > 0)
    dy = std::min(dy, dims.y - dy);
  return std::max(dx, dy);
}

int dist3D(cs::model::Cell a, cs::model::Cell b, cs::model::Extent dims) {
  return std::max(chebDistXY(a, b, dims), std::abs(a.z - b.z));
}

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

// Find a legal walkable stand inside (or closest to) a ScenarioAreaBox.
std::optional<cs::model::Cell> findStandInBox(const enc::CampaignMissionSession &session,
                                              unsigned actorSlot,
                                              const game::ScenarioAreaBox &box,
                                              bool allowAir) {
  auto cont = session.continuation();
  const auto dims = cont.world.dimensions;
  if (actorSlot >= cont.world.creatures.size())
    return std::nullopt;
  const auto &actor = cont.world.creatures[actorSlot];
  cs::NativeCreatureGeometry geom(cont, session.profile().native);
  const auto wizPos = actor.ai.position;
  const bool strictZ = session.runner().config().strictAreaZ;

  // Prefer cells strictly inside the box (including Z when strictZ is enabled)
  // that are legal + grounded for the actor, nearest to the actor.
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
    const int d = dist3D(wizPos, pt, dims);
    if (d < bestDist) {
      bestDist = d;
      best = pt;
    }
  };

  // Sample box interior (handle toroidal wrap when min > max).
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

  // Fallback: center point or nearest legal grounded cell within radius 2 around center.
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

std::optional<cs::model::Cell> findLegalStandNearCell(const enc::CampaignMissionSession &session,
                                                      unsigned actorSlot,
                                                      cs::model::Cell center,
                                                      int maxRadius,
                                                      bool allowAir) {
  auto cont = session.continuation();
  const auto dims = cont.world.dimensions;
  if (actorSlot >= cont.world.creatures.size())
    return std::nullopt;
  const auto &actor = cont.world.creatures[actorSlot];
  cs::NativeCreatureGeometry geom(cont, session.profile().native);

  for (int r = 0; r <= maxRadius; ++r) {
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

// Compute the full mission critical path:
//  1. Every PORTAL event and its transitive completeIds.
//  2. Every exit-gate defeat DIALOGUE event (DependentCharacter == player &&
//     EXITED_FROM_BATTLE) -> its incompleteIds (must be completed BEFORE exiting!).
//  3. Character-deploy edges: if a critical event depends on character X, any
//     DEPLOY event that spawns X is also critical.
//  4. Artefact-deploy edges: if a critical event depends on artefact A, any
//     event that spawns artefact A is also critical.
std::set<std::uint32_t> computePortalCriticalEvents(const ScenarioScript &script,
                                                    std::int32_t difficulty,
                                                    std::string_view playerName) {
  const std::string playerLow = toLower(playerName);
  std::map<std::uint32_t, const ScenarioEvent *> byId;
  std::map<std::string, std::vector<std::uint32_t>> deploysByChar;
  std::map<std::int32_t, std::vector<std::uint32_t>> deploysByArt;
  for (const auto &ev : script.events) {
    if (!ev.valid || !isDifficultyAllowed(ev, difficulty))
      continue;
    byId[ev.id] = &ev;
    if (ev.deployment.deployedCharacter && !ev.deployment.deployedCharacter->empty())
      deploysByChar[toLower(*ev.deployment.deployedCharacter)].push_back(ev.id);
    if (ev.deployment.deployedArtefact && *ev.deployment.deployedArtefact > 0)
      deploysByArt[*ev.deployment.deployedArtefact].push_back(ev.id);
    for (std::int32_t a : ev.deployment.artefacts) {
      if (a > 0)
        deploysByArt[a].push_back(ev.id);
    }
  }
  std::set<std::uint32_t> critical;
  std::queue<std::uint32_t> q;
  auto pushCrit = [&](std::uint32_t id) {
    if (id != 0u && byId.count(id) && critical.insert(id).second)
      q.push(id);
  };
  for (const auto &ev : script.events) {
    if (!ev.valid || !isDifficultyAllowed(ev, difficulty))
      continue;
    if (ev.type == ScenarioEventType::portal) {
      pushCrit(ev.id);
    } else if (ev.type == ScenarioEventType::dialogue &&
               ev.conditions.dependentCharacter &&
               toLower(*ev.conditions.dependentCharacter) == playerLow &&
               ev.conditions.dependentCharacterStatus &&
               toLower(*ev.conditions.dependentCharacterStatus) == "exited_from_battle") {
      // Completing any Incomplete dependency prevents this exit-gate defeat!
      for (std::uint32_t inc : ev.incompleteIds)
        pushCrit(inc);
    }
  }
  while (!q.empty()) {
    const std::uint32_t cur = q.front();
    q.pop();
    const auto it = byId.find(cur);
    if (it == byId.end())
      continue;
    const auto *ev = it->second;
    for (std::uint32_t dep : ev->completeIds)
      pushCrit(dep);
    if (ev->conditions.dependentCharacter && !ev->conditions.dependentCharacter->empty()) {
      const std::string ch = toLower(*ev->conditions.dependentCharacter);
      if (ch != playerLow) {
        if (const auto dit = deploysByChar.find(ch); dit != deploysByChar.end()) {
          for (std::uint32_t did : dit->second)
            pushCrit(did);
        }
      }
    }
    if (ev->conditions.dependentArtefact && *ev->conditions.dependentArtefact > 0) {
      if (const auto ait = deploysByArt.find(*ev->conditions.dependentArtefact);
          ait != deploysByArt.end()) {
        for (std::uint32_t aid : ait->second)
          pushCrit(aid);
      }
    }
  }
  return critical;
}

struct RegionRunResult {
  RegionSpec spec;
  std::string regionName;
  bool victory = false;
  bool defeat = false;
  bool checkpointOk = false;
  std::uint32_t ticks = 0;
  std::size_t eventsDone = 0;
  std::size_t eventsTotal = 0;
  std::size_t doorsOpened = 0;
  std::size_t enemiesKilled = 0;
  std::size_t castsIssued = 0;
  std::size_t movesIssued = 0;
  double wallMs = 0.0;
  std::string failureReason;
};

RegionRunResult runLiveCompletionBot(const fs::path &installRoot,
                                     const RegionSpec &spec,
                                     std::uint32_t maxTicks,
                                     bool verbose,
                                     std::optional<std::int32_t> difficultyOverride = std::nullopt) {
  const auto wallStart = std::chrono::steady_clock::now();
  RegionRunResult res;
  res.spec = spec;

  const bool isTutorial = (spec.realm == "Celtic" && spec.regionId == 9);
  enc::InstalledMissionLoadOptions opts;
  opts.realm = spec.realm;
  opts.regionId = spec.regionId;
  opts.difficulty = difficultyOverride.value_or(isTutorial ? 0 : 1);
  opts.seed = 17u + static_cast<unsigned>(spec.regionId);
  opts.regionSeed = 17u + static_cast<unsigned>(spec.regionId);
  opts.autoCompleteDialogue = false;
  opts.startEnemyWizardDormant = true; // Authentic campaign entry: scripts deploy rivals on schedule
  opts.stitchFullRegion = true;
  opts.loadCampaignWizardProfiles = true;
  opts.poolCapacity = 96u;
  if (isTutorial) {
    opts.startingMana = 50u;
    opts.playerMaxHealth = 200u;
    opts.playerControlLimit = 15u;
    opts.talismans = std::array<unsigned, 3>{1u, 1u, 1u};
    opts.grantIngredients = {1u, 3u, 4u};
    opts.extraSpells = {71u};
    std::array<int, 63> slots{};
    slots.fill(-1);
    slots[0] = 3;  // Brownie (1)
    slots[21] = 1; // Fireball (71)
    slots[42] = 4; // Zombie (14)
    opts.playerTalismanAssignments = slots;
  } else {
    // Prepared campaign player loadout scaled authentically by realm progression
    // (Celtic -> Greek -> Medieval) so Cornelius has realm-appropriate MaxMana/HP
    // and mid/late-campaign spells without modifying any sim/damage rules.
    if (spec.realm == "Celtic") {
      opts.startingMana = 350u;
      opts.playerMaxHealth = 650u;
      opts.playerControlLimit = 24u;
    } else if (spec.realm == "Greek") {
      opts.startingMana = 550u;
      opts.playerMaxHealth = 900u;
      opts.playerControlLimit = 28u;
    } else {
      opts.startingMana = 700u;
      opts.playerMaxHealth = 1000u;
      opts.playerControlLimit = 32u;
    }
    opts.extraSpells = {1u,  4u,  5u,  6u,  18u, 20u, 34u, 41u, 55u,
                        71u, 72u, 73u, 74u, 80u, 84u, 87u, 88u, 89u};
  }

  auto loaded = enc::loadInstalledCampaignMission(installRoot, opts);
  res.regionName = loaded.regionName;
  res.eventsTotal = loaded.script.events.size();

  auto session = enc::CampaignMissionSession::create(
      loaded.profile, opts.seed,
      game::ScenarioRunner(loaded.script, loaded.areas, loaded.diplomacy, loaded.runnerConfig),
      loaded.missionConfig);

  const auto criticalEvents =
      computePortalCriticalEvents(loaded.script, opts.difficulty, loaded.missionConfig.playerName);
  const auto &events = loaded.script.events;
  const std::string playerLower = toLower(loaded.missionConfig.playerName);
  const auto dims = session.continuation().world.dimensions;

  // Pre-compute characters whose DEAD_IN_BATTLE feeds a PORTAL event (safe to kill even if KeyCharacter).
  std::set<std::string> deadRequiredForPortal;
  for (const auto &ev : events) {
    if (!ev.valid || !isDifficultyAllowed(ev, opts.difficulty))
      continue;
    if (criticalEvents.count(ev.id) == 0u)
      continue;
    if (ev.conditions.dependentCharacter && ev.conditions.dependentCharacterStatus) {
      const std::string st = toLower(*ev.conditions.dependentCharacterStatus);
      if (st == "dead_in_battle" || st == "not_alive_in_battle" || st == "dead")
        deadRequiredForPortal.insert(toLower(*ev.conditions.dependentCharacter));
    }
  }

  auto completeDepsReady = [&](const ScenarioEvent &ev) -> bool {
    if (!ev.completeIds.empty()) {
      const bool reqAll = ev.allComplete.value_or(false);
      if (reqAll) {
        for (std::uint32_t d : ev.completeIds) {
          if (d != 0u && !session.runner().isCompleted(d))
            return false;
        }
      } else {
        bool any = false;
        for (std::uint32_t d : ev.completeIds) {
          if (d != 0u && session.runner().isCompleted(d)) {
            any = true;
            break;
          }
        }
        if (!any)
          return false;
      }
    }
    if (!ev.incompleteIds.empty()) {
      const bool reqAll = ev.allIncomplete.value_or(false);
      if (reqAll) {
        for (std::uint32_t d : ev.incompleteIds) {
          if (d != 0u && session.runner().isCompleted(d))
            return false;
        }
      } else {
        bool anyInc = false;
        for (std::uint32_t d : ev.incompleteIds) {
          if (d != 0u && !session.runner().isCompleted(d)) {
            anyInc = true;
            break;
          }
        }
        if (!anyInc)
          return false;
      }
    }
    return true;
  };

  // Exact Chaos.exe 0x0056c7a0 exit-gate defeat detection (don't exit portal early!).
  auto isExitGatePending = [&]() -> bool {
    auto view = session.buildWorldView();
    for (auto &a : view.actors) {
      if (iequals(a.name, playerLower))
        a.status = game::ScenarioCharacterStatus::exitedFromBattle;
    }
    auto runnerCopy = session.runner();
    const auto gate = runnerCopy.evaluatePlayerExitGate(view, loaded.missionConfig.playerName);
    return !gate.canExit;
  };

  auto hasPendingAliveDialogue = [&](const std::string &name) -> bool {
    const std::string low = toLower(name);
    for (const auto &ev : events) {
      if (!ev.valid || !isDifficultyAllowed(ev, opts.difficulty) || session.runner().isCompleted(ev.id))
        continue;
      if (ev.type != ScenarioEventType::dialogue)
        continue;
      if (ev.dialogue.speakingCharacter && toLower(*ev.dialogue.speakingCharacter) == low)
        return true;
    }
    return false;
  };

  auto playerHandle = [&]() -> game::Handle {
    const auto &c = session.continuation();
    return {0u, c.generations.empty() ? 1u : c.generations[0]};
  };

  auto tryCast = [&](unsigned spell, std::optional<game::Handle> target,
                     std::optional<game::Point> cell) -> bool {
    const auto &c = session.continuation();
    if (c.native.wizards && !c.native.wizards->controllers.empty() &&
        c.native.wizards->controllers[0].pendingCast.has_value()) {
      return false; // Never overwrite/waste mana while a spell windup is already active!
    }
    try {
      game::CreatureIntent intent{playerHandle(), game::CreatureOrderKind::cast,
                                  cell.value_or(game::Point{}), target};
      intent.spell = spell;
      session.command(intent);
      ++res.castsIssued;
      return true;
    } catch (const std::exception &ex) {
      if (verbose && res.ticks % 200u == 1u)
        std::cout << "    [cast fail sp=" << spell << "] " << ex.what() << "\n";
      return false;
    }
  };

  auto tryMove = [&](unsigned slot, cs::model::Cell dest) -> bool {
    const auto &c = session.continuation();
    if (slot >= c.world.creatures.size() || !isLiving(c.world.creatures[slot]))
      return false;
    try {
      game::Handle h{slot, slot < c.generations.size() ? c.generations[slot] : 1u};
      game::CreatureIntent intent{h, game::CreatureOrderKind::move,
                                  game::Point{dest.x, dest.y, dest.z}, std::nullopt};
      session.command(intent);
      if (slot == 0u)
        ++res.movesIssued;
      return true;
    } catch (const std::exception &ex) {
      if (verbose && slot == 0u && res.ticks % 200u == 1u)
        std::cout << "    [move fail dest=(" << dest.x << "," << dest.y << "," << dest.z << ")] " << ex.what() << "\n";
      return false;
    }
  };

  auto tryTarget = [&](unsigned slot, unsigned targetSlot) -> bool {
    const auto &c = session.continuation();
    if (slot >= c.world.creatures.size() || targetSlot >= c.world.creatures.size())
      return false;
    if (!isLiving(c.world.creatures[slot]) || !isLiving(c.world.creatures[targetSlot]))
      return false;
    try {
      game::Handle h{slot, slot < c.generations.size() ? c.generations[slot] : 1u};
      game::Handle th{targetSlot, targetSlot < c.generations.size() ? c.generations[targetSlot] : 1u};
      game::CreatureIntent intent{h, game::CreatureOrderKind::attack, {}, th};
      session.command(intent);
      return true;
    } catch (const std::exception &) {
      return false;
    }
  };

  // Pick a walkable intermediate teleport step toward dest (within spell 55 range 12)
  // when 3D walking stalls (e.g. across water, chasms, or steep cliffs).
  auto tryTeleportToward = [&](cs::model::Cell dest) -> bool {
    const auto &c = session.continuation();
    const auto wiz = c.world.creatures[0];
    if (!c.native.wizards || c.native.wizards->controllers.empty())
      return false;
    const unsigned mana = c.native.wizards->admission.resource[0] >> 8;
    if (!c.native.wizards->controllers[0].learned[55u] || mana < 55u)
      return false;
    const auto cur = wiz.ai.position;
    int dx = dest.x - cur.x;
    int dy = dest.y - cur.y;
    if (dims.x > 0) {
      if (dx > dims.x / 2) dx -= dims.x;
      else if (dx < -dims.x / 2) dx += dims.x;
    }
    if (dims.y > 0) {
      if (dy > dims.y / 2) dy -= dims.y;
      else if (dy < -dims.y / 2) dy += dims.y;
    }
    const double len = std::hypot(double(dx), double(dy));
    if (len < 2.0)
      return false;
    // Require at least 3 walkable neighbor cells so Teleport never lands Cornelius
    // on an isolated 1-tile roof, pillar, or altar top!
    auto contCopy = c;
    cs::NativeCreatureGeometry geom(contCopy, session.profile().native);
    auto hasWalkableExits = [&](cs::model::Cell pt) -> bool {
      int exits = 0;
      for (int oy = -1; oy <= 1; ++oy) {
        for (int ox = -1; ox <= 1; ++ox) {
          if (ox == 0 && oy == 0)
            continue;
          const int nx = ((pt.x + ox) % dims.x + dims.x) % dims.x;
          const int ny = ((pt.y + oy) % dims.y + dims.y) % dims.y;
          for (int oz = -1; oz <= 1; ++oz) {
            const int nz = pt.z + oz;
            if (nz < 1 || nz >= dims.z - 1)
              continue;
            const cs::model::Cell nb{nx, ny, nz};
            if (geom.legal(wiz, nb) && geom.ground(wiz, nb)) {
              ++exits;
              break;
            }
          }
        }
      }
      return exits >= 3;
    };
    // Try step lengths from min(10, len) down to 4
    for (double stepLen : {std::min(10.0, len), std::min(7.0, len), std::min(4.0, len)}) {
      const int tx = ((cur.x + int(std::lround(double(dx) * stepLen / len))) % dims.x + dims.x) % dims.x;
      const int ty = ((cur.y + int(std::lround(double(dy) * stepLen / len))) % dims.y + dims.y) % dims.y;
      const int tz = (stepLen >= len - 1.5) ? dest.z : cur.z;
      if (auto stand = findLegalStandNearCell(session, 0u, {tx, ty, tz}, 3, false)) {
        if (dist3D(*stand, dest, dims) < dist3D(cur, dest, dims) && hasWalkableExits(*stand)) {
          if (tryCast(55u, std::nullopt, game::Point{stand->x, stand->y, stand->z}))
            return true;
        }
      }
    }
    return false;
  };

  auto tryOpenNearbyDoors = [&]() {
    const auto &c = session.continuation();
    const auto wizPos = c.world.creatures[0].ai.position;
    for (const auto &door : session.doors().doors()) {
      if (door.state != game::DoorState::closed)
        continue;
      if (door.lockMode == game::DoorLockMode::scriptSealed)
        continue;
      if (door.lockMode == game::DoorLockMode::keyObject && door.requiredObjectNum &&
          !session.actorHasDoorKey(0u, *door.requiredObjectNum)) {
        continue;
      }
      const cs::model::Cell center{
          (door.minCorner.x + door.maxCorner.x) / 2,
          (door.minCorner.y + door.maxCorner.y) / 2,
          door.minCorner.z};
      if (chebDistXY(wizPos, center, dims) <= 3 && std::abs(wizPos.z - center.z) <= 3) {
        const auto ir = session.interactDoor(door.id, 0u);
        if (ir == game::DoorInteractionResult::opened ||
            ir == game::DoorInteractionResult::unlockedAndOpened)
          ++res.doorsOpened;
      }
    }
  };

  std::set<std::uint32_t> visitedTriggerEvents;
  std::set<std::uint32_t> openedDoorIds;
  std::set<std::size_t> blacklistedPoPs;
  std::set<std::size_t> blacklistedSprites;
  cs::model::Cell lastWizPos = session.continuation().world.creatures[0].ai.position;
  std::uint32_t stagnantMoveTicks = 0u;
  std::uint32_t lastGoalMoveTick = 0u;
  std::uint32_t lastCombatCastTick = 0u;
  std::uint32_t lastSummonTick = 0u;
  std::uint32_t lastTeleportTick = 0u;
  std::uint32_t lastIronSkinTick = 0u;
  std::uint32_t lastCureTick = 0u;
  std::uint32_t lastOrnithopterTick = 0u;
  std::uint32_t portalBypassUntilTick = 0u;
  std::uint32_t portalStallTicks = 0u;
  int bestPortalDist = INT32_MAX;
  std::uint32_t lastGoalId = 0u;
  std::uint32_t goalStallTicks = 0u;
  int bestGoalDist = INT32_MAX;
  bool rechargingMana = false;
  std::uint32_t rechargeStartTick = 0u;
  std::uint32_t rechargePoPIdx = UINT32_MAX;
  std::uint32_t rechargePoPWalkTicks = 0u;
  std::uint32_t rechargeSpriteIdx = UINT32_MAX;
  std::uint32_t rechargeSpriteWalkTicks = 0u;
  bool didCheckpoint = false;
  std::set<unsigned> prevLivingHostiles;
  auto countLivingHostiles = [&]() {
    const auto &c = session.continuation();
    std::set<unsigned> s;
    for (unsigned i = 1u; i < c.world.creatures.size(); ++i) {
      const auto &a = c.world.creatures[i];
      if (!isLiving(a) || a.ai.type == 27u)
        continue;
      if (a.ai.owner != 0 && c.world.relation[0][unsigned(std::clamp(a.ai.owner, 0, 7))] == 0)
        s.insert(i);
    }
    return s;
  };
  prevLivingHostiles = countLivingHostiles();

  for (std::uint32_t tick = 1u; tick <= maxTicks; ++tick) {
    res.ticks = tick;

    // 1. Handle paused dialogues (including Tutorial Island tutorialCommand gates!)
    if (session.pausedForDialogue()) {
      if (const auto dlg = session.pendingDialogue()) {
        if (!dlg->action.tutorialCommand.empty()) {
          const std::string tcmd = dlg->action.tutorialCommand;
          // Execute authentic action when TutorialCommand gates on SPELL_SELECT/SPELL_CAST/etc.
          session.recordTutorialCommand(tcmd);
          std::optional<std::int32_t> spArg;
          std::optional<std::int32_t> crArg;
          for (const auto &ev : events) {
            if (ev.id == dlg->eventId) {
              spArg = ev.conditions.tutorialSpell;
              crArg = ev.conditions.tutorialSelected;
              break;
            }
          }
          if (spArg)
            session.setSelectedTutorialSpell(*spArg);
          if (crArg)
            session.setSelectedCreatureType(*crArg);
          (void)session.dispatchInterfaceCommand(tcmd, spArg, crArg);
        }
        if (session.pausedForDialogue())
          (void)session.acknowledgeDialogueAndChain(dlg->eventId, false);
      }
    }

    // Check any ready incomplete event gated on InterfaceCommand / TutorialCommand
    for (const auto &ev : events) {
      if (!ev.valid || !isDifficultyAllowed(ev, opts.difficulty) || session.runner().isCompleted(ev.id))
        continue;
      if (!completeDepsReady(ev))
        continue;
      if (ev.conditions.interfaceCommand && !ev.conditions.interfaceCommand->empty()) {
        if (ev.conditions.tutorialSpell)
          session.setSelectedTutorialSpell(*ev.conditions.tutorialSpell);
        if (ev.conditions.creatureSelected)
          session.setSelectedCreatureType(*ev.conditions.creatureSelected);
        (void)session.dispatchInterfaceCommand(
            *ev.conditions.interfaceCommand, ev.conditions.tutorialSpell,
            ev.conditions.creatureSelected);
      }
      if (ev.conditions.tutorialCommand && !ev.conditions.tutorialCommand->empty()) {
        session.recordTutorialCommand(*ev.conditions.tutorialCommand);
        (void)session.dispatchInterfaceCommand(
            *ev.conditions.tutorialCommand, ev.conditions.tutorialSpell,
            ev.conditions.tutorialSelected);
      }
    }

    // 2. Mid-mission cold checkpoint save/reload round-trip at tick 200!
    if (!didCheckpoint && tick == 200u && session.outcome() == enc::MissionOutcome::inProgress) {
      didCheckpoint = true;
      const std::string beforeDigest = missionStateDigest(session);
      const auto bytes = session.exportCheckpointBytes();
      auto restored = enc::CampaignMissionSession::fromCheckpointBytes(
          loaded.profile,
          game::ScenarioRunner(loaded.script, loaded.areas, loaded.diplomacy, loaded.runnerConfig),
          bytes);
      const std::string afterDigest = missionStateDigest(restored);
      if (beforeDigest != afterDigest) {
        res.failureReason = "Mid-mission checkpoint digest mismatch at tick 200:\n  before=" +
                            beforeDigest + "\n  after =" + afterDigest;
        break;
      }
      res.checkpointOk = true;
      session = std::move(restored);
    }

    // 3. Step simulation 1 tick
    const auto rep = session.step();
    if (session.outcome() == enc::MissionOutcome::victory) {
      res.victory = true;
      break;
    }
    if (session.outcome() == enc::MissionOutcome::defeat) {
      res.defeat = true;
      res.failureReason = "Mission defeat at tick " + std::to_string(tick) + ": " +
                          session.defeatReason();
      break;
    }

    // Track enemy kills
    const auto curHostiles = countLivingHostiles();
    for (unsigned s : prevLivingHostiles) {
      if (curHostiles.count(s) == 0u)
        ++res.enemiesKilled;
    }
    prevLivingHostiles = curHostiles;

    if (session.continuation().world.creatures.empty() ||
        !isLiving(session.continuation().world.creatures[0]))
      continue;
    const auto wizPos = session.continuation().world.creatures[0].ai.position;
    if (wizPos == lastWizPos)
      ++stagnantMoveTicks;
    else
      stagnantMoveTicks = 0u;
    lastWizPos = wizPos;

    tryOpenNearbyDoors();

    // Only issue high-level bot decisions every 4 ticks to keep pathfinding/combat crisp & fast.
    if (tick % 4u != 1u)
      continue;

    auto curManaFn = [&]() -> unsigned {
      const auto &sc = session.continuation();
      return (sc.native.wizards && !sc.native.wizards->admission.resource.empty())
                 ? (sc.native.wizards->admission.resource[0] >> 8)
                 : 0u;
    };
    auto maxManaFn = [&]() -> unsigned {
      const auto &sc = session.continuation();
      return (sc.native.wizards && !sc.native.wizards->controllers.empty())
                 ? sc.native.wizards->controllers[0].maximumMana
                 : 100u;
    };
    auto spellCost = [&](unsigned sp) -> unsigned {
      const auto &sc = session.continuation();
      if (sc.native.wizards && sp < sc.native.wizards->admission.spells.size())
        return sc.native.wizards->admission.spells[sp].cost;
      return 999u;
    };

    // 4. Survival & Economy (re-fetching session.continuation() after every mutating command!):
    //    (a) Consume inventory Mana Sprites (kind 19) & Food (kind 0..6) authentically!
    {
      const auto wizCopy = session.continuation().world.creatures[0];
      const unsigned cm = curManaFn();
      const unsigned mm = maxManaFn();
      for (unsigned idx = 0u; idx < wizCopy.inventory.size(); ++idx) {
        const auto &item = wizCopy.inventory[idx];
        if (!item.available || item.count == 0u)
          continue;
        if (item.kind == 19u && cm + 15u <= mm) {
          (void)session.activateInventoryArtifact(0u, idx);
          break;
        }
        if (item.kind <= 6u && wizCopy.ai.health * 10u < wizCopy.ai.maximumHealth * 7u) {
          (void)session.activateInventoryArtifact(0u, idx);
          break;
        }
      }
    }

    //    (b) Nearest hostile check (for Iron Skin, combat override, kiting)
    unsigned nearestHostile = UINT32_MAX;
    int nearestHostileDist = INT32_MAX;
    {
      const auto &sc = session.continuation();
      for (unsigned h : curHostiles) {
        if (h >= sc.world.creatures.size() || !isLiving(sc.world.creatures[h]))
          continue;
        const int hd = chebDistXY(wizPos, sc.world.creatures[h].ai.position, dims);
        if (hd < nearestHostileDist) {
          nearestHostileDist = hd;
          nearestHostile = h;
        }
      }
    }

    //    (c) Self-heal Cornelius whenever down >= 100 HP (Cure heals 100 HP!), Iron Skin near enemies,
    //        and heal/protect injured allied KeyCharacters (Lancelot, Ariadne, Lucan, Twigkindle, etc.)
    {
      const auto wizCopy = session.continuation().world.creatures[0];
      if (!isTutorial && curManaFn() >= 15u &&
          wizCopy.ai.health + 100u <= wizCopy.ai.maximumHealth && tick >= lastCureTick + 10u) {
        if (tryCast(41u, playerHandle(), std::nullopt))
          lastCureTick = tick;
      }
    }
    if (!isTutorial && curManaFn() >= 110u && nearestHostileDist <= 14 &&
        (lastIronSkinTick == 0u || tick >= lastIronSkinTick + 500u)) {
      if (tryCast(74u, playerHandle(), std::nullopt))
        lastIronSkinTick = tick; // Iron Skin (~600-tick duration!)
    }
    unsigned urgentAllyToHeal = UINT32_MAX;
    if (!isTutorial && curManaFn() >= 20u) {
      std::optional<game::Handle> healTarget;
      {
        const auto &sc = session.continuation();
        for (const auto &act : session.actors()) {
          if (act.slot == 0u || act.exited || !act.keyCharacter ||
              act.slot >= sc.world.creatures.size())
            continue;
          const auto &a = sc.world.creatures[act.slot];
          if (!isLiving(a))
            continue;
          const bool allied =
              (a.ai.owner == 0) ||
              (a.ai.owner >= 0 && a.ai.owner < 8 && sc.world.relation[0][unsigned(a.ai.owner)] != 0);
          if (!allied)
            continue;
          const int ad = chebDistXY(wizPos, a.ai.position, dims);
          if (a.ai.health * 10u < a.ai.maximumHealth * 85u / 10u && ad <= 10 &&
              tick >= lastCureTick + 10u) {
            healTarget = game::Handle{
                act.slot, act.slot < sc.generations.size() ? sc.generations[act.slot] : 1u};
            break;
          }
          if (a.ai.health * 10u < a.ai.maximumHealth * 75u / 10u && ad > 10) {
            urgentAllyToHeal = act.slot;
          }
        }
      }
      if (healTarget) {
        if (tryCast(41u, *healTarget, std::nullopt))
          lastCureTick = tick;
      }
    }

    //    (d) Maintain player summons: park up to 3 cheap Brownies (cost 7) on nearby Places of Power
    //        for continuous mana generation, and keep up to 3 Phoenixes (cost 18) fighting!
    std::vector<unsigned> playerSummons;
    {
      const auto &sc = session.continuation();
      for (unsigned s = 1u; s < sc.world.creatures.size(); ++s) {
        const auto &a = sc.world.creatures[s];
        if (isLiving(a) && a.ai.owner == 0 && a.ai.type != 27u)
          playerSummons.push_back(s);
      }
    }
    std::set<unsigned> popHolderSlots;
    if (loaded.profile.mps && !loaded.profile.mps->powerPoints.empty() && !playerSummons.empty()) {
      const std::size_t wantHolders =
          std::min<std::size_t>(isTutorial ? 1u : 3u, loaded.profile.mps->powerPoints.size());
      std::vector<std::pair<int, cs::model::Cell>> sortedPoPs;
      for (std::size_t pi = 0; pi < loaded.profile.mps->powerPoints.size(); ++pi) {
        if (blacklistedPoPs.count(pi))
          continue;
        const auto &pp = loaded.profile.mps->powerPoints[pi];
        sortedPoPs.push_back({dist3D(wizPos, pp, dims), pp});
      }
      std::sort(sortedPoPs.begin(), sortedPoPs.end(),
                [](const auto &a, const auto &b) { return a.first < b.first; });
      for (std::size_t hi = 0; hi < wantHolders && hi < sortedPoPs.size(); ++hi) {
        const auto pp = sortedPoPs[hi].second;
        if (sortedPoPs[hi].first > 80)
          continue;
        unsigned bestSlot = UINT32_MAX;
        int bestScore = INT32_MAX;
        bool needMove = false;
        const bool preferFlyerForPoP = (!isTutorial && curManaFn() < 45u && stagnantMoveTicks >= 16u);
        {
          const auto &sc = session.continuation();
          for (unsigned s : playerSummons) {
            if (popHolderSlots.count(s) || s >= sc.world.creatures.size())
              continue;
            const auto &a = sc.world.creatures[s];
            const int typePenalty = preferFlyerForPoP ? (a.ai.type == 6u ? 0 : 25)
                                                      : (a.ai.type == 1u ? 0 : 18);
            const int score = dist3D(a.ai.position, pp, dims) + typePenalty;
            if (score < bestScore) {
              bestScore = score;
              bestSlot = s;
            }
          }
          if (bestSlot != UINT32_MAX && playerSummons.size() >= 2u) {
            const auto &holder = sc.world.creatures[bestSlot];
            needMove = (dist3D(holder.ai.position, pp, dims) > 1 && holder.ai.motion == 0);
          }
        }
        if (bestSlot != UINT32_MAX && playerSummons.size() >= 2u) {
          popHolderSlots.insert(bestSlot);
          if (needMove) {
            if (auto stand = findLegalStandNearCell(session, bestSlot, pp, 1, false))
              (void)tryMove(bestSlot, *stand);
          }
        }
      }
    }
    std::vector<unsigned> combatSummons;
    for (unsigned s : playerSummons) {
      if (popHolderSlots.count(s) == 0u)
        combatSummons.push_back(s);
    }

    if (verbose && tick == 1u) {
      std::cout << "  [costs] sp1=" << spellCost(1u) << " sp4=" << spellCost(4u)
                << " sp6=" << spellCost(6u) << " sp18=" << spellCost(18u)
                << " sp41=" << spellCost(41u) << " sp55=" << spellCost(55u)
                << " sp71=" << spellCost(71u) << " sp72=" << spellCost(72u)
                << " sp74=" << spellCost(74u) << " sp84=" << spellCost(84u)
                << " sp87=" << spellCost(87u) << " sp89=" << spellCost(89u) << "\n";
    }

    // Authentic mana-efficient summoning using real Spells.cfg costs:
    //  - 2 Brownies (sp1 = 7 mp) hold nearby Places of Power for passive mana regen.
    //  - Up to 3 Phoenixes (sp6 = 18 mp!) — flying, fire-immune, explosive — cost only
    //    54 mana total and fly straight over rivers, walls, and chasms!
    const std::size_t maxSummons = isTutorial ? 3u : 5u;
    if (playerSummons.size() < maxSummons && tick >= lastSummonTick + 28u) {
      const unsigned cm = curManaFn();
      unsigned summonSpell = 0u;
      if (isTutorial) {
        if (cm >= 15u)
          summonSpell = 1u;
      } else if (playerSummons.size() < 2u && cm >= spellCost(1u) + 20u) {
        summonSpell = 1u; // Cheap Brownie (7 mp) for PoPs
      } else if (combatSummons.size() < 3u && cm >= spellCost(6u) + 80u) {
        summonSpell = 6u; // Phoenix (18 mp flying killer!)
      }
      if (summonSpell != 0u) {
        if (auto spot = findLegalStandNearCell(session, 0u, wizPos, 3, false)) {
          if (tryCast(summonSpell, std::nullopt, game::Point{spot->x, spot->y, spot->z}))
            lastSummonTick = tick;
        }
      }
    }

    // Re-snapshot read-only continuation AFTER all Phase 4 mutations (ZERO dangling refs!)
    const unsigned curMana = curManaFn();
    const unsigned maxMana = maxManaFn();
    const auto &c = session.continuation();
    const auto wiz = c.world.creatures[0];

    // 5. Choose the highest-priority live 3D objective!
    enum class GoalKind { none, portal, moveCell, killActor, pickupObject, interactDoor, rechargePoP };
    GoalKind goalKind = GoalKind::none;
    cs::model::Cell goalCell = wizPos;
    unsigned goalActorSlot = UINT32_MAX;
    std::uint32_t goalDoorId = 0u;
    std::uint32_t goalEventId = 0u;
    bool goalNeedsCreature = false;

    const bool exitGateBlocked = isExitGatePending();

    // Priority A: Open exit portal (unless exit gate is pending OR sealed gates stalled us,
    // e.g. Medieval R1 Carbonek where Super Croc/Wraith must die to unlock bridge gates)!
    if (!exitGateBlocked && tick >= portalBypassUntilTick) {
      for (const auto &portal : session.portals()) {
        if (!portal.open)
          continue;
        if (auto stand = session.resolvePortalEntryStand(portal)) {
          const int pd = dist3D(wizPos, *stand, dims);
          if (pd < bestPortalDist) {
            bestPortalDist = pd;
            portalStallTicks = 0u;
          } else if (stagnantMoveTicks >= 12u) {
            portalStallTicks += 4u;
          }
          if (portalStallTicks >= 160u) {
            portalBypassUntilTick = tick + 240u;
            portalStallTicks = 0u;
            bestPortalDist = INT32_MAX;
            break;
          }
          goalKind = GoalKind::portal;
          goalCell = *stand;
          goalEventId = portal.eventId;
          break;
        }
      }
    }

    // Priority A2: Rush to heal/protect an injured allied KeyCharacter (e.g. Lancelot / Ariadne)!
    if (goalKind == GoalKind::none && urgentAllyToHeal < c.world.creatures.size()) {
      const auto allyPos = c.world.creatures[urgentAllyToHeal].ai.position;
      // If a hostile is attacking the ally, kill that hostile; otherwise move to heal the ally!
      unsigned threatToAlly = UINT32_MAX;
      int bestThreatDist = 12;
      for (unsigned h : curHostiles) {
        const int hd = chebDistXY(allyPos, c.world.creatures[h].ai.position, dims);
        if (hd < bestThreatDist) {
          bestThreatDist = hd;
          threatToAlly = h;
        }
      }
      if (threatToAlly != UINT32_MAX && chebDistXY(wizPos, allyPos, dims) <= 12) {
        goalKind = GoalKind::killActor;
        goalActorSlot = threatToAlly;
        goalCell = c.world.creatures[threatToAlly].ai.position;
      } else {
        goalKind = GoalKind::moveCell;
        goalCell = allyPos;
      }
    }

    std::optional<std::pair<unsigned, cs::model::Cell>> allyMoveOrder;

    // Helper: pick best objective from ready incomplete events (criticalEvents pass first, then all)
    if (goalKind == GoalKind::none) {
      for (int pass = 0; pass < 2 && goalKind == GoalKind::none; ++pass) {
        const bool criticalOnly = (pass == 0);
        for (const auto &ev : events) {
          if (!ev.valid || !isDifficultyAllowed(ev, opts.difficulty) ||
              session.runner().isCompleted(ev.id))
            continue;
          if (criticalOnly && criticalEvents.count(ev.id) == 0u)
            continue;
          if (!completeDepsReady(ev))
            continue;
          const auto &cond = ev.conditions;
          // Skip optional DeathActivate side-quests (e.g. Celtic R3 church altar sacrifice)
          if (!criticalOnly && cond.deathActivate.value_or(false))
            continue;

          // (i) Required artefact pickup (POSSESSED / ItemGained)
          std::optional<std::int32_t> wantArt;
          if (cond.dependentArtefact && *cond.dependentArtefact > 0) {
            const std::string artSt = toLower(
                cond.artefactStatus.value_or(cond.dependentArtefactStatus.value_or("")));
            if (artSt != "not" && session.gainedItems().count(*cond.dependentArtefact) == 0u)
              wantArt = *cond.dependentArtefact;
          } else if (cond.itemGained && *cond.itemGained > 0 &&
                     session.gainedItems().count(*cond.itemGained) == 0u) {
            wantArt = *cond.itemGained;
          }
          if (wantArt) {
            for (const auto &wo : c.native.worldObjects) {
              if (wo.active && static_cast<std::int32_t>(wo.objectType) == *wantArt) {
                goalKind = GoalKind::pickupObject;
                goalCell = wo.position;
                goalEventId = ev.id;
                break;
              }
            }
            if (goalKind != GoalKind::none)
              break;
            if (*wantArt >= 97 && *wantArt <= 117 && c.native.wizards) {
              for (const auto &item : c.native.wizards->strategic.items) {
                if (item.active && item.kind == cs::NativeMapItemKind::ingredient &&
                    static_cast<std::int32_t>(97u + item.itemId) == *wantArt) {
                  goalKind = GoalKind::pickupObject;
                  goalCell = item.position;
                  goalEventId = ev.id;
                  break;
                }
              }
            }
            if (goalKind != GoalKind::none)
              break;
            for (const auto &act : session.actors()) {
              if (act.owner == 0 || act.exited || act.slot >= c.world.creatures.size())
                continue;
              if (!isLiving(c.world.creatures[act.slot]))
                continue;
              if (std::find(act.artefacts.begin(), act.artefacts.end(), *wantArt) !=
                  act.artefacts.end()) {
                goalKind = GoalKind::killActor;
                goalActorSlot = act.slot;
                goalCell = c.world.creatures[act.slot].ai.position;
                goalEventId = ev.id;
                break;
              }
            }
            if (goalKind != GoalKind::none)
              break;
          }

          // (ii) Required kill (DependentCharacterStatus == DEAD_IN_BATTLE / DEAD)
          if (cond.dependentCharacter && !cond.dependentCharacter->empty() &&
              cond.dependentCharacterStatus && !cond.dependentCharacterStatus->empty()) {
            const std::string st = toLower(*cond.dependentCharacterStatus);
            if (!iequals(*cond.dependentCharacter, playerLower) &&
                (st == "dead_in_battle" || st == "not_alive_in_battle" ||
                 st == "dead_in_campaign" || st == "dead")) {
              if (const auto *act = session.findActor(*cond.dependentCharacter);
                  act && !act->exited && act->slot < c.world.creatures.size() &&
                  isLiving(c.world.creatures[act->slot])) {
                const bool hostile =
                    session.runner().diplomacy().areHostile(loaded.missionConfig.playerArmy, act->army);
                const bool allowKey =
                    !act->keyCharacter ||
                    (hostile && deadRequiredForPortal.count(toLower(act->name)) > 0u);
                if (hostile && allowKey) {
                  goalKind = GoalKind::killActor;
                  goalActorSlot = act->slot;
                  goalCell = c.world.creatures[act->slot].ai.position;
                  goalEventId = ev.id;
                  break;
                }
              }
            }
          }

          // (iii) Spatial trigger / dependent location (skip non-critical lethal spell traps)
          const bool isLethalTrap =
              (ev.type == ScenarioEventType::trap && ev.trap.trapSpell.has_value());
          if (!isLethalTrap && visitedTriggerEvents.count(ev.id) == 0u) {
            const std::optional<std::string> locOpt =
                (cond.triggerLocation && !cond.triggerLocation->empty())
                    ? cond.triggerLocation
                    : ((cond.dependentLocation && !cond.dependentLocation->empty() &&
                        !cond.notAtLocation.value_or(false))
                           ? cond.dependentLocation
                           : std::nullopt);
            if (locOpt) {
              const auto boxes = loaded.areas.findAreas(*locOpt);
              const bool excludesWizard =
                  (cond.excludeCreatureType && *cond.excludeCreatureType == 0) ||
                  (cond.triggerCreatureType && *cond.triggerCreatureType > 0);
              // If DependentCharacter is a player-owned named ally (e.g. Ariadne in Medieval R14),
              // issue an authentic move command for that ally to walk into the dependent box!
              unsigned namedAllySlot = UINT32_MAX;
              if (cond.dependentCharacter && !cond.dependentCharacter->empty() &&
                  !iequals(*cond.dependentCharacter, playerLower)) {
                if (const auto *act = session.findActor(*cond.dependentCharacter);
                    act && act->owner == 0 && !act->exited && act->slot < c.world.creatures.size() &&
                    isLiving(c.world.creatures[act->slot])) {
                  namedAllySlot = act->slot;
                }
              }
              for (const auto &box : boxes) {
                if (auto stand = findStandInBox(session, namedAllySlot != UINT32_MAX ? namedAllySlot : 0u,
                                                box, false)) {
                  if (namedAllySlot != UINT32_MAX)
                    allyMoveOrder = {namedAllySlot, *stand};
                  goalKind = GoalKind::moveCell;
                  goalCell = *stand;
                  goalEventId = ev.id;
                  goalNeedsCreature = excludesWizard;
                  break;
                }
              }
              if (goalKind != GoalKind::none)
                break;
            }
          }

          // (iv) Approach named character for RangeCharacter / CharacterDiscovered
          std::optional<std::string> nearChar;
          if (cond.rangeCharacter && !cond.rangeCharacter->empty() &&
              !iequals(*cond.rangeCharacter, playerLower)) {
            nearChar = cond.rangeCharacter;
          } else if (cond.rangeFromCharacter && !cond.rangeFromCharacter->empty() &&
                     !iequals(*cond.rangeFromCharacter, playerLower)) {
            nearChar = cond.rangeFromCharacter;
          } else if (cond.characterDiscovered && iequals(*cond.characterDiscovered, "true") &&
                     cond.dependentCharacter && !cond.dependentCharacter->empty() &&
                     !iequals(*cond.dependentCharacter, playerLower)) {
            nearChar = cond.dependentCharacter;
          }
          if (nearChar && !cond.outOfRange.value_or(false) &&
              visitedTriggerEvents.count(ev.id) == 0u) {
            if (const auto *act = session.findActor(*nearChar);
                act && !act->exited && act->slot < c.world.creatures.size() &&
                isLiving(c.world.creatures[act->slot])) {
              goalKind = GoalKind::moveCell;
              goalCell = c.world.creatures[act->slot].ai.position;
              goalEventId = ev.id;
              break;
            }
          }
        }
      }
    }

    // Priority B: If no specific event objective is pending, fight active hostile rival wizard
    if (goalKind == GoalKind::none) {
      int bestDist = INT32_MAX;
      for (const auto &act : session.actors()) {
        if (act.owner == 0 || act.exited || act.slot >= c.world.creatures.size())
          continue;
        if (!session.runner().diplomacy().areHostile(loaded.missionConfig.playerArmy, act.army))
          continue;
        const auto &a = c.world.creatures[act.slot];
        if (!isLiving(a))
          continue;
        if (act.keyCharacter && deadRequiredForPortal.count(toLower(act.name)) == 0u)
          continue;
        if (hasPendingAliveDialogue(act.name) && tick < 600u)
          continue;
        const int d = dist3D(wizPos, a.ai.position, dims) - (act.isWizard ? 40 : 0);
        if (d < bestDist) {
          bestDist = d;
          goalKind = GoalKind::killActor;
          goalActorSlot = act.slot;
          goalCell = a.ai.position;
        }
      }
    }

    // Priority C: Open closed doors when no goal OR when walking toward our goal is stalled!
    const bool needDoorDiversion =
        (goalKind == GoalKind::none) ||
        (goalKind != GoalKind::interactDoor && (stagnantMoveTicks >= 20u || goalStallTicks >= 60u));
    if (needDoorDiversion) {
      int bestDoorDist = INT32_MAX;
      GoalKind doorGoal = GoalKind::none;
      cs::model::Cell doorCell{};
      std::uint32_t doorId = 0u;
      for (const auto &door : session.doors().doors()) {
        if (door.state != game::DoorState::closed || openedDoorIds.count(door.id))
          continue;
        if (door.lockMode == game::DoorLockMode::scriptSealed)
          continue;
        if (door.lockMode == game::DoorLockMode::keyObject && door.requiredObjectNum) {
          if (!session.actorHasDoorKey(0u, *door.requiredObjectNum)) {
            for (const auto &wo : c.native.worldObjects) {
              if (wo.active && static_cast<std::int32_t>(wo.objectType) == *door.requiredObjectNum) {
                const int kd = dist3D(wizPos, wo.position, dims);
                if (kd < bestDoorDist) {
                  bestDoorDist = kd;
                  doorGoal = GoalKind::pickupObject;
                  doorCell = wo.position;
                  doorId = 0u;
                }
              }
            }
            continue;
          }
        }
        if (auto stand = session.resolveDoorInteractionStand(door, wizPos)) {
          const int dd = dist3D(wizPos, *stand, dims);
          if (dd < bestDoorDist && (goalKind == GoalKind::none || dd <= 22)) {
            bestDoorDist = dd;
            doorGoal = GoalKind::interactDoor;
            doorCell = *stand;
            doorId = door.id;
          }
        }
      }
      if (doorGoal != GoalKind::none) {
        goalKind = doorGoal;
        goalCell = doorCell;
        goalDoorId = doorId;
      }
    }

    // Priority D: Mana recharge hysteresis (with unreachable sprite AND PoP blacklisting!)
    const unsigned rechargeLow = isTutorial ? 10u : 25u;
    const unsigned rechargeHigh = isTutorial ? 36u : std::min<unsigned>(maxMana / 2u, 140u);
    if (!rechargingMana && curMana < rechargeLow) {
      rechargingMana = true;
      rechargeStartTick = tick;
      rechargePoPIdx = UINT32_MAX;
      rechargePoPWalkTicks = 0u;
      rechargeSpriteIdx = UINT32_MAX;
      rechargeSpriteWalkTicks = 0u;
    } else if (rechargingMana &&
               (curMana >= rechargeHigh || tick >= rechargeStartTick + 360u)) {
      rechargingMana = false;
    }
    const bool immediateThreatCanShoot = (nearestHostileDist <= 7 && curMana >= 10u);
    if (rechargingMana && goalKind != GoalKind::portal && !immediateThreatCanShoot) {
      int bestSpriteDist = 45;
      std::size_t bestSpriteIdx = SIZE_MAX;
      for (std::size_t wi = 0; wi < c.native.worldObjects.size(); ++wi) {
        if (blacklistedSprites.count(wi))
          continue;
        const auto &wo = c.native.worldObjects[wi];
        if (wo.active && wo.objectType == 19u) {
          const int sd = dist3D(wizPos, wo.position, dims);
          if (sd < bestSpriteDist) {
            bestSpriteDist = sd;
            bestSpriteIdx = wi;
          }
        }
      }
      if (bestSpriteIdx != SIZE_MAX) {
        if (rechargeSpriteIdx == static_cast<std::uint32_t>(bestSpriteIdx)) {
          rechargeSpriteWalkTicks += 4u;
        } else {
          rechargeSpriteIdx = static_cast<std::uint32_t>(bestSpriteIdx);
          rechargeSpriteWalkTicks = 0u;
        }
        if (rechargeSpriteWalkTicks >= 80u) {
          blacklistedSprites.insert(bestSpriteIdx);
          rechargeSpriteIdx = UINT32_MAX;
          rechargeSpriteWalkTicks = 0u;
        } else {
          goalKind = GoalKind::pickupObject;
          goalCell = c.native.worldObjects[bestSpriteIdx].position;
        }
      } else if (loaded.profile.mps && !loaded.profile.mps->powerPoints.empty()) {
        int bestPoPDist = INT32_MAX;
        std::size_t bestIdx = SIZE_MAX;
        for (std::size_t pi = 0; pi < loaded.profile.mps->powerPoints.size(); ++pi) {
          if (blacklistedPoPs.count(pi))
            continue;
          const int d = dist3D(wizPos, loaded.profile.mps->powerPoints[pi], dims);
          if (d < bestPoPDist) {
            bestPoPDist = d;
            bestIdx = pi;
          }
        }
        if (bestIdx != SIZE_MAX && bestPoPDist <= 120) {
          const auto pp = loaded.profile.mps->powerPoints[bestIdx];
          if (rechargePoPIdx == static_cast<std::uint32_t>(bestIdx)) {
            if (bestPoPDist > 1)
              rechargePoPWalkTicks += 4u;
            else
              rechargePoPWalkTicks = 0u;
          } else {
            rechargePoPIdx = static_cast<std::uint32_t>(bestIdx);
            rechargePoPWalkTicks = 0u;
          }
          if (rechargePoPWalkTicks >= 160u) {
            blacklistedPoPs.insert(bestIdx);
            rechargingMana = false;
          } else {
            goalKind = GoalKind::rechargePoP;
            goalCell = pp;
          }
        } else {
          rechargingMana = false;
        }
      } else {
        rechargingMana = false;
      }
    }

    // Track goal stall ONLY when we aren't actually making spatial progress toward goalCell!
    const int curGoalDist = dist3D(wizPos, goalCell, dims);
    if (goalEventId != 0u && goalEventId == lastGoalId) {
      if (curGoalDist < bestGoalDist) {
        bestGoalDist = curGoalDist;
        goalStallTicks = 0u;
      } else {
        goalStallTicks += 4u;
      }
    } else {
      lastGoalId = goalEventId;
      bestGoalDist = curGoalDist;
      goalStallTicks = 0u;
    }

    if (verbose && tick % 200u == 1u) {
      std::cout << "  [t=" << tick << "] wiz=(" << wizPos.x << "," << wizPos.y << "," << wizPos.z
                << ") hp=" << wiz.ai.health << "/" << wiz.ai.maximumHealth
                << " mp=" << curMana << "/" << maxMana
                << " beh=" << wiz.ai.behavior << " mot=" << wiz.ai.motion
                << " summons=" << playerSummons.size()
                << " goal=" << int(goalKind) << " evId=" << goalEventId
                << " cell=(" << goalCell.x << "," << goalCell.y << "," << goalCell.z << ")"
                << " tgtSlot=" << goalActorSlot
                << " casts=" << res.castsIssued << " moves=" << res.movesIssued;
      if (goalActorSlot < c.world.creatures.size()) {
        const auto &ta = c.world.creatures[goalActorSlot];
        std::cout << " tgtHp=" << ta.ai.health << "/" << ta.ai.maximumHealth
                  << " tgtPos=(" << ta.ai.position.x << "," << ta.ai.position.y << ","
                  << ta.ai.position.z << ")";
      }
      std::cout << "\n";
    }

    // 6. Execute chosen goal via authentic commands!
    if (allyMoveOrder) {
      const auto &sc = session.continuation();
      if (allyMoveOrder->first < sc.world.creatures.size() &&
          sc.world.creatures[allyMoveOrder->first].ai.motion == 0) {
        (void)tryMove(allyMoveOrder->first, allyMoveOrder->second);
      }
    }
    // Copy target & generation values BEFORE mutating session so zero dangling refs occur!
    if (goalKind == GoalKind::killActor && goalActorSlot < session.continuation().world.creatures.size()) {
      const auto tgt = session.continuation().world.creatures[goalActorSlot];
      const unsigned tgtGen = goalActorSlot < session.continuation().generations.size()
                                  ? session.continuation().generations[goalActorSlot]
                                  : 1u;
      const int d = chebDistXY(wizPos, tgt.ai.position, dims);
      // Direct combat summons to attack target!
      for (unsigned s : combatSummons)
        (void)tryTarget(s, goalActorSlot);
      if (combatSummons.empty()) {
        for (unsigned s : playerSummons)
          (void)tryTarget(s, goalActorSlot);
      }

      // Cast high-efficiency boss-killing spells:
      //  - Lightning (sp72 = 30 mp, 90 instant sky-bolt dmg -> ignores cliffs/walls!) at d <= 8
      //  - Super Fireball (sp89 = 10 mp!) ONLY when close in Z (|dz| <= 2) so it doesn't slam into cliffs!
      bool castOk = false;
      const int dz = std::abs(wizPos.z - tgt.ai.position.z);
      if (d <= 8 && tick >= lastCombatCastTick + 4u) {
        game::Handle th{goalActorSlot, tgtGen};
        if (!isTutorial && curMana >= spellCost(72u) + 15u && (dz > 2 || curMana >= 90u)) {
          castOk = tryCast(72u, th, std::nullopt); // Lightning (90 instant sky-bolt dmg!)
        }
        if (!castOk && !isTutorial && dz <= 2 && curMana >= spellCost(89u) + 15u)
          castOk = tryCast(89u, th, std::nullopt); // Super Fireball (10 mp!)
        if (!castOk && dz <= 2 && curMana >= spellCost(71u))
          castOk = tryCast(71u, th, std::nullopt); // Fireball (6 mp!)
        if (!castOk && !isTutorial && curMana >= spellCost(72u))
          castOk = tryCast(72u, th, std::nullopt); // Lightning fallback across cliffs!
        if (castOk)
          lastCombatCastTick = tick;
      }

      // Only defend against OTHER hostiles when they're right in melee (<= 3 tiles)!
      if (!castOk && nearestHostile != UINT32_MAX && nearestHostile != goalActorSlot &&
          nearestHostileDist <= 3 && curMana >= spellCost(89u) + 40u &&
          tick >= lastCombatCastTick + 12u) {
        const auto &sc = session.continuation();
        const unsigned ng =
            nearestHostile < sc.generations.size() ? sc.generations[nearestHostile] : 1u;
        game::Handle nh{nearestHostile, ng};
        if (tryCast(89u, nh, std::nullopt))
          lastCombatCastTick = tick;
      }

      // Kite away if a melee enemy is right in Cornelius's face!
      if (d <= 2 && tgt.ai.type != 0u && wiz.ai.health * 10u < wiz.ai.maximumHealth * 8u &&
          tick >= lastGoalMoveTick + 12u) {
        int dx = wizPos.x - tgt.ai.position.x;
        int dy = wizPos.y - tgt.ai.position.y;
        if (dx == 0 && dy == 0)
          dx = 1;
        const int kx = std::clamp(wizPos.x + (dx > 0 ? 4 : (dx < 0 ? -4 : 0)), 1, dims.x - 2);
        const int ky = std::clamp(wizPos.y + (dy > 0 ? 4 : (dy < 0 ? -4 : 0)), 1, dims.y - 2);
        if (auto kiteSpot = findLegalStandNearCell(session, 0u, {kx, ky, wizPos.z}, 3, false)) {
          (void)tryMove(0u, *kiteSpot);
          lastGoalMoveTick = tick;
        }
      } else {
        const bool alreadyWalkingToward =
            wiz.ai.motion != 0 && dist3D(wiz.destination, tgt.ai.position, dims) <= 5;
        if ((d > 7 || (d > 4 && !castOk && curMana >= 6u)) && !alreadyWalkingToward &&
            tick >= lastGoalMoveTick + 16u) {
          if (auto stand = findLegalStandNearCell(session, 0u, tgt.ai.position, 4, false))
            (void)tryMove(0u, *stand);
          lastGoalMoveTick = tick;
        }
      }
      if (d > 8 && stagnantMoveTicks >= 24u) {
        // Authentic mobility over rivers/fences/walls: Ornithopter (84, 30 mp, 900-tick flight!)
        // Reserve expensive Teleport (55, 50 mp) with 64-tick cooldown only if still stuck!
        if (!isTutorial && curMana >= spellCost(84u) + 40u &&
            (lastOrnithopterTick == 0u || tick >= lastOrnithopterTick + 800u)) {
          if (tryCast(84u, playerHandle(), std::nullopt)) {
            lastOrnithopterTick = tick;
            stagnantMoveTicks = 0u;
          }
        } else if (!isTutorial && curMana >= 150u && tick >= lastTeleportTick + 64u) {
          if (tryTeleportToward(tgt.ai.position)) {
            lastTeleportTick = tick;
            stagnantMoveTicks = 0u;
          }
        }
      }
    } else if (goalKind == GoalKind::portal || goalKind == GoalKind::moveCell ||
               goalKind == GoalKind::pickupObject || goalKind == GoalKind::interactDoor ||
               goalKind == GoalKind::rechargePoP) {
      const int d = dist3D(wizPos, goalCell, dims);

      // Self-defense: let combat summons engage nearby hostiles, only zap melee threats (<= 3 tiles)!
      if (nearestHostile != UINT32_MAX && nearestHostileDist <= 11) {
        for (unsigned s : combatSummons)
          (void)tryTarget(s, nearestHostile);
        if (nearestHostileDist <= 3 &&
            (isTutorial || curMana >= 140u || wiz.ai.health * 10u < wiz.ai.maximumHealth * 8u) &&
            curMana >= spellCost(71u) && tick >= lastCombatCastTick + 12u) {
          const auto &sc = session.continuation();
          const unsigned ng =
              nearestHostile < sc.generations.size() ? sc.generations[nearestHostile] : 1u;
          game::Handle th{nearestHostile, ng};
          if (tryCast(isTutorial ? 71u : 72u, th, std::nullopt))
            lastCombatCastTick = tick;
        }
      }

      if (goalKind == GoalKind::interactDoor && d <= 2) {
        const auto ir = session.interactDoor(goalDoorId, 0u);
        if (ir == game::DoorInteractionResult::opened ||
            ir == game::DoorInteractionResult::unlockedAndOpened) {
          ++res.doorsOpened;
          openedDoorIds.insert(goalDoorId);
        } else {
          openedDoorIds.insert(goalDoorId);
        }
      } else if (goalKind == GoalKind::rechargePoP && d <= 1) {
        // Already standing on/beside the Place of Power — wait cleanly for PoP pulse!
      } else if (goalKind == GoalKind::moveCell && d <= 1 && goalEventId != 0u) {
        if (goalNeedsCreature && !playerSummons.empty()) {
          (void)tryMove(playerSummons.front(), goalCell);
        }
        if (goalStallTicks >= 48u)
          visitedTriggerEvents.insert(goalEventId);
      } else {
        if (goalNeedsCreature && !playerSummons.empty()) {
          (void)tryMove(playerSummons.front(), goalCell);
        }
        // Clear any player summon sitting directly on/beside the open exit portal so Cornelius can step in!
        if (goalKind == GoalKind::portal) {
          for (unsigned s : playerSummons) {
            const auto &sc = session.continuation();
            if (s >= sc.world.creatures.size())
              continue;
            const auto sPos = sc.world.creatures[s].ai.position;
            if (chebDistXY(sPos, goalCell, dims) <= 1) {
              const int ox = ((goalCell.x + 3) % dims.x + dims.x) % dims.x;
              const int oy = ((goalCell.y + 3) % dims.y + dims.y) % dims.y;
              if (auto away = findLegalStandNearCell(session, s, {ox, oy, goalCell.z}, 3, false))
                (void)tryMove(s, *away);
            }
          }
        }
        const bool alreadyWalking =
            wiz.ai.motion != 0 && dist3D(wiz.destination, goalCell, dims) <= 2;
        if (!alreadyWalking && (tick >= lastGoalMoveTick + 16u || stagnantMoveTicks >= 12u)) {
          if (goalKind == GoalKind::portal) {
            // goalCell is ALREADY resolved by session.resolvePortalEntryStand(portal)!
            (void)tryMove(0u, goalCell);
          } else if (auto stand = findLegalStandNearCell(session, 0u, goalCell, 2, false))
            (void)tryMove(0u, *stand);
          else
            (void)tryMove(0u, goalCell);
          lastGoalMoveTick = tick;
        }
        if (stagnantMoveTicks >= 24u) {
          const bool criticalGoal = (goalKind == GoalKind::portal) ||
                                    (goalEventId != 0u && criticalEvents.count(goalEventId) > 0u);
          if (!isTutorial && curMana >= spellCost(84u) + 40u &&
              (lastOrnithopterTick == 0u || tick >= lastOrnithopterTick + 800u)) {
            if (tryCast(84u, playerHandle(), std::nullopt)) {
              lastOrnithopterTick = tick;
              stagnantMoveTicks = 0u;
            }
          } else if (!isTutorial && curMana >= (criticalGoal ? 110u : 180u) &&
                     tick >= lastTeleportTick + 64u) {
            if (tryTeleportToward(goalCell)) {
              lastTeleportTick = tick;
              stagnantMoveTicks = 0u;
            }
          }
        }
        if (goalKind == GoalKind::moveCell && goalStallTicks >= 160u && goalEventId != 0u) {
          visitedTriggerEvents.insert(goalEventId);
        }
      }
    }
  }

  res.eventsDone = session.runner().completedEventCount();
  res.wallMs = std::chrono::duration<double, std::milli>(
                   std::chrono::steady_clock::now() - wallStart)
                   .count();

  if (!res.victory && res.failureReason.empty()) {
    std::ostringstream oss;
    oss << "Did not reach victory within " << maxTicks << " ticks (ev=" << res.eventsDone << "/"
        << res.eventsTotal << ", portals=" << session.portals().size() << ", wiz=("
        << session.continuation().world.creatures[0].ai.position.x << ","
        << session.continuation().world.creatures[0].ai.position.y << ","
        << session.continuation().world.creatures[0].ai.position.z << "))";
    if (true) {
      oss << " pendingCritical=[";
      int shown = 0;
      for (const auto &ev : events) {
        if (!ev.valid || !isDifficultyAllowed(ev, opts.difficulty) ||
            session.runner().isCompleted(ev.id))
          continue;
        if (criticalEvents.count(ev.id) == 0u || !completeDepsReady(ev))
          continue;
        if (shown++ >= 6)
          break;
        oss << " E" << ev.id << "(" << scenarioEventTypeName(ev.type);
        if (ev.conditions.dependentCharacter)
          oss << " char=" << *ev.conditions.dependentCharacter << ":"
              << ev.conditions.dependentCharacterStatus.value_or("?");
        if (ev.conditions.triggerLocation)
          oss << " trig=" << *ev.conditions.triggerLocation;
        if (ev.conditions.dependentArtefact)
          oss << " art=" << *ev.conditions.dependentArtefact;
        if (ev.timeElapsed)
          oss << " time=" << *ev.timeElapsed;
        oss << ")";
      }
      oss << " ]";
    }
    res.failureReason = oss.str();
  }
  return res;
}

} // namespace

int main(int argc, char **argv) {
  if (argc < 2) {
    std::cerr << "Usage: " << argv[0]
              << " <game-install-root> [--realm Celtic|Greek|Medieval] [--region N] [--ticks N] [--verbose]\n";
    return 2;
  }
  const fs::path installRoot(argv[1]);
  std::string realmFilter;
  std::optional<std::int32_t> regionFilter;
  std::optional<std::int32_t> difficultyOverride;
  std::uint32_t maxTicks = 5000u;
  bool verbose = true;
  bool noCatch = false;
  bool smokeOnly = false;

  for (int i = 2; i < argc; ++i) {
    const std::string arg(argv[i]);
    if (arg == "--realm" && i + 1 < argc)
      realmFilter = argv[++i];
    else if (arg == "--region" && i + 1 < argc)
      regionFilter = std::stoi(argv[++i]);
    else if (arg == "--difficulty" && i + 1 < argc)
      difficultyOverride = std::clamp(std::stoi(argv[++i]), 0, 3);
    else if (arg == "--ticks" && i + 1 < argc)
      maxTicks = static_cast<std::uint32_t>(std::stoul(argv[++i]));
    else if (arg == "--quiet")
      verbose = false;
    else if (arg == "--verbose")
      verbose = true;
    else if (arg == "--no-catch")
      noCatch = true;
    else if (arg == "--smoke")
      smokeOnly = true;
  }
  if (noCatch) {
    std::set_terminate([]() {
      void *bt[48];
      const int n = backtrace(bt, 48);
      std::cerr << "\n=== TERMINATE BACKTRACE ===\n";
      backtrace_symbols_fd(bt, n, 2);
      std::_Exit(134);
    });
  }

  const auto all = all37Regions();
  std::vector<RegionSpec> specs;
  if (smokeOnly) {
    // Representative multi-realm zero-cheat 3D completion + checkpoint smoke covering
    // Celtic (incl. Tutorial Island), Greek (Styx flight + Sparta rescue + Knossos labyrinth),
    // and Medieval (Owain, Broceliande, Enchanted Garden, Bedegraine, Anglesey).
    const std::vector<std::pair<std::string, std::int32_t>> smokeList = {
        {"Celtic", 1},   {"Celtic", 2},   {"Celtic", 9},   {"Greek", 2},    {"Greek", 3},
        {"Greek", 6},    {"Greek", 9},    {"Greek", 11},   {"Greek", 12},   {"Medieval", 3},
        {"Medieval", 6}, {"Medieval", 7}, {"Medieval", 11}, {"Medieval", 15}};
    for (const auto &s : all) {
      for (const auto &m : smokeList) {
        if (s.realm == m.first && s.regionId == m.second)
          specs.push_back(s);
      }
    }
  } else {
    for (const auto &s : all) {
      if (!realmFilter.empty() && !iequals(s.realm, realmFilter))
        continue;
      if (regionFilter && s.regionId != *regionFilter)
        continue;
      specs.push_back(s);
    }
  }

  std::size_t passed = 0u;
  std::size_t failed = 0u;
  double totalMs = 0.0;
  for (const auto &s : specs) {
    auto runOne = [&]() {
      const auto r = runLiveCompletionBot(installRoot, s, maxTicks, verbose, difficultyOverride);
      totalMs += r.wallMs;
      if (r.victory) {
        ++passed;
        std::cout << "[VICTORY] " << std::left << std::setw(8) << s.realm << " R"
                  << std::setw(2) << s.regionId << " | " << std::setw(32)
                  << r.regionName.substr(0, 32)
                  << " | ticks=" << std::setw(5) << r.ticks
                  << " ev=" << std::setw(3) << r.eventsDone << "/" << std::setw(3) << r.eventsTotal
                  << " kills=" << std::setw(2) << r.enemiesKilled
                  << " doors=" << r.doorsOpened
                  << " casts=" << std::setw(3) << r.castsIssued
                  << " ckpt=" << (r.checkpointOk ? "OK" : "SKIP")
                  << " | " << std::fixed << std::setprecision(1) << r.wallMs << "ms\n";
      } else {
        ++failed;
        std::cout << "[STALLED] " << std::left << std::setw(8) << s.realm << " R"
                  << std::setw(2) << s.regionId << " | " << std::setw(32)
                  << r.regionName.substr(0, 32)
                  << " | " << r.failureReason << " (" << std::fixed << std::setprecision(1)
                  << r.wallMs << "ms)\n";
      }
    };
    if (noCatch) {
      runOne();
    } else {
      try {
        runOne();
      } catch (const std::exception &ex) {
        ++failed;
        std::cout << "[EXCEPT ] " << std::left << std::setw(8) << s.realm << " R"
                  << std::setw(2) << s.regionId << " | " << ex.what() << "\n";
      }
    }
  }

  std::cout << "\nLIVE 37-REGION COMPLETION BOT SUMMARY: victory=" << passed << "/"
            << specs.size() << " failed=" << failed << " totalMs=" << std::fixed
            << std::setprecision(1) << totalMs << "\n";
  return failed == 0u ? 0 : 1;
}
