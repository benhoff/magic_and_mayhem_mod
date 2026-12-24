#include "../apps/native-encounter/encounter.hpp"
#include "../game/persistence/snapshot.hpp"
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace mnm::encounter;
using namespace mnm::game;

void require(bool condition, const std::string &message) {
  if (!condition)
    throw std::runtime_error(message);
}

std::string continuationDigest(const cs::Continuation &c) {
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
      << "|rng=" << c.native.random.left << ":" << c.native.random.right << ":"
      << c.native.random.words[c.native.random.left];

  if (c.native.wizards) {
    const auto &w = *c.native.wizards;
    oss << "|w=" << w.casts << "," << w.summons << "," << w.impacts << ","
        << w.interruptions << "," << w.terrainEdits << "," << w.subversions << ","
        << w.teleports << "," << w.dispels << "," << w.economy.manaRefundedFixed << ","
        << w.economy.creatureDeathsRefunded << "," << w.economy.powerPointTicks << ","
        << w.strategic.itemsCollected
        << "|wrng=" << w.random.left << ":" << w.random.right << ":"
        << w.random.words[w.random.left];
    for (std::size_t i = 0; i < w.controllers.size(); ++i) {
      const auto &ctrl = w.controllers[i];
      const unsigned res =
          ctrl.actor < w.admission.resource.size() ? w.admission.resource[ctrl.actor] : 0u;
      oss << "|wc" << i << "=" << ctrl.actor << ":" << res;
      if (ctrl.pendingCast) {
        oss << ":pc" << ctrl.pendingCast->spell << ":" << ctrl.pendingCast->remainingTicks << ":"
            << ctrl.pendingCast->target;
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

  for (std::size_t i = 0; i < c.native.projectiles.size(); ++i) {
    const auto &pr = c.native.projectiles[i];
    if (!pr.active)
      continue;
    oss << "|pr" << i << "=" << pr.owner << ":" << pr.spell << ":" << pr.damage << ":"
        << pr.placement.position[0] << "," << pr.placement.position[1] << ","
        << pr.placement.position[2];
  }

  for (const auto &a : c.world.creatures) {
    if (!a.ai.active)
      continue;
    oss << "|u" << a.ai.slot << "=" << a.ai.owner << "," << a.ai.type << "," << a.ai.health
        << "," << a.ai.position.x << "," << a.ai.position.y << "," << a.ai.position.z << ","
        << a.finePosition.x << "," << a.finePosition.y << "," << a.finePosition.z << ","
        << a.ai.action << "," << a.ai.behavior << "," << (a.ai.motion ? 1 : 0) << ","
        << a.ai.target << "," << a.inventoryCount;
  }

  return oss.str();
}

struct SkirmishArmSpec {
  std::string name;
  RealmBattleRequest request;
  std::uint32_t seed = 17u;
  unsigned totalTicks = 300u;
  unsigned reloadEveryTicks = 50u;
  bool requireCombatActivity = true;
};

struct SkirmishArmResult {
  unsigned ticksRun = 0u;
  unsigned reloadsPerformed = 0u;
  unsigned casts = 0u;
  unsigned summons = 0u;
  unsigned impacts = 0u;
  unsigned livingWizardsEnd = 0u;
  unsigned survivingFactionsEnd = 0u;
  unsigned maxActiveActors = 0u;
  double maxTickMs = 0.0;
  bool endedDecisively = false;
  std::string digest;
};

void checkSkirmishInvariants(const cs::Continuation &c, const Profile &p,
                             const std::vector<unsigned> &teams, const std::string &armName) {
  const unsigned wizCount = static_cast<unsigned>(teams.size());
  const auto dims = c.world.dimensions;
  require(c.native.wizards.has_value(), armName + ": missing native wizard state");
  const auto &ws = *c.native.wizards;
  require(ws.controllers.size() == wizCount,
          armName + ": wizard controller count drifted (" +
              std::to_string(ws.controllers.size()) + " vs " + std::to_string(wizCount) + ")");

  // 1. Relation & vision sharing matrices must match team assignments at every tick.
  for (unsigned a = 0; a < wizCount; ++a) {
    for (unsigned b = 0; b < wizCount; ++b) {
      const int expectedRel = (teams[a] == teams[b]) ? 1 : 0;
      require(c.world.relation[a][b] == expectedRel,
              armName + ": relation[" + std::to_string(a) + "][" + std::to_string(b) +
                  "] drifted to " + std::to_string(c.world.relation[a][b]));
      if (c.native.ownerVisibility) {
        const int expectedShare = (a != b && teams[a] == teams[b]) ? 1 : 0;
        require(c.native.ownerVisibility->sharing[a][b] == expectedShare,
                armName + ": ownerVisibility.sharing[" + std::to_string(a) + "][" +
                    std::to_string(b) + "] drifted");
      }
    }
  }

  // 2. Wizard controller + creature bounds & zero-friendly-target invariant.
  unsigned livingWizards = 0u;
  std::set<unsigned> survivingTeams;
  for (unsigned w = 0; w < wizCount; ++w) {
    const unsigned slot = ws.controllers[w].actor;
    require(slot < c.world.creatures.size(), armName + ": wizard controller actor OOB");
    const auto &wa = c.world.creatures[slot];
    require(wa.ai.type == 0u, armName + ": wizard slot changed species");
    require(wa.ai.owner == int(w), armName + ": wizard slot changed owner");
    require(wa.ai.health <= wa.ai.maximumHealth, armName + ": wizard HP exceeded maxHealth");
    if (wa.ai.active && wa.ai.health > 0u) {
      ++livingWizards;
      survivingTeams.insert(teams[w]);
    }
  }

  for (const auto &a : c.world.creatures) {
    if (!a.ai.active)
      continue;
    require(a.ai.owner >= 0 && static_cast<unsigned>(a.ai.owner) < 8u,
            armName + ": active creature has invalid owner " + std::to_string(a.ai.owner));
    require(a.ai.health <= a.ai.maximumHealth,
            armName + ": creature slot " + std::to_string(a.ai.slot) + " HP exceeded maxHealth");
    require(a.ai.position.x >= 0 && a.ai.position.x < dims.x &&
                a.ai.position.y >= 0 && a.ai.position.y < dims.y &&
                a.ai.position.z >= 0 && a.ai.position.z < dims.z,
            armName + ": creature slot " + std::to_string(a.ai.slot) + " position out of bounds");
    // Check pending attack orders don't target an allied unit (ai.target is 0-based slot, -1 = none).
    if (a.ai.health > 0u && a.ai.action == 2u && a.ai.target >= 0 &&
        static_cast<std::size_t>(a.ai.target) < c.world.creatures.size()) {
      const auto &tgt = c.world.creatures[static_cast<std::size_t>(a.ai.target)];
      if (tgt.ai.active && tgt.ai.health > 0u &&
          tgt.ai.owner >= 0 && static_cast<unsigned>(tgt.ai.owner) < wizCount &&
          static_cast<unsigned>(a.ai.owner) < wizCount) {
        const bool allied = c.world.relation[static_cast<unsigned>(a.ai.owner)]
                                            [static_cast<unsigned>(tgt.ai.owner)] != 0;
        require(!allied,
                armName + ": friendly-fire melee/attack target! slot=" + std::to_string(a.ai.slot) +
                    " owner=" + std::to_string(a.ai.owner) + " targeting slot=" +
                    std::to_string(tgt.ai.slot) + " owner=" + std::to_string(tgt.ai.owner));
      }
    }
  }

  // 3. Places of Power invariants: never contested by only allies; dead wizards never control a PoP.
  const auto sites = realmPowerSites(c, p);
  for (const auto &site : sites) {
    if (site.controllingOwner >= 0) {
      require(static_cast<unsigned>(site.controllingOwner) < wizCount,
              armName + ": PoP controllingOwner OOB");
      const unsigned slot = ws.controllers[static_cast<unsigned>(site.controllingOwner)].actor;
      require(c.world.creatures[slot].ai.active && c.world.creatures[slot].ai.health > 0u,
              armName + ": dead wizard controls Place of Power");
    }
    if (site.contested) {
      std::set<unsigned> occupyingTeams;
      for (unsigned w = 0; w < wizCount; ++w) {
        if ((site.ownerMask & (1u << w)) != 0u)
          occupyingTeams.insert(teams[w]);
      }
      require(occupyingTeams.size() >= 2u,
              armName + ": PoP marked contested without >=2 opposing teams occupying it");
    }
  }

  // 4. evaluateBattleOutcome matches livingWizards and survivingTeams for both global (-1) and local (0).
  const auto globalOut = evaluateBattleOutcome(c, -1);
  require(globalOut.livingWizards == livingWizards,
          armName + ": evaluateBattleOutcome(-1) livingWizards mismatch (" +
              std::to_string(globalOut.livingWizards) + " vs " + std::to_string(livingWizards) + ")");
  require(globalOut.survivingFactions == survivingTeams.size(),
          armName + ": evaluateBattleOutcome(-1) survivingFactions mismatch (" +
              std::to_string(globalOut.survivingFactions) + " vs " +
              std::to_string(survivingTeams.size()) + ")");
  if (survivingTeams.size() >= 2u) {
    require(globalOut.result == BattleResult::ongoing,
            armName + ": global outcome declared finished while >=2 factions still have living wizards");
  } else if (livingWizards == 0u) {
    require(globalOut.result == BattleResult::draw,
            armName + ": 0 living wizards must yield draw");
  } else {
    require(globalOut.result == BattleResult::victory,
            armName + ": single surviving faction must yield global victory");
  }

  const auto localOut = evaluateBattleOutcome(c, 0);
  const bool team0Alive = survivingTeams.count(teams[0]) != 0u;
  if (livingWizards == 0u) {
    require(localOut.result == BattleResult::draw, armName + ": local outcome expected draw");
  } else if (!team0Alive) {
    require(localOut.result == BattleResult::defeat,
            armName + ": local outcome must report defeat once team 0 is eliminated");
  } else if (survivingTeams.size() == 1u) {
    require(localOut.result == BattleResult::victory,
            armName + ": local outcome must report victory when only team 0 survives");
  } else {
    require(localOut.result == BattleResult::ongoing,
            armName + ": local outcome must stay ongoing while team 0 and enemies survive");
  }
}

std::string firstDigestDiff(const std::string &a, const std::string &b) {
  auto split = [](const std::string &s) {
    std::vector<std::string> out;
    std::size_t start = 0;
    while (start <= s.size()) {
      const std::size_t sep = s.find('|', start);
      if (sep == std::string::npos) {
        out.push_back(s.substr(start));
        break;
      }
      out.push_back(s.substr(start, sep - start));
      start = sep + 1;
    }
    return out;
  };
  const auto ta = split(a);
  const auto tb = split(b);
  const std::size_t n = std::min(ta.size(), tb.size());
  for (std::size_t i = 0; i < n; ++i) {
    if (ta[i] != tb[i]) {
      return "token#" + std::to_string(i) + " reload=[" + ta[i] + "] vs cont=[" + tb[i] + "]";
    }
  }
  return "len " + std::to_string(ta.size()) + " vs " + std::to_string(tb.size());
}

SkirmishArmResult runSkirmishArmPair(const std::filesystem::path &installRoot,
                                     const SkirmishArmSpec &spec) {
  const Bytes batBytes = loadRealmBattleInputs(installRoot, spec.request);
  require(isRealmBattle(batBytes), spec.name + ": invalid MNMBAT01 header");
  const Profile p = decodeInputs(batBytes);

  std::vector<unsigned> teams;
  teams.reserve(spec.request.wizards.size());
  for (const auto &w : spec.request.wizards)
    teams.push_back(w.team);
  require(p.wizardTeams == teams, spec.name + ": decoded wizardTeams mismatch");

  Limits lim;
  lim.bytes = 32u * 1024u * 1024u;

  auto live = createLive(p, spec.seed);
  auto cont = createLive(p, spec.seed);
  SkirmishArmResult res{};
  unsigned lastReloadTick = 0u;

  for (unsigned t = 1u; t <= spec.totalTicks; ++t) {
    const auto t0 = std::chrono::steady_clock::now();
    (void)live.step();
    const auto t1 = std::chrono::steady_clock::now();
    const double tickMs =
        std::chrono::duration<double, std::milli>(t1 - t0).count();
    res.maxTickMs = std::max(res.maxTickMs, tickMs);
    require(tickMs <= 2000.0,
            spec.name + ": tick " + std::to_string(t) + " exceeded 2000 ms livelock bound (" +
                std::to_string(tickMs) + " ms)");
    (void)cont.step();

    const auto &c = live.continuation();
    checkSkirmishInvariants(c, p, teams, spec.name);

    const std::string dLive = continuationDigest(c);
    const std::string dCont = continuationDigest(cont.continuation());
    if (dLive != dCont) {
      require(false,
              spec.name + ": CMD1 cold-reload diverged at tick=" + std::to_string(t) +
                  " (lastReload=" + std::to_string(lastReloadTick) + ") " +
                  firstDigestDiff(dLive, dCont));
    }

    unsigned activeCount = 0u;
    for (const auto &a : c.world.creatures) {
      if (a.ai.active && a.ai.health > 0u)
        ++activeCount;
    }
    res.maxActiveActors = std::max(res.maxActiveActors, activeCount);
    res.ticksRun = t;

    const auto out = evaluateBattleOutcome(c, -1);
    if (out.result != BattleResult::ongoing) {
      res.endedDecisively = true;
      break;
    }

    if (spec.reloadEveryTicks > 0u && (t % spec.reloadEveryTicks) == 0u) {
      const Bytes snapBytes = encodeSnapshot(live.exportState(), lim);
      const State decoded = decodeSnapshot(snapBytes, lim);
      live = cs::LiveSession::fromState(decoded, runtime(p));
      const std::string postDigest = continuationDigest(live.continuation());
      require(dLive == postDigest,
              spec.name + ": CMD1 cold-reload altered immediate continuation digest at tick " +
                  std::to_string(t));
      lastReloadTick = t;
      ++res.reloadsPerformed;
    }
  }

  const auto &cEnd = live.continuation();
  const auto outEnd = evaluateBattleOutcome(cEnd, -1);
  res.livingWizardsEnd = outEnd.livingWizards;
  res.survivingFactionsEnd = outEnd.survivingFactions;
  if (cEnd.native.wizards) {
    res.casts = cEnd.native.wizards->casts;
    res.summons = cEnd.native.wizards->summons;
    res.impacts = cEnd.native.wizards->impacts;
  }
  res.digest = continuationDigest(cEnd);

  if (spec.requireCombatActivity) {
    require(res.casts > 0u, spec.name + ": all-AI multi-wizard skirmish performed zero casts!");
  }
  return res;
}

unsigned findMultiplayerRegionMatching(const std::filesystem::path &installRoot,
                                       const std::string &pathSubstring,
                                       unsigned fallbackRegionId) {
  const auto regions = listMultiplayerRegions(installRoot);
  for (const auto &r : regions) {
    if (r.path.find(pathSubstring) != std::string::npos)
      return r.id;
  }
  return fallbackRegionId;
}

} // namespace

int main(int argc, char **argv) try {
  if (argc != 2)
    throw std::invalid_argument("usage: native-multiwizard-skirmish-soak-test <install-root>");
  const std::filesystem::path installRoot(argv[1]);

  const unsigned greekMpRegion = findMultiplayerRegionMatching(installRoot, "Greek", 1u);
  const unsigned medievalMpRegion = findMultiplayerRegionMatching(installRoot, "Medieval", 2u);

  std::vector<SkirmishArmSpec> arms;

  // Arm 1: 4-Wizard 2v2 Team Skirmish on Multiplayer REGION1 (Celtic Forest 80x80)
  {
    SkirmishArmSpec arm;
    arm.name = "4wiz-2v2-celtic-mp1";
    arm.seed = 101u;
    arm.totalTicks = 250u;
    arm.reloadEveryTicks = 50u;
    arm.request.realm = "Multiplayer";
    arm.request.regionId = 1u;
    arm.request.regionSeed = 17u;
    arm.request.summonRoster = {1u, 3u, 10u, 11u, 13u, 15u, 16u, 21u};
    arm.request.poolCapacity = 48u;
    arm.request.startingMana = 250u;
    arm.request.enableFullSpellbook = true;
    arm.request.enableStrategicAI = true;
    arm.request.wizards = {
        {"Wizards/_start.wzd", 0u, false, true},
        {"Wizards/Greek11.wzd", 0u, false, true},
        {"Wizards/Celtic11.wzd", 1u, false, true},
        {"Wizards/Medieval11.wzd", 1u, false, true},
    };
    arms.push_back(std::move(arm));
  }

  // Arm 2: 4-Wizard FFA Skirmish on Greek Multiplayer region
  {
    SkirmishArmSpec arm;
    arm.name = "4wiz-ffa-greek-mp" + std::to_string(greekMpRegion);
    arm.seed = 202u;
    arm.totalTicks = 250u;
    arm.reloadEveryTicks = 50u;
    arm.request.realm = "Multiplayer";
    arm.request.regionId = greekMpRegion;
    arm.request.regionSeed = 23u;
    arm.request.summonRoster = {2u, 3u, 9u, 10u, 15u, 16u, 18u, 21u};
    arm.request.poolCapacity = 48u;
    arm.request.startingMana = 250u;
    arm.request.enableFullSpellbook = true;
    arm.request.enableStrategicAI = true;
    arm.request.wizards = {
        {"Wizards/Celtic81.wzd", 0u, false, true},
        {"Wizards/Greek11.wzd", 1u, false, true},
        {"Wizards/Medieval11.wzd", 2u, false, true},
        {"Wizards/Medieval165.wzd", 3u, false, true},
    };
    arms.push_back(std::move(arm));
  }

  // Arm 3: 8-Wizard 4v4 Team Skirmish on Medieval Multiplayer region (full 8 controllers!)
  {
    SkirmishArmSpec arm;
    arm.name = "8wiz-4v4-medieval-mp" + std::to_string(medievalMpRegion);
    arm.seed = 303u;
    arm.totalTicks = 250u;
    arm.reloadEveryTicks = 50u;
    arm.request.realm = "Multiplayer";
    arm.request.regionId = medievalMpRegion;
    arm.request.regionSeed = 31u;
    arm.request.summonRoster = {1u, 2u, 3u, 9u, 10u, 11u, 13u, 15u, 16u, 18u, 20u, 23u};
    arm.request.poolCapacity = 64u;
    arm.request.startingMana = 250u;
    arm.request.enableFullSpellbook = true;
    arm.request.enableStrategicAI = true;
    arm.request.wizards = {
        {"Wizards/_start.wzd", 0u, false, true},
        {"Wizards/Celtic11.wzd", 0u, false, true},
        {"Wizards/Greek11.wzd", 0u, false, true},
        {"Wizards/Medieval11.wzd", 0u, false, true},
        {"Wizards/Celtic81.wzd", 1u, false, true},
        {"Wizards/Celtic82.wzd", 1u, false, true},
        {"Wizards/Celtic83.wzd", 1u, false, true},
        {"Wizards/Medieval165.wzd", 1u, false, true},
    };
    arms.push_back(std::move(arm));
  }

  // Arm 4: 8-Wizard FFA High-Density Clash + Places of Power on compact CFsec01 arena
  {
    SkirmishArmSpec arm;
    arm.name = "8wiz-ffa-cfsec01-pop-clash";
    arm.seed = 404u;
    arm.totalTicks = 500u;
    arm.reloadEveryTicks = 50u;
    arm.request.realm = "Celtic/Forest";
    arm.request.section = "CFsec01";
    arm.request.summonRoster = {1u, 2u, 3u, 8u, 9u, 10u, 11u, 15u, 16u, 18u, 20u, 23u};
    arm.request.poolCapacity = 64u;
    arm.request.startingMana = 300u;
    arm.request.enableFullSpellbook = true;
    arm.request.enableStrategicAI = true;
    arm.request.wizards = {
        {"Wizards/_start.wzd", 0u, false, true},
        {"Wizards/Celtic11.wzd", 1u, false, true},
        {"Wizards/Greek11.wzd", 2u, false, true},
        {"Wizards/Medieval11.wzd", 3u, false, true},
        {"Wizards/Celtic81.wzd", 4u, false, true},
        {"Wizards/Celtic82.wzd", 5u, false, true},
        {"Wizards/Celtic83.wzd", 6u, false, true},
        {"Wizards/Medieval165.wzd", 7u, false, true},
    };
    arms.push_back(std::move(arm));
  }

  // Arm 5: 8-Wizard 4v4 Team High-Density Clash on compact CFsec01 arena (heavy allied/death soak)
  {
    SkirmishArmSpec arm;
    arm.name = "8wiz-4v4-cfsec01-clash";
    arm.seed = 505u;
    arm.totalTicks = 500u;
    arm.reloadEveryTicks = 50u;
    arm.request.realm = "Celtic/Forest";
    arm.request.section = "CFsec01";
    arm.request.summonRoster = {1u, 2u, 3u, 8u, 9u, 10u, 11u, 15u, 16u, 18u, 20u, 23u};
    arm.request.poolCapacity = 64u;
    arm.request.startingMana = 300u;
    arm.request.enableFullSpellbook = true;
    arm.request.enableStrategicAI = true;
    arm.request.wizards = {
        {"Wizards/_start.wzd", 0u, false, true},
        {"Wizards/Celtic11.wzd", 0u, false, true},
        {"Wizards/Greek11.wzd", 0u, false, true},
        {"Wizards/Medieval11.wzd", 0u, false, true},
        {"Wizards/Celtic81.wzd", 1u, false, true},
        {"Wizards/Celtic82.wzd", 1u, false, true},
        {"Wizards/Celtic83.wzd", 1u, false, true},
        {"Wizards/Medieval165.wzd", 1u, false, true},
    };
    arms.push_back(std::move(arm));
  }

  for (const auto &arm : arms) {
    const auto reloadRun = runSkirmishArmPair(installRoot, arm);

    std::cout << "[SKIRMISH_SOAK] " << arm.name
              << " ticks=" << reloadRun.ticksRun
              << " reloads=" << reloadRun.reloadsPerformed
              << " casts=" << reloadRun.casts
              << " summons=" << reloadRun.summons
              << " impacts=" << reloadRun.impacts
              << " livingWizards=" << reloadRun.livingWizardsEnd << "/" << arm.request.wizards.size()
              << " factions=" << reloadRun.survivingFactionsEnd
              << " peakActors=" << reloadRun.maxActiveActors
              << " maxTickMs=" << reloadRun.maxTickMs
              << (reloadRun.endedDecisively ? " [DECISIVE]" : " [HORIZON]")
              << " parity=EXACT\n";
  }

  std::cout << "native-multiwizard-skirmish-soak-test: all " << arms.size()
            << " multi-wizard soak arms passed with exact cold-reload determinism\n";
  return 0;
} catch (const std::exception &error) {
  std::cerr << "native-multiwizard-skirmish-soak-test failed: " << error.what() << '\n';
  return 1;
}
