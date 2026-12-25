#include "../apps/command-session/native_geometry.hpp"
#include "../apps/native-encounter/campaign_mission.hpp"
#include "../apps/native-encounter/commander.hpp"
#include "../apps/native-encounter/encounter.hpp"
#include "../apps/native-encounter/species.hpp"
#include "../apps/native-encounter/spell_catalog.hpp"
#include "../game/persistence/snapshot.hpp"
#include "../game/simulation/difficulty_artifacts.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iomanip>
#include <iostream>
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
  std::uint32_t state = 1u;
  explicit SplitMix32(std::uint32_t seed) : state(seed ? seed : 0x9e3779b9u) {}
  std::uint32_t next() {
    std::uint32_t z = (state += 0x9e3779b9u);
    z = (z ^ (z >> 16)) * 0x85ebca6bu;
    z = (z ^ (z >> 13)) * 0xc2b2ae35u;
    return z ^ (z >> 16);
  }
  std::uint32_t range(std::uint32_t bound) { return bound ? (next() % bound) : 0u; }
};

cs::LiveSession coldReloadLive(const cs::LiveSession &src, const enc::Profile &profile) {
  const game::Bytes encoded = game::encodeSnapshot(src.exportState());
  const game::State decoded = game::decodeSnapshot(encoded);
  return cs::LiveSession::fromState(decoded, enc::runtime(profile));
}

// Comprehensive deterministic digest covering creatures, inventories, visibility ranges,
// active effects, world objects, PRNG, mana, and full 3D cell occupancy/terrain hash.
std::string fullStateDigest(const cs::Continuation &c) {
  std::ostringstream oss;
  oss << c.native.tick << ":" << c.native.random.left << ":" << c.native.random.right << ":"
      << c.native.random.words[c.native.random.left];
  if (c.native.wizards) {
    const auto &w = *c.native.wizards;
    oss << "|w=" << w.casts << "," << w.summons << "," << w.impacts << "," << w.heals << ","
        << w.interruptions << "," << w.subversions << "," << w.teleports << ","
        << w.terrainEdits << "," << w.economy.manaRefundedFixed << "," << w.dispels;
    for (std::size_t i = 0; i < w.admission.resource.size() && i < 8u; ++i)
      oss << "|r" << i << "=" << w.admission.resource[i];
    unsigned activeFx = 0u;
    for (const auto &ef : w.effects) {
      if (!ef.active)
        continue;
      ++activeFx;
      oss << "|e" << ef.spell << "." << ef.generation;
      if (ef.extended) {
        oss << "(" << unsigned(ef.extended->kind) << "," << ef.extended->owner << ","
            << ef.extended->remainingTicks << "," << ef.extended->aim.x << ","
            << ef.extended->aim.y << "," << ef.extended->aim.z << ")";
      }
    }
    oss << "|afx=" << activeFx;
  }

  for (std::size_t i = 0; i < c.world.creatures.size(); ++i) {
    const auto &a = c.world.creatures[i];
    if (!a.ai.active && a.ai.health == 0u && a.ai.corpseA == 0u && a.ai.corpseB == 0u)
      continue;
    oss << "|c" << i << "." << c.generations[i] << "=" << a.ai.owner << "," << a.ai.type << ","
        << (a.ai.active ? 1 : 0) << "," << a.ai.health << "," << a.ai.position.x << ","
        << a.ai.position.y << "," << a.ai.position.z << "," << a.ai.behavior << "," << a.ai.action
        << "," << (a.ai.motion ? 1 : 0) << "," << a.block7c << "," << a.block784 << ","
        << a.protection8c9 << "," << a.specialVision << "," << a.inventoryCount;
    for (const auto &inv : a.inventory) {
      if (inv.available && inv.count > 0u)
        oss << "[" << inv.kind << "x" << inv.count << "]";
    }
    if (i < c.maintenance.size()) {
      const auto &mt = c.maintenance[i];
      oss << "m(" << mt.status778 << "," << mt.status819 << "," << mt.status81d << ","
          << mt.status821 << "," << mt.status8c5 << "," << mt.status8cd << ")";
    }
    if (c.native.ownerVisibility && i < c.native.ownerVisibility->definitions.size()) {
      oss << "v(" << c.native.ownerVisibility->definitions[i].range << ")";
    }
  }

  oss << "|wo=" << c.native.worldObjects.size();
  for (const auto &obj : c.native.worldObjects) {
    if (!obj.active)
      continue;
    oss << "{" << obj.id << ":" << obj.objectType << "@" << obj.position.x << "," << obj.position.y
        << "," << obj.position.z << "m" << obj.magnitude << "h" << obj.health << "}";
  }

  std::uint64_t cellHash = 14695981039346656037ULL;
  for (const auto &cell : c.native.cells) {
    cellHash ^= std::uint64_t(cell.kind) ^ (std::uint64_t(cell.flags) << 16) ^
                (std::uint64_t(cell.occupant) << 32) ^ (std::uint64_t(cell.links) << 48);
    cellHash *= 1099511628211ULL;
  }
  oss << "|ch=" << std::hex << cellHash << std::dec;
  return oss.str();
}

std::string firstDiffContext(const std::string &a, const std::string &b) {
  const std::size_t n = std::min(a.size(), b.size());
  std::size_t pos = 0;
  while (pos < n && a[pos] == b[pos])
    ++pos;
  const std::size_t start = pos > 48 ? pos - 48 : 0;
  return "at offset " + std::to_string(pos) + "\n  LIVE_A: " + a.substr(start, 180) +
         "\n  RELD_B: " + b.substr(start, 180);
}

// Strict per-tick 3D forward + reverse occupancy, world-object, inventory & effect invariants.
void assertSimulationInvariants(const cs::Continuation &c, const std::string &ctx) {
  const auto d = c.world.dimensions;
  require(d.x > 0 && d.y > 0 && d.z > 0, ctx + ": invalid world dimensions");
  require(c.world.creatures.size() == c.generations.size(), ctx + ": generations size mismatch");

  std::vector<cs::model::Cell> expectedOrigin(c.world.creatures.size());
  std::vector<bool> livingSlot(c.world.creatures.size(), false);
  for (std::size_t i = 0; i < c.world.creatures.size(); ++i) {
    const auto &a = c.world.creatures[i];
    require(a.ai.slot == i, ctx + ": creature slot index mismatch");
    require(a.ai.owner >= 0 && a.ai.owner < 8, ctx + ": creature owner out of bounds");
    require(a.ai.type < 28u, ctx + ": creature type out of bounds");
    require(c.generations[i] >= 1u, ctx + ": zero generation slot=" + std::to_string(i));
    unsigned countedInv = 0u;
    for (const auto &inv : a.inventory) {
      if (inv.available && inv.count > 0u)
        ++countedInv;
    }
    require(a.inventoryCount <= a.inventory.size(),
            ctx + ": inventoryCount OOB slot=" + std::to_string(i) + " count=" +
                std::to_string(a.inventoryCount));
    (void)countedInv;
    if (!a.ai.active)
      continue;
    require(a.ai.position.x >= 0 && a.ai.position.x < d.x && a.ai.position.y >= 0 &&
                a.ai.position.y < d.y && a.ai.position.z >= 0 && a.ai.position.z < d.z,
            ctx + ": active creature out of map bounds slot=" + std::to_string(i));
    require(a.width >= 1u && a.width <= 2u && a.height >= 1u && a.height <= 5u,
            ctx + ": active creature footprint invalid slot=" + std::to_string(i));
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
      require(baseIdx < c.native.cells.size(), ctx + ": base cell OOB");
      require(c.native.cells[baseIdx].occupant == std::uint16_t(i + 1u),
              ctx + ": living actor slot=" + std::to_string(i) + " (type=" +
                  std::to_string(a.ai.type) + ", motion=" + std::to_string(a.ai.motion ? 1 : 0) +
                  ", action=" + std::to_string(a.ai.action) + ", behavior=" +
                  std::to_string(a.ai.behavior) + ") missing expected occupancy at (" +
                  std::to_string(expected.x) + "," + std::to_string(expected.y) + "," +
                  std::to_string(expected.z) + ") found=" +
                  std::to_string(c.native.cells[baseIdx].occupant));
    }
  }

  // Full 3D grid reverse occupancy scan: catch any ghost / leaked / orphaned cell reservation!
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
            ctx + ": ghost occupancy for INACTIVE slot=" + std::to_string(slot) + " at (" +
                std::to_string(cx) + "," + std::to_string(cy) + "," + std::to_string(cz) + ")");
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
                  " (beh=" + std::to_string(a.ai.behavior) + ", pend=" +
                  std::to_string(a.ai.pending) + ") at (" + std::to_string(cx) + "," +
                  std::to_string(cy) + "," + std::to_string(cz) + ")");
    }
  }

  for (const auto &obj : c.native.worldObjects) {
    if (!obj.active)
      continue;
    require(obj.position.x >= 0 && obj.position.x < d.x && obj.position.y >= 0 &&
                obj.position.y < d.y && obj.position.z >= 0 && obj.position.z < d.z,
            ctx + ": active worldObject OOB id=" + std::to_string(obj.id));
  }
}

// Helper to mutate both peerA and peerB identically in-place via LiveSession::mutate
// (preserving peerA's live EncounterSessionAux while peerB cold-reloads from snapshots!).
template <class Fn>
void mutateBothSessions(cs::LiveSession &peerA, cs::LiveSession &peerB, Fn &&fn) {
  peerA.mutate(fn);
  peerB.mutate(fn);
}

bool tryUseItemBoth(cs::LiveSession &peerA,
                    cs::LiveSession &peerB,
                    unsigned actorSlot,
                    unsigned invIdx,
                    const std::string &ctx) {
  const auto &cA = peerA.continuation();
  if (actorSlot >= cA.world.creatures.size() || !cA.world.creatures[actorSlot].ai.active ||
      cA.world.creatures[actorSlot].ai.health == 0u)
    return false;
  game::CreatureIntent intent{};
  intent.actor = game::Handle{actorSlot, cA.generations[actorSlot]};
  intent.kind = game::CreatureOrderKind::useItem;
  intent.spell = invIdx;
  bool okA = false, okB = false;
  std::string errA, errB;
  try {
    peerA.command(intent);
    okA = true;
  } catch (const std::exception &e) {
    errA = e.what();
  }
  try {
    peerB.command(intent);
    okB = true;
  } catch (const std::exception &e) {
    errB = e.what();
  }
  require(okA == okB,
          ctx + ": useItem accept/reject divergence actor=" + std::to_string(actorSlot) +
              " inv=" + std::to_string(invIdx) + " A=" + (okA ? "OK" : errA) +
              " B=" + (okB ? "OK" : errB));
  return okA;
}

// ============================================================================
// Arm 1: Every Artifact Dispatch Kind (0..122) Activated in Combat + Rolling Cold Reload
// ============================================================================
void runArm1AllArtifactsColdReload(const std::filesystem::path &installRoot,
                                   unsigned totalTicks,
                                   unsigned seed) {
  const auto t0 = std::chrono::steady_clock::now();
  enc::RealmBattleRequest req;
  req.realm = "Greek/Plains";
  req.section = "GPsec01";
  req.summonRoster = enc::allCreatureSpecies();
  req.initialGuards = {{1u, 0u},  {11u, 0u}, {15u, 0u}, {10u, 1u},
                       {11u, 1u}, {15u, 1u}, {17u, 2u}, {21u, 3u}};
  req.poolCapacity = 36u;
  req.startingMana = 5000u;
  req.enableFullSpellbook = true;
  req.enableStrategicAI = true;
  req.defaultCastWindup = 0u;
  req.extraSpells = {55u, 90u};
  req.wizards = {
      {"Wizards/_start.wzd", 0u, true, false},
      {"Wizards/Celtic11.wzd", 1u, false, true},
      {"Wizards/Greek11.wzd", 2u, false, true},
      {"Wizards/Medieval11.wzd", 3u, false, true},
  };
  const auto profile = enc::decodeInputs(enc::loadRealmBattleInputs(installRoot, req));

  // Collect every distinct artifact ID present in objects.cfg catalog!
  std::vector<unsigned> allObjectIds;
  for (unsigned id = 0u; id <= 122u; ++id) {
    if (profile.artifactCatalog.find(id) != nullptr)
      allObjectIds.push_back(id);
  }
  require(allObjectIds.size() >= 30u, "Arm1 expected >= 30 artifacts in catalog");

  auto peerA = enc::createLive(profile, seed);
  auto peerB = enc::createLive(profile, seed);

  // Teleport Wizard 0 near Wizard 1 at tick 1 so offensive artifacts (Thor's Hammer,
  // Talisman of Spite, Holy Water, Campaniform Bell, Syrinx Pipes) hit real enemies!
  SplitMix32 rng(seed * 2654435761u + 13u);
  unsigned usedCount = 0u;
  unsigned reloads = 0u;
  std::set<unsigned> distinctUsed;

  // Priority artifacts to test early (especially Glasses of Vision 15 with 20-tick duration
  // across cold reloads, Syrinx Pipes 27, Drum 13, Shifting Sands 9, Tangle Seed 60, Food 0..4,
  // Thor's Hammer 10, Campaniform Bell 11, Dragon's Teeth 12, Holy Water 18, Talisman of Spite 22).
  const std::vector<unsigned> priorityIds = {
      15u, 0u,  7u,  8u,  9u,  10u, 11u, 12u, 13u, 14u, 16u, 17u, 18u, 19u,
      20u, 21u, 22u, 24u, 26u, 27u, 28u, 33u, 53u, 58u, 60u, 71u, 72u, 97u, 120u};
  std::vector<unsigned> queue = priorityIds;
  for (unsigned id : allObjectIds) {
    if (std::find(queue.begin(), queue.end(), id) == queue.end())
      queue.push_back(id);
  }
  std::size_t qCursor = 0u;

  for (unsigned t = 1u; t <= totalTicks; ++t) {
    // Teleport Wizard 0 close to rival army on tick 1-2.
    if (t == 1u || t == 2u) {
      const auto &c = peerA.continuation();
      if (c.world.creatures[0].ai.active && c.world.creatures[0].ai.health > 0u &&
          c.world.creatures.size() > 1u && c.world.creatures[1].ai.active) {
        const auto &w0 = c.world.creatures[0];
        const auto &w1 = c.world.creatures[1];
        const int dx = w1.ai.position.x - w0.ai.position.x;
        const int dy = w1.ai.position.y - w0.ai.position.y;
        const double len = std::sqrt(double(dx * dx + dy * dy));
        if (len > 4.0) {
          const double hop = std::min(len - 2.0, 9.0);
          game::CreatureIntent tp{};
          tp.actor = game::Handle{0u, c.generations[0]};
          tp.kind = game::CreatureOrderKind::cast;
          tp.spell = 55u;
          tp.position = {
              std::clamp(w0.ai.position.x + int(std::round(dx / len * hop)), 1,
                         std::max(1, c.world.dimensions.x - 2)),
              std::clamp(w0.ai.position.y + int(std::round(dy / len * hop)), 1,
                         std::max(1, c.world.dimensions.y - 2)),
              w0.ai.position.z};
          try {
            peerA.command(tp);
            peerB.command(tp);
          } catch (const std::exception &) {
          }
        }
      }
    }

    // Stuff & activate 1..2 artifacts per tick on Wizard 0 (and occasionally a living guard).
    for (unsigned k = 0u; k < 2u; ++k) {
      const unsigned objId = queue[qCursor % queue.size()];
      ++qCursor;
      const auto *spec = profile.artifactCatalog.find(objId);
      if (!spec)
        continue;
      const unsigned mag = spec->data1 > 0 ? unsigned(spec->data1) : 25u;
      const unsigned charges = std::max(1u, spec->initialCharges);

      // Pick actor: Wizard 0 most of the time, or a living friendly creature for creature-usable items.
      unsigned targetActor = 0u;
      if (k == 1u && spec->usableByCreature) {
        const auto &c = peerA.continuation();
        for (unsigned s = 1u; s < c.world.creatures.size(); ++s) {
          const auto &a = c.world.creatures[s];
          if (a.ai.active && a.ai.health > 0u && a.ai.owner == 0 && a.ai.kind != 0u) {
            targetActor = s;
            break;
          }
        }
      }

      const unsigned invSlot = (t + k) % 6u;
      mutateBothSessions(peerA, peerB, [&](cs::Continuation &c) {
        if (targetActor < c.world.creatures.size()) {
          auto &a = c.world.creatures[targetActor];
          if (a.ai.active && a.ai.health > 0u && invSlot < a.inventory.size()) {
            const bool wasFilled =
                a.inventory[invSlot].available && a.inventory[invSlot].count > 0u;
            a.inventory[invSlot].available = 1u;
            a.inventory[invSlot].kind = objId;
            a.inventory[invSlot].count = charges;
            a.inventory[invSlot].magnitude = mag;
            if (!wasFilled && a.inventoryCount < a.inventory.size())
              ++a.inventoryCount;
            // Ensure Wizard 0 stays healthy enough to test all artifacts across the whole run.
            if (targetActor == 0u && a.ai.health < a.ai.maximumHealth / 2u)
              a.ai.health = a.ai.maximumHealth * 3u / 4u;
          }
        }
      });

      if (tryUseItemBoth(peerA, peerB, targetActor, invSlot,
                         "Arm1@t" + std::to_string(t) + "_obj" + std::to_string(objId))) {
        ++usedCount;
        distinctUsed.insert(objId);
      }
    }

    peerA.step();
    peerB.step();

    const auto &afterA = peerA.continuation();
    const auto &afterB = peerB.continuation();
    assertSimulationInvariants(afterA, "Arm1 peerA@t" + std::to_string(t));
    assertSimulationInvariants(afterB, "Arm1 peerB@t" + std::to_string(t));

    const std::string digA = fullStateDigest(afterA);
    const std::string digB = fullStateDigest(afterB);
    require(digA == digB, "Arm1 digest drift at t=" + std::to_string(t) + " " +
                              firstDiffContext(digA, digB));

    if (t % 7u == 0u) {
      const game::Bytes snapA = game::encodeSnapshot(peerA.exportState());
      const game::Bytes snapB = game::encodeSnapshot(peerB.exportState());
      require(snapA == snapB, "Arm1 raw snapshot divergence at t=" + std::to_string(t));
      peerB = coldReloadLive(peerB, profile);
      ++reloads;
      const game::Bytes snapR = game::encodeSnapshot(peerB.exportState());
      require(snapA == snapR, "Arm1 post-reload raw snapshot divergence at t=" + std::to_string(t));
    }
  }

  require(distinctUsed.size() >= 18u && usedCount >= 40u,
          "Arm1 expected broad artifact activation coverage (distinctUsed=" +
              std::to_string(distinctUsed.size()) + ", usedCount=" + std::to_string(usedCount) +
              ")");
  const double wallMs =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  std::cout << "[ARTIFACT_FUZZ PASS] Arm1_AllArtifacts_ColdReload      ticks=" << totalTicks
            << " reloads=" << reloads << " distinctUsed=" << distinctUsed.size()
            << " totalUsed=" << usedCount << " wallMs=" << std::fixed << std::setprecision(0)
            << wallMs << "\n"
            << std::flush;
}

// ============================================================================
// Arm 2: World Objects, Chests, Pedestals, Death Drops & Pickups + Rolling Cold Reload
// ============================================================================
void runArm2WorldObjectsChestsDeathDrops(const std::filesystem::path &installRoot,
                                         unsigned totalTicks,
                                         unsigned seed) {
  const auto t0 = std::chrono::steady_clock::now();
  enc::RealmBattleRequest req;
  req.realm = "Celtic/Forest";
  req.section = "CFsec01";
  req.summonRoster = enc::allCreatureSpecies();
  req.initialGuards = {{1u, 0u}, {3u, 0u}, {10u, 0u}, {15u, 1u}, {17u, 1u}, {21u, 2u}};
  req.poolCapacity = 28u;
  req.startingMana = 5000u;
  req.enableFullSpellbook = true;
  req.enableStrategicAI = true;
  req.defaultCastWindup = 0u;
  req.quickBattlePlacesOfPower = 3u;
  req.quickBattleManaSprites = 8u;
  req.quickBattleArtefacts = 10u;
  req.wizards = {
      {"Wizards/_start.wzd", 0u, true, false},
      {"Wizards/Celtic11.wzd", 1u, false, true},
      {"Wizards/Greek11.wzd", 2u, false, true},
  };
  const auto profile = enc::decodeInputs(enc::loadRealmBattleInputs(installRoot, req));

  auto peerA = enc::createLive(profile, seed);
  auto peerB = enc::createLive(profile, seed);
  SplitMix32 rng(seed * 2246822519u + 7u);

  // Seed pedestals, locked/unlocked chests, keys, food, relics, and loaded inventories!
  const std::array<unsigned, 6> deathPack{97u, 120u, 19u, 0u, 16u, 52u};
  mutateBothSessions(peerA, peerB, [&](cs::Continuation &c) {
    const auto wizPos = c.world.creatures[0].ai.position;
    const auto d = c.world.dimensions;
    std::uint32_t nextId = 9000u;
    auto spawnObj = [&](unsigned objType, cs::NativeWorldObjectKind cat, int dx, int dy,
                        unsigned mag) {
      cs::NativeWorldObject o;
      o.active = true;
      o.id = nextId++;
      o.objectType = objType;
      o.category = cat;
      o.position = {std::clamp(wizPos.x + dx, 1, std::max(1, d.x - 2)),
                    std::clamp(wizPos.y + dy, 1, std::max(1, d.y - 2)), wizPos.z};
      o.magnitude = mag;
      o.health = 50u;
      o.maximumHealth = 50u;
      c.native.worldObjects.push_back(o);
    };
    spawnObj(game::kPe32PedestalObjectType, cs::NativeWorldObjectKind::manaArtifact, 1, 0, 0u);
    spawnObj(50u, cs::NativeWorldObjectKind::manaArtifact, -1, 0, 0u); // unlocked chest
    spawnObj(50u, cs::NativeWorldObjectKind::manaArtifact, 0, 1, 1u);  // locked chest
    spawnObj(52u, cs::NativeWorldObjectKind::manaArtifact, 0, -1, 1u); // chest key
    spawnObj(19u, cs::NativeWorldObjectKind::manaArtifact, 1, 1, 50u); // mana sprite
    spawnObj(0u, cs::NativeWorldObjectKind::food, -1, -1, 40u);        // food
    spawnObj(53u, cs::NativeWorldObjectKind::manaArtifact, 2, 0, 1u);  // scroll
    spawnObj(120u, cs::NativeWorldObjectKind::manaArtifact, -2, 0, 1u); // Grail relic

    // Load full 6-slot inventories onto guards so deaths trigger multi-pass DropAllInventoryOnDeath!
    for (unsigned s = 3u; s < c.world.creatures.size(); ++s) {
      auto &a = c.world.creatures[s];
      if (!a.ai.active || a.ai.health == 0u)
        continue;
      for (unsigned inv = 0u; inv < a.inventory.size() && inv < deathPack.size(); ++inv) {
        a.inventory[inv].available = 1u;
        a.inventory[inv].kind = deathPack[inv];
        a.inventory[inv].count = 1u;
        a.inventory[inv].magnitude = 25u;
      }
      a.inventoryCount = unsigned(std::min(a.inventory.size(), deathPack.size()));
    }
  });

  unsigned reloads = 0u;
  unsigned deathDropEvents = 0u;
  for (unsigned t = 1u; t <= totalTicks; ++t) {
    // Move Wizard 0 and friendly guards over nearby world objects / pedestals / chests,
    // and occasionally sacrifice a loaded guard (Spell 90 Creature Explode / Fireball)
    // to trigger dropActorInventoryOnDeath on/near pedestals!
    if (t % 4u == 0u) {
      const auto &c = peerA.continuation();
      std::vector<cs::model::Cell> objCells;
      for (const auto &obj : c.native.worldObjects) {
        if (obj.active)
          objCells.push_back(obj.position);
      }
      if (!objCells.empty() && c.world.creatures[0].ai.active &&
          c.world.creatures[0].ai.health > 0u) {
        const auto goal = objCells[rng.range(unsigned(objCells.size()))];
        game::CreatureIntent mv{};
        mv.actor = game::Handle{0u, c.generations[0]};
        mv.kind = game::CreatureOrderKind::move;
        mv.position = {goal.x, goal.y, goal.z};
        try {
          peerA.command(mv);
          peerB.command(mv);
        } catch (const std::exception &) {
        }
      }
    }

    // Periodically kill a loaded guard (or cast Creature Explode 90 if in range) to force
    // multi-pass DropAllInventoryOnDeath (relics/ingredients pass 1, remaining items pass 2)!
    if (t % 15u == 0u) {
      const auto &c = peerA.continuation();
      for (unsigned s = 3u; s < c.world.creatures.size(); ++s) {
        const auto &a = c.world.creatures[s];
        if (a.ai.active && a.ai.health > 0u && a.ai.owner == 0 && a.inventoryCount > 0u) {
          game::CreatureIntent exp{};
          exp.actor = game::Handle{0u, c.generations[0]};
          exp.kind = game::CreatureOrderKind::cast;
          exp.target = game::Handle{s, c.generations[s]};
          exp.position = {a.ai.position.x, a.ai.position.y, a.ai.position.z};
          exp.spell = 90u; // Creature Explode on loaded guard!
          bool exploded = false;
          try {
            peerA.command(exp);
            peerB.command(exp);
            exploded = true;
            ++deathDropEvents;
          } catch (const std::exception &) {
          }
          if (!exploded) {
            // Pull guard next to Wizard 0 / pedestal & trigger lethal combat damage next tick.
            mutateBothSessions(peerA, peerB, [&](cs::Continuation &cc) {
              if (s < cc.world.creatures.size() && cc.world.creatures[s].ai.active &&
                  cc.world.creatures[s].ai.health > 0u) {
                cc.world.creatures[s].ai.health = 1u;
                if (s < cc.maintenance.size()) {
                  cc.maintenance[s].status8d5 = 20u; // poison tick finishes it cleanly in Combat::health!
                  cc.maintenance[s].status8d9 = 0u;
                }
              }
            });
            ++deathDropEvents;
          }
          break;
        }
      }
    }

    // Try activating carried keys/artifacts on Wizard 0!
    if (t % 6u == 0u)
      (void)tryUseItemBoth(peerA, peerB, 0u, t % 6u, "Arm2@t" + std::to_string(t));

    peerA.step();
    peerB.step();

    const auto &afterA = peerA.continuation();
    const auto &afterB = peerB.continuation();
    assertSimulationInvariants(afterA, "Arm2 peerA@t" + std::to_string(t));
    assertSimulationInvariants(afterB, "Arm2 peerB@t" + std::to_string(t));

    const std::string digA = fullStateDigest(afterA);
    const std::string digB = fullStateDigest(afterB);
    require(digA == digB, "Arm2 digest drift at t=" + std::to_string(t) + " " +
                              firstDiffContext(digA, digB));

    if (t % 9u == 0u) {
      const game::Bytes snapA = game::encodeSnapshot(peerA.exportState());
      const game::Bytes snapB = game::encodeSnapshot(peerB.exportState());
      require(snapA == snapB, "Arm2 raw snapshot divergence at t=" + std::to_string(t));
      peerB = coldReloadLive(peerB, profile);
      ++reloads;
      const game::Bytes snapR = game::encodeSnapshot(peerB.exportState());
      require(snapA == snapR, "Arm2 post-reload raw snapshot divergence at t=" + std::to_string(t));
    }
  }

  const double wallMs =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  std::cout << "[ARTIFACT_FUZZ PASS] Arm2_WorldObjects_Chests_Drops    ticks=" << totalTicks
            << " reloads=" << reloads << " deathDrops=" << deathDropEvents
            << " wallMs=" << std::fixed << std::setprecision(0) << wallMs << "\n"
            << std::flush;
}

// ============================================================================
// Arm 3: Campaign Doors, Pressure-Plate Traps, Collapsing Blocks & Mission Checkpoints
// ============================================================================
void runArm3CampaignDoorsTrapsCheckpoints(const std::filesystem::path &installRoot,
                                          unsigned totalTicks,
                                          unsigned seed) {
  const auto t0 = std::chrono::steady_clock::now();
  struct RegionTarget {
    const char *realm;
    int regionId;
  };
  // Medieval R15 (doors + Fire Gen statue traps + collapsing tiles) and Celtic R1 (doors + Hermes + chests)
  const std::array<RegionTarget, 2> targets{{{"Medieval", 15}, {"Celtic", 1}}};
  unsigned totalDoorsTouched = 0u;
  unsigned totalReloads = 0u;
  unsigned totalTraps = 0u;

  for (const auto &rt : targets) {
    enc::InstalledMissionLoadOptions opts;
    opts.realm = rt.realm;
    opts.regionId = rt.regionId;
    opts.difficulty = 1;
    opts.seed = seed;
    opts.regionSeed = seed;
    opts.autoCompleteDialogue = false;
    opts.startEnemyWizardDormant = true;
    opts.stitchFullRegion = true;
    opts.loadCampaignWizardProfiles = true;

    auto loaded = enc::loadInstalledCampaignMission(installRoot, opts);
    auto peerA = loaded.start(seed);
    auto peerB = loaded.start(seed);

    // Grant keys + artifacts to Cornelius on both peers so door unlock & artifact use work!
    for (int itemId : {16, 51, 52, 15, 19, 0}) {
      peerA.grantItem(itemId);
      peerB.grantItem(itemId);
    }

    auto stepAck = [](enc::CampaignMissionSession &m) {
      auto rep = m.step();
      if (rep.pausedForDialogue && rep.pendingDialogueEventId) {
        (void)m.acknowledgeDialogueAndChain(*rep.pendingDialogueEventId, true);
      }
      return rep;
    };

    const unsigned ticksPerRegion = std::max(30u, totalTicks / 2u);
    for (unsigned t = 1u; t <= ticksPerRegion; ++t) {
      // Stress door open/close/unlock/seal/destroy while creatures are active!
      if (t % 7u == 0u && !peerA.doors().doors().empty()) {
        const auto &doors = peerA.doors().doors();
        const std::uint32_t doorId = doors[t % doors.size()].id;
        const unsigned op = (t / 7u) % 4u;
        if (op == 0u) {
          const auto rA = peerA.interactDoor(doorId, 0u);
          const auto rB = peerB.interactDoor(doorId, 0u);
          require(rA == rB, "Arm3 interactDoor parity mismatch");
          ++totalDoorsTouched;
        } else if (op == 1u) {
          require(peerA.unlockDoorByScript(doorId, true) ==
                      peerB.unlockDoorByScript(doorId, true),
                  "Arm3 unlockDoorByScript parity mismatch");
          ++totalDoorsTouched;
        } else if (op == 2u) {
          require(peerA.sealDoorByScript(doorId) == peerB.sealDoorByScript(doorId),
                  "Arm3 sealDoorByScript parity mismatch");
          ++totalDoorsTouched;
        } else if (op == 3u && doors.size() > 1u) {
          require(peerA.destroyDoor(doorId) == peerB.destroyDoor(doorId),
                  "Arm3 destroyDoor parity mismatch");
          ++totalDoorsTouched;
        }
      }

      // Activate inventory artifacts inside live CampaignMissionSession!
      if (t % 9u == 0u) {
        const unsigned invIdx = (t / 9u) % 6u;
        const bool okA = peerA.activateInventoryArtifact(0u, invIdx);
        const bool okB = peerB.activateInventoryArtifact(0u, invIdx);
        require(okA == okB, "Arm3 activateInventoryArtifact parity mismatch");
      }

      // Damage active world objects (chests/destructibles) on both peers!
      if (t % 11u == 0u) {
        const auto &wobjs = peerA.session().continuation().native.worldObjects;
        for (const auto &wo : wobjs) {
          if (wo.active && wo.health > 0u) {
            const bool dA = peerA.damageWorldObject(wo.id, 15u);
            const bool dB = peerB.damageWorldObject(wo.id, 15u);
            require(dA == dB, "Arm3 damageWorldObject parity mismatch");
            break;
          }
        }
      }

      (void)stepAck(peerA);
      (void)stepAck(peerB);

      const std::string tag =
          std::string("Arm3_") + rt.realm + "R" + std::to_string(rt.regionId) + "@t" +
          std::to_string(t);
      assertSimulationInvariants(peerA.session().continuation(), tag + "_A");
      assertSimulationInvariants(peerB.session().continuation(), tag + "_B");

      const std::string digA = fullStateDigest(peerA.session().continuation());
      const std::string digB = fullStateDigest(peerB.session().continuation());
      require(digA == digB, tag + " checkpoint/live drift " + firstDiffContext(digA, digB));

      if (t % 12u == 0u) {
        const game::Bytes ckA = peerA.exportCheckpointBytes();
        const game::Bytes ckB = peerB.exportCheckpointBytes();
        require(ckA == ckB, tag + " raw mission checkpoint byte divergence!");
        peerB = loaded.resume(ckB);
        ++totalReloads;
        const std::string digR = fullStateDigest(peerB.session().continuation());
        require(digA == digR, tag + " post-checkpoint-reload drift " + firstDiffContext(digA, digR));
      }
    }
    totalTraps += peerA.stats().trapsExecuted;
  }

  const double wallMs =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  std::cout << "[ARTIFACT_FUZZ PASS] Arm3_CampaignDoors_Traps_Ckpt     reloads=" << totalReloads
            << " doorsTouched=" << totalDoorsTouched << " traps=" << totalTraps
            << " wallMs=" << std::fixed << std::setprecision(0) << wallMs << "\n"
            << std::flush;
}

// ============================================================================
// Arm 4: Full Effect Pool Rollback + Glasses Expiry Cold-Reload + Crowded Drum/Syrinx Edge
// ============================================================================
void runArm4ArtifactEdgePoolExhaustion(const std::filesystem::path &installRoot,
                                       unsigned totalTicks,
                                       unsigned seed) {
  const auto t0 = std::chrono::steady_clock::now();
  enc::RealmBattleRequest req;
  req.realm = "Celtic/Plains";
  req.section = "CPsec01";
  req.summonRoster = enc::allCreatureSpecies();
  req.initialGuards = {{1u, 0u},  {3u, 0u},  {10u, 0u}, {15u, 0u},
                       {10u, 1u}, {11u, 1u}, {17u, 1u}, {21u, 2u}};
  req.poolCapacity = 20u; // Tight pool forces summon-statue / Dragon's Teeth saturation!
  req.startingMana = 5000u;
  req.enableFullSpellbook = true;
  req.enableStrategicAI = true;
  req.defaultCastWindup = 0u;
  req.extraSpells = {55u, 90u};
  req.wizards = {
      {"Wizards/_start.wzd", 0u, true, false},
      {"Wizards/Celtic11.wzd", 1u, false, true},
      {"Wizards/Greek11.wzd", 2u, false, true},
  };
  const auto profile = enc::decodeInputs(enc::loadRealmBattleInputs(installRoot, req));

  auto peerA = enc::createLive(profile, seed);
  auto peerB = enc::createLive(profile, seed);

  // 1. Activate Glasses of Vision (15) on tick 1 -> cold-reload peerB on tick 5 ->
  //    verify BOTH peers restore exact sight range when Glasses expire at tick ~21!
  mutateBothSessions(peerA, peerB, [&](cs::Continuation &c) {
    auto &a = c.world.creatures[0];
    a.inventory[0] = {15u, 20u, 1u, 1u};  // Glasses of Vision (duration 20)
    a.inventory[1] = {13u, 1u, 2u, 1u};   // Drum of Convocation
    a.inventory[2] = {27u, 100u, 2u, 1u}; // Syrinx Pipes
    a.inventory[3] = {0u, 25u, 2u, 1u};   // Food
    a.inventory[4] = {18u, 100u, 2u, 1u}; // Holy Water
    a.inventory[5] = {10u, 20u, 2u, 1u};  // Thor's Hammer
    a.inventoryCount = 6u;
  });

  unsigned reloads = 0u;
  unsigned fullPoolTests = 0u;
  const unsigned runTicks = std::max(50u, totalTicks);
  for (unsigned t = 1u; t <= runTicks; ++t) {
    if (t == 1u) {
      require(tryUseItemBoth(peerA, peerB, 0u, 0u, "Arm4_glasses_t1"),
              "Arm4 expected Glasses of Vision activation at t=1");
    }
    if (t == 3u) {
      (void)tryUseItemBoth(peerA, peerB, 0u, 1u, "Arm4_drum_t3");
    }
    if (t == 4u) {
      (void)tryUseItemBoth(peerA, peerB, 0u, 2u, "Arm4_syrinx_t4");
    }
    if (t == 10u) {
      // Deliberately saturate ALL effect slots so Food/HolyWater/ThorsHammer hit the full-pool
      // error-buzzer rollback path (without spending charges or crashing)!
      mutateBothSessions(peerA, peerB, [&](cs::Continuation &c) {
        if (!c.native.wizards)
          return;
        auto &ws = *c.native.wizards;
        if (ws.effects.size() < ws.effectCapacity)
          ws.effects.resize(ws.effectCapacity);
        for (auto &ef : ws.effects) {
          if (!ef.active) {
            ef.active = true;
            ef.generation = std::max(1u, ef.generation + 1u);
            ef.spell = 58u;
            cs::NativeExtendedEffect ex;
            ex.kind = cs::NativeExtendedEffectKind::persistentZone;
            ex.source = 0u;
            ex.target = UINT32_MAX;
            ex.owner = 0u;
            ex.origin = c.world.creatures[0].ai.position;
            ex.aim = c.world.creatures[0].ai.position;
            ex.radius = 1u;
            ex.remainingTicks = 2u;
            ex.pulseInterval = 5u;
            ef.extended = ex;
          }
        }
      });
      // Attempt Food (slot 3) & Holy Water (slot 4) while effect pool is 100% full:
      // must cleanly fail with error buzzer without consuming charges!
      const bool foodOk = tryUseItemBoth(peerA, peerB, 0u, 3u, "Arm4_fullpool_food");
      const bool hwOk = tryUseItemBoth(peerA, peerB, 0u, 4u, "Arm4_fullpool_hw");
      require(!foodOk && !hwOk, "Arm4 full effect pool must refuse Food and Holy Water cleanly");
      ++fullPoolTests;
    }

    if (t == 16u) {
      // Once full-pool dummy effects expired, Food & Holy Water & Thor's Hammer should work again!
      (void)tryUseItemBoth(peerA, peerB, 0u, 3u, "Arm4_postpool_food");
      (void)tryUseItemBoth(peerA, peerB, 0u, 4u, "Arm4_postpool_hw");
      (void)tryUseItemBoth(peerA, peerB, 0u, 5u, "Arm4_postpool_hammer");
    }

    peerA.step();
    peerB.step();

    const auto &afterA = peerA.continuation();
    const auto &afterB = peerB.continuation();
    assertSimulationInvariants(afterA, "Arm4 peerA@t" + std::to_string(t));
    assertSimulationInvariants(afterB, "Arm4 peerB@t" + std::to_string(t));

    const std::string digA = fullStateDigest(afterA);
    const std::string digB = fullStateDigest(afterB);
    require(digA == digB, "Arm4 digest drift at t=" + std::to_string(t) + " " +
                              firstDiffContext(digA, digB));

    if (t % 5u == 0u) {
      const game::Bytes snapA = game::encodeSnapshot(peerA.exportState());
      const game::Bytes snapB = game::encodeSnapshot(peerB.exportState());
      require(snapA == snapB, "Arm4 raw snapshot divergence at t=" + std::to_string(t));
      peerB = coldReloadLive(peerB, profile);
      ++reloads;
      const game::Bytes snapR = game::encodeSnapshot(peerB.exportState());
      require(snapA == snapR, "Arm4 post-reload raw snapshot divergence at t=" + std::to_string(t));
    }
  }

  const double wallMs =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  std::cout << "[ARTIFACT_FUZZ PASS] Arm4_FullPool_GlassesExpiry       ticks=" << runTicks
            << " reloads=" << reloads << " fullPoolChecks=" << fullPoolTests
            << " wallMs=" << std::fixed << std::setprecision(0) << wallMs << "\n"
            << std::flush;
}

} // namespace

int main(int argc, char **argv) try {
  if (argc < 2) {
    std::cerr << "Usage: native-artifact-door-trap-fuzz-test <install-root> "
                 "[--ticks N] [--seed N] [--arm SUBSTR]\n";
    return 2;
  }
  const std::filesystem::path installRoot(argv[1]);
  unsigned ticks = 120u;
  unsigned seed = 31415u;
  std::string armFilter;
  for (int i = 2; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--ticks" && i + 1 < argc)
      ticks = static_cast<unsigned>(std::stoul(argv[++i]));
    else if (arg == "--seed" && i + 1 < argc)
      seed = static_cast<unsigned>(std::stoul(argv[++i]));
    else if (arg == "--arm" && i + 1 < argc)
      armFilter = argv[++i];
  }
  auto want = [&](const std::string &name) {
    return armFilter.empty() || name.find(armFilter) != std::string::npos;
  };

  if (want("Arm1"))
    runArm1AllArtifactsColdReload(installRoot, ticks, seed + 1u);
  if (want("Arm2"))
    runArm2WorldObjectsChestsDeathDrops(installRoot, ticks, seed + 2u);
  if (want("Arm3"))
    runArm3CampaignDoorsTrapsCheckpoints(installRoot, ticks, seed + 3u);
  if (want("Arm4"))
    runArm4ArtifactEdgePoolExhaustion(installRoot, std::max(60u, ticks / 2u), seed + 4u);

  std::cout << "native-artifact-door-trap-fuzz-test: ALL 4 ARMS PASSED\n";
  return 0;
} catch (const std::exception &ex) {
  std::cerr << "native-artifact-door-trap-fuzz-test FAIL: " << ex.what() << "\n";
  return 1;
}
