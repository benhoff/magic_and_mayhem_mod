#include "../apps/command-session/runtime.hpp"
#include "../apps/native-encounter/campaign_mission.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
namespace cs = mnm::command_session;
namespace enc = mnm::encounter;
namespace fs = std::filesystem;
namespace game = mnm::game;

void require(bool cond, const std::string &msg) {
  if (!cond)
    throw std::runtime_error("CHECKPOINT INVARIANT FAILED: " + msg);
}

void requireThrowsContaining(const std::function<void()> &fn, const std::string &needle,
                             const std::string &label) {
  try {
    fn();
  } catch (const std::exception &ex) {
    const std::string what = ex.what();
    require(what.find(needle) != std::string::npos,
            label + ": expected error containing '" + needle + "', got '" + what + "'");
    return;
  }
  throw std::runtime_error("CHECKPOINT INVARIANT FAILED: " + label + " did not throw");
}

cs::NativeWizardEffect makeExtendedEffect(unsigned spell, unsigned generation,
                                          cs::model::Cell cell, std::size_t trailCount) {
  cs::NativeWizardEffect ef{};
  ef.active = true;
  ef.generation = generation;
  ef.spell = spell;
  ef.extended.emplace();
  auto &ex = *ef.extended;
  ex.kind = cs::NativeExtendedEffectKind::persistentZone;
  ex.source = UINT32_MAX;
  ex.target = UINT32_MAX;
  ex.owner = 0u;
  ex.origin = cell;
  ex.aim = cell;
  ex.radius = 4u;
  ex.damage = 10;
  ex.strength = 25;
  ex.remainingTicks = 200u;
  ex.pulseInterval = 5u;
  ex.pulseCounter = 1u;
  ex.hopsRemaining = 10u;
  ex.trailCells.reserve(trailCount);
  for (std::size_t i = 0u; i < trailCount; ++i)
    ex.trailCells.push_back(cell);
  return ef;
}

enc::CampaignMissionSession makeSession(const enc::LoadedCampaignMission &loaded,
                                        std::uint32_t seed) {
  return enc::CampaignMissionSession::create(
      loaded.profile, seed,
      game::ScenarioRunner(loaded.script, loaded.areas, loaded.diplomacy, loaded.runnerConfig),
      loaded.missionConfig);
}

} // namespace

int main(int argc, char **argv) {
  if (argc < 2) {
    std::cerr << "Usage: " << argv[0] << " <game-install-root>\n";
    return 2;
  }
  const fs::path installRoot(argv[1]);
  enc::InstalledMissionLoadOptions loadOpts;
  loadOpts.realm = "Celtic";
  loadOpts.regionId = 1;
  const auto loaded = enc::loadInstalledCampaignMission(installRoot, loadOpts);
  auto session = makeSession(loaded, loadOpts.seed);
  for (int i = 0; i < 10; ++i)
    (void)session.step();

  // 1. Fire cluster (spell=58) with >128 trailCells (e.g. 300) must round-trip cleanly.
  {
    auto cont = session.continuation();
    require(cont.native.wizards.has_value(), "native wizard state missing");
    auto &ws = *cont.native.wizards;
    const cs::model::Cell validCell{
        std::min(2, std::max(0, cont.world.dimensions.x - 1)),
        std::min(2, std::max(0, cont.world.dimensions.y - 1)),
        std::min(2, std::max(0, cont.world.dimensions.z - 1))};
    if (ws.effects.empty())
      ws.effects.resize(1u);
    ws.effects[0] = makeExtendedEffect(58u, 777u, validCell, 300u);

    const auto encoded = cs::encode(cont);
    const auto decoded = cs::decode(encoded);
    require(decoded.native.wizards.has_value(), "decoded wizard state missing");
    require(!decoded.native.wizards->effects.empty(), "decoded effects empty");
    require(decoded.native.wizards->effects[0].extended.has_value(), "decoded extended missing");
    require(decoded.native.wizards->effects[0].extended->trailCells.size() == 300u,
            "decoded fire cluster trailCells size mismatch");
    std::cout << "[PASS] Fire cluster (>128 trailCells) checkpoint encode/decode round-trip\n";
  }

  // 2. Diagnostic validator errors report exact failing predicate + spell metadata.
  {
    auto cont = session.continuation();
    auto &ws = *cont.native.wizards;
    const cs::model::Cell validCell{1, 1, 1};
    if (ws.effects.empty())
      ws.effects.resize(1u);

    ws.effects[0] = makeExtendedEffect(35u, 778u, validCell, 129u);
    requireThrowsContaining([&]() { cs::validate(cont); }, "trailCells.size()>128",
                            "non-fire trailCells>128");
    requireThrowsContaining([&]() { cs::validate(cont); }, "spell=35",
                            "non-fire spell id diagnostic");

    ws.effects[0] = makeExtendedEffect(58u, 779u, validCell, 1025u);
    requireThrowsContaining([&]() { cs::validate(cont); }, "trailCells.size()>1024",
                            "fire trailCells>1024");

    ws.effects[0] = makeExtendedEffect(62u, 780u, validCell, 4u);
    ws.effects[0].extended->hopsRemaining = 512u;
    cs::validate(cont); // Valid BlastWave partialSlotsBelow <= 1024
    ws.effects[0].extended->hopsRemaining = 1025u;
    requireThrowsContaining([&]() { cs::validate(cont); }, "hopsRemaining>1024",
                            "hopsRemaining diagnostic");
    std::cout << "[PASS] Diagnostic extended-effect validator predicates\n";
  }

  // 3. Checkpoint save/restore + 20 ticks produces bit-identical continuation bytes.
  {
    auto freshA = makeSession(loaded, loadOpts.seed);
    for (int i = 0; i < 10; ++i)
      (void)freshA.step();
    const auto cp = freshA.exportCheckpoint();
    auto freshB = enc::CampaignMissionSession::fromCheckpoint(
        loaded.profile,
        game::ScenarioRunner(loaded.script, loaded.areas, loaded.diplomacy, loaded.runnerConfig),
        cp);
    for (int i = 0; i < 20; ++i) {
      (void)freshA.step();
      (void)freshB.step();
    }
    const auto encA = cs::encode(freshA.continuation());
    const auto encB = cs::encode(freshB.continuation());
    require(encA == encB, "checkpoint restore + 20 ticks diverged");
    std::cout << "[PASS] Checkpoint save/restore + 20 ticks bit-exact determinism\n";
  }

  // 4. Verify live spell catalog GC prunes stale fallingFireTiles on step().
  {
    auto sGc = makeSession(loaded, loadOpts.seed);
    for (int i = 0; i < 5; ++i)
      (void)sGc.step();
    auto cp = sGc.exportCheckpoint();
    auto cont = cs::decode(cp.simulationState.systems);
    for (std::uint64_t i = 0u; i < 480u; ++i) {
      const std::uint64_t staleKey =
          (std::uint64_t(0xfeu) << 40u) | (std::uint64_t(0xbeefu) << 24u) | i;
      cont.native.wizards->fallingFireTiles.emplace(staleKey, std::make_pair(64, 0u));
    }
    cp.simulationState.systems = cs::encode(cont);
    auto sRestored = enc::CampaignMissionSession::fromCheckpoint(
        loaded.profile,
        game::ScenarioRunner(loaded.script, loaded.areas, loaded.diplomacy, loaded.runnerConfig),
        cp);
    require(sRestored.continuation().native.wizards->fallingFireTiles.size() == 480u,
            "restored stale fallingFireTiles count mismatch");
    (void)sRestored.step();
    require(sRestored.continuation().native.wizards->fallingFireTiles.empty(),
            "stale fallingFireTiles were not garbage-collected on step()");
    std::cout << "[PASS] Live step() stale fallingFireTiles GC (480 -> 0)\n";
  }

  std::cout << "ALL CHECKPOINT INVARIANT TESTS PASSED\n";
  return 0;
}
