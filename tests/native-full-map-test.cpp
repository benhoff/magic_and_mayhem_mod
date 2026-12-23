#include "../apps/native-encounter/commander.hpp"
#include "../apps/native-encounter/encounter.hpp"
#include "../apps/command-session/native_geometry.hpp"
#include "../game/persistence/snapshot.hpp"
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace mnm;

void require(bool condition, const char *message) {
  if (!condition)
    throw std::runtime_error(message);
}

template <class Fn> void expectFailure(Fn fn, const char *label) {
  bool failed = false;
  try {
    fn();
  } catch (const std::exception &) {
    failed = true;
  }
  if (!failed)
    throw std::runtime_error(std::string("Expected refusal: ") + label);
}

} // namespace

int main(int argc, char **argv) try {
  require(argc == 2, "usage: native-full-map-test INSTALL_ROOT");
  const std::filesystem::path install(argv[1]);
  const auto started = std::chrono::steady_clock::now();

  // 1. Cross-realm full-map + MPS loading across 6 realms (Celtic, Greek,
  // Medieval), removing the 32x32 CPsec01 crop lock.
  struct RealmCase {
    const char *realm;
    const char *section;
    int expectedW, expectedH, expectedZ;
    std::vector<encounter::SkirmishUnitSpec> units;
    unsigned seed;
    unsigned ticks;
  };
  const std::vector<RealmCase> realms = {
      {"Celtic/Forest", "CFsec01", 40, 40, 19, {{5, 0}, {21, 1}}, 17, 384},
      {"Celtic/Plains", "CPsec01", 40, 40, 23, {{2, 0}, {17, 1}}, 17, 384},
      {"Celtic/Swamp", "CSsec00", 40, 40, 23, {{3, 0}, {19, 1}}, 42, 384},
      {"Greek/Plains", "GPsec01", 40, 40, 24, {{5, 0}, {17, 1}}, 91, 384},
      {"Medieval/Camelot", "MCsec00", 40, 40, 15, {{7, 0}, {21, 1}}, 23, 384},
      {"Medieval/Forest", "MFsec01", 20, 20, 25, {{1, 0}, {16, 1}}, 17, 384},
  };

  unsigned totalRealmTicks = 0, totalRealmHits = 0, totalMpsAnchors = 0;
  for (const auto &rc : realms) {
    encounter::RealmMapRequest req;
    req.realm = rc.realm;
    req.section = rc.section;
    req.loadMps = true;
    const auto bytes = encounter::loadRealmMapSkirmishInputs(install, req, rc.units);
    require(encounter::isRealmMapSkirmish(bytes), "MNMMAP01 magic missing");
    auto profile = encounter::decodeInputs(bytes);
    const auto dims = profile.initial.world.dimensions;
    require(dims.x == rc.expectedW && dims.y == rc.expectedH && dims.z == rc.expectedZ,
            rc.section);
    require(profile.mps.has_value() && !profile.mps->wizardAnchors.empty() &&
                !profile.mps->powerPoints.empty(),
            "expected MPS wizard anchors and power points");
    totalMpsAnchors += unsigned(profile.mps->wizardAnchors.size() +
                                profile.mps->powerPoints.size() +
                                profile.mps->creatures.size());

    auto live = encounter::createLive(profile, rc.seed);
    // Issue explicit attack commands so every species pair (including timid
    // species like Brownie/Unicorn) engages across full realm geometry.
    const auto &init = live.continuation();
    live.command({{0, init.generations[0]},
                  game::CreatureOrderKind::attack,
                  {},
                  game::Handle{1, init.generations[1]}});
    live.command({{1, init.generations[1]},
                  game::CreatureOrderKind::attack,
                  {},
                  game::Handle{0, init.generations[0]}});

    unsigned moved = 0;
    bool checkedColdResume = false;
    for (unsigned t = 0; t < rc.ticks; ++t) {
      const auto prev0 = live.continuation().world.creatures[0].finePosition;
      const auto prev1 = live.continuation().world.creatures[1].finePosition;
      if (t == 64) {
        const auto savedBytes = game::encodeSnapshot(live.exportState());
        auto restoredState = game::decodeSnapshot(savedBytes);
        auto coldProfile = encounter::decodeInputs(restoredState.campaign);
        auto coldLive = command_session::LiveSession::fromState(
            restoredState, encounter::runtime(coldProfile));
        live.step();
        coldLive.step();
        require(game::encodeSnapshot(live.exportState()) ==
                    game::encodeSnapshot(coldLive.exportState()),
                "realm full-map cold resume diverged");
        checkedColdResume = true;
      } else {
        live.step();
      }
      ++totalRealmTicks;
      if (!(prev0 == live.continuation().world.creatures[0].finePosition) ||
          !(prev1 == live.continuation().world.creatures[1].finePosition))
        ++moved;
    }
    require(checkedColdResume && moved > 0, rc.section);
    const auto stats = encounter::statistics(live.continuation());
    require(stats.hits > 0 && stats.damage > 0, rc.section);
    totalRealmHits += stats.hits;

    // Dead actors that completed removal must hold zero cell occupancy.
    for (const auto &a : live.continuation().world.creatures) {
      if (!a.ai.active) {
        require(a.ai.health == 0, "dead actor retained health");
        for (const auto &cell : live.continuation().native.cells)
          require(cell.occupant != a.ai.slot + 1, "dead actor retained cell occupancy");
      }
    }
  }

  // 2. Byte-for-byte equivalence & speedup benchmark: LiveSession vs
  // CreatureRuleSession on full 40x40x23 CPsec01 with commands + rollback.
  encounter::RealmMapRequest eqReq;
  eqReq.realm = "Celtic/Plains";
  eqReq.section = "CPsec01";
  const std::vector<encounter::SkirmishUnitSpec> eqUnits{
      {5, 0}, {2, 0}, {21, 1}, {17, 1}};
  const auto eqProfile = encounter::decodeInputs(
      encounter::loadRealmMapSkirmishInputs(install, eqReq, eqUnits));

  const unsigned eqTicks = 64;
  const auto legacyStart = std::chrono::steady_clock::now();
  auto legacy = encounter::create(eqProfile, 17);
  {
    const auto c = command_session::decode(legacy.world().state().systems);
    legacy.command({{0, c.generations[0]},
                    game::CreatureOrderKind::attack,
                    {},
                    game::Handle{2, c.generations[2]}});
    legacy.command({{1, c.generations[1]},
                    game::CreatureOrderKind::move,
                    {30, 20, 3},
                    {}});
  }
  for (unsigned t = 0; t < eqTicks; ++t)
    legacy.step();
  const auto legacySnap = game::encodeSnapshot(legacy.world().state());
  const auto legacyUs = std::chrono::duration_cast<std::chrono::microseconds>(
                            std::chrono::steady_clock::now() - legacyStart)
                            .count();

  const auto liveStart = std::chrono::steady_clock::now();
  auto fast = encounter::createLive(eqProfile, 17);
  {
    const auto &c = fast.continuation();
    // Verify rejected command preserves LiveSession state bit-for-bit.
    const auto beforeReject = game::encodeSnapshot(fast.exportState());
    expectFailure(
        [&] {
          fast.command({{0, c.generations[0]},
                        game::CreatureOrderKind::move,
                        {999, 999, 3},
                        {}});
        },
        "out-of-bounds move in LiveSession");
    expectFailure(
        [&] {
          fast.command({{0, c.generations[0] + 1},
                        game::CreatureOrderKind::clear,
                        {},
                        {}});
        },
        "stale actor generation in LiveSession");
    require(game::encodeSnapshot(fast.exportState()) == beforeReject,
            "rejected LiveSession command mutated state");

    fast.command({{0, c.generations[0]},
                  game::CreatureOrderKind::attack,
                  {},
                  game::Handle{2, c.generations[2]}});
    fast.command({{1, c.generations[1]},
                  game::CreatureOrderKind::move,
                  {30, 20, 3},
                  {}});
  }
  for (unsigned t = 0; t < eqTicks; ++t)
    fast.step();
  const auto fastSnap = game::encodeSnapshot(fast.exportState());
  const auto liveUs = std::chrono::duration_cast<std::chrono::microseconds>(
                          std::chrono::steady_clock::now() - liveStart)
                          .count();

  require(fastSnap == legacySnap,
          "LiveSession diverged from CreatureRuleSession on 40x40x23 full map");

  // 3. Full campaign-scale 100x100x23 (230,000-cell) world benchmark & cold
  // checkpoint round-trip.
  encounter::RealmMapRequest scaleReq;
  scaleReq.realm = "Celtic/Plains";
  scaleReq.section = "CPsec01";
  scaleReq.targetWidth = 100;
  scaleReq.targetHeight = 100;
  const auto scaleProfile = encounter::decodeInputs(
      encounter::loadRealmMapSkirmishInputs(install, scaleReq, eqUnits));
  require(scaleProfile.initial.world.dimensions.x == 100 &&
              scaleProfile.initial.world.dimensions.y == 100 &&
              scaleProfile.initial.world.dimensions.z == 23 &&
              scaleProfile.initial.native.cells.size() == 230000,
          "100x100x23 scale world dimensions mismatch");

  auto scaleLive = encounter::createLive(scaleProfile, 17);
  {
    const auto &c = scaleLive.continuation();
    scaleLive.command({{0, c.generations[0]},
                       game::CreatureOrderKind::attack,
                       {},
                       game::Handle{2, c.generations[2]}});
    scaleLive.command({{2, c.generations[2]},
                       game::CreatureOrderKind::attack,
                       {},
                       game::Handle{0, c.generations[0]}});
  }
  const unsigned scaleTicks = 256;
  const auto scaleStart = std::chrono::steady_clock::now();
  for (unsigned t = 0; t < scaleTicks; ++t)
    scaleLive.step();
  const auto scaleMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::steady_clock::now() - scaleStart)
                           .count();
  const auto scaleStats = encounter::statistics(scaleLive.continuation());
  require(scaleStats.hits > 0 && scaleStats.damage > 0,
          "100x100x23 full-scale skirmish produced no combat");

  // Cold checkpoint save + restore on the 230,000-cell world.
  const auto scaleSnap = game::encodeSnapshot(scaleLive.exportState());
  auto scaleRestored = game::decodeSnapshot(scaleSnap);
  auto scaleColdProfile = encounter::decodeInputs(scaleRestored.campaign);
  auto scaleColdLive = command_session::LiveSession::fromState(
      scaleRestored, encounter::runtime(scaleColdProfile));
  scaleLive.step();
  scaleColdLive.step();
  require(game::encodeSnapshot(scaleLive.exportState()) ==
              game::encodeSnapshot(scaleColdLive.exportState()),
          "100x100x23 cold checkpoint resume diverged");

  // 3b. Toroidal map-wrapping movement & multi-unit formation orders across X seam.
  {
    encounter::RealmBattleRequest wrapReq;
    wrapReq.realm = "Celtic/Plains";
    wrapReq.section = "CPsec01";
    wrapReq.summonRoster = {2, 5};
    wrapReq.initialGuards = {{2, 0}, {5, 0}, {2, 1}};
    wrapReq.humanPlayer = true;
    const auto wrapProfile =
        encounter::decodeInputs(encounter::loadRealmBattleInputs(install, wrapReq));
    auto wrapLive = encounter::createLive(wrapProfile, 19);
    const auto d = wrapLive.continuation().world.dimensions;
    std::vector<unsigned> playerCreatures;
    for (unsigned s = 0; s < wrapLive.continuation().world.creatures.size(); ++s) {
      const auto &a = wrapLive.continuation().world.creatures[s].ai;
      if (a.active && a.health > 0 && a.owner == 0 && command_session::isOrdinaryCombatType(a.type))
        playerCreatures.push_back(s);
    }
    require(playerCreatures.size() >= 2, "expected 2 player creatures for seam formation test");
    const unsigned slotA = playerCreatures[0];
    const unsigned slotB = playerCreatures[1];
    int seamY = -1;
    int seamZ = -1;
    {
      auto probeState = wrapLive.continuation();
      command_session::NativeCreatureGeometry geom(probeState, wrapProfile.native);
      const auto &probe0 = probeState.world.creatures.at(slotA);
      const auto &probe1 = probeState.world.creatures.at(slotB);
      for (int y = 2; y < d.y - 2 && seamY < 0; ++y) {
        for (int z = 1; z < d.z - 1; ++z) {
          bool ok = true;
          for (int cx : {0, 1, 2, 4, d.x - 2, d.x - 1}) {
            const command_session::model::Cell c{cx, y, z};
            if (!geom.legal(probe0, c) || !geom.ground(probe0, c) ||
                !geom.legal(probe1, c) || !geom.ground(probe1, c)) {
              ok = false;
              break;
            }
          }
          if (ok) {
            seamY = y;
            seamZ = z;
            break;
          }
        }
      }
    }
    require(seamY >= 0 && seamZ >= 0, "expected walkable X seam row on 40x40 CPsec01");
    wrapLive.mutate([&](command_session::Continuation &c) {
      command_session::NativeCreatureGeometry geom(c, wrapProfile.native);
      geom.reserve(c.world.creatures.at(slotA), c.world.creatures.at(slotA).ai.position, false);
      geom.reserve(c.world.creatures.at(slotB), c.world.creatures.at(slotB).ai.position, false);
      auto place = [&](unsigned slot, command_session::model::Cell dst) {
        auto &a = c.world.creatures.at(slot);
        geom.snap(a, dst);
        geom.reserve(a, dst, true);
        a.ai.behavior = 1;
        a.ai.pending = 0;
        a.ai.motion = 0;
      };
      place(slotA, {2, seamY, seamZ});
      place(slotB, {4, seamY, seamZ});
    });
    const auto &cBefore = wrapLive.continuation();
    const std::vector<game::Handle> squad = {
        {slotA, cBefore.generations[slotA]},
        {slotB, cBefore.generations[slotB]},
    };
    const auto wrapRuntime = encounter::runtime(wrapProfile);
    // Line formation centered at x=0 must wrap across the x=0|width-1 seam.
    require(encounter::moveGroup(wrapLive, wrapRuntime, wrapProfile.native, squad, {0, seamY, seamZ},
                                 encounter::Formation::line, false, false),
            "moveGroup line formation across x=0|width-1 seam must succeed");
    const int dest0 = wrapLive.continuation().world.creatures.at(slotA).destination.x;
    const int dest1 = wrapLive.continuation().world.creatures.at(slotB).destination.x;
    require(dest0 == d.x - 1 || dest0 == d.x - 2 || dest1 == d.x - 1 || dest1 == d.x - 2,
            "moveGroup formation across x=0|width-1 must wrap at least one slot onto opposite edge");
    const unsigned wrappedSlot = (dest0 >= d.x - 2) ? slotA : slotB;
    const int wrappedTargetX = (dest0 >= d.x - 2) ? dest0 : dest1;
    bool sawZero = false;
    bool sawOpposite = false;
    for (unsigned t = 0; t < 160; ++t) {
      wrapLive.step();
      const int x = wrapLive.continuation().world.creatures.at(wrappedSlot).ai.position.x;
      if (x == 0)
        sawZero = true;
      if (x == d.x - 1 || x == d.x - 2)
        sawOpposite = true;
      if (x == wrappedTargetX)
        break;
    }
    require(sawZero && sawOpposite &&
                wrapLive.continuation().world.creatures.at(wrappedSlot).ai.position.x ==
                    wrappedTargetX,
            "unit must walk across x=0|width-1 seam and arrive on the opposite side");
  }

  // 4. Fail-closed negative controls.
  expectFailure(
      [&] {
        encounter::RealmMapRequest bad;
        bad.realm = "Celtic/NonExistent";
        bad.section = "XXsec99";
        encounter::loadRealmMapSkirmishInputs(install, bad, {{5, 0}, {21, 1}});
      },
      "missing realm map");
  expectFailure(
      [&] {
        encounter::RealmMapRequest bad;
        bad.realm = "Celtic/Plains";
        bad.section = "CPsec01";
        bad.crop = scene::MapCrop{0, 0, 12, 12};
        bad.targetWidth = 100;
        bad.targetHeight = 100;
        encounter::loadRealmMapSkirmishInputs(install, bad, {{5, 0}, {21, 1}});
      },
      "crop combined with target tiling");
  expectFailure(
      [&] {
        encounter::RealmMapRequest bad;
        bad.realm = "Celtic/Plains";
        bad.section = "CPsec01";
        encounter::loadRealmMapSkirmishInputs(install, bad, {{0, 0}, {21, 1}});
      },
      "invalid wizard species in realm map");
  auto validMapBytes =
      encounter::loadRealmMapSkirmishInputs(install, eqReq, {{5, 0}, {21, 1}});
  auto truncated = validMapBytes;
  truncated.pop_back();
  expectFailure([&] { encounter::decodeInputs(truncated); }, "truncated MNMMAP01");

  const auto totalMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::steady_clock::now() - started)
                           .count();
  const double speedup = liveUs > 0 ? double(legacyUs) / double(liveUs) : 0.0;
  const unsigned scaleTps =
      scaleMs > 0 ? unsigned(1000.0 * double(scaleTicks) / double(scaleMs)) : 0u;
  std::cout << "native-full-map-test PASS: realms=" << realms.size()
            << " mps_anchors=" << totalMpsAnchors
            << " realm_ticks=" << totalRealmTicks
            << " realm_hits=" << totalRealmHits
            << " eq_legacy_ms=" << (legacyUs / 1000)
            << " eq_live_ms=" << (liveUs / 1000)
            << " live_speedup=" << speedup << "x"
            << " world_100x100x23_ms=" << scaleMs
            << " world_100x100x23_tps=" << scaleTps
            << " world_100x100x23_snap_kb=" << (scaleSnap.size() / 1024)
            << " total_ms=" << totalMs << '\n';
  return 0;
} catch (const std::exception &error) {
  std::cerr << "native-full-map-test FAIL: " << error.what() << '\n';
  return 1;
}
