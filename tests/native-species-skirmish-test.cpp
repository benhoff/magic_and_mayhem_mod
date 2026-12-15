#include "../apps/command-session/native_geometry.hpp"
#include "../apps/native-encounter/encounter.hpp"
#include "../game/persistence/snapshot.hpp"
#include <chrono>
#include <iostream>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace mnm;

void require(bool condition, const char *message) {
  if (!condition)
    throw std::runtime_error(message);
}

game::Bytes snapshot(const game::CreatureRuleSession &session) {
  return game::encodeSnapshot(session.world().state());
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

struct MatchupResult {
  unsigned ticks = 0;
  unsigned hits = 0;
  unsigned damage = 0;
  unsigned stuns = 0;
  unsigned knockbacks = 0;
  unsigned deaths = 0;
  unsigned movements = 0;
  unsigned acquisitions = 0;
  std::uint64_t digest = 0;
};

MatchupResult runMatchup(const std::filesystem::path &install,
                         scene::MapCrop crop,
                         const std::vector<encounter::SkirmishUnitSpec> &units,
                         unsigned seed,
                         unsigned maxTicks,
                         bool withRegionalAndVisibility = false,
                         bool issueAttackOrders = false) {
  auto bytes = encounter::loadSpeciesSkirmishInputs(install, crop, units);
  require(encounter::isSpeciesSkirmish(bytes), "MNMSPC01 tag missing");
  auto profile = encounter::decodeInputs(bytes);
  require(profile.initial.world.creatures.size() == units.size(),
          "decoded actor count mismatch");

  if (withRegionalAndVisibility) {
    encounter::enableRegionalNavigation(profile);
    encounter::enableOwnerVisibility(profile);
  }

  // Verify each actor has its own installed species metadata and bounds.
  for (unsigned i = 0; i < units.size(); ++i) {
    const auto &a = profile.initial.world.creatures[i];
    const auto &nt = profile.native.types.at(units[i].type);
    require(a.ai.type == units[i].type && a.ai.owner == int(units[i].owner),
            "actor species/owner mismatch");
    require(a.ai.health > 0 && a.ai.health == a.ai.maximumHealth,
            "actor initial health mismatch");
    require(int(a.width) == nt.width && int(a.height) == nt.height &&
                int(a.movementKind) == nt.movementKind,
            "actor geometry mismatch");
    require(nt.scalar.type_3c > 0, "species movement speed must be positive");
  }

  auto live = encounter::create(profile, seed);

  // Pause invariance.
  const auto pausedBefore = snapshot(live);
  live.step({false, false, false});
  require(snapshot(live) == pausedBefore, "paused tick mutated skirmish state");

  if (issueAttackOrders) {
    const auto init = command_session::decode(live.world().state().systems);
    for (unsigned i = 0; i < units.size(); ++i) {
      for (unsigned j = 0; j < units.size(); ++j) {
        if (units[i].owner != units[j].owner) {
          game::CreatureIntent intent{{i, init.generations.at(i)},
                                      game::CreatureOrderKind::attack,
                                      {},
                                      game::Handle{j, init.generations.at(j)}};
          live.command(intent);
          break;
        }
      }
    }
  }

  MatchupResult out;
  unsigned coldCheckTick = maxTicks / 4;
  bool verifiedColdResume = false;

  for (unsigned tick = 0; tick < maxTicks; ++tick) {
    const auto before = command_session::decode(live.world().state().systems);

    // Cold checkpoint save/resume verification without any installation path.
    if (tick == coldCheckTick) {
      const auto encoded = snapshot(live);
      auto decodedState = game::decodeSnapshot(encoded);
      auto coldProfile = encounter::decodeInputs(decodedState.campaign);
      game::World coldWorld(0);
      coldWorld.restore(std::move(decodedState));
      game::CreatureRuleSession coldSession(std::move(coldWorld),
                                            encounter::runtime(coldProfile));
      live.step();
      coldSession.step();
      require(snapshot(live) == snapshot(coldSession),
              "cold checkpoint resume diverged");
      verifiedColdResume = true;
    } else {
      live.step();
    }
    ++out.ticks;

    const auto after = command_session::decode(live.world().state().systems);
    for (unsigned i = 0; i < units.size(); ++i) {
      if (!(before.world.creatures[i].finePosition ==
            after.world.creatures[i].finePosition))
        ++out.movements;
      if (before.world.creatures[i].ai.target < 0 &&
          after.world.creatures[i].ai.target >= 0)
        ++out.acquisitions;
      require(after.world.creatures[i].ai.health <=
                  after.world.creatures[i].ai.maximumHealth,
              "actor health exceeded its own species maximum");
    }

    // Stop early once one team is eliminated (after giving death animation time
    // to clear occupancy).
    unsigned aliveA = 0, aliveB = 0;
    for (const auto &a : after.world.creatures) {
      if (a.ai.active) {
        if (a.ai.owner == 0)
          ++aliveA;
        else
          ++aliveB;
      }
    }
    if (verifiedColdResume && (aliveA == 0 || aliveB == 0))
      break;
  }

  require(verifiedColdResume, "cold resume checkpoint did not execute");

  const auto finalState = command_session::decode(live.world().state().systems);
  const auto stats = encounter::statistics(finalState);
  out.hits = stats.hits;
  out.damage = stats.damage;
  out.stuns = stats.stuns;
  out.knockbacks = stats.knockbacks;
  out.deaths = stats.deaths;

  // Dead actors that finished removal must hold zero cell occupancy.
  for (const auto &a : finalState.world.creatures) {
    if (!a.ai.active) {
      require(a.ai.health == 0, "inactive actor retained nonzero health");
      for (const auto &cell : finalState.native.cells)
        require(cell.occupant != a.ai.slot + 1,
                "removed actor retained terrain cell occupancy");
    }
  }

  std::uint64_t hash = 1469598103934665603ull;
  for (auto byte : snapshot(live))
    hash = (hash ^ byte) * 1099511628211ull;
  out.digest = hash;
  return out;
}

} // namespace

int main(int argc, char **argv) try {
  require(argc == 2, "usage: native-species-skirmish-test INSTALL_ROOT");
  const std::filesystem::path install(argv[1]);
  const auto started = std::chrono::steady_clock::now();

  // 1. Verify full ordinary ground species catalog (9 species).
  const auto species = encounter::ordinaryGroundSpecies();
  require(species.size() == 9, "expected 9 ordinary physical ground species");
  for (unsigned type : species) {
    require(encounter::isOrdinaryGroundSpecies(type), "ground species check");
    const auto meta = encounter::speciesMetadata(type);
    require(meta.has_value() && meta->type == type &&
                std::string(meta->name) == encounter::creatureName(type),
            "species metadata mismatch");
  }
  require(std::string(encounter::creatureName(0)) == "wizard",
          "wizard display name regression");

  // 2. Cover all 9 ordinary ground species across mixed footprints (1x3, 1x4,
  // 2x2, 2x3, 2x4) and swimming modes (1, 3).
  struct Case {
    const char *label;
    scene::MapCrop crop;
    std::vector<encounter::SkirmishUnitSpec> units;
    unsigned seed;
    unsigned ticks;
    bool regional;
    bool ordered;
  };
  const std::vector<Case> cases = {
      {"brownie-vs-basilisk-ordered (1x3 vs 1x3)", {0, 0, 12, 12}, {{1, 0}, {16, 1}}, 17, 768, false, true},
      {"centaur-vs-crocodile (2x4 vs 2x2)", {0, 0, 12, 12}, {{2, 0}, {17, 1}}, 17, 1024, false, false},
      {"elf-vs-faun (1x4 vs 1x4)", {0, 0, 12, 12}, {{3, 0}, {19, 1}}, 42, 768, false, false},
      {"hero-vs-troll (1x4 vs 1x4)", {0, 0, 12, 12}, {{5, 0}, {21, 1}}, 91, 1024, false, false},
      {"unicorn-vs-centaur-ordered (2x3 vs 2x4)", {0, 0, 12, 12}, {{7, 0}, {2, 1}}, 23, 1024, false, true},
      {"3v3-mixed-regional (Hero+Elf+Brownie vs Troll+Faun+Unicorn)",
       {0, 0, 16, 16},
       {{5, 0}, {3, 0}, {1, 0}, {21, 1}, {19, 1}, {7, 1}},
       17,
       768,
       true,
       false},
  };

  std::set<unsigned> exercisedSpecies;
  unsigned totalTicks = 0, totalHits = 0, totalDeaths = 0, totalStuns = 0,
           totalKnockbacks = 0;

  for (const auto &tc : cases) {
    const auto res = runMatchup(install, tc.crop, tc.units, tc.seed, tc.ticks,
                                tc.regional, tc.ordered);
    require(res.movements > 0 && (tc.ordered || res.acquisitions > 0) &&
                res.hits > 0 && res.damage > 0,
            tc.label);
    for (const auto &u : tc.units)
      exercisedSpecies.insert(u.type);
    totalTicks += res.ticks;
    totalHits += res.hits;
    totalDeaths += res.deaths;
    totalStuns += res.stuns;
    totalKnockbacks += res.knockbacks;
  }

  require(exercisedSpecies.size() == 9, "not all 9 species were exercised");
  require(totalDeaths > 0 && (totalStuns > 0 || totalKnockbacks > 0),
          "expected deaths and stun/knockback coverage across matrix");

  // 3. Determinism check: re-running a matchup with the same seed yields an
  // identical snapshot digest.
  const auto repeat =
      runMatchup(install, {0, 0, 12, 12}, {{5, 0}, {21, 1}}, 91, 256, false);
  const auto repeatAgain =
      runMatchup(install, {0, 0, 12, 12}, {{5, 0}, {21, 1}}, 91, 256, false);
  require(repeat.digest == repeatAgain.digest, "non-deterministic skirmish replay");
  totalTicks += repeat.ticks + repeatAgain.ticks;

  // 4. Fail-closed negative controls: flyers, ranged, undead/non-physical,
  // wizard, invalid counts/owners, and truncated blobs must refuse.
  for (unsigned rejected : {0u, 4u, 6u, 8u, 9u, 10u, 11u, 12u, 13u, 14u, 15u,
                            18u, 20u, 22u, 23u, 99u}) {
    expectFailure(
        [&] {
          encounter::loadSpeciesSkirmishInputs(
              install, {0, 0, 12, 12}, {{rejected, 0}, {17, 1}});
        },
        "unsupported species");
  }
  expectFailure(
      [&] {
        encounter::loadSpeciesSkirmishInputs(install, {0, 0, 12, 12}, {{1, 0}});
      },
      "fewer than 2 actors");
  expectFailure(
      [&] {
        std::vector<encounter::SkirmishUnitSpec> tooMany(17, {1, 0});
        encounter::loadSpeciesSkirmishInputs(install, {0, 0, 12, 12}, tooMany);
      },
      "more than 16 actors");
  expectFailure(
      [&] {
        encounter::loadSpeciesSkirmishInputs(
            install, {0, 0, 12, 12}, {{1, 0}, {2, 8}});
      },
      "owner >= 8");
  auto validBytes = encounter::loadSpeciesSkirmishInputs(
      install, {0, 0, 12, 12}, {{1, 0}, {16, 1}});
  auto truncated = validBytes;
  truncated.pop_back();
  expectFailure([&] { encounter::decodeInputs(truncated); }, "truncated MNMSPC01");
  auto trailing = validBytes;
  trailing.push_back(0);
  expectFailure([&] { encounter::decodeInputs(trailing); }, "trailing MNMSPC01");

  const auto elapsedMs =
      std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::steady_clock::now() - started)
          .count();
  const double ticksPerSec =
      elapsedMs > 0 ? (1000.0 * double(totalTicks) / double(elapsedMs)) : 0.0;
  std::cout << "native-species-skirmish-test PASS: species=9/9 cases="
            << cases.size() << " ticks=" << totalTicks << " hits=" << totalHits
            << " deaths=" << totalDeaths << " stuns=" << totalStuns
            << " knockbacks=" << totalKnockbacks << " elapsed_ms=" << elapsedMs
            << " ticks_per_sec=" << static_cast<unsigned>(ticksPerSec) << '\n';
  return 0;
} catch (const std::exception &error) {
  std::cerr << "native-species-skirmish-test FAIL: " << error.what() << '\n';
  return 1;
}
