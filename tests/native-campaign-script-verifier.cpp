#include "../apps/native-encounter/campaign_mission.hpp"
#include "../assets/evt.hpp"
#include "../assets/region_recipe.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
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

namespace fs = std::filesystem;
using namespace mnm::assets;
using namespace mnm::encounter;
using namespace mnm::game;

std::string toLower(std::string_view sv) {
  std::string out(sv);
  std::transform(out.begin(), out.end(), out.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return out;
}

bool iequals(std::string_view a, std::string_view b) {
  return toLower(a) == toLower(b);
}

std::string jsonEscape(std::string_view s) {
  std::string out;
  out.reserve(s.size() + 8);
  for (char ch : s) {
    switch (ch) {
    case '"': out += "\\\""; break;
    case '\\': out += "\\\\"; break;
    case '\n': out += "\\n"; break;
    case '\r': out += "\\r"; break;
    case '\t': out += "\\t"; break;
    default:
      if (static_cast<unsigned char>(ch) < 0x20u)
        out += ' ';
      else
        out += ch;
      break;
    }
  }
  return out;
}

struct RegionSpec {
  std::string realm;
  std::int32_t regionId;
  std::int32_t globalRegionId;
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

struct StaticAudit {
  std::size_t totalEvents = 0;
  std::size_t validEvents = 0;
  std::size_t portalEvents = 0;
  std::size_t unknownEventTypes = 0;
  std::size_t invalidFlags = 0;
  std::size_t invalidSpells = 0;
  std::size_t invalidSpecies = 0;
  std::size_t completeCycles = 0;
  std::size_t danglingCompleteDeps = 0;
  std::size_t locationRefsTotal = 0;
  std::size_t locationRefsResolved = 0;
  std::size_t unresolvedRandomPool = 0;
  std::size_t unresolvedShippedMissing = 0;
  std::vector<std::string> unresolvedLocations;
  std::vector<std::string> errors;
  std::vector<std::string> warnings;
};

struct RegionEvtInventory {
  bool loaded = false;
  std::set<std::string> specificNames;
  std::set<std::string> randomNames;
};

RegionEvtInventory loadRegionEvtInventory(const fs::path &installRoot,
                                          const std::string &realm,
                                          std::int32_t regionId) {
  RegionEvtInventory inv;
  fs::path cfgPath = installRoot / "Realms" / realm / (realm + ".cfg");
  if (!fs::exists(cfgPath))
    cfgPath = installRoot / "Realms" / realm / (realm + ".CFG");
  std::ifstream cfgIn(cfgPath, std::ios::binary);
  if (!cfgIn)
    return inv;
  Bytes cfgBytes((std::istreambuf_iterator<char>(cfgIn)), std::istreambuf_iterator<char>());
  const auto recipesRes = decodeRegionRecipes(cfgBytes);
  const auto *recipes = std::get_if<std::vector<RegionRecipe>>(&recipesRes);
  if (!recipes)
    return inv;
  const RegionRecipe *match = nullptr;
  for (const auto &r : *recipes) {
    if (static_cast<std::int32_t>(r.id) == regionId) {
      match = &r;
      break;
    }
  }
  if (!match)
    return inv;

  auto collectSection = [&](std::uint32_t secNum, std::set<std::string> &dst) {
    std::string rel = regionSectionPath(*match, secNum);
    std::replace(rel.begin(), rel.end(), '\\', '/');
    fs::path evtPath = (installRoot / rel).replace_extension(".evt");
    if (!fs::exists(evtPath))
      evtPath = (installRoot / rel).replace_extension(".EVT");
    std::ifstream in(evtPath, std::ios::binary);
    if (!in)
      return;
    std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)),
                                    std::istreambuf_iterator<char>());
    const auto evtRes = decodeEvt(bytes);
    if (const auto *evt = std::get_if<EvtAsset>(&evtRes)) {
      for (const auto &area : evt->areas) {
        std::string name = evtAreaName(area);
        while (!name.empty() && std::isspace(static_cast<unsigned char>(name.back())))
          name.pop_back();
        std::size_t lead = 0;
        while (lead < name.size() && std::isspace(static_cast<unsigned char>(name[lead])))
          ++lead;
        name.erase(0, lead);
        if (!name.empty())
          dst.insert(toLower(name));
      }
    }
  };

  for (const auto &sp : match->specific)
    collectSection(sp.section, inv.specificNames);
  for (const auto &rn : match->random)
    collectSection(rn.section, inv.randomNames);
  inv.loaded = true;
  return inv;
}

StaticAudit runStaticAudit(const LoadedCampaignMission &loaded,
                           const fs::path &installRoot,
                           std::int32_t difficulty) {
  StaticAudit sa;
  const auto &events = loaded.script.events;
  sa.totalEvents = events.size();
  const RegionEvtInventory evtInv =
      loadRegionEvtInventory(installRoot, loaded.realm, loaded.regionId);

  std::map<std::uint32_t, const ScenarioEvent *> byId;
  for (const auto &ev : events)
    byId[ev.id] = &ev;

  const auto dims = loaded.profile.initial.world.dimensions;
  auto checkLocation = [&](std::uint32_t evId, const char *field,
                           const std::optional<std::string> &locOpt) {
    if (!locOpt || locOpt->empty())
      return;
    const std::string low = toLower(*locOpt);
    if (low == "null" || low == "none" || low == "random" || low == "character" ||
        low == "artefact" || low == "location" || low == "any") {
      return;
    }
    ++sa.locationRefsTotal;
    if (const auto center = loaded.areas.centerOf(*locOpt)) {
      if (center->x < 0 || center->x >= dims.x || center->y < 0 || center->y >= dims.y) {
        sa.errors.push_back("Event " + std::to_string(evId) + " " + field + "='" + *locOpt +
                            "' resolved out of map bounds (" + std::to_string(center->x) + "," +
                            std::to_string(center->y) + ")");
      } else {
        ++sa.locationRefsResolved;
      }
    } else {
      const std::string tag = "E" + std::to_string(evId) + "." + field + "=" + *locOpt;
      sa.unresolvedLocations.push_back(tag);
      if (evtInv.loaded) {
        if (evtInv.specificNames.count(low) != 0u) {
          sa.errors.push_back("Specific-section EVT location failed to resolve: " + tag);
        } else if (evtInv.randomNames.count(low) != 0u) {
          ++sa.unresolvedRandomPool;
        } else {
          ++sa.unresolvedShippedMissing;
          sa.warnings.push_back("Shipped script references location absent from all region EVTs: " +
                                tag);
        }
      }
    }
  };

  for (const auto &ev : events) {
    if (!ev.valid)
      continue;
    ++sa.validEvents;

    if (ev.type == ScenarioEventType::unknown) {
      ++sa.unknownEventTypes;
      sa.errors.push_back("Event " + std::to_string(ev.id) + " has unknown event type '" +
                          ev.rawEventType + "'");
    }
    if (ev.type == ScenarioEventType::portal && isDifficultyAllowed(ev, difficulty))
      ++sa.portalEvents;

    // Flag index bounds (0..59 in Chaos.exe 60-byte table)
    auto checkFlag = [&](const char *kind, std::optional<std::int32_t> f) {
      if (f && (*f < -1 || *f >= static_cast<std::int32_t>(simulation::kPe32EvtFlagArraySize))) {
        ++sa.invalidFlags;
        sa.errors.push_back("Event " + std::to_string(ev.id) + " " + kind + "=" +
                            std::to_string(*f) + " out of [0,60)");
      }
    };
    checkFlag("FlagSet", ev.conditions.flagSet);
    checkFlag("FlagClear", ev.conditions.flagClear);
    checkFlag("SetFlag", ev.flag.setFlag);
    checkFlag("ClearFlag", ev.flag.clearFlag);

    // Spell ID bounds (1..104)
    auto checkSpell = [&](const char *kind, std::optional<std::int32_t> sp) {
      if (sp && (*sp <= 0 || *sp > 104)) {
        ++sa.invalidSpells;
        sa.errors.push_back("Event " + std::to_string(ev.id) + " " + kind + "=" +
                            std::to_string(*sp) + " outside 1..104");
      }
    };
    checkSpell("TrapSpell", ev.trap.trapSpell);
    checkSpell("SpellToCast", ev.command.spellToCast);

    // Creature species bounds (0..28)
    if (ev.deployment.creatureType &&
        (*ev.deployment.creatureType < 0 || *ev.deployment.creatureType > 28)) {
      ++sa.invalidSpecies;
      sa.errors.push_back("Event " + std::to_string(ev.id) + " CreatureType=" +
                          std::to_string(*ev.deployment.creatureType) + " outside 0..28");
    }

    // Complete dependency IDs
    for (std::uint32_t dep : ev.completeIds) {
      if (dep != 0u && byId.find(dep) == byId.end()) {
        ++sa.danglingCompleteDeps;
        sa.warnings.push_back("Event " + std::to_string(ev.id) + " references missing Complete=" +
                              std::to_string(dep));
      }
    }

    // Location anchors against stitched EVT area index
    checkLocation(ev.id, "DeploymentLocation", ev.deployment.deploymentLocation);
    checkLocation(ev.id, "SpeechLocation", ev.dialogue.speechLocation);
    checkLocation(ev.id, "TrapTargetLocation", ev.trap.trapTargetLocation);
    checkLocation(ev.id, "SourceLocation", ev.trap.sourceLocation);
    checkLocation(ev.id, "DestinationLocation", ev.command.destinationLocation);
    checkLocation(ev.id, "PortalLocation", ev.portal.portalLocation);
    checkLocation(ev.id, "TriggerLocation", ev.conditions.triggerLocation);
    checkLocation(ev.id, "DependentLocation", ev.conditions.dependentLocation);
  }

  // DFS cycle detection on Complete dependency graph
  std::map<std::uint32_t, int> color; // 0=unvisited, 1=visiting, 2=done
  auto dfs = [&](auto &&self, std::uint32_t id) -> void {
    color[id] = 1;
    auto it = byId.find(id);
    if (it != byId.end() && it->second->valid) {
      for (std::uint32_t dep : it->second->completeIds) {
        if (dep == 0u || byId.find(dep) == byId.end())
          continue;
        const int c = color[dep];
        if (c == 1) {
          ++sa.completeCycles;
          sa.errors.push_back("Complete dependency cycle involving event " + std::to_string(id) +
                              " -> " + std::to_string(dep));
        } else if (c == 0) {
          self(self, dep);
        }
      }
    }
    color[id] = 2;
  };
  for (const auto &ev : events) {
    if (ev.valid && color[ev.id] == 0)
      dfs(dfs, ev.id);
  }

  return sa;
}

struct RegionResult {
  std::string realm;
  std::int32_t regionId = 0;
  std::int32_t difficulty = 1;
  unsigned seed = 17u;
  std::string regionName;
  StaticAudit staticAudit;
  bool reachedVictory = false;
  bool playerDied = false;
  std::size_t completedEvents = 0;
  std::size_t eligibleEvents = 0;
  std::size_t portalsOpened = 0;
  std::size_t validPortals = 0;
  std::size_t doorsRegistered = 0;
  std::size_t doorsExercised = 0;
  std::uint32_t deploymentsExecuted = 0;
  std::uint32_t trapsExecuted = 0;
  std::uint32_t dialoguesEmitted = 0;
  std::int64_t experienceAwarded = 0;
  std::uint32_t ticksStepped = 0;
  double wallMs = 0.0;
  std::vector<std::string> liveErrors;
};

RegionResult verifyRegion(const fs::path &installRoot,
                          const RegionSpec &spec,
                          const std::set<std::int32_t> &completedGlobalRegions,
                          std::int32_t difficulty,
                          unsigned seed,
                          bool debug = false) {
  const auto t0 = std::chrono::steady_clock::now();
  RegionResult res;
  res.realm = spec.realm;
  res.regionId = spec.regionId;
  res.difficulty = difficulty;
  res.seed = seed;

  InstalledMissionLoadOptions opts;
  opts.realm = spec.realm;
  opts.regionId = spec.regionId;
  opts.difficulty = difficulty;
  opts.seed = seed;
  opts.regionSeed = seed;
  opts.autoCompleteDialogue = true;
  opts.startEnemyWizardDormant = true;
  opts.stitchFullRegion = true;
  opts.loadCampaignWizardProfiles = true;
  opts.poolCapacity = 48u;

  LoadedCampaignMission loaded = loadInstalledCampaignMission(installRoot, opts);
  loaded.missionConfig.completedRegions = completedGlobalRegions;
  res.regionName = loaded.regionName;
  res.staticAudit = runStaticAudit(loaded, installRoot, difficulty);

  const auto &events = loaded.script.events;
  std::set<std::int32_t> flagsSetByScript;
  std::set<std::string> portalDeadRequiredChars;
  std::set<std::string> deadRequiredChars;
  std::map<std::uint32_t, const ScenarioEvent *> eventById;
  std::map<std::string, std::vector<std::uint32_t>> deployEventsByChar;
  for (const auto &ev : events) {
    if (!ev.valid || !isDifficultyAllowed(ev, difficulty))
      continue;
    ++res.eligibleEvents;
    eventById[ev.id] = &ev;
    if (ev.type == ScenarioEventType::deployment && ev.deployment.deployedCharacter &&
        !ev.deployment.deployedCharacter->empty()) {
      deployEventsByChar[toLower(*ev.deployment.deployedCharacter)].push_back(ev.id);
    }
    if (ev.flag.setFlag && *ev.flag.setFlag >= 0)
      flagsSetByScript.insert(*ev.flag.setFlag);
    if (ev.conditions.dependentCharacter && ev.conditions.dependentCharacterStatus) {
      const std::string st = toLower(*ev.conditions.dependentCharacterStatus);
      if (st == "dead_in_battle" || st == "not_alive_in_battle" || st == "dead_in_campaign" ||
          st == "dead") {
        deadRequiredChars.insert(toLower(*ev.conditions.dependentCharacter));
        if (ev.type == ScenarioEventType::portal)
          portalDeadRequiredChars.insert(toLower(*ev.conditions.dependentCharacter));
      }
    }
  }

  // Reverse-BFS from all PORTAL events and Cornelius exit-gate prerequisites to find
  // story-required events (following Complete/Incomplete links and Speaker/Dependent ->
  // DEPLOYMENT links). Optional boss banter / MaximumHealth dialogues stay excluded.
  std::set<std::uint32_t> portalChainEvents;
  {
    std::vector<std::uint32_t> queue;
    auto pushId = [&](std::uint32_t id) {
      if (id != 0u && eventById.count(id) != 0u && portalChainEvents.insert(id).second)
        queue.push_back(id);
    };
    for (const auto &ev : events) {
      if (!ev.valid || !isDifficultyAllowed(ev, difficulty))
        continue;
      if (ev.type == ScenarioEventType::portal) {
        pushId(ev.id);
      } else if (ev.type == ScenarioEventType::dialogue && ev.conditions.dependentCharacter &&
                 ev.conditions.dependentCharacterStatus && ev.dialogue.speakingCharacter &&
                 iequals(*ev.conditions.dependentCharacter, loaded.missionConfig.playerName) &&
                 iequals(*ev.dialogue.speakingCharacter, loaded.missionConfig.playerName) &&
                 iequals(*ev.conditions.dependentCharacterStatus, "EXITED_FROM_BATTLE")) {
        for (std::uint32_t incId : ev.incompleteIds)
          pushId(incId);
      }
    }
    for (std::size_t qi = 0; qi < queue.size(); ++qi) {
      const auto *ev = eventById[queue[qi]];
      for (std::uint32_t dep : ev->completeIds)
        pushId(dep);
      if (ev->type == ScenarioEventType::dialogue && ev->dialogue.speakingCharacter &&
          !ev->dialogue.speakingCharacter->empty()) {
        if (const auto it = deployEventsByChar.find(toLower(*ev->dialogue.speakingCharacter));
            it != deployEventsByChar.end()) {
          for (std::uint32_t depId : it->second)
            pushId(depId);
        }
      }
      if (ev->conditions.dependentCharacter && !ev->conditions.dependentCharacter->empty()) {
        if (const auto it = deployEventsByChar.find(toLower(*ev->conditions.dependentCharacter));
            it != deployEventsByChar.end()) {
          for (std::uint32_t depId : it->second)
            pushId(depId);
        }
      }
    }
  }

  CampaignMissionSession session = loaded.start(seed);
  res.doorsRegistered = session.doors().doors().size();
  const auto dims = loaded.profile.initial.world.dimensions;

  auto safeStep = [&](int count) {
    for (int i = 0; i < count; ++i) {
      if (session.outcome() != MissionOutcome::inProgress)
        break;
      if (const auto dlg = session.pendingDialogue())
        session.acknowledgeDialogue(dlg->eventId);
      const unsigned hpBefore = session.continuation().world.creatures.empty()
                                    ? 0u
                                    : session.continuation().world.creatures[0].ai.health;
      const auto stepRep = session.step();
      ++res.ticksStepped;
      // Keep Cornelius alive during long multi-tick sweeps (only after tick 6, so genuine
      // tick-0..5 spawn-death bugs still fail immediately).
      if (session.runner().elapsedTicks() >= 6u && !session.continuation().world.creatures.empty()) {
        const auto &p0Now = session.continuation().world.creatures[0].ai;
        if (p0Now.active && p0Now.health > 0 &&
            p0Now.health < (p0Now.maximumHealth * 3u) / 4u) {
          auto ckpt = session.exportCheckpoint();
          auto cont = cs::decode(ckpt.simulationState.systems);
          if (!cont.world.creatures.empty()) {
            cont.world.creatures[0].ai.health = cont.world.creatures[0].ai.maximumHealth;
            ckpt.simulationState.systems = cs::encode(cont);
            session = CampaignMissionSession::fromCheckpoint(
                loaded.profile,
                ScenarioRunner(loaded.script, loaded.areas, loaded.diplomacy, loaded.runnerConfig),
                ckpt);
          }
        }
      }
      if (debug && !session.continuation().world.creatures.empty()) {
        const auto &p0 = session.continuation().world.creatures[0].ai;
        if (p0.health != hpBefore) {
          std::cout << "  [DBG t=" << session.runner().elapsedTicks() << "] p0 hp " << hpBefore
                    << " -> " << p0.health << " simEvs=" << stepRep.simulationEvents.size()
                    << " scenAct=" << stepRep.scenarioActions.size() << " fx:";
          if (session.continuation().native.wizards) {
            for (const auto &fx : session.continuation().native.wizards->effects) {
              if (fx.active)
                std::cout << " [sp=" << fx.spell << "]";
            }
          }
          std::cout << " proj:" << session.continuation().native.projectiles.size()
                    << " inv0:" << session.continuation().world.creatures[0].inventoryCount
                    << "\n";
          for (const auto &se : stepRep.simulationEvents) {
            std::cout << "    simEv kind=" << se.kind << " actor=" << se.actor.slot
                      << " val=" << se.value << "\n";
          }
        }
      }
    }
  };

  // Initial settle ticks to fire root tick-0..5 events (spawns/deployments)
  safeStep(6);
  const Point safeHomePos =
      session.findActor(loaded.missionConfig.playerName)
          ? session.findActor(loaded.missionConfig.playerName)->lastScriptPosition
          : Point{10, 10, 0};

  // Track which actors we already defeated/relocated per event so we don't thrash
  std::set<std::uint32_t> nudgedEvents;
  std::set<std::string> visitedAreas;
  const std::string playerLower = toLower(loaded.missionConfig.playerName);
  bool doorsExercisedOnce = false;

  auto isExitGatePending = [&]() -> bool {
    for (const auto &ev : events) {
      if (!ev.valid || !isDifficultyAllowed(ev, difficulty) || session.runner().isCompleted(ev.id))
        continue;
      if (ev.type != ScenarioEventType::dialogue || !ev.conditions.dependentCharacter ||
          !ev.conditions.dependentCharacterStatus || !ev.dialogue.speakingCharacter)
        continue;
      if (!iequals(*ev.conditions.dependentCharacter, loaded.missionConfig.playerName) ||
          !iequals(*ev.dialogue.speakingCharacter, loaded.missionConfig.playerName))
        continue;
      if (!iequals(*ev.conditions.dependentCharacterStatus, "EXITED_FROM_BATTLE"))
        continue;
      for (std::uint32_t incId : ev.incompleteIds) {
        if (incId != 0u && !session.runner().isCompleted(incId))
          return true;
      }
    }
    return false;
  };

  auto hasPendingAliveDialogue = [&](const std::string &actorName) -> bool {
    for (const auto &ev : events) {
      if (!ev.valid || !isDifficultyAllowed(ev, difficulty) || session.runner().isCompleted(ev.id))
        continue;
      if (portalChainEvents.count(ev.id) == 0u)
        continue;
      if (ev.type != ScenarioEventType::dialogue || !ev.dialogue.speakingCharacter)
        continue;
      if (!iequals(*ev.dialogue.speakingCharacter, actorName))
        continue;
      if (ev.dialogue.speakerStatus) {
        const std::string st = toLower(*ev.dialogue.speakerStatus);
        if (st != "alive_in_battle" && st != "alive_in_campaign")
          continue;
      }
      return true;
    }
    return false;
  };

  // Iterative topological / accelerated-trigger driver
  int stagnantRounds = 0;
  for (int round = 0; round < 320 && session.outcome() == MissionOutcome::inProgress; ++round) {
    // Keep Cornelius alive if teleporting onto hostile boss/trap triggers damaged him mid-sweep
    // (only after tick 6, so genuine tick-0 spawn-death bugs still fail immediately).
    if (round > 0 && !session.continuation().world.creatures.empty()) {
      const auto &p0 = session.continuation().world.creatures[0].ai;
      if (p0.active && p0.health > 0 && p0.health < p0.maximumHealth / 2u) {
        auto ckpt = session.exportCheckpoint();
        auto cont = cs::decode(ckpt.simulationState.systems);
        if (!cont.world.creatures.empty()) {
          cont.world.creatures[0].ai.health = cont.world.creatures[0].ai.maximumHealth;
          ckpt.simulationState.systems = cs::encode(cont);
          session = CampaignMissionSession::fromCheckpoint(
              loaded.profile,
              ScenarioRunner(loaded.script, loaded.areas, loaded.diplomacy, loaded.runnerConfig),
              ckpt);
        }
      }
    }

    // Exercise registered script doors once after opening events settle
    if (!doorsExercisedOnce && round >= 2) {
      doorsExercisedOnce = true;
      const auto doorList = session.doors().doors();
      for (const auto &door : doorList) {
        if (door.lockMode != DoorLockMode::unlocked)
          (void)session.unlockDoorByScript(door.id, true);
        else
          (void)session.interactDoor(door.id, 0u);
        ++res.doorsExercised;
      }
    }
    const auto &runner = session.runner();
    bool madeProgress = false;
    std::uint64_t minNeededElapsed = UINT64_MAX;
    const std::size_t completedAtRoundStart = runner.completedEventCount();

    // 1. If an open exit portal exists AND no Cornelius exit-gate defeat condition
    //    (Chaos.exe 0x0056c7a0) is still pending, verify its stand & exit to Victory!
    const bool exitGatePending = isExitGatePending();
    if (!exitGatePending) {
      for (const auto &portal : session.portals()) {
        if (!portal.open)
          continue;
        const bool inBounds = portal.arenaPosition.x >= 0 && portal.arenaPosition.x < dims.x &&
                              portal.arenaPosition.y >= 0 && portal.arenaPosition.y < dims.y;
        if (!inBounds) {
          res.liveErrors.push_back("Opened portal E" + std::to_string(portal.eventId) + " ('" +
                                   portal.locationName + "') out of map bounds");
          continue;
        }
        const auto stand = session.resolvePortalEntryStand(portal);
        if (!stand) {
          res.liveErrors.push_back("Opened portal E" + std::to_string(portal.eventId) + " ('" +
                                   portal.locationName + "') has no walkable entry stand");
          continue;
        }
        ++res.validPortals;
        (void)session.relocateActor(loaded.missionConfig.playerName, portal.scriptPosition);
        if (session.exitActorThroughPortal(loaded.missionConfig.playerName)) {
          safeStep(2);
          madeProgress = true;
          break;
        }
      }
    }
    if (session.outcome() != MissionOutcome::inProgress)
      break;

    // 2. Inspect incomplete difficulty-allowed events whose Complete deps are satisfied
    for (const auto &ev : events) {
      if (session.outcome() != MissionOutcome::inProgress)
        break;
      if (!ev.valid || !isDifficultyAllowed(ev, difficulty) || session.runner().isCompleted(ev.id))
        continue;

      // Check Complete1..5 dependency readiness (PE32 default: AllComplete = false / OR)
      bool completeReady = true;
      if (!ev.completeIds.empty()) {
        const bool requireAll = ev.allComplete.value_or(false);
        if (requireAll) {
          for (std::uint32_t dep : ev.completeIds) {
            if (dep != 0u && !session.runner().isCompleted(dep)) {
              completeReady = false;
              break;
            }
          }
        } else {
          completeReady = false;
          for (std::uint32_t dep : ev.completeIds) {
            if (dep != 0u && session.runner().isCompleted(dep)) {
              completeReady = true;
              break;
            }
          }
        }
      }
      if (!completeReady)
        continue;

      // Check InComplete1..5 blocking (PE32 default: AllIncomplete = false / OR)
      if (!ev.incompleteIds.empty()) {
        const bool requireAll = ev.allIncomplete.value_or(false);
        bool blocked = false;
        if (requireAll) {
          for (std::uint32_t dep : ev.incompleteIds) {
            if (dep != 0u && session.runner().isCompleted(dep)) {
              blocked = true;
              break;
            }
          }
        } else {
          bool anyIncomplete = false;
          for (std::uint32_t dep : ev.incompleteIds) {
            if (dep != 0u && !session.runner().isCompleted(dep)) {
              anyIncomplete = true;
              break;
            }
          }
          blocked = !anyIncomplete;
        }
        if (blocked)
          continue;
      }

      const auto &cond = ev.conditions;

      // TimeElapsed gate
      if (ev.timeElapsed && *ev.timeElapsed > 0) {
        const auto reqTick = static_cast<std::uint64_t>(*ev.timeElapsed);
        if (session.runner().elapsedTicks() < reqTick) {
          minNeededElapsed = std::min(minNeededElapsed, reqTick);
        }
      }

      // Dependent character status (boss kills / key character defeats / exits)
      if (cond.dependentCharacter && !cond.dependentCharacter->empty() &&
          cond.dependentCharacterStatus && !cond.dependentCharacterStatus->empty()) {
        const std::string targetName = *cond.dependentCharacter;
        const std::string statusLow = toLower(*cond.dependentCharacterStatus);
        if (!iequals(targetName, loaded.missionConfig.playerName)) {
          if (statusLow == "dead_in_battle" || statusLow == "not_alive_in_battle" ||
              statusLow == "dead_in_campaign" || statusLow == "dead") {
            if (const auto *act = session.findActor(targetName)) {
              // Exact Chaos.exe 0x0056c290: never kill friendly KeyCharacter allies
              // (killing them triggers authentic mission defeat!), but DO allow defeating
              // hostile KeyCharacters who have an explicit Death Portal (e.g. Greek R3 Ariadne).
              // Also defer killing actors who still have incomplete alive-speaker DIALOGUE
              // chains (e.g. Medieval R1 Gurgurant E43..E46, Medieval R8 Lucan E12..E54 &
              // Overlord E24..E61) until those story dialogues complete or the driver stalls.
              const bool allowKeyDeathPortal =
                  act->keyCharacter &&
                  portalDeadRequiredChars.count(toLower(targetName)) > 0u &&
                  session.runner().diplomacy().areHostile(loaded.missionConfig.playerArmy, act->army);
              const bool deferForAliveDialogue =
                  hasPendingAliveDialogue(targetName) && stagnantRounds < 2;
              if ((!act->keyCharacter || allowKeyDeathPortal) && !deferForAliveDialogue &&
                  !act->exited && session.defeatActor(targetName)) {
                safeStep(2);
                madeProgress = true;
              }
            }
          } else if (statusLow == "exited_from_battle" || statusLow == "exited") {
            if (portalDeadRequiredChars.count(toLower(targetName)) == 0u) {
              if (const auto *act = session.findActor(targetName)) {
                if (!act->exited && session.exitActorThroughPortal(targetName)) {
                  safeStep(2);
                  madeProgress = true;
                }
              }
            }
          }
        }
      }

      // Dependent artefact / ItemGained (respect ArtefactStatus != NOT!)
      if (cond.dependentArtefact && *cond.dependentArtefact > 0) {
        const std::string artSt = toLower(
            cond.artefactStatus.value_or(cond.dependentArtefactStatus.value_or("")));
        const bool wantsNot = (artSt == "not");
        const std::int32_t artId = *cond.dependentArtefact;
        if (!wantsNot && session.gainedItems().count(artId) == 0u) {
          session.grantItem(artId);
          safeStep(1);
          madeProgress = true;
        }
        // Also relocate player onto matching active world object if present
        if (!wantsNot) {
          const auto &wobjs = session.continuation().native.worldObjects;
          for (const auto &wo : wobjs) {
            if (wo.active && static_cast<std::int32_t>(wo.objectType) == artId) {
              if (session.relocateActor(loaded.missionConfig.playerName,
                                        {wo.position.x, wo.position.y, wo.position.z})) {
                safeStep(2);
                (void)session.relocateActor(loaded.missionConfig.playerName, safeHomePos);
                madeProgress = true;
              }
              break;
            }
          }
        }
      }
      if (cond.itemGained && *cond.itemGained > 0 &&
          session.gainedItems().count(*cond.itemGained) == 0u) {
        session.grantItem(*cond.itemGained);
        safeStep(1);
        madeProgress = true;
      }

      // Interface / tutorial command triggers
      if (cond.tutorialSpell) {
        session.setSelectedTutorialSpell(*cond.tutorialSpell);
        safeStep(1);
        madeProgress = true;
      }
      if (cond.creatureSelected) {
        session.setSelectedCreatureType(*cond.creatureSelected);
        safeStep(1);
        madeProgress = true;
      }
      if (cond.interfaceCommand && !cond.interfaceCommand->empty()) {
        (void)session.dispatchInterfaceCommand(
            *cond.interfaceCommand, cond.tutorialSpell, cond.creatureSelected);
        safeStep(1);
        madeProgress = true;
      }
      if (cond.tutorialCommand && !cond.tutorialCommand->empty()) {
        session.recordTutorialCommand(*cond.tutorialCommand);
        (void)session.dispatchInterfaceCommand(
            *cond.tutorialCommand, cond.tutorialSpell, cond.tutorialSelected);
        safeStep(1);
        madeProgress = true;
      }

      // TriggerLocation / DependentLocation -> relocate ONE event at a time and step immediately!
      // Skip teleporting Cornelius directly onto lethal repeating spell traps (e.g. Lucifer's
      // Farewell TrapSpell=79 in Joyous Garde!) that aren't required for progression.
      const bool isLethalSpellTrap =
          (ev.type == ScenarioEventType::trap && ev.trap.trapSpell.has_value());
      const bool firstNudge = nudgedEvents.insert(ev.id).second;
      if (!isLethalSpellTrap && (firstNudge || !session.runner().isCompleted(ev.id))) {
        const std::optional<std::string> locOpt =
            cond.triggerLocation ? cond.triggerLocation : cond.dependentLocation;
        if (locOpt && !locOpt->empty() && !cond.notAtLocation.value_or(false)) {
          const std::string areaKey = std::to_string(ev.id) + ":" + toLower(*locOpt);
          if (visitedAreas.insert(areaKey).second) {
            const auto boxes = loaded.areas.findAreas(*locOpt);
            std::string mover = loaded.missionConfig.playerName;
            if (cond.triggerCharacter && !cond.triggerCharacter->empty() &&
                session.findActor(*cond.triggerCharacter) != nullptr) {
              mover = *cond.triggerCharacter;
            } else if (cond.dependentCharacter && !cond.dependentCharacter->empty() &&
                       !cond.dependentCharacterStatus &&
                       session.findActor(*cond.dependentCharacter) != nullptr) {
              mover = *cond.dependentCharacter;
            }
            bool relocatedInBox = false;
            for (const auto &box : boxes) {
              std::vector<Point> candidates;
              candidates.push_back(box.center());
              for (int y = box.minPoint.y; y <= box.maxPoint.y && candidates.size() < 25u; ++y) {
                for (int x = box.minPoint.x; x <= box.maxPoint.x && candidates.size() < 25u; ++x)
                  candidates.push_back({x, y, box.minPoint.z});
              }
              for (const auto &pt : candidates) {
                if (session.relocateActor(mover, pt)) {
                  const auto *ma = session.findActor(mover);
                  const Point landed =
                      ma ? Point{ma->lastArenaPosition.x, ma->lastArenaPosition.y, ma->lastArenaPosition.z}
                         : pt;
                  if (box.contains(landed, false)) {
                    safeStep(2);
                    if (iequals(mover, loaded.missionConfig.playerName))
                      (void)session.relocateActor(loaded.missionConfig.playerName, safeHomePos);
                    madeProgress = true;
                    relocatedInBox = true;
                    break;
                  }
                }
              }
              if (relocatedInBox)
                break;
            }
            if (!relocatedInBox) {
              if (const auto center = loaded.areas.centerOf(*locOpt)) {
                if (session.relocateActor(mover, *center)) {
                  safeStep(2);
                  if (iequals(mover, loaded.missionConfig.playerName))
                    (void)session.relocateActor(loaded.missionConfig.playerName, safeHomePos);
                  madeProgress = true;
                }
              }
            }
          }
        }

        // RangeCharacter / CharacterDiscovered -> relocate player next to target character & step
        // Note: CharacterDiscovered is a bool string ("True"/"False"); the target name is in
        // RangeCharacter / RangeFromCharacter (or DependentCharacter if non-player).
        std::optional<std::string> nearChar;
        if (cond.rangeCharacter && !cond.rangeCharacter->empty() &&
            !iequals(*cond.rangeCharacter, playerLower)) {
          nearChar = cond.rangeCharacter;
        } else if (cond.rangeFromCharacter && !cond.rangeFromCharacter->empty() &&
                   !iequals(*cond.rangeFromCharacter, playerLower)) {
          nearChar = cond.rangeFromCharacter;
        } else if (cond.characterDiscovered && !cond.characterDiscovered->empty() &&
                   !iequals(*cond.characterDiscovered, "true") &&
                   !iequals(*cond.characterDiscovered, "false") &&
                   !iequals(*cond.characterDiscovered, playerLower)) {
          nearChar = cond.characterDiscovered;
        } else if (cond.characterDiscovered && iequals(*cond.characterDiscovered, "true") &&
                   cond.dependentCharacter && !cond.dependentCharacter->empty() &&
                   !iequals(*cond.dependentCharacter, playerLower)) {
          nearChar = cond.dependentCharacter;
        }
        if (nearChar && !nearChar->empty() && !cond.outOfRange.value_or(false)) {
          const std::string charKey = std::to_string(ev.id) + ":char:" + toLower(*nearChar);
          if (visitedAreas.insert(charKey).second) {
            if (const auto *act = session.findActor(*nearChar)) {
              if (session.relocateActor(loaded.missionConfig.playerName, act->lastScriptPosition)) {
                safeStep(2);
                (void)session.relocateActor(loaded.missionConfig.playerName, safeHomePos);
                madeProgress = true;
              }
            }
          }
        }
      }

      if (!isExitGatePending() && !session.portals().empty())
        break;
    }

    if (session.outcome() != MissionOutcome::inProgress)
      break;
    if (!isExitGatePending() && !session.portals().empty())
      continue;

    const bool progressedThisRound =
        madeProgress || (session.runner().completedEventCount() != completedAtRoundStart);

    // 3. Clear hostile non-wizard wave creatures (with no pending portal-chain dialogue)
    //    before advancing long timers, so stacked survival waves (e.g. Medieval R13) do not
    //    overwhelm Cornelius while waiting out multi-thousand-tick PrePause/TimeElapsed gates.
    if (!progressedThisRound) {
      if (round > 2) {
        bool clearedWave = false;
        for (const auto &act : session.actors()) {
          if (act.owner == 0 || act.exited || act.isWizard || act.keyCharacter)
            continue;
          if (!session.runner().diplomacy().areHostile(loaded.missionConfig.playerArmy, act.army))
            continue;
          if (hasPendingAliveDialogue(act.name))
            continue;
          if (act.slot < session.continuation().world.creatures.size()) {
            const auto &c = session.continuation().world.creatures[act.slot];
            if (c.ai.active && c.ai.health > 0 && session.defeatActor(act.name))
              clearedWave = true;
          }
        }
        if (clearedWave) {
          safeStep(2);
          stagnantRounds = 0;
          continue;
        }
      }

      // Advance deterministic script timers (drain armed PrePause/PostPause timers first,
      // then jump long TimeElapsed gates via exact checkpoint clock round-trip) BEFORE
      // fallback boss killing so timed intro/dialogue chains (e.g. Greek R10 Ariadne,
      // Medieval R1 Gurgurant PrePause=40, Medieval R13 TimeElapsed=8000) never get cut off.
      // Never spin draining PostPause on infinite repeating events (NumberOfActions <= 0,
      // e.g. CelticScript8 EVENT_154 on difficulty 3), which re-arm forever without completing.
      const auto rsnapNow = session.runner().snapshot();
      int maxArmedPause = 0;
      for (std::size_t si = 0; si < rsnapNow.slots.size() && si < events.size(); ++si) {
        const auto &sl = rsnapNow.slots[si];
        if (sl.completed)
          continue;
        if (sl.prePauseRemaining > 0)
          maxArmedPause = std::max(maxArmedPause, sl.prePauseRemaining);
        const bool finiteActions =
            !events[si].numberOfActions || *events[si].numberOfActions > 0;
        if (finiteActions && sl.postPauseRemaining > 0)
          maxArmedPause = std::max(maxArmedPause, sl.postPauseRemaining);
      }
      if (maxArmedPause > 0) {
        safeStep(std::min(maxArmedPause + 2, 80));
        stagnantRounds = 0;
        continue;
      }
      // Allow active deferred COMMAND moves (e.g. Greek R10 E4 Ariadne balcony walk with
      // deferCommandCompletion=true) to finish walking before declaring stagnation.
      if (std::any_of(session.pendingInteractions().begin(),
                      session.pendingInteractions().end(),
                      [](const MissionPendingInteraction &pi) { return pi.eventId != 0u; }) &&
          stagnantRounds < 20) {
        safeStep(20);
        ++stagnantRounds;
        continue;
      }
      if (minNeededElapsed != UINT64_MAX && minNeededElapsed > session.runner().elapsedTicks()) {
        const auto delta = minNeededElapsed - session.runner().elapsedTicks();
        if (delta <= 40u) {
          safeStep(static_cast<int>(delta + 2u));
          stagnantRounds = 0;
          continue;
        }
        auto ckpt = session.exportCheckpoint();
        auto rsnap = decodeScenarioRunnerSnapshot(ckpt.runnerSnapshot);
        rsnap.elapsedTicks = minNeededElapsed;
        ckpt.runnerSnapshot = encodeScenarioRunnerSnapshot(rsnap);
        session = CampaignMissionSession::fromCheckpoint(
            loaded.profile,
            ScenarioRunner(loaded.script, loaded.areas, loaded.diplomacy, loaded.runnerConfig),
            ckpt);
        safeStep(3);
        stagnantRounds = 0;
        continue;
      }

      // 4. Defeat active HOSTILE named bosses / enemies blocking portal chains
      //    (NEVER kill friendly allies, and NEVER prematurely kill hostile narrative
      //     speakers like Ariadne in Attica who have pending alive dialogues and no
      //     DEAD_IN_BATTLE requirement!).
      bool killedAny = false;
      for (const auto &act : session.actors()) {
        if (act.owner == 0 || act.exited)
          continue;
        if (!session.runner().diplomacy().areHostile(loaded.missionConfig.playerArmy, act.army))
          continue;
        const std::string actLow = toLower(act.name);
        if (hasPendingAliveDialogue(act.name) &&
            (deadRequiredChars.count(actLow) == 0u || stagnantRounds < 2))
          continue;
        if (act.slot < session.continuation().world.creatures.size()) {
          const auto &c = session.continuation().world.creatures[act.slot];
          if (c.ai.active && c.ai.health > 0 && (act.isWizard || act.keyCharacter || round > 3)) {
            if (session.defeatActor(act.name))
              killedAny = true;
          }
        }
      }
      if (killedAny) {
        safeStep(4);
        stagnantRounds = 0;
        continue;
      }

      // If a hostile boss or character is STILL waiting on a location we visited before doors
      // opened, clear visitedAreas once after doors are opened so newly-accessible areas re-check!
      if (doorsExercisedOnce && !visitedAreas.empty() && stagnantRounds < 2) {
        visitedAreas.clear();
        ++stagnantRounds;
        safeStep(4);
        continue;
      }
      safeStep(8);
      if (session.runner().completedEventCount() == completedAtRoundStart) {
        ++stagnantRounds;
        if (stagnantRounds > 6)
          break;
      } else {
        stagnantRounds = 0;
      }
    } else {
      stagnantRounds = 0;
      safeStep(2);
    }
  }

  // Final check if a portal opened on the last burst
  if (!isExitGatePending() && session.outcome() == MissionOutcome::inProgress) {
    for (const auto &portal : session.portals()) {
      if (!portal.open)
        continue;
      if (session.resolvePortalEntryStand(portal)) {
        ++res.validPortals;
        (void)session.relocateActor(loaded.missionConfig.playerName, portal.scriptPosition);
        if (session.exitActorThroughPortal(loaded.missionConfig.playerName)) {
          safeStep(2);
          break;
        }
      }
    }
  }

  if (debug) {
    for (const auto &act : session.actors()) {
      std::cout << "  [DBG_ACTOR] name=" << act.name << " army=" << act.army
                << " slot=" << act.slot << " owner=" << act.owner
                << " pos=(" << act.lastArenaPosition.x << "," << act.lastArenaPosition.y << ","
                << act.lastArenaPosition.z << ") exited=" << act.exited << "\n";
    }
    for (const auto &ev : events) {
      if (!ev.valid || !isDifficultyAllowed(ev, difficulty) || session.runner().isCompleted(ev.id))
        continue;
      if (ev.id == 28 || ev.id == 29 || ev.id == 1 || ev.id == 33) {
        std::cout << "  [DBG_EV] E" << ev.id << " type=" << scenarioEventTypeName(ev.type)
                  << " trigLoc=" << ev.conditions.triggerLocation.value_or("-")
                  << " boxes="
                  << (ev.conditions.triggerLocation
                          ? loaded.areas.findAreas(*ev.conditions.triggerLocation).size()
                          : 0u)
                  << "\n";
      }
    }
  }
  res.reachedVictory = (session.outcome() == MissionOutcome::victory);
  res.playerDied = (session.outcome() == MissionOutcome::defeat);
  res.completedEvents = session.runner().completedEventCount();
  res.portalsOpened = session.portals().size();
  res.deploymentsExecuted = session.stats().deploymentsExecuted;
  res.trapsExecuted = session.stats().trapsExecuted;
  res.dialoguesEmitted = session.stats().dialoguesEmitted;
  res.experienceAwarded = session.totalExperience();

  if (!res.reachedVictory) {
    // Report why Victory wasn't reached (incomplete PORTAL events & their unmet conditions)
    std::ostringstream oss;
    oss << "Did not reach Victory (outcome="
        << (res.playerDied ? "DEFEAT" : "IN_PROGRESS");
    if (res.playerDied && !session.defeatReason().empty())
      oss << ", reason=\"" << session.defeatReason() << "\"";
    oss << ", tick=" << session.runner().elapsedTicks()
        << ", p0_hp=" << (session.continuation().world.creatures.empty()
                              ? 0u
                              : session.continuation().world.creatures[0].ai.health)
        << ", p0_act=" << (session.continuation().world.creatures.empty()
                               ? 0u
                               : unsigned(session.continuation().world.creatures[0].ai.active))
        << ", p0_pos=(" << (session.continuation().world.creatures.empty()
                                ? 0
                                : session.continuation().world.creatures[0].ai.position.x)
        << "," << (session.continuation().world.creatures.empty()
                       ? 0
                       : session.continuation().world.creatures[0].ai.position.y)
        << "," << (session.continuation().world.creatures.empty()
                       ? 0
                       : session.continuation().world.creatures[0].ai.position.z)
        << ")"
        << ", portalsOpened=" << res.portalsOpened
        << ", completed=" << res.completedEvents << "/" << res.eligibleEvents << ")";
    for (const auto &ev : events) {
      if (ev.valid && ev.type == ScenarioEventType::portal &&
          isDifficultyAllowed(ev, difficulty) && !session.runner().isCompleted(ev.id)) {
        oss << " | pending PORTAL E" << ev.id << "(loc="
            << ev.portal.portalLocation.value_or("<none>") << ", deps=[";
        for (std::size_t k = 0; k < ev.completeIds.size(); ++k) {
          if (k) oss << ",";
          oss << ev.completeIds[k]
              << (session.runner().isCompleted(ev.completeIds[k]) ? ":ok" : ":wait");
        }
        oss << "]";
        if (ev.conditions.flagSet)
          oss << ", flagSet=" << *ev.conditions.flagSet
              << (session.runner().hasFlag(*ev.conditions.flagSet) ? ":set" : ":clr");
        if (ev.conditions.dependentCharacter)
          oss << ", depChar=" << *ev.conditions.dependentCharacter << ":"
              << ev.conditions.dependentCharacterStatus.value_or("?");
        if (ev.conditions.triggerLocation)
          oss << ", trigLoc=" << *ev.conditions.triggerLocation;
        if (ev.timeElapsed)
          oss << ", timeElapsed=" << *ev.timeElapsed;
        oss << ")";
      }
    }
    res.liveErrors.push_back(oss.str());
  }

  const auto t1 = std::chrono::steady_clock::now();
  res.wallMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
  return res;
}

} // namespace

int main(int argc, char **argv) {
  if (argc < 2) {
    std::cerr << "Usage: " << argv[0]
              << " <game-install-dir> [--difficulty N | --all-difficulties] [--seed N]"
              << " [--realm Celtic|Greek|Medieval|all] [--region N] [--debug] [--json out.json]\n";
    return 2;
  }

  const fs::path installRoot = argv[1];
  std::int32_t difficulty = 1;
  bool allDifficulties = false;
  unsigned seed = 17u;
  std::string realmFilter = "all";
  std::int32_t regionFilter = 0;
  bool debug = false;
  fs::path jsonOutPath;
  for (int i = 2; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--difficulty" && i + 1 < argc)
      difficulty = std::stoi(argv[++i]);
    else if (arg == "--all-difficulties")
      allDifficulties = true;
    else if (arg == "--seed" && i + 1 < argc)
      seed = static_cast<unsigned>(std::stoul(argv[++i]));
    else if (arg == "--realm" && i + 1 < argc)
      realmFilter = argv[++i];
    else if (arg == "--region" && i + 1 < argc)
      regionFilter = std::stoi(argv[++i]);
    else if (arg == "--debug")
      debug = true;
    else if (arg == "--json" && i + 1 < argc)
      jsonOutPath = argv[++i];
  }

  const std::vector<std::int32_t> difficulties =
      allDifficulties ? std::vector<std::int32_t>{0, 1, 2, 3}
                      : std::vector<std::int32_t>{difficulty};

  const auto totalStart = std::chrono::steady_clock::now();
  const auto regions = all37Regions();
  std::vector<RegionResult> results;
  results.reserve(regions.size() * difficulties.size());

  std::size_t staticFails = 0;
  std::size_t victoryCount = 0;
  std::size_t liveFailCount = 0;
  std::size_t totalEvents = 0;
  std::size_t totalCompleted = 0;
  std::size_t totalLocRefs = 0;
  std::size_t totalLocResolved = 0;
  std::size_t totalUnresolvedRandom = 0;
  std::size_t totalUnresolvedShipped = 0;
  std::size_t totalPortals = 0;
  std::size_t totalDoors = 0;

  for (std::int32_t diff : difficulties) {
    if (allDifficulties)
      std::cout << "=== DIFFICULTY " << diff << " (seed=" << seed << ") ===\n";
    std::set<std::int32_t> completedGlobal;
    for (const auto &spec : regions) {
      if (!iequals(realmFilter, "all") && !iequals(realmFilter, spec.realm))
        continue;
      if (regionFilter > 0 && spec.regionId != regionFilter)
        continue;

      RegionResult res;
      try {
        res = verifyRegion(installRoot, spec, completedGlobal, diff, seed, debug);
      } catch (const std::exception &ex) {
        res.realm = spec.realm;
        res.regionId = spec.regionId;
        res.difficulty = diff;
        res.seed = seed;
        res.regionName = "<EXCEPTION>";
        res.liveErrors.push_back(std::string("Unhandled exception: ") + ex.what());
      }
      completedGlobal.insert(spec.globalRegionId);

      const bool staticOk = res.staticAudit.errors.empty();
      const bool liveOk = res.reachedVictory && res.liveErrors.empty();
      if (!staticOk)
        ++staticFails;
      if (res.reachedVictory)
        ++victoryCount;
      if (!liveOk)
        ++liveFailCount;

      totalEvents += res.eligibleEvents;
      totalCompleted += res.completedEvents;
      totalLocRefs += res.staticAudit.locationRefsTotal;
      totalLocResolved += res.staticAudit.locationRefsResolved;
      totalUnresolvedRandom += res.staticAudit.unresolvedRandomPool;
      totalUnresolvedShipped += res.staticAudit.unresolvedShippedMissing;
      totalPortals += res.portalsOpened;
      totalDoors += res.doorsRegistered;

      const char *tag = (staticOk && liveOk) ? "PASS" : "FAIL";
      std::cout << "[" << tag << "] ";
      if (allDifficulties)
        std::cout << "D" << diff << " ";
      std::cout << std::setw(8) << std::left << res.realm
                << " R" << std::setw(2) << std::right << res.regionId << " | "
                << std::setw(30) << std::left << res.regionName.substr(0, 30)
                << " | ev=" << std::setw(3) << std::right << res.completedEvents << "/"
                << std::setw(3) << std::left << res.eligibleEvents
                << " | loc=" << res.staticAudit.locationRefsResolved << "/"
                << res.staticAudit.locationRefsTotal
                << " | portals=" << res.portalsOpened
                << " | doors=" << res.doorsRegistered
                << " | victory=" << (res.reachedVictory ? "YES" : "NO ")
                << " | " << std::fixed << std::setprecision(1) << res.wallMs << "ms\n";

      for (const auto &e : res.staticAudit.errors)
        std::cout << "    [STATIC_ERR] " << e << "\n";
      for (const auto &e : res.liveErrors)
        std::cout << "    [LIVE_ERR]   " << e << "\n";

      results.push_back(std::move(res));
    }
  }

  const auto totalEnd = std::chrono::steady_clock::now();
  const double totalMs = std::chrono::duration<double, std::milli>(totalEnd - totalStart).count();

  std::cout << "\n37-REGION SCRIPT VERIFIER SUMMARY: regions=" << results.size()
            << " victory=" << victoryCount << "/" << results.size()
            << " staticFails=" << staticFails
            << " liveFails=" << liveFailCount
            << " events=" << totalCompleted << "/" << totalEvents
            << " locResolved=" << totalLocResolved << "/" << totalLocRefs
            << " (randomOmitted=" << totalUnresolvedRandom
            << " shippedMissing=" << totalUnresolvedShipped << ")"
            << " portals=" << totalPortals
            << " doors=" << totalDoors
            << " wallMs=" << std::fixed << std::setprecision(1) << totalMs << "\n";

  if (!jsonOutPath.empty()) {
    fs::create_directories(jsonOutPath.parent_path());
    std::ofstream out(jsonOutPath);
    out << "{\n"
        << "  \"regions\": " << results.size() << ",\n"
        << "  \"seed\": " << seed << ",\n"
        << "  \"allDifficulties\": " << (allDifficulties ? "true" : "false") << ",\n"
        << "  \"victoryCount\": " << victoryCount << ",\n"
        << "  \"staticFails\": " << staticFails << ",\n"
        << "  \"liveFails\": " << liveFailCount << ",\n"
        << "  \"eventsCompleted\": " << totalCompleted << ",\n"
        << "  \"eventsEligible\": " << totalEvents << ",\n"
        << "  \"locationsResolved\": " << totalLocResolved << ",\n"
        << "  \"locationsTotal\": " << totalLocRefs << ",\n"
        << "  \"unresolvedRandomPool\": " << totalUnresolvedRandom << ",\n"
        << "  \"unresolvedShippedMissing\": " << totalUnresolvedShipped << ",\n"
        << "  \"wallMs\": " << std::fixed << std::setprecision(1) << totalMs << ",\n"
        << "  \"details\": [\n";
    for (std::size_t i = 0; i < results.size(); ++i) {
      const auto &r = results[i];
      out << "    {\"realm\": \"" << jsonEscape(r.realm) << "\", \"regionId\": " << r.regionId
          << ", \"difficulty\": " << r.difficulty
          << ", \"seed\": " << r.seed
          << ", \"name\": \"" << jsonEscape(r.regionName) << "\", \"reachedVictory\": "
          << (r.reachedVictory ? "true" : "false")
          << ", \"completedEvents\": " << r.completedEvents
          << ", \"eligibleEvents\": " << r.eligibleEvents
          << ", \"portalsOpened\": " << r.portalsOpened
          << ", \"doorsRegistered\": " << r.doorsRegistered
          << ", \"locationsResolved\": " << r.staticAudit.locationRefsResolved
          << ", \"locationsTotal\": " << r.staticAudit.locationRefsTotal
          << ", \"unresolvedLocations\": " << r.staticAudit.unresolvedLocations.size()
          << ", \"unresolvedRandomPool\": " << r.staticAudit.unresolvedRandomPool
          << ", \"unresolvedShippedMissing\": " << r.staticAudit.unresolvedShippedMissing
          << ", \"staticErrors\": " << r.staticAudit.errors.size()
          << ", \"liveErrors\": " << r.liveErrors.size()
          << ", \"wallMs\": " << std::fixed << std::setprecision(1) << r.wallMs << "}"
          << (i + 1 < results.size() ? "," : "") << "\n";
    }
    out << "  ]\n}\n";
  }

  return (staticFails == 0 && liveFailCount == 0) ? 0 : 1;
}
