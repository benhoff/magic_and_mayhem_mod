#include "../apps/command-session/native_geometry.hpp"
#include "../apps/native-encounter/commander.hpp"
#include "../apps/native-encounter/encounter.hpp"
#include "../apps/native-encounter/species.hpp"
#include "../apps/native-encounter/spell_catalog.hpp"
#include "../game/persistence/snapshot.hpp"
#include "../game/simulation/pe32_lockstep.hpp"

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

std::vector<unsigned> allPlayableSpells() {
  std::vector<unsigned> out;
  for (unsigned sid = 1u; sid <= 102u; ++sid) {
    if (cs::classifyWizardSpell(sid) != cs::NativeSpellCategory::none)
      out.push_back(sid);
  }
  return out;
}

const cs::Continuation &liveContinuationOf(const game::CreatureRuleSession &session,
                                           std::optional<cs::Continuation> &storage) {
  if (auto shared = cs::sharedContinuation(session)) {
    storage = *shared;
    return *storage;
  }
  storage = cs::decode(session.world().state().systems);
  return *storage;
}

std::uint32_t prngWordOf(const cs::Continuation &c) {
  const auto &r = c.native.random;
  const std::uint32_t a = r.words[r.left % r.words.size()];
  const std::uint32_t b = r.words[r.right % r.words.size()];
  std::uint32_t w = a ^ b;
  if (c.native.wizards) {
    const auto &wr = c.native.wizards->random;
    w ^= wr.words[wr.left % wr.words.size()] ^ wr.words[wr.right % wr.words.size()];
  }
  return w;
}

std::string fullStateDigest(const cs::Continuation &c) {
  std::ostringstream oss;
  oss << "t=" << c.native.tick << "|rng=" << c.native.random.left << ":"
      << c.native.random.right << ":" << c.native.random.words[c.native.random.left];

  if (c.native.wizards) {
    const auto &w = *c.native.wizards;
    oss << "|w=" << w.casts << "," << w.summons << "," << w.impacts << ","
        << w.interruptions << "," << w.terrainEdits << "," << w.subversions << ","
        << w.teleports << "," << w.dispels << "," << w.economy.manaRefundedFixed << ","
        << w.strategic.itemsCollected;
    for (std::size_t i = 0; i < w.admission.resource.size(); ++i)
      oss << "|r" << i << "=" << w.admission.resource[i];
    for (std::size_t i = 0; i < w.controllers.size(); ++i) {
      const auto &ctrl = w.controllers[i];
      oss << "|c" << i << "=" << ctrl.actor << ":" << ctrl.cursor << ":" << ctrl.nextThink;
      if (ctrl.lastCastTick)
        oss << ":lct" << *ctrl.lastCastTick;
      if (ctrl.pendingCast) {
        oss << ":pc" << ctrl.pendingCast->spell << ":" << ctrl.pendingCast->remainingTicks
            << ":" << ctrl.pendingCast->target;
      }
    }
    for (std::size_t i = 0; i < w.effects.size(); ++i) {
      const auto &e = w.effects[i];
      if (!e.active)
        continue;
      oss << "|ef" << i << "=" << e.generation << ":" << e.spell << ":" << e.animationSequence;
      if (e.extended) {
        oss << ":" << unsigned(e.extended->kind) << ":" << e.extended->remainingTicks << ":"
            << e.extended->pulseCounter << ":" << e.extended->appliedCount << ":"
            << (e.extended->resolved ? 1 : 0);
      }
    }
  }

  for (std::size_t i = 0; i < c.world.creatures.size(); ++i) {
    const auto &a = c.world.creatures[i];
    const auto gen = i < c.generations.size() ? c.generations[i] : 0u;
    oss << "|u" << i << "=" << gen << "," << (a.ai.active ? 1 : 0) << "," << a.ai.owner << ","
        << a.ai.type << "," << a.ai.kind << "," << a.block7c << "," << a.ai.health << ","
        << a.ai.position.x << "," << a.ai.position.y << "," << a.ai.position.z << ","
        << a.finePosition.x << "," << a.finePosition.y << "," << a.finePosition.z << ","
        << a.ai.target << "," << a.ai.behavior << "," << (a.ai.motion ? 1 : 0) << ","
        << a.specialVision << "," << a.protection8c9 << "," << a.ai.corpseA << ","
        << a.ai.corpseB << "," << a.inventoryCount;
    if (i < c.maintenance.size()) {
      const auto &mt = c.maintenance[i];
      oss << ",m=" << mt.lifespan << "/" << mt.status778 << "/" << mt.status77c << "/"
          << mt.status780 << "/" << mt.status78c << "/" << mt.status81d << "/" << mt.status821
          << "/" << mt.status8c5 << "/" << mt.status8cd << "/" << mt.status8d5;
    }
  }

  for (std::size_t i = 0; i < c.native.projectiles.size(); ++i) {
    const auto &pr = c.native.projectiles[i];
    if (!pr.active)
      continue;
    oss << "|pr" << i << "=" << pr.spell << "," << pr.owner << "," << pr.remaining << ","
        << pr.placement.position[0] << "," << pr.placement.position[1] << ","
        << pr.placement.position[2];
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
  return "at offset " + std::to_string(pos) + "\n  PEER_A: " + a.substr(start, 160) +
         "\n  PEER_B: " + b.substr(start, 160);
}

// Per-tick structural simulation invariant checks.
void assertSimulationInvariants(const cs::Continuation &c, const enc::Profile &profile,
                                const std::string &ctx) {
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
              ctx + ": engaged actor has OOB target slot=" + std::to_string(i) +
                  " action=" + std::to_string(a.ai.action) + " target=" + std::to_string(tgt));
    }
    if (a.ai.health > 0u) {
      livingSlot[i] = true;
      // Every living active creature reserves either its destination route cell
      // (while mid-segment: initializeMotionSegment releases from and reserves to)
      // or its base a.ai.position cell (when stationary).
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
      if (c.native.cells[baseIdx].occupant != std::uint16_t(i + 1u)) {
        std::string extra;
        const auto foundOcc = c.native.cells[baseIdx].occupant;
        if (foundOcc != 0xffffu && foundOcc >= 1u &&
            std::size_t(foundOcc - 1u) < c.world.creatures.size()) {
          const auto &other = c.world.creatures[foundOcc - 1u];
          extra = " [occupier slot=" + std::to_string(foundOcc - 1u) +
                  " type=" + std::to_string(other.ai.type) +
                  " active=" + std::to_string(other.ai.active ? 1 : 0) +
                  " hp=" + std::to_string(other.ai.health) +
                  " motion=" + std::to_string(other.ai.motion ? 1 : 0) +
                  " pos=(" + std::to_string(other.ai.position.x) + "," +
                  std::to_string(other.ai.position.y) + "," +
                  std::to_string(other.ai.position.z) + ") w=" +
                  std::to_string(other.width) + " h=" + std::to_string(other.height) + "]";
        }
        require(false,
                ctx + ": living actor slot=" + std::to_string(i) +
                    " (motion=" + std::to_string(a.ai.motion ? 1 : 0) +
                    ", action=" + std::to_string(a.ai.action) +
                    ", behavior=" + std::to_string(a.ai.behavior) +
                    ", type=" + std::to_string(a.ai.type) +
                    ", block71c=" + std::to_string(a.block71c) +
                    ", w=" + std::to_string(a.width) + " h=" + std::to_string(a.height) +
                    ") missing expected occupancy at (" + std::to_string(expected.x) + "," +
                    std::to_string(expected.y) + "," + std::to_string(expected.z) + ") (found " +
                    std::to_string(foundOcc) + ")" + extra);
      }
    }
  }

  // Reverse occupancy scan: detect ANY ghost / leaked occupancy cell across the entire 3D grid!
  const std::size_t layerStride = std::size_t(d.x) * std::size_t(d.y);
  for (std::size_t idx = 0; idx < c.native.cells.size(); ++idx) {
    const std::uint16_t occ = c.native.cells[idx].occupant;
    if (occ == 0xffffu)
      continue;
    require(occ >= 1u && std::size_t(occ - 1u) < c.world.creatures.size(),
            ctx + ": cell idx=" + std::to_string(idx) + " has OOB occupant=" +
                std::to_string(occ));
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
      const bool inFootprint =
          dx >= 0 && dx < int(a.width) && dy >= 0 && dy < int(a.width) && dz >= 0 &&
          dz < int(a.height);
      require(inFootprint,
              ctx + ": ghost occupancy for living slot=" + std::to_string(slot) +
                  " (type=" + std::to_string(a.ai.type) + ", motion=" +
                  std::to_string(a.ai.motion ? 1 : 0) + ") at (" + std::to_string(cx) + "," +
                  std::to_string(cy) + "," + std::to_string(cz) + ") outside footprint origin (" +
                  std::to_string(orig.x) + "," + std::to_string(orig.y) + "," +
                  std::to_string(orig.z) + ") w=" + std::to_string(a.width) +
                  " h=" + std::to_string(a.height));
    } else {
      const bool dyingOrFalling =
          a.ai.behavior == 5u || a.ai.pending == 5u || a.ai.behavior == 16u ||
          a.ai.pending == 16u;
      require(dyingOrFalling && a.ai.corpseA == 0u && a.ai.corpseB == 0u,
              ctx + ": ghost occupancy for DEAD/CORPSE slot=" + std::to_string(slot) +
                  " (type=" + std::to_string(a.ai.type) +
                  ", behavior=" + std::to_string(a.ai.behavior) +
                  ", pending=" + std::to_string(a.ai.pending) +
                  ", action=" + std::to_string(a.ai.action) +
                  ", corpseA=" + std::to_string(a.ai.corpseA) +
                  ", corpseB=" + std::to_string(a.ai.corpseB) + ") at (" + std::to_string(cx) +
                  "," + std::to_string(cy) + "," + std::to_string(cz) + ")");
    }
  }

  // Verify wizard controller / active effect bounds.
  if (c.native.wizards) {
    const auto &ws = *c.native.wizards;
    for (const auto &ctrl : ws.controllers) {
      require(ctrl.actor < c.world.creatures.size(),
              ctx + ": wizard controller OOB actor=" + std::to_string(ctrl.actor));
      if (ctrl.pendingCast) {
        require(ctrl.pendingCast->spell < 128u, ctx + ": pendingCast spell OOB");
      }
    }
    for (std::size_t ei = 0; ei < ws.effects.size(); ++ei) {
      const auto &ef = ws.effects[ei];
      if (!ef.active)
        continue;
      if (ef.extended) {
        require(ef.extended->owner < 8u,
                ctx + ": extended effect OOB owner idx=" + std::to_string(ei));
        require(ef.extended->radius <= 64u,
                ctx + ": extended effect huge radius idx=" + std::to_string(ei));
      }
    }
  }

  // Verify worldSummonGenerations vs usedSummonSlots invariant for dynamic summon pools.
  if (c.native.wizards && c.native.worldSummonGenerations &&
      profile.initial.native.wizards && profile.initial.native.wizards->dynamicSummonPool) {
    const auto &wsg = *c.native.worldSummonGenerations;
    const auto &used = c.native.wizards->usedSummonSlots;
    for (std::size_t i = 0; i < wsg.size() && i < used.size(); ++i) {
      if (wsg[i] == 0u) {
        require(!used[i],
                ctx + ": slot=" + std::to_string(i) +
                    " has worldSummonGenerations==0 but usedSummonSlots!=0");
      }
    }
  }
}

game::CreatureRuleSession coldReloadSession(const game::CreatureRuleSession &src,
                                            const enc::Profile &profile) {
  const game::Bytes encoded = game::encodeSnapshot(src.world().state());
  game::State decoded = game::decodeSnapshot(encoded);
  game::World world(0);
  world.restore(std::move(decoded));
  return game::CreatureRuleSession(std::move(world), enc::runtime(profile));
}

struct LockstepHarness {
  game::Pe32LockstepHost host;
  game::Pe32LockstepClient clientA;
  game::Pe32LockstepClient clientB;

  LockstepHarness()
      : clientA(1u, game::Pe32LockstepTransport::TcpIp,
                game::Pe32NetworkConfig{2, 2, 2, 500, true}),
        clientB(2u, game::Pe32LockstepTransport::TcpIp,
                game::Pe32NetworkConfig{2, 2, 2, 500, true}) {
    require(host.registerPeer(1u, "PeerA"), "lockstep register PeerA");
    require(host.registerPeer(2u, "PeerB"), "lockstep register PeerB");
    clientA.primeInitialLookahead();
    clientB.primeInitialLookahead();
    // Exchange HostLobbyReady (opcode 20) via real wire encode/decode so session starts.
    for (std::uint8_t slot : {std::uint8_t(1u), std::uint8_t(2u)}) {
      game::Pe32LockstepPacket ready{};
      ready.opcode = static_cast<std::uint8_t>(game::Pe32LockstepOpcode::HostLobbyReady);
      ready.senderSlot = slot;
      std::vector<std::uint8_t> wire;
      std::string err;
      require(game::encodeLockstepPacket(ready, wire, &err), "encode ready: " + err);
      game::Pe32LockstepPacket decoded{};
      require(game::decodeLockstepPacket(wire, decoded, &err), "decode ready: " + err);
      std::vector<game::Pe32LockstepPacket> bcasts;
      (void)host.ingestClientPacket(decoded, bcasts);
      for (const auto &bc : bcasts) {
        std::vector<std::uint8_t> bwire;
        require(game::encodeLockstepPacket(bc, bwire, &err), "encode ready bcast: " + err);
        game::Pe32LockstepPacket bdec{};
        require(game::decodeLockstepPacket(bwire, bdec, &err), "decode ready bcast: " + err);
        (void)clientA.ingestHostPacket(bdec);
        (void)clientB.ingestHostPacket(bdec);
      }
    }
    require(host.sessionStarted() && clientA.sessionStarted() && clientB.sessionStarted(),
            "lockstep session failed to start");
  }

  // Pump one lockstep frame through wire encode/decode + host aggregation + PRNG check.
  void exchangeFrame(std::uint32_t frame, std::uint32_t prngA, std::uint32_t prngB,
                     const std::vector<game::Pe32LockstepEvent> &eventsA) {
    clientA.recordLocalPrngWord(frame, prngA);
    clientB.recordLocalPrngWord(frame, prngB);
    for (const auto &ev : eventsA)
      require(clientA.queueLocalEvent(ev), "lockstep queueLocalEvent failed");

    const auto pktA = clientA.buildClientFramePacket(frame, prngA);
    const auto pktB = clientB.buildClientFramePacket(frame, prngB);
    for (const auto &pkt : {pktA, pktB}) {
      std::vector<std::uint8_t> wire;
      std::string err;
      require(game::encodeLockstepPacket(pkt, wire, &err), "encode client frame: " + err);
      game::Pe32LockstepPacket dec{};
      require(game::decodeLockstepPacket(wire, dec, &err), "decode client frame: " + err);
      std::vector<game::Pe32LockstepPacket> bcasts;
      require(host.ingestClientPacket(dec, bcasts), "host ingest client frame");
      for (const auto &bc : bcasts) {
        std::vector<std::uint8_t> bwire;
        require(game::encodeLockstepPacket(bc, bwire, &err), "encode host frame: " + err);
        game::Pe32LockstepPacket bdec{};
        require(game::decodeLockstepPacket(bwire, bdec, &err), "decode host frame: " + err);
        require(clientA.ingestHostPacket(bdec), "clientA ingest host frame");
        require(clientB.ingestHostPacket(bdec), "clientB ingest host frame");
      }
    }

    require(clientA.canAdvanceFrame(frame) && clientB.canAdvanceFrame(frame),
            "lockstep clients cannot advance frame " + std::to_string(frame));
    const auto repA = clientA.executeFrame(frame);
    const auto repB = clientB.executeFrame(frame);
    require(repA.status == game::Pe32FrameExecuteStatus::Executed &&
                repB.status == game::Pe32FrameExecuteStatus::Executed,
            "lockstep PRNG desync or failure at frame " + std::to_string(frame) + ": " +
                repA.diagnostic + " / " + repB.diagnostic);
    require(!clientA.desynced() && !clientB.desynced(),
            "lockstep client marked desynced at frame " + std::to_string(frame));
  }
};

struct EdgeTargets {
  std::vector<game::Handle> selfWizard;
  std::vector<game::Handle> rivalWizards;
  std::vector<game::Handle> friendlyCreatures;
  std::vector<game::Handle> hostileCreatures;
  std::vector<game::Handle> flyingUnits;
  std::vector<game::Handle> illusions;
  std::vector<game::Handle> lowHpUnits;
  std::vector<game::Handle> corpses;
};

EdgeTargets collectEdgeTargets(const cs::Continuation &c) {
  EdgeTargets out;
  for (unsigned i = 0u; i < c.world.creatures.size(); ++i) {
    const auto &a = c.world.creatures[i];
    const game::Handle h{i, c.generations.at(i)};
    if (a.ai.active && a.ai.health == 0u && (a.ai.corpseA != 0u || a.ai.corpseB != 0u)) {
      out.corpses.push_back(h);
      continue;
    }
    if (!a.ai.active || a.ai.health == 0u)
      continue;
    if (a.ai.kind == 0u && a.block7c == 0u) {
      if (a.ai.owner == 0)
        out.selfWizard.push_back(h);
      else
        out.rivalWizards.push_back(h);
    } else {
      if (a.ai.owner == 0)
        out.friendlyCreatures.push_back(h);
      else
        out.hostileCreatures.push_back(h);
    }
    if (a.ai.flying != 0u || a.flag104 != 0u)
      out.flyingUnits.push_back(h);
    if (a.block7c != 0u)
      out.illusions.push_back(h);
    if (a.ai.maximumHealth > 0u && a.ai.health * 2u <= a.ai.maximumHealth)
      out.lowHpUnits.push_back(h);
  }
  return out;
}

struct FuzzArmStats {
  unsigned ticks = 0;
  unsigned reloads = 0;
  unsigned commandsIssued = 0;
  unsigned commandsAccepted = 0;
  unsigned commandsRejected = 0;
  unsigned distinctSpellsAccepted = 0;
  unsigned totalCasts = 0;
  unsigned totalSummons = 0;
  unsigned totalImpacts = 0;
  unsigned totalSubversions = 0;
  unsigned totalTeleports = 0;
  unsigned totalDispels = 0;
  unsigned totalTerrainEdits = 0;
  unsigned maxSlotGeneration = 1;
  double maxTickMs = 0.0;
  double wallMs = 0.0;
};

// Issue an identical command to both peerA and peerB and assert BOTH agree on accept vs reject.
bool issueLockstepCommand(game::CreatureRuleSession &peerA,
                          game::CreatureRuleSession &peerB,
                          const game::CreatureIntent &intent,
                          const std::string &ctx,
                          FuzzArmStats &stats) {
  ++stats.commandsIssued;
  bool okA = false;
  bool okB = false;
  std::string errA;
  std::string errB;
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
          ctx + ": lockstep command accept/reject divergence for spell=" +
              std::to_string(intent.spell) + " kind=" + std::to_string(unsigned(intent.kind)) +
              " A=" + (okA ? "OK" : errA) + " B=" + (okB ? "OK" : errB));
  if (okA)
    ++stats.commandsAccepted;
  else
    ++stats.commandsRejected;
  return okA;
}

game::CreatureIntent buildEdgeSpellIntent(const cs::Continuation &c,
                                          unsigned spell,
                                          const EdgeTargets &targets,
                                          SplitMix32 &rng,
                                          bool preferCrowdedPocket) {
  const auto &wiz = c.world.creatures.at(0);
  const game::Handle wizH{0u, c.generations.at(0)};
  game::CreatureIntent intent{wizH, game::CreatureOrderKind::cast, {}, {}};
  intent.spell = spell;

  const auto dims = c.world.dimensions;
  auto wrappedDist2 = [&](const cs::model::Cell &a, const cs::model::Cell &b) -> int {
    int dx = std::abs(a.x - b.x);
    int dy = std::abs(a.y - b.y);
    if (dims.x > 0 && dx > dims.x / 2)
      dx = dims.x - dx;
    if (dims.y > 0 && dy > dims.y / 2)
      dy = dims.y - dy;
    return dx * dx + dy * dy;
  };
  const int spellRange =
      (c.native.wizards && spell < c.native.wizards->spells.size() &&
       c.native.wizards->spells[spell].range > 0)
          ? c.native.wizards->spells[spell].range
          : 12;
  const int maxRange2 = spellRange * spellRange;

  auto pickInRange = [&](const std::vector<game::Handle> &v) -> std::optional<game::Handle> {
    std::vector<game::Handle> near;
    for (const auto &h : v) {
      if (wrappedDist2(wiz.ai.position, c.world.creatures.at(h.slot).ai.position) <= maxRange2)
        near.push_back(h);
    }
    if (!near.empty())
      return near[rng.range(unsigned(near.size()))];
    return std::nullopt;
  };
  auto pick = [&](const std::vector<game::Handle> &v) -> std::optional<game::Handle> {
    if (auto near = pickInRange(v))
      return near;
    if (v.empty())
      return std::nullopt;
    return v[rng.range(unsigned(v.size()))];
  };
  auto clampGroundNearWizard =
      [&](const cs::model::Cell &goal) -> decltype(intent.position) {
    const int d2 = wrappedDist2(wiz.ai.position, goal);
    if (d2 <= maxRange2)
      return {goal.x, goal.y, goal.z};
    int dx = goal.x - wiz.ai.position.x;
    int dy = goal.y - wiz.ai.position.y;
    const double len = std::sqrt(double(dx * dx + dy * dy));
    if (len < 1e-6)
      return {wiz.ai.position.x, wiz.ai.position.y, wiz.ai.position.z};
    const double step = std::max(1.0, double(spellRange) - 1.0);
    const int tx = std::clamp(wiz.ai.position.x + int(std::round(dx / len * step)), 1,
                              std::max(1, dims.x - 2));
    const int ty = std::clamp(wiz.ai.position.y + int(std::round(dy / len * step)), 1,
                              std::max(1, dims.y - 2));
    return {tx, ty, wiz.ai.position.z};
  };

  if (cs::isSummonSpell(spell)) {
    const int radius = preferCrowdedPocket ? 2 : std::min(5, std::max(2, spellRange - 1));
    const int tx = std::clamp(wiz.ai.position.x + int(rng.range(unsigned(radius * 2 + 1))) - radius,
                              1, std::max(1, dims.x - 2));
    const int ty = std::clamp(wiz.ai.position.y + int(rng.range(unsigned(radius * 2 + 1))) - radius,
                              1, std::max(1, dims.y - 2));
    intent.position = {tx, ty, wiz.ai.position.z};
    return intent;
  }

  if (spell == 52u) { // Raise Dead: deliberately try corpses first, else ground near wizard
    if (auto corpse = pickInRange(targets.corpses)) {
      intent.target = *corpse;
      const auto &ca = c.world.creatures.at(corpse->slot);
      intent.position = {ca.ai.position.x, ca.ai.position.y, ca.ai.position.z};
      return intent;
    }
    intent.position = {std::clamp(wiz.ai.position.x + int(rng.range(5u)) - 2, 1,
                                  std::max(1, dims.x - 2)),
                       std::clamp(wiz.ai.position.y + int(rng.range(5u)) - 2, 1,
                                  std::max(1, dims.y - 2)),
                       wiz.ai.position.z};
    return intent;
  }

  if (spell == 86u) { // Illusion: stress wizard-self, rival-wizard, illusion-of-illusion, flying, creatures
    const unsigned mode = rng.range(5u);
    std::optional<game::Handle> chosen;
    if (mode == 0u)
      chosen = pickInRange(targets.selfWizard);
    else if (mode == 1u)
      chosen = pickInRange(targets.rivalWizards);
    else if (mode == 2u)
      chosen = pickInRange(targets.illusions);
    else if (mode == 3u)
      chosen = pickInRange(targets.flyingUnits);
    if (!chosen)
      chosen = pickInRange(targets.hostileCreatures);
    if (!chosen)
      chosen = pickInRange(targets.friendlyCreatures);
    if (!chosen)
      chosen = wizH;
    intent.target = *chosen;
    const auto &ta = c.world.creatures.at(chosen->slot);
    intent.position = {ta.ai.position.x, ta.ai.position.y, ta.ai.position.z};
    return intent;
  }

  if (cs::spellTargetsGround(spell)) {
    // 65% target right under an enemy/living creature (clamped in range!), 35% target crowded pocket
    if (rng.range(3u) != 0u) {
      std::optional<game::Handle> anchor = pickInRange(targets.hostileCreatures);
      if (!anchor)
        anchor = pickInRange(targets.rivalWizards);
      if (!anchor)
        anchor = pick(targets.hostileCreatures);
      if (!anchor)
        anchor = pick(targets.rivalWizards);
      if (!anchor)
        anchor = pick(targets.friendlyCreatures);
      if (!anchor)
        anchor = wizH;
      const auto &ta = c.world.creatures.at(anchor->slot);
      intent.position = clampGroundNearWizard(ta.ai.position);
    } else {
      const int rad = preferCrowdedPocket ? 2 : std::min(6, std::max(2, spellRange - 1));
      const int tx = std::clamp(wiz.ai.position.x + int(rng.range(unsigned(rad * 2 + 1))) - rad, 1,
                                std::max(1, dims.x - 2));
      const int ty = std::clamp(wiz.ai.position.y + int(rng.range(unsigned(rad * 2 + 1))) - rad, 1,
                                std::max(1, dims.y - 2));
      intent.position = {tx, ty, wiz.ai.position.z};
    }
    return intent;
  }

  // Actor-targeted spell: prefer IN-RANGE targets matching hostility (plus occasional
  // adversarial corpse/illusion/wrong-side targets to stress rejection & rollback paths!).
  const bool hostile = enc::spellIsHostileActorTarget(spell);
  std::optional<game::Handle> chosen;
  const unsigned roll = rng.range(12u);
  if (roll == 0u) {
    chosen = pickInRange(targets.corpses);
    if (!chosen)
      chosen = pickInRange(targets.illusions);
  } else if (hostile) {
    if (spell == 54u || spell == 97u || spell == 101u || spell == 50u) {
      // Subversion / Hypnotic Gaze / Lure: prioritize living non-wizard hostile creatures in range!
      chosen = pickInRange(targets.hostileCreatures);
      if (!chosen)
        chosen = pickInRange(targets.rivalWizards);
    } else if (roll <= 2u) {
      chosen = pickInRange(targets.lowHpUnits);
    } else if (roll <= 4u) {
      chosen = pickInRange(targets.flyingUnits);
    }
    if (!chosen)
      chosen = pickInRange(targets.hostileCreatures);
    if (!chosen)
      chosen = pickInRange(targets.rivalWizards);
    if (!chosen)
      chosen = pick(targets.hostileCreatures);
    if (!chosen)
      chosen = pick(targets.rivalWizards);
  } else {
    if (spell == 42u || spell == 60u || spell == 79u || spell == 90u) {
      // Blood Lust / Unsummon / Sacrifice / Creature Explode: target friendly creatures!
      chosen = pickInRange(targets.friendlyCreatures);
    }
    if (!chosen && roll <= 4u)
      chosen = pickInRange(targets.friendlyCreatures);
    if (!chosen && roll <= 6u)
      chosen = pickInRange(targets.illusions);
    if (!chosen)
      chosen = wizH;
  }
  if (!chosen)
    chosen = wizH;
  intent.target = *chosen;
  const auto &ta = c.world.creatures.at(chosen->slot);
  intent.position = {ta.ai.position.x, ta.ai.position.y, ta.ai.position.z};
  return intent;
}

FuzzArmStats runEdgeLockstepArm(const std::string &armName,
                                const std::filesystem::path &installRoot,
                                const enc::RealmBattleRequest &req,
                                const std::vector<unsigned> &spellPool,
                                unsigned seed,
                                unsigned totalTicks,
                                unsigned reloadEveryTicks,
                                bool preferCrowdedPocket,
                                bool interruptMidWindup,
                                bool forceNonOriginalRules = false) {
  const auto t0 = std::chrono::steady_clock::now();
  const auto bytes = enc::loadRealmBattleInputs(installRoot, req);
  auto profile = enc::decodeInputs(bytes);
  if (forceNonOriginalRules && profile.initial.native.wizards)
    profile.initial.native.wizards->economy.originalRules = false;

  auto peerA = enc::create(profile, seed);
  auto peerB = enc::create(profile, seed);
  LockstepHarness lockstep;

  SplitMix32 rng(seed * 2654435761u + 97u);
  FuzzArmStats stats{};
  std::set<unsigned> acceptedSpells;
  std::vector<unsigned> pendingSweep = spellPool;

  for (unsigned t = 1u; t <= totalTicks; ++t) {
    std::optional<cs::Continuation> stA, stB;
    const auto &cA = liveContinuationOf(peerA, stA);
    const auto &cB = liveContinuationOf(peerB, stB);

    // 1. Exchange real wire-serialized Pe32Lockstep frame + PRNG validation BEFORE stepping.
    std::vector<game::Pe32LockstepEvent> wireEvents;
    if (!cA.world.creatures.empty() && cA.world.creatures[0].ai.active &&
        cA.world.creatures[0].ai.health > 0u) {
      const auto targets = collectEdgeTargets(cA);

      // Early point-blank teleport bootstrap: close distance onto the nearest rival wizard
      // so ALL hostile spells (Subversion, Bury, Disenchant, Hypnotic Gaze, Lightning,
      // Fireball, Raise Dead, Illusion) actually land inside an active brawl!
      if ((t == 1u || t == 3u || t == 25u) && !targets.rivalWizards.empty() &&
          !interruptMidWindup) {
        const auto &wiz = cA.world.creatures[0];
        const auto &rival = cA.world.creatures[targets.rivalWizards[0].slot];
        const int dx = rival.ai.position.x - wiz.ai.position.x;
        const int dy = rival.ai.position.y - wiz.ai.position.y;
        if (dx * dx + dy * dy > 36) {
          game::CreatureIntent tp{game::Handle{0u, cA.generations.at(0)},
                                  game::CreatureOrderKind::cast,
                                  {},
                                  {}};
          tp.spell = 55u;
          const double len = std::sqrt(double(dx * dx + dy * dy));
          const double hop = std::min(len - 2.0, 9.0);
          const auto dims = cA.world.dimensions;
          tp.position = {
              std::clamp(wiz.ai.position.x + int(std::round(dx / len * hop)), 1,
                         std::max(1, dims.x - 2)),
              std::clamp(wiz.ai.position.y + int(std::round(dy / len * hop)), 1,
                         std::max(1, dims.y - 2)),
              wiz.ai.position.z};
          if (issueLockstepCommand(peerA, peerB, tp, armName + "@tp_t" + std::to_string(t),
                                   stats)) {
            acceptedSpells.insert(55u);
          }
        }
      }

      // Issue 1..3 spell/movement/interruption commands every tick to saturate all edge cases!
      const unsigned attempts = !pendingSweep.empty() ? 3u : 2u;
      for (unsigned k = 0u; k < attempts; ++k) {
        std::optional<cs::Continuation> curSt;
        const auto &cur = liveContinuationOf(peerA, curSt);
        if (!cur.world.creatures[0].ai.active || cur.world.creatures[0].ai.health == 0u)
          break;
        const auto curTargets = collectEdgeTargets(cur);

        // Mid-windup interruption stress when a pendingCast is active
        if (interruptMidWindup && cur.native.wizards && !cur.native.wizards->controllers.empty() &&
            cur.native.wizards->controllers[0].pendingCast.has_value() && rng.range(3u) == 0u) {
          const auto wizPos = cur.world.creatures[0].ai.position;
          const auto dims = cur.world.dimensions;
          game::CreatureIntent mv{};
          mv.actor = game::Handle{0u, cur.generations.at(0)};
          mv.kind =
              (rng.range(2u) == 0u) ? game::CreatureOrderKind::move : game::CreatureOrderKind::clear;
          mv.position = {std::clamp(wizPos.x + int(rng.range(5u)) - 2, 1, std::max(1, dims.x - 2)),
                         std::clamp(wizPos.y + int(rng.range(5u)) - 2, 1, std::max(1, dims.y - 2)),
                         wizPos.z};
          (void)issueLockstepCommand(peerA, peerB, mv, armName + "@t" + std::to_string(t), stats);
          continue;
        }

        // Prioritize un-accepted spells from pendingSweep (retrying later if out of range / no target).
        unsigned spell = 0u;
        bool fromSweep = false;
        std::size_t sweepIdx = 0u;
        if (!pendingSweep.empty() && (k == 0u || rng.range(2u) == 0u)) {
          sweepIdx = (t + k) % pendingSweep.size();
          spell = pendingSweep[sweepIdx];
          fromSweep = true;
        } else {
          spell = spellPool[rng.range(unsigned(spellPool.size()))];
        }
        const auto intent =
            buildEdgeSpellIntent(cur, spell, curTargets, rng, preferCrowdedPocket);
        const bool ok =
            issueLockstepCommand(peerA, peerB, intent, armName + "@t" + std::to_string(t), stats);
        if (ok) {
          acceptedSpells.insert(spell);
          if (fromSweep)
            pendingSweep.erase(pendingSweep.begin() + std::ptrdiff_t(sweepIdx));
          game::Pe32LockstepEvent ev{};
          ev.opcode = static_cast<std::uint8_t>(game::Pe32LockstepOpcode::SpellCast);
          ev.peerSlot = 1u;
          ev.arg0 = spell;
          ev.arg1 = intent.target ? std::int32_t(intent.target->slot) : -1;
          ev.arg2 = (intent.position.x << 16) | (intent.position.y & 0xffff);
          ev.arg3 = intent.position.z;
          wireEvents.push_back(ev);

          // Periodically fire duplicate same-tick cast to assert RBF-08 guard parity!
          if (t % 11u == 0u) {
            (void)issueLockstepCommand(peerA, peerB, intent,
                                       armName + "@dup_t" + std::to_string(t), stats);
          }
        }
      }

      // Periodically command friendly summons to attack rival wizards/creatures to generate
      // corpses, low-HP targets, and melee piles.
      if (t % 5u == 0u && !targets.friendlyCreatures.empty()) {
        std::optional<game::Handle> enemy =
            !targets.hostileCreatures.empty()
                ? std::optional<game::Handle>(
                      targets.hostileCreatures[rng.range(unsigned(targets.hostileCreatures.size()))])
                : (!targets.rivalWizards.empty()
                       ? std::optional<game::Handle>(
                             targets.rivalWizards[rng.range(unsigned(targets.rivalWizards.size()))])
                       : std::nullopt);
        if (enemy) {
          (void)enc::targetGroup(peerA, targets.friendlyCreatures, *enemy, false, false);
          (void)enc::targetGroup(peerB, targets.friendlyCreatures, *enemy, false, false);
        }
      }
    }

    lockstep.exchangeFrame(t - 1u, prngWordOf(cA), prngWordOf(cB), wireEvents);

    // 2. Step both peers and measure tick latency.
    const auto tickStart = std::chrono::steady_clock::now();
    peerA.step();
    peerB.step();
    const double tickMs =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tickStart)
            .count();
    stats.maxTickMs = std::max(stats.maxTickMs, tickMs);
    require(tickMs < 10000.0,
            armName + ": tick " + std::to_string(t) + " exceeded livelock cap (" +
                std::to_string(tickMs) + " ms)");

    // 3. Assert per-tick structural invariants + EVERY-TICK bit-exact lockstep parity!
    std::optional<cs::Continuation> postA, postB;
    const auto &afterA = liveContinuationOf(peerA, postA);
    const auto &afterB = liveContinuationOf(peerB, postB);
    assertSimulationInvariants(afterA, profile, armName + " peerA@t" + std::to_string(t));
    assertSimulationInvariants(afterB, profile, armName + " peerB@t" + std::to_string(t));

    const std::string digA = fullStateDigest(afterA);
    const std::string digB = fullStateDigest(afterB);
    require(digA == digB, armName + " lockstep desync at tick " + std::to_string(t) + " " +
                              firstDiffContext(digA, digB));

    // 4. Rolling mid-action cold snapshot reload on peerB + byte-for-byte snapshot parity!
    if (reloadEveryTicks > 0u && t % reloadEveryTicks == 0u) {
      const game::Bytes snapA = game::encodeSnapshot(peerA.world().state());
      const game::Bytes snapB = game::encodeSnapshot(peerB.world().state());
      require(snapA == snapB,
              armName + " raw snapshot byte divergence between peerA and peerB at tick " +
                  std::to_string(t) + " (sizeA=" + std::to_string(snapA.size()) +
                  ", sizeB=" + std::to_string(snapB.size()) + ")");
      peerB = coldReloadSession(peerB, profile);
      ++stats.reloads;
      std::optional<cs::Continuation> postReload;
      const auto &reloadedB = liveContinuationOf(peerB, postReload);
      assertSimulationInvariants(reloadedB, profile, armName + " reloadB@t" + std::to_string(t));
      const std::string digR = fullStateDigest(reloadedB);
      require(digA == digR, armName + " post-reload mismatch at tick " + std::to_string(t) + " " +
                                firstDiffContext(digA, digR));
      const game::Bytes snapR = game::encodeSnapshot(peerB.world().state());
      require(snapA == snapR,
              armName + " post-reload raw snapshot byte divergence at tick " + std::to_string(t) +
                  " (sizeA=" + std::to_string(snapA.size()) +
                  ", sizeR=" + std::to_string(snapR.size()) + ")");
    }

    for (unsigned g : afterA.generations)
      stats.maxSlotGeneration = std::max(stats.maxSlotGeneration, g);
  }

  std::optional<cs::Continuation> finSt;
  const auto &fin = liveContinuationOf(peerA, finSt);
  stats.ticks = totalTicks;
  stats.distinctSpellsAccepted = unsigned(acceptedSpells.size());
  if (fin.native.wizards) {
    stats.totalCasts = fin.native.wizards->casts;
    stats.totalSummons = fin.native.wizards->summons;
    stats.totalImpacts = fin.native.wizards->impacts;
    stats.totalSubversions = fin.native.wizards->subversions;
    stats.totalTeleports = fin.native.wizards->teleports;
    stats.totalDispels = fin.native.wizards->dispels;
    stats.totalTerrainEdits = fin.native.wizards->terrainEdits;
  }
  stats.wallMs =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();

  std::cout << "[SPELL_LOCKSTEP PASS] " << std::left << std::setw(34) << armName
            << " ticks=" << stats.ticks << " reloads=" << stats.reloads
            << " spells=" << stats.distinctSpellsAccepted << "/" << spellPool.size()
            << " casts=" << stats.totalCasts << " sum=" << stats.totalSummons
            << " imp=" << stats.totalImpacts << " sub=" << stats.totalSubversions
            << " tp=" << stats.totalTeleports << " disp=" << stats.totalDispels
            << " ter=" << stats.totalTerrainEdits << " maxGen=" << stats.maxSlotGeneration
            << " maxTickMs=" << std::fixed << std::setprecision(1) << stats.maxTickMs
            << " wallMs=" << std::setprecision(0) << stats.wallMs << "\n"
            << std::flush;
  return stats;
}

} // namespace

int main(int argc, char **argv) try {
  if (argc < 2) {
    std::cerr << "Usage: native-spell-edge-lockstep-fuzz-test <install-root> "
                 "[--ticks N] [--seed N]\n";
    return 2;
  }
  const std::filesystem::path installRoot(argv[1]);
  unsigned baseTicks = 160u;
  unsigned seedBase = 1001u;
  std::string armFilter;
  for (int i = 2; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--ticks" && i + 1 < argc)
      baseTicks = static_cast<unsigned>(std::stoul(argv[++i]));
    else if (arg == "--seed" && i + 1 < argc)
      seedBase = static_cast<unsigned>(std::stoul(argv[++i]));
    else if (arg == "--arm" && i + 1 < argc)
      armFilter = argv[++i];
  }
  auto wantArm = [&](const std::string &name) {
    return armFilter.empty() || name.find(armFilter) != std::string::npos;
  };

  const auto all74 = allPlayableSpells();
  require(all74.size() >= 60u, "expected >= 60 playable spells in catalog");

  // Arm 1: All-74-Spell Systematic Edge-Target Matrix (4-Wiz FFA, all 23 species, 0-windup)
  if (wantArm("Arm1_All74Spells_EdgeMatrix")) {
    enc::RealmBattleRequest req;
    req.realm = "Greek/Plains";
    req.section = "GPsec01";
    req.summonRoster = enc::allCreatureSpecies();
    req.initialGuards = {{1u, 0u}, {3u, 0u}, {15u, 1u}, {21u, 1u}, {10u, 2u}, {17u, 3u}};
    req.poolCapacity = 36u;
    req.startingMana = 10000u;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = true;
    req.defaultCastWindup = 0u;
    req.extraSpells = all74;
    req.wizards = {
        {"Wizards/_start.wzd", 0u, true, false},
        {"Wizards/Celtic11.wzd", 1u, false, true},
        {"Wizards/Greek11.wzd", 2u, false, true},
        {"Wizards/Medieval11.wzd", 3u, false, true},
    };
    const auto st = runEdgeLockstepArm("Arm1_All74Spells_EdgeMatrix", installRoot, req, all74,
                                       seedBase + 1u, baseTicks, 13u, false, false);
    if (baseTicks >= 100u) {
      require(st.distinctSpellsAccepted >= 45u && st.totalCasts >= 50u,
              "Arm 1 expected broad 74-spell execution coverage");
    } else {
      require(st.distinctSpellsAccepted >= 25u && st.totalCasts >= 20u,
              "Arm 1 expected broad short-run spell coverage");
    }
  }

  // Arm 2: Subversion + Illusion + Polymorph + Unsummon + Raise Dead + Dispel Slot-Recycle Cascade
  if (wantArm("Arm2_IllusionSubvertRecycle")) {
    const std::vector<unsigned> cascadeSpells = {
        1u, 10u, 15u, 17u, 21u, 41u, 42u, 43u, 52u, 54u, 55u, 80u, 86u, 87u, 90u};
    enc::RealmBattleRequest req;
    req.realm = "Celtic/Forest";
    req.section = "CFsec01";
    req.summonRoster = enc::allCreatureSpecies();
    req.initialGuards = {{10u, 0u}, {15u, 1u}, {17u, 2u}, {21u, 3u}};
    req.poolCapacity = 20u; // Tight pool forces rapid generation rebirth & slot recycling!
    req.startingMana = 5000u;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = true;
    req.defaultCastWindup = 0u;
    req.extraSpells = all74;
    req.wizards = {
        {"Wizards/_start.wzd", 0u, true, false},
        {"Wizards/Celtic11.wzd", 1u, false, true},
        {"Wizards/Greek11.wzd", 2u, false, true},
        {"Wizards/Medieval11.wzd", 3u, false, true},
    };
    (void)runEdgeLockstepArm("Arm2_IllusionSubvertRecycle", installRoot, req, cascadeSpells,
                             seedBase + 2u, baseTicks, 11u, false, false);
  }

  // Arm 3: Crowded Pocket + Terrain Deformation + Tornado + Teleport + Illusion Storm
  if (wantArm("Arm3_CrowdedPocket_TerrainStorm")) {
    const std::vector<unsigned> pocketSpells = {
        10u, 12u, 16u, 34u, 38u, 52u, 55u, 58u, 65u, 69u, 70u, 75u, 86u, 88u, 91u, 92u};
    enc::RealmBattleRequest req;
    req.realm = "Celtic/Forest";
    req.section = "CFsec01";
    req.summonRoster = enc::allCreatureSpecies();
    req.initialGuards = {{10u, 0u}, {12u, 0u}, {16u, 0u}, {10u, 1u}, {15u, 1u}};
    req.poolCapacity = 32u;
    req.startingMana = 5000u;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = true;
    req.defaultCastWindup = 0u;
    req.extraSpells = all74;
    req.wizards = {
        {"Wizards/_start.wzd", 0u, true, false},
        {"Wizards/Medieval11.wzd", 1u, false, true},
    };
    (void)runEdgeLockstepArm("Arm3_CrowdedPocket_TerrainStorm", installRoot, req, pocketSpells,
                             seedBase + 3u, baseTicks, 13u, true, false);
  }

  // Arm 4: Mid-Windup Interruption + Target-Death-In-Flight Stress (windup=4)
  if (wantArm("Arm4_MidWindup_InterruptStress")) {
    enc::RealmBattleRequest req;
    req.realm = "Greek/Plains";
    req.section = "GPsec01";
    req.summonRoster = enc::allCreatureSpecies();
    req.initialGuards = {{10u, 0u}, {10u, 1u}, {16u, 1u}, {17u, 2u}};
    req.poolCapacity = 32u;
    req.startingMana = 5000u;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = true;
    req.defaultCastWindup = 4u;
    req.extraSpells = all74;
    req.wizards = {
        {"Wizards/_start.wzd", 0u, true, false},
        {"Wizards/Celtic11.wzd", 1u, false, true},
        {"Wizards/Greek11.wzd", 2u, false, true},
    };
    (void)runEdgeLockstepArm("Arm4_MidWindup_InterruptStress", installRoot, req, all74,
                             seedBase + 4u, baseTicks, 9u, false, true);
  }

  // Arm 5: 8-Wizard Max-Density Chaos Lockstep + Rolling Reload
  if (wantArm("Arm5_8Wiz_MaxDensity_Lockstep")) {
    enc::RealmBattleRequest req;
    req.realm = "Celtic/Plains";
    req.section = "CPsec01";
    req.summonRoster = enc::allCreatureSpecies();
    req.poolCapacity = 48u;
    req.startingMana = 5000u;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = true;
    req.defaultCastWindup = 0u;
    req.extraSpells = all74;
    req.wizards = {
        {"Wizards/_start.wzd", 0u, true, false},
        {"Wizards/Celtic11.wzd", 1u, false, true},
        {"Wizards/Greek11.wzd", 2u, false, true},
        {"Wizards/Medieval11.wzd", 3u, false, true},
        {"Wizards/Celtic11.wzd", 4u, false, true},
        {"Wizards/Greek11.wzd", 5u, false, true},
        {"Wizards/Medieval11.wzd", 6u, false, true},
        {"Wizards/Celtic11.wzd", 7u, false, true},
    };
    (void)runEdgeLockstepArm("Arm5_8Wiz_MaxDensity_Lockstep", installRoot, req, all74,
                             seedBase + 5u, baseTicks, 17u, false, false);
  }

  // Arm 6: Point-Blank Brawl + Non-OriginalRules Bury Terrain Deformation + Dispel/Subvert Storm
  if (wantArm("Arm6_TerrainBury_DispelStorm")) {
    const std::vector<unsigned> brawlTerrainSpells = {
        1u,  10u, 15u, 17u, 21u, 33u, 34u, 35u, 38u, 41u, 42u, 43u, 44u, 46u, 50u,
        52u, 54u, 55u, 58u, 60u, 62u, 65u, 68u, 69u, 70u, 71u, 72u, 75u, 76u, 77u,
        79u, 80u, 81u, 86u, 87u, 88u, 89u, 90u, 91u, 92u, 97u, 100u, 101u};
    enc::RealmBattleRequest req;
    req.realm = "Celtic/Forest";
    req.section = "CFsec01";
    req.summonRoster = enc::allCreatureSpecies();
    req.initialGuards = {{10u, 0u}, {15u, 0u}, {10u, 1u}, {15u, 1u}, {17u, 2u}, {21u, 2u}};
    req.poolCapacity = 24u;
    req.startingMana = 10000u;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = true;
    req.defaultCastWindup = 0u;
    req.extraSpells = all74;
    req.wizards = {
        {"Wizards/_start.wzd", 0u, true, false},
        {"Wizards/Celtic11.wzd", 1u, false, true},
        {"Wizards/Greek11.wzd", 2u, false, true},
    };
    const auto st =
        runEdgeLockstepArm("Arm6_TerrainBury_DispelStorm", installRoot, req, brawlTerrainSpells,
                           seedBase + 6u, baseTicks, 11u, true, false, true);
    require(st.totalTerrainEdits > 0u, "Arm 6 expected real terrain edits to execute");
  }

  std::cout << "native-spell-edge-lockstep-fuzz-test: ALL 6 ARMS PASSED\n";
  return 0;
} catch (const std::exception &ex) {
  std::cerr << "native-spell-edge-lockstep-fuzz-test FAIL: " << ex.what() << "\n";
  return 1;
}
