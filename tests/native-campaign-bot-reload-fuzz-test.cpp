#include "../apps/command-session/native_geometry.hpp"
#include "../apps/native-encounter/campaign_mission.hpp"
#include "../apps/native-encounter/encounter.hpp"
#include "../apps/native-encounter/spell_catalog.hpp"
#include "../game/persistence/snapshot.hpp"
#include "../game/simulation/pe32_los_projectile.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

namespace cs = mnm::command_session;
namespace enc = mnm::encounter;
namespace game = mnm::game;

void require(bool ok, const std::string &msg) {
  if (!ok)
    throw std::runtime_error(msg);
}

struct SplitMix32 {
  std::uint32_t state = 0x12345678u;
  explicit SplitMix32(std::uint32_t seed) : state(seed ? seed : 0x9e3779b9u) {}
  std::uint32_t next() {
    state += 0x9e3779b9u;
    std::uint32_t z = state;
    z = (z ^ (z >> 16)) * 0x85ebca6bu;
    z = (z ^ (z >> 13)) * 0xc2b2ae35u;
    return z ^ (z >> 16);
  }
  unsigned range(unsigned n) { return n == 0u ? 0u : (next() % n); }
};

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

bool hasBackendMarker(const game::Bytes &backend, const char marker[4]) {
  if (backend.size() < 4)
    return false;
  for (std::size_t i = 0; i + 4 <= backend.size(); ++i) {
    if (backend[i] == static_cast<std::uint8_t>(marker[0]) &&
        backend[i + 1] == static_cast<std::uint8_t>(marker[1]) &&
        backend[i + 2] == static_cast<std::uint8_t>(marker[2]) &&
        backend[i + 3] == static_cast<std::uint8_t>(marker[3])) {
      return true;
    }
  }
  return false;
}

void assertCampaignGridInvariants(const cs::Continuation &c,
                                  const enc::Profile &profile,
                                  const std::string &ctx) {
  const auto d = c.world.dimensions;
  require(d.x > 0 && d.y > 0 && d.z > 0, ctx + ": invalid world dimensions");
  require(c.world.creatures.size() == c.generations.size(), ctx + ": generations size mismatch");

  std::vector<cs::model::Cell> expectedOrigin(c.world.creatures.size());
  std::vector<bool> livingSlot(c.world.creatures.size(), false);
  for (std::size_t i = 0; i < c.world.creatures.size(); ++i) {
    const auto &a = c.world.creatures[i];
    require(a.ai.slot == i, ctx + ": creature slot mismatch");
    require(a.ai.owner >= 0 && a.ai.owner < 8, ctx + ": creature owner OOB");
    require(a.ai.type < 28u, ctx + ": creature type OOB");
    require(c.generations[i] >= 1u, ctx + ": zero generation slot=" + std::to_string(i));
    if (!a.ai.active)
      continue;
    require(a.ai.position.x >= 0 && a.ai.position.x < d.x && a.ai.position.y >= 0 &&
                a.ai.position.y < d.y && a.ai.position.z >= 0 && a.ai.position.z < d.z,
            ctx + ": active creature OOB slot=" + std::to_string(i));
    require(a.width >= 1u && a.width <= 2u && a.height >= 1u && a.height <= 5u,
            ctx + ": invalid footprint slot=" + std::to_string(i));
    if (a.ai.engaged && (a.ai.action == 10u || a.ai.action == 20u)) {
      const int tgt = (a.ai.action == 10u) ? a.ai.target : a.alternateTarget;
      require(tgt >= 0 && std::size_t(tgt) < c.world.creatures.size(),
              ctx + ": engaged actor OOB target slot=" + std::to_string(i));
    }
    if (a.ai.health > 0u) {
      livingSlot[i] = true;
      auto expected = a.ai.position;
      if (a.ai.motion && i < c.actions.segments.size()) {
        const auto &seg = c.actions.segments[i];
        if (seg.cursor < seg.count && seg.cursor < seg.route.size()) {
          expected = seg.route[seg.cursor].position;
          expected.x = ((expected.x % d.x) + d.x) % d.x;
          expected.y = ((expected.y % d.y) + d.y) % d.y;
        }
      }
      expectedOrigin[i] = expected;
      require(expected.x >= 0 && expected.x < d.x && expected.y >= 0 && expected.y < d.y &&
                  expected.z >= 0 && expected.z < d.z,
              ctx + ": expected occupied cell OOB slot=" + std::to_string(i));
      const std::size_t baseIdx =
          (std::size_t(expected.z) * std::size_t(d.y) + std::size_t(expected.y)) *
              std::size_t(d.x) +
          std::size_t(expected.x);
      require(baseIdx < c.native.cells.size(), ctx + ": baseIdx OOB");
      require(c.native.cells[baseIdx].occupant == std::uint16_t(i + 1u),
              ctx + ": living actor slot=" + std::to_string(i) + " (type=" +
                  std::to_string(a.ai.type) + ", motion=" + std::to_string(a.ai.motion ? 1 : 0) +
                  ", action=" + std::to_string(a.ai.action) + ", behavior=" +
                  std::to_string(a.ai.behavior) + ") missing occupancy at (" +
                  std::to_string(expected.x) + "," + std::to_string(expected.y) + "," +
                  std::to_string(expected.z) + ") found=" +
                  std::to_string(c.native.cells[baseIdx].occupant));
    }
  }

  const std::size_t layerStride = std::size_t(d.x) * std::size_t(d.y);
  for (std::size_t idx = 0; idx < c.native.cells.size(); ++idx) {
    const std::uint16_t occ = c.native.cells[idx].occupant;
    if (occ == 0xffffu)
      continue;
    require(occ >= 1u && std::size_t(occ - 1u) < c.world.creatures.size(),
            ctx + ": cell idx=" + std::to_string(idx) + " OOB occupant=" + std::to_string(occ));
    const std::size_t slot = std::size_t(occ - 1u);
    const auto &a = c.world.creatures[slot];
    const int cz = int(idx / layerStride);
    const int rem = int(idx % layerStride);
    const int cy = rem / d.x;
    const int cx = rem % d.x;
    require(a.ai.active,
            ctx + ": ghost occupancy for INACTIVE slot=" + std::to_string(slot) +
                " (type=" + std::to_string(a.ai.type) + ") at (" + std::to_string(cx) + "," +
                std::to_string(cy) + "," + std::to_string(cz) + ")");
    if (livingSlot[slot]) {
      const auto &orig = expectedOrigin[slot];
      const int dx = (cx - orig.x + d.x) % d.x;
      const int dy = (cy - orig.y + d.y) % d.y;
      const int dz = cz - orig.z;
      const bool inFootprint = dx >= 0 && dx < int(a.width) && dy >= 0 && dy < int(a.width) &&
                               dz >= 0 && dz < int(a.height);
      require(inFootprint,
              ctx + ": ghost occupancy for living slot=" + std::to_string(slot) + " at (" +
                  std::to_string(cx) + "," + std::to_string(cy) + "," + std::to_string(cz) +
                  ") outside origin (" + std::to_string(orig.x) + "," + std::to_string(orig.y) +
                  "," + std::to_string(orig.z) + ")");
    } else {
      const bool dyingOrFalling = a.ai.behavior == 5u || a.ai.pending == 5u ||
                                  a.ai.behavior == 16u || a.ai.pending == 16u;
      require(dyingOrFalling && a.ai.corpseA == 0u && a.ai.corpseB == 0u,
              ctx + ": ghost occupancy for DEAD/CORPSE slot=" + std::to_string(slot) +
                  " (type=" + std::to_string(a.ai.type) + ", beh=" +
                  std::to_string(a.ai.behavior) + ", pend=" + std::to_string(a.ai.pending) +
                  ") at (" + std::to_string(cx) + "," + std::to_string(cy) + "," +
                  std::to_string(cz) + ")");
    }
  }

  for (const auto &obj : c.native.worldObjects) {
    if (!obj.active)
      continue;
    require(obj.position.x >= 0 && obj.position.x < d.x && obj.position.y >= 0 &&
                obj.position.y < d.y && obj.position.z >= 0 && obj.position.z < d.z,
            ctx + ": active worldObject OOB id=" + std::to_string(obj.id));
  }

  if (c.native.wizards && c.native.worldSummonGenerations &&
      profile.initial.native.wizards && profile.initial.native.wizards->dynamicSummonPool) {
    const auto &wsg = *c.native.worldSummonGenerations;
    const auto &used = c.native.wizards->usedSummonSlots;
    for (std::size_t i = 0; i < wsg.size() && i < used.size(); ++i) {
      if (wsg[i] == 0u) {
        require(!used[i], ctx + ": slot=" + std::to_string(i) +
                              " has worldSummonGenerations==0 but usedSummonSlots!=0");
      }
    }
  }
}

std::string missionStateDigest(const enc::CampaignMissionSession &sess) {
  const auto &c = sess.continuation();
  std::uint64_t cellHash = 14695981039346656037ull;
  for (const auto &cell : c.native.cells) {
    cellHash ^= static_cast<std::uint64_t>(cell.kind) |
                (static_cast<std::uint64_t>(cell.flags) << 16) |
                (static_cast<std::uint64_t>(cell.occupant) << 32) |
                (static_cast<std::uint64_t>(cell.links) << 48);
    cellHash *= 1099511628211ull;
  }
  std::ostringstream oss;
  oss << "t=" << c.native.tick << "|ch=" << std::hex << cellHash << std::dec
      << "|xp=" << sess.totalExperience()
      << "|out=" << static_cast<int>(sess.outcome())
      << "|st=" << sess.stats().deploymentsExecuted << ","
      << sess.stats().trapsExecuted << ","
      << sess.stats().terrainEditsExecuted << ","
      << sess.stats().commandsIssued << ","
      << sess.stats().diplomacyUpdates << ","
      << sess.stats().experienceAwards << ","
      << sess.stats().portalsOpened << ","
      << sess.stats().dialoguesEmitted << ","
      << sess.stats().flagsSet << ","
      << sess.stats().doorsTriggered
      << "|gi=" << sess.gainedItems().size()
      << "|ing=" << sess.awardedIngredients().size()
      << "|act=" << sess.actors().size()
      << "|prt=" << sess.portals().size()
      << "|dlg=" << sess.dialogueHistory().size()
      << "|pi=" << sess.pendingInteractions().size()
      << "|rng=" << c.native.random.left << ":" << c.native.random.right
      << ":" << c.native.random.words[c.native.random.left];

  if (c.native.wizards) {
    const auto &w = *c.native.wizards;
    oss << "|w=" << w.casts << "," << w.summons << "," << w.impacts << ","
        << w.interruptions << "," << w.terrainEdits << "," << w.subversions << ","
        << w.teleports << "," << w.dispels << "," << w.economy.manaRefundedFixed
        << "," << w.strategic.itemsCollected;
    for (std::size_t i = 0; i < w.controllers.size(); ++i) {
      const auto &ctrl = w.controllers[i];
      const unsigned res =
          ctrl.actor < w.admission.resource.size() ? w.admission.resource[ctrl.actor] : 0u;
      oss << "|wc" << i << "=" << ctrl.actor << ":" << res;
      if (ctrl.pendingCast) {
        oss << ":pc" << ctrl.pendingCast->spell << ":" << ctrl.pendingCast->remainingTicks
            << ":" << ctrl.pendingCast->target;
      }
    }
    for (std::size_t i = 0; i < w.effects.size(); ++i) {
      const auto &e = w.effects[i];
      if (!e.active)
        continue;
      oss << "|ef" << i << "=" << e.generation << ":" << e.spell;
      if (e.extended) {
        oss << ":" << static_cast<unsigned>(e.extended->kind) << ":"
            << e.extended->remainingTicks << ":" << e.extended->pulseCounter << ":"
            << e.extended->appliedCount << ":" << (e.extended->resolved ? 1 : 0);
      }
    }
  }

  for (const auto &a : c.world.creatures) {
    if (!a.ai.active)
      continue;
    oss << "|u" << a.ai.slot << "=" << a.ai.owner << "," << a.ai.type << ","
        << a.ai.health << "," << a.ai.position.x << "," << a.ai.position.y << ","
        << a.ai.position.z << "," << a.finePosition.x << "," << a.finePosition.y
        << "," << a.finePosition.z << "," << a.ai.action << "," << a.ai.behavior
        << "," << (a.ai.motion ? 1 : 0) << "," << a.ai.target << ","
        << a.inventoryCount;
  }

  for (const auto &d : sess.doors().doors()) {
    oss << "|d" << d.id << "=" << static_cast<int>(d.state) << ","
        << d.transitionRemainingTicks << "," << static_cast<int>(d.lockMode);
  }
  for (const auto &p : sess.portals()) {
    oss << "|p" << p.eventId << "=" << (p.open ? 1 : 0) << ","
        << (p.countdown ? *p.countdown : -999);
  }
  const auto view = sess.buildWorldView();
  oss << "|ua=";
  for (auto id : view.usedArtefacts) oss << id << ",";
  oss << "|pa=";
  for (auto id : view.pickedUpArtefacts) oss << id << ",";
  oss << "|gi=";
  for (auto id : view.gainedItems) oss << id << ",";
  oss << "|ic=";
  for (const auto &s : view.observedInterfaceCommands) oss << s << ",";
  oss << "|tc=";
  for (const auto &s : view.observedTutorialCommands) oss << s << ",";
  oss << "|ts=" << (view.selectedTutorialSpell ? *view.selectedTutorialSpell : -1)
      << "|sc=" << (view.selectedCreatureType ? *view.selectedCreatureType : -1)
      << "|dr=" << sess.defeatReason()
      << "|pe32o=" << sess.pe32OwnerForNativeOwner(0) << ","
      << sess.pe32OwnerForNativeOwner(1) << ","
      << sess.pe32OwnerForNativeOwner(2) << ","
      << sess.pe32OwnerForNativeOwner(3);
  return oss.str();
}

std::string firstDigestDiff(const std::string &a, const std::string &b) {
  auto split = [](const std::string &s) {
    std::vector<std::string> out;
    std::size_t start = 0;
    while (start <= s.size()) {
      const auto sep = s.find('|', start);
      if (sep == std::string::npos) {
        out.push_back(s.substr(start));
        break;
      }
      out.push_back(s.substr(start, sep - start));
      start = sep + 1;
    }
    return out;
  };
  const auto va = split(a);
  const auto vb = split(b);
  const std::size_t n = std::min(va.size(), vb.size());
  for (std::size_t i = 0; i < n; ++i) {
    if (va[i] != vb[i])
      return "control[" + va[i] + "] vs shadow[" + vb[i] + "]";
  }
  if (va.size() != vb.size()) {
    return "fieldCount control=" + std::to_string(va.size()) +
           " shadow=" + std::to_string(vb.size());
  }
  return "identical";
}

struct BotCommand {
  enum class Kind {
    creatureIntent,
    interactDoor,
    activateArtifact,
    ackDialogue,
    interfaceCmd
  };
  Kind kind = Kind::creatureIntent;
  game::CreatureIntent intent{};
  std::uint32_t doorId = 0;
  unsigned actorSlot = 0;
  unsigned invIndex = 0;
  std::uint32_t dialogueEventId = 0;
  std::string interfaceCommand;
};

struct BotActivityStats {
  std::uint64_t moveOrders = 0;
  std::uint64_t stopOrders = 0;
  std::uint64_t attackOrders = 0;
  std::uint64_t castOrdersAccepted = 0;
  std::uint64_t castOrdersRefused = 0;
  std::uint64_t doorInteractions = 0;
  std::uint64_t artifactActivations = 0;
  std::uint64_t dialoguesAcked = 0;
  std::uint64_t reloadsExecuted = 0;
  std::map<std::string, std::uint64_t> reloadTriggers;
};

bool applyBotCommand(enc::CampaignMissionSession &sess, const BotCommand &cmd,
                     BotActivityStats *stats) {
  switch (cmd.kind) {
  case BotCommand::Kind::creatureIntent:
    try {
      sess.command(cmd.intent);
      if (stats) {
        if (cmd.intent.kind == game::CreatureOrderKind::move) ++stats->moveOrders;
        else if (cmd.intent.kind == game::CreatureOrderKind::clear) ++stats->stopOrders;
        else if (cmd.intent.kind == game::CreatureOrderKind::attack) ++stats->attackOrders;
        else if (cmd.intent.kind == game::CreatureOrderKind::cast) ++stats->castOrdersAccepted;
      }
      return true;
    } catch (const std::exception &) {
      if (stats && cmd.intent.kind == game::CreatureOrderKind::cast)
        ++stats->castOrdersRefused;
      return false;
    }
  case BotCommand::Kind::interactDoor: {
    const auto res = sess.interactDoor(cmd.doorId, cmd.actorSlot);
    const bool ok = (res == game::DoorInteractionResult::opened ||
                     res == game::DoorInteractionResult::unlockedAndOpened);
    if (stats && ok)
      ++stats->doorInteractions;
    return ok;
  }
  case BotCommand::Kind::activateArtifact: {
    const bool ok = sess.activateInventoryArtifact(cmd.actorSlot, cmd.invIndex);
    if (stats && ok)
      ++stats->artifactActivations;
    return ok;
  }
  case BotCommand::Kind::ackDialogue: {
    (void)sess.acknowledgeDialogueAndChain(cmd.dialogueEventId, false);
    if (stats)
      ++stats->dialoguesAcked;
    return true;
  }
  case BotCommand::Kind::interfaceCmd: {
    const auto res = sess.dispatchInterfaceCommand(cmd.interfaceCommand);
    return res.dismissedDialogueEventId.has_value() || !res.triggeredActions.empty();
  }
  }
  return false;
}

int chebyshevXY(const cs::model::Cell &a, const cs::model::Cell &b) {
  return std::max(std::abs(a.x - b.x), std::abs(a.y - b.y));
}

std::optional<cs::model::Cell> findLegalTileNear(const cs::Continuation &c,
                                                 const enc::Profile &profile,
                                                 const cs::model::AutonomousCreature &a,
                                                 cs::model::Cell target,
                                                 int maxRadius) {
  auto &mutableC = const_cast<cs::Continuation &>(c);
  cs::NativeCreatureGeometry geom(mutableC, profile.native);
  const auto dims = c.world.dimensions;
  const int maxX = std::max(0, dims.x - int(a.width));
  const int maxY = std::max(0, dims.y - int(a.width));
  const int cx = std::clamp(target.x, 1, std::max(1, maxX - 1));
  const int cy = std::clamp(target.y, 1, std::max(1, maxY - 1));
  const int cz = std::clamp(target.z, 1, std::max(1, dims.z - 2));

  auto tryXY = [&](int x, int y) -> std::optional<cs::model::Cell> {
    if (x < 1 || x >= maxX || y < 1 || y >= maxY)
      return std::nullopt;
    for (int dz : {0, 1, -1, 2, -2, 3, -3}) {
      const int z = cz + dz;
      if (z < 1 || z >= dims.z - 1)
        continue;
      const cs::model::Cell q{x, y, z};
      if (geom.legal(a, q) && (a.ai.flying || geom.ground(a, q)))
        return q;
    }
    return std::nullopt;
  };

  if (auto exact = tryXY(cx, cy))
    return exact;
  for (int r = 1; r <= maxRadius; ++r) {
    for (int dy = -r; dy <= r; ++dy) {
      for (int dx = -r; dx <= r; ++dx) {
        if (std::max(std::abs(dx), std::abs(dy)) != r)
          continue;
        if (auto found = tryXY(cx + dx, cy + dy))
          return found;
      }
    }
  }
  return std::nullopt;
}

std::vector<BotCommand> planPlayerBotCommands(const enc::CampaignMissionSession &sess,
                                              const enc::Profile &profile,
                                              std::uint32_t tick,
                                              SplitMix32 &rng) {
  std::vector<BotCommand> cmds;
  const auto &c = sess.continuation();
  if (c.world.creatures.empty() || !c.world.creatures[0].ai.active ||
      c.world.creatures[0].ai.health == 0u) {
    return cmds;
  }

  const auto &cornelius = c.world.creatures[0];
  const game::Handle corneliusHandle{0u, c.generations.at(0)};

  // Collect living allies (non-wizard) and living hostiles.
  std::vector<unsigned> allies;
  std::vector<unsigned> hostiles;
  for (const auto &a : c.world.creatures) {
    if (!a.ai.active || a.ai.health == 0u)
      continue;
    if (a.ai.owner == 0) {
      if (a.ai.slot != 0u)
        allies.push_back(a.ai.slot);
    } else if (a.ai.owner >= 0 && a.ai.owner < 8 && c.world.relation[0][unsigned(a.ai.owner)] == 0) {
      hostiles.push_back(a.ai.slot);
    }
  }

  // 1. Inventory artifact activation on Cornelius or minions (legitimate item use).
  if (tick % 7u == 3u) {
    for (const auto &a : c.world.creatures) {
      if (!a.ai.active || a.ai.health == 0u || a.ai.owner != 0)
        continue;
      if (a.inventoryCount > 0u) {
        BotCommand act;
        act.kind = BotCommand::Kind::activateArtifact;
        act.actorSlot = a.ai.slot;
        act.invIndex = 0u;
        cmds.push_back(std::move(act));
        break;
      }
    }
  }

  // 2. Wizard spellcasting (using only Cornelius's authentic known spellbook & mana).
  if (c.native.wizards && !c.native.wizards->controllers.empty() && tick % 4u == 1u) {
    const auto &ws = *c.native.wizards;
    const auto &ctrl = ws.controllers[0];
    if (!ctrl.pendingCast && ctrl.actor == 0u &&
        0u < ws.admission.resource.size()) {
      const unsigned manaWhole = ws.admission.resource[0] >> 8;

      // Gather available known spells (from spellbook or loaded admission spells).
      std::vector<unsigned> summonSpells;
      std::vector<unsigned> enemySpells;
      std::vector<unsigned> allySpells;
      std::vector<unsigned> groundSpells;
      for (unsigned sp = 1u; sp < ws.admission.spells.size() && sp <= 92u; ++sp) {
        const unsigned cost = ws.admission.spells[sp].cost;
        if (cost == 0u || cost > manaWhole)
          continue;
        const bool known = (sp < ctrl.learned.size() && ctrl.learned[sp]) ||
                           (sp < ctrl.spellbook.innateSpells.size() && ctrl.spellbook.innateSpells[sp]);
        if (!known)
          continue;
        if (cs::isSummonSpell(sp)) {
          summonSpells.push_back(sp);
        } else if (sp == 41u || sp == 42u || sp == 74u || sp == 82u || sp == 78u ||
                   sp == 83u || sp == 84u || sp == 85u) {
          allySpells.push_back(sp);
        } else if (sp == 71u || sp == 72u || sp == 73u || sp == 44u || sp == 46u ||
                   sp == 54u || sp == 80u || sp == 87u || sp == 89u) {
          enemySpells.push_back(sp);
        } else if (sp == 33u || sp == 34u || sp == 35u || sp == 38u || sp == 43u ||
                   sp == 55u || sp == 58u || sp == 65u || sp == 68u || sp == 69u ||
                   sp == 70u || sp == 75u || sp == 77u || sp == 88u || sp == 91u ||
                   sp == 92u) {
          groundSpells.push_back(sp);
        }
      }

      // Prefer summoning when under control limit, else combat/buff/ground spells.
      bool castPlanned = false;
      const unsigned ctrlLimit = std::max(2u, ctrl.spellbook.controlLimit);
      if (!summonSpells.empty() && allies.size() < std::min(ctrlLimit, 5u) &&
          (rng.range(100u) < 55u || hostiles.empty())) {
        const unsigned sp = summonSpells[rng.range(unsigned(summonSpells.size()))];
        const cs::model::Cell aimGuess{
            cornelius.ai.position.x + int(rng.range(5u)) - 2,
            cornelius.ai.position.y + int(rng.range(5u)) - 2,
            cornelius.ai.position.z};
        if (auto aim = findLegalTileNear(c, profile, cornelius, aimGuess, 3)) {
          BotCommand castCmd;
          castCmd.kind = BotCommand::Kind::creatureIntent;
          castCmd.intent.actor = corneliusHandle;
          castCmd.intent.kind = game::CreatureOrderKind::cast;
          castCmd.intent.spell = sp;
          castCmd.intent.position = {aim->x, aim->y, aim->z};
          cmds.push_back(std::move(castCmd));
          castPlanned = true;
        }
      }

      if (!castPlanned && !enemySpells.empty() && !hostiles.empty()) {
        // Find nearest hostile in exact PE32 3D range for a chosen enemy spell.
        const unsigned sp = enemySpells[rng.range(unsigned(enemySpells.size()))];
        const int r = sp < ws.spells.size() && ws.spells[sp].range > 0 ? ws.spells[sp].range : 8;
        int bestDist = 999999;
        std::optional<unsigned> bestTarget;
        for (unsigned hs : hostiles) {
          const auto &h = c.world.creatures[hs];
          if (game::pe32CheckTileRange3D(
                  {cornelius.ai.position.x, cornelius.ai.position.y, cornelius.ai.position.z},
                  {h.ai.position.x, h.ai.position.y, h.ai.position.z}, r,
                  c.world.dimensions.x, c.world.dimensions.y)
                  .withinRange) {
            const int d = chebyshevXY(cornelius.ai.position, h.ai.position);
            if (d < bestDist) {
              bestDist = d;
              bestTarget = hs;
            }
          }
        }
        if (bestTarget) {
          const auto &t = c.world.creatures[*bestTarget];
          BotCommand castCmd;
          castCmd.kind = BotCommand::Kind::creatureIntent;
          castCmd.intent.actor = corneliusHandle;
          castCmd.intent.kind = game::CreatureOrderKind::cast;
          castCmd.intent.spell = sp;
          castCmd.intent.target = game::Handle{*bestTarget, c.generations.at(*bestTarget)};
          castCmd.intent.position = {t.ai.position.x, t.ai.position.y, t.ai.position.z};
          cmds.push_back(std::move(castCmd));
          castPlanned = true;
        }
      }

      if (!castPlanned && !allySpells.empty() && rng.range(100u) < 40u) {
        const unsigned sp = allySpells[rng.range(unsigned(allySpells.size()))];
        unsigned targetSlot = 0u;
        if (!allies.empty() && sp != 78u && sp != 83u && sp != 84u) {
          targetSlot = allies[rng.range(unsigned(allies.size()))];
        }
        const auto &t = c.world.creatures[targetSlot];
        const int r = sp < ws.spells.size() && ws.spells[sp].range > 0 ? ws.spells[sp].range : 8;
        if (targetSlot == 0u ||
            game::pe32CheckTileRange3D(
                {cornelius.ai.position.x, cornelius.ai.position.y, cornelius.ai.position.z},
                {t.ai.position.x, t.ai.position.y, t.ai.position.z}, r,
                c.world.dimensions.x, c.world.dimensions.y)
                .withinRange) {
          BotCommand castCmd;
          castCmd.kind = BotCommand::Kind::creatureIntent;
          castCmd.intent.actor = corneliusHandle;
          castCmd.intent.kind = game::CreatureOrderKind::cast;
          castCmd.intent.spell = sp;
          castCmd.intent.target = game::Handle{targetSlot, c.generations.at(targetSlot)};
          castCmd.intent.position = {t.ai.position.x, t.ai.position.y, t.ai.position.z};
          cmds.push_back(std::move(castCmd));
          castPlanned = true;
        }
      }

      if (!castPlanned && !groundSpells.empty() && rng.range(100u) < 35u) {
        const unsigned sp = groundSpells[rng.range(unsigned(groundSpells.size()))];
        const int r = sp < ws.spells.size() && ws.spells[sp].range > 0 ? ws.spells[sp].range : 7;
        cs::model::Cell aim{
            cornelius.ai.position.x + int(rng.range(7u)) - 3,
            cornelius.ai.position.y + int(rng.range(7u)) - 3,
            cornelius.ai.position.z};
        if (!hostiles.empty() && sp != 55u && sp != 69u && sp != 70u) {
          for (unsigned hs : hostiles) {
            const auto &h = c.world.creatures[hs];
            if (game::pe32CheckTileRange3D(
                    {cornelius.ai.position.x, cornelius.ai.position.y, cornelius.ai.position.z},
                    {h.ai.position.x, h.ai.position.y, h.ai.position.z}, r,
                    c.world.dimensions.x, c.world.dimensions.y)
                    .withinRange) {
              aim = h.ai.position;
              break;
            }
          }
        }
        if (auto legalAim = findLegalTileNear(c, profile, cornelius, aim, 2)) {
          if (game::pe32CheckTileRange3D(
                  {cornelius.ai.position.x, cornelius.ai.position.y, cornelius.ai.position.z},
                  {legalAim->x, legalAim->y, legalAim->z}, r,
                  c.world.dimensions.x, c.world.dimensions.y)
                  .withinRange) {
            BotCommand castCmd;
            castCmd.kind = BotCommand::Kind::creatureIntent;
            castCmd.intent.actor = corneliusHandle;
            castCmd.intent.kind = game::CreatureOrderKind::cast;
            castCmd.intent.spell = sp;
            castCmd.intent.position = {legalAim->x, legalAim->y, legalAim->z};
            cmds.push_back(std::move(castCmd));
          }
        }
      }
    }
  }

  // 3. Door interaction when Cornelius is near a closed interactable door.
  if (tick % 3u == 0u) {
    for (const auto &d : sess.doors().doors()) {
      if (d.state != game::DoorState::closed)
        continue;
      if (d.lockMode == game::DoorLockMode::scriptSealed)
        continue;
      if (d.lockMode == game::DoorLockMode::keyObject &&
          (!d.requiredObjectNum.has_value() || !sess.actorHasDoorKey(0u, *d.requiredObjectNum)))
        continue;
      const cs::model::Cell doorCell{d.minCorner.x, d.minCorner.y, d.minCorner.z};
      if (chebyshevXY(cornelius.ai.position, doorCell) <= 3) {
        BotCommand doorCmd;
        doorCmd.kind = BotCommand::Kind::interactDoor;
        doorCmd.doorId = d.id;
        doorCmd.actorSlot = 0u;
        cmds.push_back(std::move(doorCmd));
        break;
      }
    }
  }

  // 4. Cornelius movement: open portal -> nearby closed door -> nearby world object ->
  //    Place of Power -> explore / advance toward encounters.
  if (tick % 6u == 2u && !sess.isActorScriptControlled("Cornelius")) {
    std::optional<cs::model::Cell> goal;

    // 4a. Walk to an open portal if one is open!
    for (const auto &p : sess.portals()) {
      if (!p.open)
        continue;
      if (auto stand = sess.resolvePortalEntryStand(p)) {
        goal = *stand;
        break;
      }
    }

    // 4b. Walk to a closed door we can open (broad search, stepping toward distant doors).
    if (!goal) {
      int bestDist = 80;
      for (const auto &d : sess.doors().doors()) {
        if (d.state != game::DoorState::closed)
          continue;
        if (d.lockMode == game::DoorLockMode::scriptSealed)
          continue;
        if (d.lockMode == game::DoorLockMode::keyObject &&
            (!d.requiredObjectNum.has_value() || !sess.actorHasDoorKey(0u, *d.requiredObjectNum)))
          continue;
        const cs::model::Cell dcell{d.minCorner.x, d.minCorner.y, d.minCorner.z};
        const int dist = chebyshevXY(cornelius.ai.position, dcell);
        if (dist < bestDist) {
          if (dist <= 14) {
            if (auto stand = sess.resolveDoorInteractionStand(d, cornelius.ai.position)) {
              bestDist = dist;
              goal = *stand;
            }
          } else {
            const int dx = std::clamp(dcell.x - cornelius.ai.position.x, -10, 10);
            const int dy = std::clamp(dcell.y - cornelius.ai.position.y, -10, 10);
            const cs::model::Cell stepTarget{
                cornelius.ai.position.x + dx, cornelius.ai.position.y + dy,
                cornelius.ai.position.z};
            if (auto stand = findLegalTileNear(c, profile, cornelius, stepTarget, 3)) {
              bestDist = dist;
              goal = *stand;
            }
          }
        }
      }
    }

    // 4c. Walk onto a nearby active world object (artifact/food/key/mana).
    if (!goal && !c.native.worldObjects.empty()) {
      int bestDist = 42;
      for (const auto &obj : c.native.worldObjects) {
        if (!obj.active || obj.objectType == 57u || obj.objectType == 61u)
          continue;
        const cs::model::Cell ocell{obj.position.x, obj.position.y, obj.position.z};
        const int dist = chebyshevXY(cornelius.ai.position, ocell);
        if (dist > 0 && dist < bestDist) {
          if (auto stand = findLegalTileNear(c, profile, cornelius, ocell, 2)) {
            bestDist = dist;
            goal = *stand;
          }
        }
      }
    }

    // 4d. Walk onto a Place of Power if mana is not full.
    if (!goal && profile.mps && !profile.mps->powerPoints.empty()) {
      int bestDist = 24;
      for (const auto &pp : profile.mps->powerPoints) {
        const int dist = chebyshevXY(cornelius.ai.position, pp);
        if (dist > 0 && dist < bestDist) {
          if (auto stand = findLegalTileNear(c, profile, cornelius, pp, 1)) {
            bestDist = dist;
            goal = *stand;
          }
        }
      }
    }

    // 4e. Explore a nearby legal cell toward the closest hostile or a random local offset.
    if (!goal) {
      cs::model::Cell target = cornelius.ai.position;
      if (!hostiles.empty()) {
        int bestDist = 999999;
        for (unsigned hs : hostiles) {
          const int d = chebyshevXY(cornelius.ai.position, c.world.creatures[hs].ai.position);
          if (d < bestDist) {
            bestDist = d;
            target = c.world.creatures[hs].ai.position;
          }
        }
        // Step up to 8 tiles toward the hostile so we stay active without walking across half the map blindly.
        const int dx = std::clamp(target.x - cornelius.ai.position.x, -8, 8);
        const int dy = std::clamp(target.y - cornelius.ai.position.y, -8, 8);
        target = {cornelius.ai.position.x + dx, cornelius.ai.position.y + dy,
                  cornelius.ai.position.z};
      } else {
        target = {cornelius.ai.position.x + int(rng.range(13u)) - 6,
                  cornelius.ai.position.y + int(rng.range(13u)) - 6,
                  cornelius.ai.position.z};
      }
      goal = findLegalTileNear(c, profile, cornelius, target, 4);
    }

    if (goal && !(*goal == cornelius.ai.position)) {
      BotCommand mv;
      mv.kind = BotCommand::Kind::creatureIntent;
      mv.intent.actor = corneliusHandle;
      mv.intent.kind = game::CreatureOrderKind::move;
      mv.intent.position = {goal->x, goal->y, goal->z};
      cmds.push_back(std::move(mv));
    }
  } else if (tick % 19u == 11u && cornelius.ai.motion &&
             !sess.isActorScriptControlled("Cornelius")) {
    // Occasional mid-motion stop order to stress motion cancellation + save/reload.
    BotCommand st;
    st.kind = BotCommand::Kind::creatureIntent;
    st.intent.actor = corneliusHandle;
    st.intent.kind = game::CreatureOrderKind::clear;
    cmds.push_back(std::move(st));
  }

  // 5. Player minion combat/exploration orders.
  if (tick % 5u == 0u && !allies.empty()) {
    for (unsigned slot : allies) {
      const auto &a = c.world.creatures[slot];
      const game::Handle h{slot, c.generations.at(slot)};
      if (!hostiles.empty()) {
        int bestDist = 999999;
        unsigned bestH = hostiles[0];
        for (unsigned hs : hostiles) {
          const int d = chebyshevXY(a.ai.position, c.world.creatures[hs].ai.position);
          if (d < bestDist) {
            bestDist = d;
            bestH = hs;
          }
        }
        BotCommand atk;
        atk.kind = BotCommand::Kind::creatureIntent;
        atk.intent.actor = h;
        atk.intent.kind = game::CreatureOrderKind::attack;
        atk.intent.target = game::Handle{bestH, c.generations.at(bestH)};
        cmds.push_back(std::move(atk));
      } else if (!a.ai.motion) {
        const cs::model::Cell explore{
            a.ai.position.x + int(rng.range(11u)) - 5,
            a.ai.position.y + int(rng.range(11u)) - 5,
            a.ai.position.z};
        if (auto stand = findLegalTileNear(c, profile, a, explore, 3)) {
          BotCommand mv;
          mv.kind = BotCommand::Kind::creatureIntent;
          mv.intent.actor = h;
          mv.intent.kind = game::CreatureOrderKind::move;
          mv.intent.position = {stand->x, stand->y, stand->z};
          cmds.push_back(std::move(mv));
        }
      }
    }
  }

  // 6. Occasional legitimate UI interface command so tutorial/UI state crosses MNMMIS01 reloads.
  if (tick == 12u || tick == 45u) {
    BotCommand ui;
    ui.kind = BotCommand::Kind::interfaceCmd;
    ui.interfaceCommand = (tick == 12u) ? "SELECT_WIZARD" : "OPEN_SPELLBOX";
    cmds.push_back(std::move(ui));
  }

  return cmds;
}

std::string detectMidActionTrigger(const enc::CampaignMissionSession &sess,
                                   bool justAckedDialogue,
                                   const std::set<std::string> &seenTriggers) {
  const auto &c = sess.continuation();

  auto pick = [&](const std::string &tag) -> std::string {
    return seenTriggers.count(tag) == 0 ? tag : std::string{};
  };

  if (c.native.wizards) {
    const auto &ws = *c.native.wizards;
    if (!ws.controllers.empty() && ws.controllers[0].pendingCast.has_value()) {
      if (auto t = pick("mid_windup"); !t.empty())
        return t;
    }
    for (const auto &ef : ws.effects) {
      if (!ef.active)
        continue;
      if (ef.extended) {
        if (ef.extended->kind == cs::NativeExtendedEffectKind::castDelivery ||
            ef.extended->kind == cs::NativeExtendedEffectKind::summonThrow ||
            ef.extended->kind == cs::NativeExtendedEffectKind::areaProjectile) {
          if (auto t = pick("mid_projectile"); !t.empty())
            return t;
        } else {
          if (auto t = pick("mid_persistent_effect"); !t.empty())
            return t;
        }
      } else {
        if (auto t = pick("mid_classic_effect"); !t.empty())
          return t;
      }
    }
  }

  if (hasBackendMarker(c.backend, "PKUP") || !sess.pendingInteractions().empty()) {
    if (auto t = pick("mid_pickup"); !t.empty())
      return t;
  }

  for (const auto &d : sess.doors().doors()) {
    if (d.state == game::DoorState::opening || d.state == game::DoorState::closing ||
        d.transitionRemainingTicks > 0) {
      if (auto t = pick("mid_door"); !t.empty())
        return t;
    }
  }

  if (justAckedDialogue) {
    if (auto t = pick("post_dialogue"); !t.empty())
      return t;
  }

  for (const auto &p : sess.portals()) {
    if (p.open) {
      if (auto t = pick("mid_portal"); !t.empty())
        return t;
    }
  }

  for (const auto &a : c.world.creatures) {
    if (a.ai.active && a.ai.health > 0u && a.ai.owner == 0 && a.ai.motion) {
      if (auto t = pick("mid_motion"); !t.empty())
        return t;
    }
  }

  return {};
}

struct RegionBotReport {
  std::string label;
  std::uint32_t ticksRun = 0;
  std::uint32_t reloads = 0;
  double maxTickMs = 0.0;
  double wallMs = 0.0;
  enc::MissionOutcome outcome = enc::MissionOutcome::inProgress;
  std::vector<std::string> triggersHit;
};

RegionBotReport runRegionBotAndReloadFuzz(const std::filesystem::path &installRoot,
                                          const RegionSpec &spec,
                                          std::uint32_t maxTicks,
                                          std::uint32_t maxReloads,
                                          std::uint32_t baseSeed,
                                          std::int32_t difficulty,
                                          BotActivityStats &totals) {
  const auto wallStart = std::chrono::steady_clock::now();
  const std::string label = spec.realm + " R" + std::to_string(spec.regionId);
  const std::uint32_t seed = baseSeed + static_cast<std::uint32_t>(spec.globalId * 37);

  enc::InstalledMissionLoadOptions opts;
  opts.realm = spec.realm;
  opts.regionId = spec.regionId;
  opts.difficulty = (difficulty < 0) ? (spec.globalId % 3) : difficulty;
  opts.seed = seed;
  opts.regionSeed = seed;
  opts.autoCompleteDialogue = false;
  opts.startEnemyWizardDormant = true;
  opts.stitchFullRegion = true;
  opts.loadCampaignWizardProfiles = true;
  // Exercise multi-tick cast windup on alternating regions so both instant and windup
  // cold reloads are covered across the 37-region sweep.
  opts.defaultCastWindup = (spec.globalId % 2 == 0) ? 3u : 0u;

  auto loaded = enc::loadInstalledCampaignMission(installRoot, opts);
  // Seed prior completed regions realistically so multi-region progression checks work.
  for (std::int32_t prev = 1; prev < spec.globalId; ++prev)
    loaded.missionConfig.completedRegions.insert(prev);

  auto control = loaded.start(seed);
  auto shadow = loaded.start(seed);
  require(control.findActor("Cornelius") != nullptr, label + ": missing Cornelius");
  require(missionStateDigest(control) == missionStateDigest(shadow),
          label + ": initial control/shadow digest mismatch");

  SplitMix32 botRng(seed ^ 0x51a7c3u);
  std::set<std::string> seenTriggers;
  std::vector<std::string> triggersHit;
  std::string lastReloadTrigger = "none";
  std::uint32_t lastReloadTick = 0;
  std::uint32_t reloadsDone = 0;
  double maxTickMs = 0.0;
  std::uint32_t ticksExecuted = 0;
  std::uint32_t pausedDialogueStreak = 0;
  const std::uint32_t periodicInterval =
      std::max<std::uint32_t>(12u, maxTicks / std::max<std::uint32_t>(1u, maxReloads));

  for (std::uint32_t t = 1; t <= maxTicks; ++t) {
    // Plan legitimate player commands strictly from control state and replay identically to both.
    const auto planned = planPlayerBotCommands(control, loaded.profile, t, botRng);
    for (const auto &cmd : planned) {
      std::string errC, errS;
      auto runCmd = [&](enc::CampaignMissionSession &s, BotActivityStats *st,
                        std::string &errOut) -> bool {
        if (cmd.kind == BotCommand::Kind::creatureIntent) {
          try {
            s.command(cmd.intent);
            if (st) {
              if (cmd.intent.kind == game::CreatureOrderKind::move) ++st->moveOrders;
              else if (cmd.intent.kind == game::CreatureOrderKind::clear) ++st->stopOrders;
              else if (cmd.intent.kind == game::CreatureOrderKind::attack) ++st->attackOrders;
              else if (cmd.intent.kind == game::CreatureOrderKind::cast) ++st->castOrdersAccepted;
            }
            return true;
          } catch (const std::exception &ex) {
            errOut = ex.what();
            if (st && cmd.intent.kind == game::CreatureOrderKind::cast)
              ++st->castOrdersRefused;
            return false;
          }
        }
        return applyBotCommand(s, cmd, st);
      };
      const bool okC = runCmd(control, &totals, errC);
      const bool okS = runCmd(shadow, nullptr, errS);
      if (okC != okS) {
        std::ostringstream detail;
        detail << label << " tick " << t << " (after reload " << lastReloadTrigger << "@"
               << lastReloadTick << "): command acceptance diverged"
               << " kind=" << static_cast<int>(cmd.kind)
               << " order=" << static_cast<int>(cmd.intent.kind)
               << " spell=" << cmd.intent.spell
               << " actor=" << cmd.intent.actor.slot << ":" << cmd.intent.actor.generation
               << " door=" << cmd.doorId
               << " ui=" << cmd.interfaceCommand
               << " okC=" << okC << "(" << errC << ")"
               << " okS=" << okS << "(" << errS << ")";
        require(false, detail.str());
      }
    }

    const auto t0 = std::chrono::steady_clock::now();
    enc::MissionStepReport repC{};
    enc::MissionStepReport repS{};
    try {
      repC = control.step();
    } catch (const std::exception &ex) {
      std::ostringstream diag;
      diag << label << " control.step() tick " << t << ": " << ex.what() << " [";
      const auto &cc = control.continuation();
      for (unsigned i = 0; i < cc.world.creatures.size(); ++i) {
        const auto &a = cc.world.creatures[i].ai;
        const unsigned wsg = (cc.native.worldSummonGenerations && i < cc.native.worldSummonGenerations->size())
                                 ? (*cc.native.worldSummonGenerations)[i]
                                 : 999u;
        const unsigned uss = (cc.native.wizards && i < cc.native.wizards->usedSummonSlots.size())
                                 ? cc.native.wizards->usedSummonSlots[i]
                                 : 999u;
        if (a.active || (wsg && !uss && i < 20u)) {
          diag << "s" << i << "(t=" << a.type << ",k=" << a.kind << ",act=" << a.active
               << ",hp=" << a.health << ",own=" << a.owner << ",wsg=" << wsg
               << ",uss=" << uss << ") ";
        }
      }
      diag << "]";
      throw std::runtime_error(diag.str());
    }
    const auto t1 = std::chrono::steady_clock::now();
    const double tickMs =
        std::chrono::duration<double, std::milli>(t1 - t0).count();
    maxTickMs = std::max(maxTickMs, tickMs);
    require(tickMs <= 8000.0,
            label + " tick " + std::to_string(t) + ": tick livelock (" +
                std::to_string(tickMs) + " ms > 8000 ms)");

    try {
      repS = shadow.step();
    } catch (const std::exception &ex) {
      throw std::runtime_error(label + " shadow.step() tick " + std::to_string(t) +
                               " (after reload " + lastReloadTrigger + "@" +
                               std::to_string(lastReloadTick) + "): " + ex.what());
    }
    ticksExecuted = t;

    require(repC.simulationTick == repS.simulationTick &&
                repC.scenarioTick == repS.scenarioTick &&
                repC.pausedForDialogue == repS.pausedForDialogue &&
                repC.pendingDialogueEventId == repS.pendingDialogueEventId &&
                repC.outcome == repS.outcome,
            label + " tick " + std::to_string(t) + " (after reload " + lastReloadTrigger +
                "@" + std::to_string(lastReloadTick) + "): step report diverged");

    bool justAckedDialogue = false;
    if (repC.pausedForDialogue && repC.pendingDialogueEventId.has_value()) {
      ++pausedDialogueStreak;
      BotCommand ack;
      ack.kind = BotCommand::Kind::ackDialogue;
      ack.dialogueEventId = *repC.pendingDialogueEventId;
      const bool okC = applyBotCommand(control, ack, &totals);
      const bool okS = applyBotCommand(shadow, ack, nullptr);
      require(okC && okS,
              label + " tick " + std::to_string(t) + ": dialogue acknowledgement failed");
      justAckedDialogue = true;
      // If a tutorial dialogue still re-pauses after several ticks, send legitimate UI commands.
      if (pausedDialogueStreak >= 4u) {
        static constexpr const char *kTutorialCmds[] = {
            "SELECT_WIZARD", "OPEN_SPELLBOX", "CLOSE_SPELLBOX", "SELECT_CREATURE"};
        BotCommand ui;
        ui.kind = BotCommand::Kind::interfaceCmd;
        ui.interfaceCommand = kTutorialCmds[pausedDialogueStreak % 4u];
        (void)applyBotCommand(control, ui, nullptr);
        (void)applyBotCommand(shadow, ui, nullptr);
      }
    } else {
      pausedDialogueStreak = 0u;
    }

    // Strict per-tick 3D forward + reverse occupancy & world-object invariant scan.
    assertCampaignGridInvariants(control.continuation(), loaded.profile,
                                 label + " control@t" + std::to_string(t));
    assertCampaignGridInvariants(shadow.continuation(), loaded.profile,
                                 label + " shadow@t" + std::to_string(t));

    // Per-tick full state digest parity check between un-reloaded control and reloaded shadow.
    const std::string digC = missionStateDigest(control);
    const std::string digS = missionStateDigest(shadow);
    if (digC != digS) {
      throw std::runtime_error(
          label + " tick " + std::to_string(t) + " (after reload " + lastReloadTrigger +
          "@" + std::to_string(lastReloadTick) + "): state digest diverged: " +
          firstDigestDiff(digC, digS));
    }

    // Trigger rolling mid-action MNMMIS01 cold save/reload on shadow.
    if (reloadsDone < maxReloads && t < maxTicks) {
      std::string trigger = detectMidActionTrigger(control, justAckedDialogue, seenTriggers);
      if (trigger.empty() && (t % periodicInterval == 0u))
        trigger = "periodic";
      if (!trigger.empty()) {
        const game::Bytes ctrlBytes = control.exportCheckpointBytes();
        const game::Bytes shadBytes = shadow.exportCheckpointBytes();
        if (ctrlBytes != shadBytes) {
          throw std::runtime_error(
              label + " tick " + std::to_string(t) + " (pre-reload " + trigger +
              ", prev " + lastReloadTrigger + "@" + std::to_string(lastReloadTick) +
              "): MNMMIS01 checkpoint bytes diverged (ctrl=" +
              std::to_string(ctrlBytes.size()) + "B shad=" +
              std::to_string(shadBytes.size()) + "B)");
        }
        const auto decoded = enc::decodeMissionCheckpoint(shadBytes);
        require(!decoded.runnerSnapshot.empty() && !decoded.doorsSnapshot.empty(),
                label + ": decoded MNMMIS01 missing runner/doors snapshot");
        shadow = loaded.resume(shadBytes);
        const game::Bytes postBytes = shadow.exportCheckpointBytes();
        if (postBytes != shadBytes) {
          throw std::runtime_error(
              label + " tick " + std::to_string(t) + " (immediate post-reload " + trigger +
              "): MNMMIS01 round-trip not byte-idempotent (before=" +
              std::to_string(shadBytes.size()) + "B after=" +
              std::to_string(postBytes.size()) + "B)");
        }
        const std::string postDig = missionStateDigest(shadow);
        if (postDig != digC) {
          throw std::runtime_error(
              label + " tick " + std::to_string(t) + " (immediate post-reload " + trigger +
              "): digest diverged immediately after resume: " +
              firstDigestDiff(digC, postDig));
        }

        if (trigger != "periodic")
          seenTriggers.insert(trigger);
        triggersHit.push_back(trigger + "@" + std::to_string(t));
        lastReloadTrigger = trigger;
        lastReloadTick = t;
        ++reloadsDone;
        ++totals.reloadsExecuted;
        ++totals.reloadTriggers[trigger];
      }
    }

    if (repC.outcome != enc::MissionOutcome::inProgress)
      break;
  }

  // Final end-of-region bit-exact MNMMIS01 checkpoint byte equality check.
  const game::Bytes finalC = control.exportCheckpointBytes();
  const game::Bytes finalS = shadow.exportCheckpointBytes();
  if (finalC != finalS) {
    throw std::runtime_error(
        label + " final (after reload " + lastReloadTrigger + "@" +
        std::to_string(lastReloadTick) +
        "): final MNMMIS01 checkpoint bytes diverged (ctrl=" +
        std::to_string(finalC.size()) + "B shad=" +
        std::to_string(finalS.size()) + "B)");
  }

  RegionBotReport report;
  report.label = label;
  report.ticksRun = ticksExecuted;
  report.reloads = reloadsDone;
  report.maxTickMs = maxTickMs;
  report.wallMs = std::chrono::duration<double, std::milli>(
                      std::chrono::steady_clock::now() - wallStart)
                      .count();
  report.outcome = control.outcome();
  report.triggersHit = std::move(triggersHit);
  return report;
}

} // namespace

int main(int argc, char **argv) {
  if (argc < 2) {
    std::cerr << "Usage: native-campaign-bot-reload-fuzz-test <install-root> "
                 "[--ticks N] [--reloads N] [--seed N] [--realm NAME] [--region ID]\n";
    return 2;
  }

  const std::filesystem::path installRoot = argv[1];
  std::uint32_t ticksPerRegion = 90u;
  std::uint32_t reloadsPerRegion = 5u;
  std::uint32_t baseSeed = 1009u;
  std::int32_t difficulty = 1;
  std::string filterRealm;
  std::optional<std::int32_t> filterRegion;

  for (int i = 2; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--ticks" && i + 1 < argc) {
      ticksPerRegion = static_cast<std::uint32_t>(std::stoul(argv[++i]));
    } else if (arg == "--reloads" && i + 1 < argc) {
      reloadsPerRegion = static_cast<std::uint32_t>(std::stoul(argv[++i]));
    } else if (arg == "--seed" && i + 1 < argc) {
      baseSeed = static_cast<std::uint32_t>(std::stoul(argv[++i]));
    } else if (arg == "--difficulty" && i + 1 < argc) {
      difficulty = std::stoi(argv[++i]);
    } else if (arg == "--realm" && i + 1 < argc) {
      filterRealm = argv[++i];
    } else if (arg == "--region" && i + 1 < argc) {
      filterRegion = std::stoi(argv[++i]);
    } else {
      std::cerr << "Unknown argument: " << arg << "\n";
      return 2;
    }
  }

  try {
    const auto allRegions = all37Regions();
    BotActivityStats totals{};
    std::uint32_t regionsRun = 0u;
    double globalMaxTickMs = 0.0;
    const auto sweepStart = std::chrono::steady_clock::now();

    for (const auto &spec : allRegions) {
      if (!filterRealm.empty() && spec.realm != filterRealm)
        continue;
      if (filterRegion.has_value() && spec.regionId != *filterRegion)
        continue;

      const auto rep = runRegionBotAndReloadFuzz(
          installRoot, spec, ticksPerRegion, reloadsPerRegion, baseSeed, difficulty, totals);
      ++regionsRun;
      globalMaxTickMs = std::max(globalMaxTickMs, rep.maxTickMs);

      std::ostringstream trigList;
      for (std::size_t i = 0; i < rep.triggersHit.size(); ++i) {
        if (i) trigList << ",";
        trigList << rep.triggersHit[i];
      }
      std::cout << "[BOT_RELOAD PASS] " << std::left << std::setw(12) << rep.label
                << " ticks=" << std::setw(3) << rep.ticksRun
                << " reloads=" << rep.reloads
                << " maxTickMs=" << std::fixed << std::setprecision(1) << rep.maxTickMs
                << " wallMs=" << std::setprecision(0) << rep.wallMs
                << " triggers=[" << trigList.str() << "]\n"
                << std::flush;
    }

    require(regionsRun > 0u, "no regions matched filter");
    if (filterRealm.empty() && !filterRegion.has_value()) {
      require(regionsRun == 37u, "expected all 37 campaign regions");
      require(totals.moveOrders >= 37u, "bot issued too few move orders across 37 regions");
      require(totals.castOrdersAccepted >= 20u,
              "bot issued too few accepted casts across 37 regions");
      require(totals.reloadsExecuted >= 100u,
              "bot executed too few rolling mid-action reloads across 37 regions");
    }

    const double totalSec = std::chrono::duration<double>(
                                std::chrono::steady_clock::now() - sweepStart)
                                .count();
    std::cout << "native-campaign-bot-reload-fuzz-test: ALL " << regionsRun
              << " REGIONS PASSED"
              << " moves=" << totals.moveOrders
              << " stops=" << totals.stopOrders
              << " attacks=" << totals.attackOrders
              << " casts=" << totals.castOrdersAccepted
              << " (refused=" << totals.castOrdersRefused << ")"
              << " doors=" << totals.doorInteractions
              << " items=" << totals.artifactActivations
              << " dialogues=" << totals.dialoguesAcked
              << " reloads=" << totals.reloadsExecuted
              << " maxTickMs=" << std::fixed << std::setprecision(1) << globalMaxTickMs
              << " wallS=" << std::setprecision(1) << totalSec << "\n";
    std::cout << "  reload triggers:";
    for (const auto &[k, v] : totals.reloadTriggers)
      std::cout << " " << k << "=" << v;
    std::cout << "\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "native-campaign-bot-reload-fuzz-test FAIL: " << ex.what() << "\n";
    return 1;
  }
}
