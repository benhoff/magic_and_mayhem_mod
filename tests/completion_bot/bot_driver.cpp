#include "bot_driver.hpp"
#include "bot_casting_controller.hpp"
#include "bot_escort_controller.hpp"
#include "bot_movement_controller.hpp"
#include "bot_planner.hpp"
#include "bot_playguide_controller.hpp"
#include "bot_squad_controller.hpp"

#include "../../apps/native-encounter/encounter_projectiles.hpp"
#include "../../apps/native-encounter/spell_catalog.hpp"
#include "../../game/simulation/pe32_creature_status_fsm.hpp"
#include "../../game/simulation/pe32_los_projectile.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace mnm::completion_bot {

using namespace mnm::assets;

namespace {

game::Bytes readWholeBinaryFile(const fs::path &p) {
  std::ifstream f(p, std::ios::binary | std::ios::ate);
  if (!f)
    throw std::runtime_error("Cannot open binary file: " + p.string());
  const auto sz = f.tellg();
  if (sz < 0)
    throw std::runtime_error("Cannot size binary file: " + p.string());
  f.seekg(0, std::ios::beg);
  game::Bytes out(static_cast<std::size_t>(sz));
  if (sz > 0)
    f.read(reinterpret_cast<char *>(out.data()), sz);
  return out;
}

} // namespace

BotMissionContext BotMissionContext::load(const fs::path &installRoot,
                                          const RegionSpec &spec,
                                          std::optional<std::int32_t> difficultyOverride,
                                          const BotOracleOptions &oracleOpts) {
  BotMissionContext ctx;
  ctx.installRoot = installRoot;
  ctx.spec = spec;
  ctx.oracleOpts = oracleOpts;
  ctx.fromSav = !oracleOpts.loadSavPath.empty();
  ctx.isTutorial = (spec.realm == "Celtic" && spec.regionId == 9);

  if (ctx.fromSav) {
    const auto rawSav = readWholeBinaryFile(oracleOpts.loadSavPath);
    game::Bytes plainSav;
    auto packedNoCd = decodePackedContainer(
        rawSav, PersistenceLimits{}, ContainerTransform::noCdSave);
    if (std::holds_alternative<PackedContainer>(packedNoCd)) {
      plainSav = std::move(std::get<PackedContainer>(packedNoCd).decoded);
    } else {
      auto packedCfg = decodePackedContainer(
          rawSav, PersistenceLimits{}, ContainerTransform::cfgBytes);
      if (std::holds_alternative<PackedContainer>(packedCfg)) {
        plainSav = std::move(std::get<PackedContainer>(packedCfg).decoded);
      } else {
        plainSav = rawSav;
      }
    }
    auto savedGameRes = decodeSavedGame(plainSav);
    if (const auto *err = std::get_if<PersistenceError>(&savedGameRes))
      throw std::runtime_error("decodeSavedGame failed: " + err->detail);
    const auto &savedGame = std::get<SavedGame>(savedGameRes);
    SavedCampaignOptions campOpts;
    campOpts.requireSpellboxConsistency = false;
    auto campRes = decodeSavedCampaign(savedGame, campOpts);
    if (const auto *err = std::get_if<PersistenceError>(&campRes))
      throw std::runtime_error("decodeSavedCampaign failed: " + err->detail);
    ctx.loadedSavCampaign = std::move(std::get<SavedCampaignProgress>(campRes));
    auto worldRes = decodeSavedWorld(savedGame);
    if (const auto *err = std::get_if<PersistenceError>(&worldRes))
      throw std::runtime_error("decodeSavedWorld failed: " + err->detail);
    ctx.loadedSavWorld = std::move(std::get<SavedWorld>(worldRes));
  }

  auto &opts = ctx.opts;
  opts.realm = spec.realm;
  opts.regionId = spec.regionId;
  opts.difficulty = difficultyOverride.value_or(
      ctx.loadedSavCampaign
          ? static_cast<std::int32_t>(std::clamp(ctx.loadedSavCampaign->difficulty, 0u, 3u))
          : (ctx.isTutorial ? 0 : 1));
  const unsigned baseSeed =
      oracleOpts.reseed.value_or(17u + static_cast<unsigned>(spec.regionId));
  opts.seed = baseSeed;
  opts.regionSeed = baseSeed;
  opts.autoCompleteDialogue = false;
  opts.startEnemyWizardDormant = true;
  opts.stitchFullRegion = true;
  opts.loadCampaignWizardProfiles = true;
  opts.poolCapacity = 96u;
  opts.enablePe32DualOwnerBrain = oracleOpts.pe32DualOwnerBrain;
  if (ctx.fromSav && ctx.loadedSavCampaign && ctx.loadedSavWorld) {
    enc::populateLoadOptionsFromSavedBattle(opts, *ctx.loadedSavCampaign, *ctx.loadedSavWorld);
  } else if (!ctx.fromSav) {
    if (ctx.isTutorial) {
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
      if (spec.realm == "Celtic") {
        opts.startingMana = 450u;
        opts.playerMaxHealth = 700u;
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
      opts.extraSpells = {1u,  3u,  6u,  13u, 34u, 35u, 41u, 43u, 46u, 55u,
                          60u, 69u, 71u, 72u, 74u, 84u, 87u, 88u, 89u, 91u};
    }
  }

  ctx.loaded = enc::loadInstalledCampaignMission(installRoot, opts);
  if (oracleOpts.strictPe32) {
    ctx.loaded.profile.pe32StatusTick.strictPe32PestilenceQuirks = true;
    ctx.loaded.profile.strictPe32Effigy84SlotLeak = true;
    ctx.loaded.missionConfig.strictPe32PortalScatter = true;
    ctx.loaded.missionConfig.strictPe32BossDeathPortal = true;
    if (ctx.loaded.profile.pe32StatusTick.mrRecoveryDelay >
        mnm::game::simulation::kPe32MrRecoveryDelayMax) {
      ctx.loaded.profile.pe32StatusTick.mrRecoveryDelay =
          mnm::game::simulation::kPe32MrRecoveryDelayMax;
      for (auto &mt : ctx.loaded.profile.initial.maintenance) {
        if (mt.powerDeadline > 0u) {
          mt.powerDeadline = unsigned(std::max<std::int32_t>(
              1, ctx.loaded.profile.pe32StatusTick.mrRecoveryDelay));
        }
      }
    }
  }

  ctx.baseTick = (ctx.loadedSavWorld && ctx.loadedSavCampaign) ? ctx.loadedSavWorld->counter : 0u;
  ctx.playerLower = toLower(ctx.loaded.missionConfig.playerName);
  ctx.dims = ctx.loaded.profile.initial.world.dimensions;

  if (ctx.loaded.profile.mps) {
    int minPz = INT32_MAX, maxPz = INT32_MIN;
    for (const auto &pp : ctx.loaded.profile.mps->powerPoints) {
      minPz = std::min(minPz, pp.z);
      maxPz = std::max(maxPz, pp.z);
    }
    if (ctx.loaded.profile.mps->powerPoints.size() >= 8u && maxPz - minPz >= 10)
      ctx.isOverlordArena = true;
    if (ctx.loaded.profile.mps->powerPoints.size() >= 9u && maxPz >= 12)
      ctx.isDinasEmrys = true;
    if (ctx.loaded.profile.mps->powerPoints.size() == 5u && maxPz <= 7)
      ctx.hasFlat5PoPKnightEscort = true;
  }
  for (const auto &ev : ctx.loaded.script.events) {
    if (ev.valid && ev.type == ScenarioEventType::trap && ev.trap.terrainEvent &&
        iequals(*ev.trap.terrainEvent, "collapse") && ev.trap.trapTargetLocation &&
        toLower(*ev.trap.trapTargetLocation).find("portal") != std::string::npos) {
      ctx.hasPortalCollapseTrap = true;
      break;
    }
  }

  {
    auto probe = ctx.createInitialSession();
    const auto &sc = probe.continuation();
    ctx.dims = sc.world.dimensions;
    const unsigned maxMp = (sc.native.wizards && !sc.native.wizards->controllers.empty())
                               ? sc.native.wizards->controllers[0].maximumMana
                               : 100u;
    const unsigned maxHp = sc.world.creatures.empty() ? 200u : sc.world.creatures[0].ai.maximumHealth;
    const bool hasCure = sc.native.wizards && !sc.native.wizards->controllers.empty() &&
                         41u < sc.native.wizards->controllers[0].learned.size() &&
                         sc.native.wizards->controllers[0].learned[41u];
    const bool hasOrni = sc.native.wizards && !sc.native.wizards->controllers.empty() &&
                         84u < sc.native.wizards->controllers[0].learned.size() &&
                         sc.native.wizards->controllers[0].learned[84u];
    ctx.era = classifyBotEra(ctx.fromSav, spec, maxMp, maxHp, hasCure, hasOrni);
    ctx.basePolicy = makeBasePolicy(ctx.era, spec, ctx.loaded.profile, ctx.loaded.script);
  }
  return ctx;
}

enc::CampaignMissionSession BotMissionContext::createInitialSession() const {
  auto session = enc::CampaignMissionSession::create(
      loaded.profile, opts.seed,
      game::ScenarioRunner(loaded.script, loaded.areas, loaded.diplomacy, loaded.runnerConfig),
      loaded.missionConfig);
  if (loadedSavWorld && loadedSavCampaign) {
    (void)session.applyOriginalSavedWorld(*loadedSavWorld, *loadedSavCampaign);
    session.setSimulationTick(baseTick);
  }
  return session;
}

BotRunner::BotRunner(const BotMissionContext &ctx,
                     enc::CampaignMissionSession session,
                     mnm::test_oracle::OracleTapeRecorder tape,
                     BotRuntimeState state,
                     BotPolicy policy,
                     bool verbose)
    : ctx_(ctx),
      session_(std::move(session)),
      tape_(std::move(tape)),
      state_(std::move(state)),
      policy_(std::move(policy)),
      verbose_(verbose) {}

BotRunner BotRunner::create(const BotMissionContext &ctx,
                            const BotPolicy &policy,
                            bool recordTape,
                            bool verbose) {
  auto session = ctx.createInitialSession();
  mnm::test_oracle::OracleTapeRecorder tape(recordTape, /*commandDelayTicks=*/2u,
                                            /*directSlotIndices=*/ctx.fromSav);
  tape.setBaseTick(ctx.baseTick);
  if (recordTape) {
    tape.recordComment("Recorded by native-campaign-37region-completion-test for " +
                       ctx.spec.realm + " R" + std::to_string(ctx.spec.regionId) +
                       " (baseTick=" + std::to_string(ctx.baseTick) + ")");
  }
  if (ctx.oracleOpts.reseed) {
    session.reseedSimulationRandom(*ctx.oracleOpts.reseed);
    tape.recordReseed(ctx.fromSav ? ctx.baseTick : 1u, *ctx.oracleOpts.reseed);
  }

  BotRuntimeState st;
  auto critSets = computePortalCriticalEvents(ctx.loaded.script, ctx.opts.difficulty,
                                              ctx.loaded.missionConfig.playerName, &session.runner());
  st.criticalEvents = std::move(critSets.critical);
  st.exitGateEvents = std::move(critSets.exitGate);
  for (const auto &ev : ctx.loaded.script.events) {
    if (!ev.valid || !isDifficultyAllowed(ev, ctx.opts.difficulty))
      continue;
    if (st.criticalEvents.count(ev.id) == 0u)
      continue;
    if (ev.conditions.dependentCharacter && ev.conditions.dependentCharacterStatus) {
      const std::string cst = toLower(*ev.conditions.dependentCharacterStatus);
      if (cst == "dead_in_battle" || cst == "not_alive_in_battle" || cst == "dead")
        st.deadRequiredForPortal.insert(toLower(*ev.conditions.dependentCharacter));
    }
  }
  if (!session.continuation().world.creatures.empty())
    st.lastWizPos = session.continuation().world.creatures[0].ai.position;

  {
    const auto &c = session.continuation();
    std::set<unsigned> protectedKeySlots;
    for (const auto &act : session.actors()) {
      if (act.slot != 0u && !act.exited && act.keyCharacter &&
          st.deadRequiredForPortal.count(toLower(act.name)) == 0u) {
        protectedKeySlots.insert(act.slot);
      }
    }
    for (unsigned i = 1u; i < c.world.creatures.size(); ++i) {
      if (protectedKeySlots.count(i))
        continue;
      const auto &a = c.world.creatures[i];
      if (!isLiving(a) || a.ai.type == 27u)
        continue;
      if (a.ai.owner != 0 && c.world.relation[0][unsigned(std::clamp(a.ai.owner, 0, 7))] == 0)
        st.prevLivingHostiles.insert(i);
    }
  }

  st.telemetry.armTimeline.emplace_back(0u, policy.armName);
  return BotRunner(ctx, std::move(session), std::move(tape), std::move(st), policy, verbose);
}

BotRunner BotRunner::fromCheckpoint(const BotMissionContext &ctx,
                                    const BotCheckpoint &cp,
                                    const BotPolicy &policy,
                                    bool verbose) {
  auto session = enc::CampaignMissionSession::fromCheckpoint(
      ctx.loaded.profile,
      game::ScenarioRunner(ctx.loaded.script, ctx.loaded.areas, ctx.loaded.diplomacy,
                           ctx.loaded.runnerConfig),
      cp.missionCheckpoint);
  BotRuntimeState st = cp.botState;
  if (st.telemetry.armTimeline.empty() || st.telemetry.armTimeline.back().second != policy.armName)
    st.telemetry.armTimeline.emplace_back(st.tick, policy.armName);
  return BotRunner(ctx, std::move(session), cp.tape, std::move(st), policy, verbose);
}

BotCheckpoint BotRunner::captureCheckpoint() const {
  BotCheckpoint cp;
  cp.tick = state_.tick;
  cp.score = evaluateScore();
  cp.criticalDone = completedCriticalCount();
  cp.bossMinHpPct = lowestBossHpPct();
  for (const auto &p : session_.portals()) {
    if (p.open)
      ++cp.portalsOpen;
  }
  cp.missionCheckpoint = session_.exportCheckpoint();
  cp.tape = tape_;
  cp.botState = state_;
  return cp;
}

std::size_t BotRunner::completedCriticalCount() const {
  std::size_t done = 0u;
  for (std::uint32_t id : state_.criticalEvents) {
    if (session_.runner().isCompleted(id))
      ++done;
  }
  return done;
}

unsigned BotRunner::lowestBossHpPct() const {
  unsigned bestPct = 100u;
  for (const auto &[slot, minHp] : state_.telemetry.bossMinHp) {
    const auto it = state_.telemetry.bossMaxHp.find(slot);
    if (it != state_.telemetry.bossMaxHp.end() && it->second > 0u && it->second < 5000u) {
      bestPct = std::min(bestPct, minHp * 100u / it->second);
    }
  }
  return bestPct;
}

std::int64_t BotRunner::evaluateScore() const {
  if (isVictory())
    return 10000000;
  if (isDefeat())
    return -5000000 + static_cast<std::int64_t>(state_.tick) * 10 +
           static_cast<std::int64_t>(completedCriticalCount()) * 20000;

  const auto &c = session_.continuation();
  std::int64_t score = 0;
  score += static_cast<std::int64_t>(completedCriticalCount()) * 25000;
  for (std::uint32_t id : state_.exitGateEvents) {
    if (session_.runner().isCompleted(id))
      score += 8000;
  }
  for (const auto &p : session_.portals()) {
    if (p.open)
      score += 15000;
    if (p.entryStarted)
      score += 30000;
  }
  score += static_cast<std::int64_t>(session_.runner().completedEventCount()) * 500;
  score += static_cast<std::int64_t>(state_.enemiesKilled) * 250;

  if (!c.world.creatures.empty() && isLiving(c.world.creatures[0])) {
    const auto &wiz = c.world.creatures[0];
    const unsigned hpPct = wiz.ai.maximumHealth > 0u ? (wiz.ai.health * 100u / wiz.ai.maximumHealth) : 100u;
    score += static_cast<std::int64_t>(hpPct) * 20;
    if (c.native.wizards && !c.native.wizards->admission.resource.empty())
      score += static_cast<std::int64_t>(c.native.wizards->admission.resource[0] >> 8) * 3;
  }

  unsigned minAllyPct = 100u;
  for (const auto &act : session_.actors()) {
    if (act.slot == 0u || act.slot >= c.world.creatures.size())
      continue;
    const auto &a = c.world.creatures[act.slot];
    if (act.keyCharacter && !act.exited && isLiving(a)) {
      const bool allied = (a.ai.owner == 0) ||
                          (a.ai.owner > 0 && a.ai.owner < 8 &&
                           c.world.relation[0][unsigned(a.ai.owner)] != 0);
      if (allied && a.ai.maximumHealth > 0u)
        minAllyPct = std::min(minAllyPct, a.ai.health * 100u / a.ai.maximumHealth);
    }
    if (act.isWizard && !act.exited && a.ai.owner > 0 && a.ai.owner < 8 &&
        c.world.relation[0][unsigned(a.ai.owner)] == 0) {
      if (!isLiving(a))
        score += 18000;
      else if (a.ai.maximumHealth > a.ai.health && a.ai.maximumHealth < 5000u)
        score += static_cast<std::int64_t>(a.ai.maximumHealth - a.ai.health) * 18;
    }
  }
  score += static_cast<std::int64_t>(minAllyPct) * 15;
  return score;
}

bool BotRunner::stepUntil(std::uint32_t targetTick, std::uint32_t maxTicks) {
  const std::uint32_t cap = std::min(targetTick, maxTicks);
  while (state_.tick < cap) {
    if (!stepOneTick(maxTicks))
      return false;
  }
  return !isVictory() && !isDefeat() && !hasError();
}

RegionRunResult BotRunner::buildResult(std::uint32_t maxTicks,
                                       double wallMs,
                                       std::size_t branchesExplored) const {
  RegionRunResult res;
  res.spec = ctx_.spec;
  res.regionName = ctx_.loaded.regionName;
  res.victory = isVictory();
  res.defeat = isDefeat();
  res.checkpointOk = state_.checkpointOk;
  res.ticks = state_.tick;
  res.eventsDone = session_.runner().completedEventCount();
  res.eventsTotal = ctx_.loaded.script.events.size();
  res.criticalDone = completedCriticalCount();
  res.criticalTotal = state_.criticalEvents.size();
  res.doorsOpened = state_.doorsOpened;
  res.enemiesKilled = state_.enemiesKilled;
  res.castsIssued = state_.castsIssued;
  res.movesIssued = state_.movesIssued;
  res.branchesExplored = branchesExplored;
  res.winningArm = policy_.armName;
  res.armTimeline = state_.telemetry.armTimeline;
  if (res.armTimeline.size() >= 2u) {
    std::string composed;
    for (std::size_t i = 0u; i < res.armTimeline.size(); ++i) {
      if (i > 0u)
        composed += "->";
      composed += res.armTimeline[i].second;
    }
    res.winningArm = composed;
  }
  res.uniqueVisitedCells = state_.telemetry.visitedCellKeys.size();
  res.manaStarvedPct =
      state_.tick > 0u ? (state_.telemetry.manaStarvedTicks * 100u / state_.tick) : 0u;
  res.stagnantTicks = state_.telemetry.stagnantTotalTicks;
  if (!state_.telemetry.topStuckCells.empty())
    res.stuckSampleCell = state_.telemetry.topStuckCells.back();
  {
    unsigned bestPct = 100u;
    std::string bestName;
    for (const auto &[slot, minHp] : state_.telemetry.bossMinHp) {
      const auto itMax = state_.telemetry.bossMaxHp.find(slot);
      if (itMax != state_.telemetry.bossMaxHp.end() && itMax->second > 0u &&
          itMax->second < 5000u) {
        const unsigned pct = minHp * 100u / itMax->second;
        if (pct < bestPct || bestName.empty()) {
          bestPct = pct;
          if (const auto itNm = state_.telemetry.bossName.find(slot);
              itNm != state_.telemetry.bossName.end())
            bestName = itNm->second;
        }
      }
    }
    res.bossMinHpPct = bestPct;
    res.bossMinHpName = bestName;
  }
  res.wallMs = wallMs;
  res.failureReason = state_.failureReason;

  // Structured failure-mode classification for telemetry & regression triage
  if (res.victory) {
    res.failureCategory = FailureCategory::Victory;
  } else if (res.defeat) {
    const std::string lowReason = toLower(state_.telemetry.lastDefeatReason.empty()
                                              ? res.failureReason
                                              : state_.telemetry.lastDefeatReason);
    if (lowReason.find("you were killed") != std::string::npos ||
        lowReason.find("cornelius") != std::string::npos) {
      res.failureCategory = FailureCategory::WizardDied;
    } else {
      res.failureCategory = FailureCategory::EscortDied;
    }
  } else {
    bool anyOpenPortal = false;
    for (const auto &p : session_.portals()) {
      if (p.open) {
        anyOpenPortal = true;
        break;
      }
    }
    bool hasLivingKillableBoss = false;
    const auto &cc = session_.continuation();
    for (const auto &act : session_.actors()) {
      if (!act.isWizard || act.slot == 0u || act.slot >= cc.world.creatures.size() || act.exited)
        continue;
      const auto &cr = cc.world.creatures[act.slot];
      if (isLiving(cr) && cr.ai.maximumHealth < 5000u && cr.ai.owner > 0 && cr.ai.owner < 8 &&
          cc.world.relation[0][unsigned(cr.ai.owner)] == 0) {
        hasLivingKillableBoss = true;
        break;
      }
    }
    if (anyOpenPortal) {
      res.failureCategory = FailureCategory::PortalUnreachable;
    } else if (hasLivingKillableBoss &&
               (res.bossMinHpPct < 90u || state_.squadFocusRegenCount >= 2u)) {
      res.failureCategory = FailureCategory::BossRegenStall;
    } else if (res.manaStarvedPct >= 55u) {
      res.failureCategory = FailureCategory::ManaStarved;
    } else if (res.stagnantTicks >= std::max<std::uint32_t>(1500u, state_.tick * 45u / 100u) ||
               res.uniqueVisitedCells < 45u) {
      res.failureCategory = FailureCategory::NavStuck;
    } else {
      res.failureCategory = FailureCategory::BudgetExhausted;
    }
  }

  const auto &events = ctx_.loaded.script.events;
  auto completeDepsReady = [&](const ScenarioEvent &ev) -> bool {
    if (!ev.completeIds.empty()) {
      const bool reqAll = ev.allComplete.value_or(false);
      if (reqAll) {
        for (std::uint32_t d : ev.completeIds) {
          if (d != 0u && !session_.runner().isCompleted(d))
            return false;
        }
      } else {
        bool any = false;
        for (std::uint32_t d : ev.completeIds) {
          if (d != 0u && session_.runner().isCompleted(d)) {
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
          if (d != 0u && session_.runner().isCompleted(d))
            return false;
        }
      } else {
        bool anyInc = false;
        for (std::uint32_t d : ev.incompleteIds) {
          if (d != 0u && !session_.runner().isCompleted(d)) {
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

  if (!res.victory && res.failureReason.empty()) {
    std::ostringstream oss;
    oss << "Did not reach victory within " << maxTicks << " ticks (ev=" << res.eventsDone << "/"
        << res.eventsTotal << ", portals=" << session_.portals().size() << ", wiz=("
        << session_.continuation().world.creatures[0].ai.position.x << ","
        << session_.continuation().world.creatures[0].ai.position.y << ","
        << session_.continuation().world.creatures[0].ai.position.z << "))";
    oss << " pendingCritical=[";
    int shown = 0;
    for (const auto &ev : events) {
      if (!ev.valid || !isDifficultyAllowed(ev, ctx_.opts.difficulty) ||
          session_.runner().isCompleted(ev.id))
        continue;
      if (state_.criticalEvents.count(ev.id) == 0u || !completeDepsReady(ev))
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
    res.failureReason = oss.str();
  }
  return res;
}

bool BotRunner::stepOneTick(std::uint32_t maxTicks) {
  (void)maxTicks;
  const std::uint32_t tick = ++state_.tick;
  const bool fromSav = ctx_.fromSav;
  const bool isTutorial = ctx_.isTutorial;
  const bool recordTape = tape_.enabled();
  const bool verbose = verbose_;
  const auto &loaded = ctx_.loaded;
  const auto &opts = ctx_.opts;
  const auto &events = loaded.script.events;
  const std::string &playerLower = ctx_.playerLower;
  const auto dims = ctx_.dims;
  const unsigned baseTick = ctx_.baseTick;
  const bool isOverlordArena = ctx_.isOverlordArena;
  const bool isDinasEmrys = ctx_.isDinasEmrys;
  const bool hasFlat5PoPKnightEscort = ctx_.hasFlat5PoPKnightEscort;
  const bool hasPortalCollapseTrap = ctx_.hasPortalCollapseTrap;

  auto &session = session_;
  auto &tape = tape_;
  auto &criticalEvents = state_.criticalEvents;
  auto &exitGateEvents = state_.exitGateEvents;
  auto &lastCompletedCountForCrit = state_.lastCompletedCountForCrit;
  auto &deadRequiredForPortal = state_.deadRequiredForPortal;
  auto &triggerCooldownUntil = state_.triggerCooldownUntil;
  auto &openedDoorIds = state_.openedDoorIds;
  auto &blacklistedPoPs = state_.blacklistedPoPs;
  auto &provenWorkingPoPs = state_.provenWorkingPoPs;
  auto &blacklistedSprites = state_.blacklistedSprites;
  auto &allyLastDamaged = state_.allyLastDamaged;
  auto &lastWizPos = state_.lastWizPos;
  auto &lastSurfacePos = state_.lastSurfacePos;
  auto &dungeonExitRampPos = state_.dungeonExitRampPos;
  auto &dungeonRampBottomPos = state_.dungeonRampBottomPos;
  auto &dungeonFloorBreadcrumbs = state_.dungeonFloorBreadcrumbs;
  auto &backtrackingDungeon = state_.backtrackingDungeon;
  auto &surfaceTicks = state_.surfaceTicks;
  auto &stagnantMoveTicks = state_.stagnantMoveTicks;
  auto &lastGoalMoveTick = state_.lastGoalMoveTick;
  auto &lastUnstickTick = state_.lastUnstickTick;
  auto &hostileWizardAtStart = state_.hostileWizardAtStart;
  auto &lastCombatCastTick = state_.lastCombatCastTick;
  auto &lastSuperFireballTick = state_.lastSuperFireballTick;
  auto &recentSuperFireballs = state_.recentSuperFireballs;
  auto &lastSummonTick = state_.lastSummonTick;
  auto &lastTeleportTick = state_.lastTeleportTick;
  auto &lastIronSkinTick = state_.lastIronSkinTick;
  auto &lastCureTick = state_.lastCureTick;
  auto &lastOrnithopterTick = state_.lastOrnithopterTick;
  auto &lastGorgonTick = state_.lastGorgonTick;
  auto &lastBombardTick = state_.lastBombardTick;
  auto &lastMeteorTick = state_.lastMeteorTick;
  auto &lastAllyIronSkinTick = state_.lastAllyIronSkinTick;
  auto &portalBypassUntilTick = state_.portalBypassUntilTick;
  auto &followerRescueUntilTick = state_.followerRescueUntilTick;
  auto &followerRescueSlot = state_.followerRescueSlot;
  auto &sameFloorStalledCritEvents = state_.sameFloorStalledCritEvents;
  auto &portalStallTicks = state_.portalStallTicks;
  auto &bestPortalDist = state_.bestPortalDist;
  auto &lastGoalId = state_.lastGoalId;
  auto &goalStallTicks = state_.goalStallTicks;
  auto &bestGoalDist = state_.bestGoalDist;
  auto &rechargingMana = state_.rechargingMana;
  auto &rechargeStartTick = state_.rechargeStartTick;
  auto &rechargePoPIdx = state_.rechargePoPIdx;
  auto &rechargePoPWalkTicks = state_.rechargePoPWalkTicks;
  auto &rechargePoPChargeTicks = state_.rechargePoPChargeTicks;
  auto &rechargePoPStartMana = state_.rechargePoPStartMana;
  auto &rechargePoPStartHp = state_.rechargePoPStartHp;
  auto &rechargePoPStartCasts = state_.rechargePoPStartCasts;
  auto &bestRechargePoPDist = state_.bestRechargePoPDist;
  auto &rechargeSpriteIdx = state_.rechargeSpriteIdx;
  auto &rechargeSpriteWalkTicks = state_.rechargeSpriteWalkTicks;
  auto &savSummonMarchUntil = state_.savSummonMarchUntil;
  auto &savSiegeLastTarget = state_.savSiegeLastTarget;
  auto &savSiegeLastHp = state_.savSiegeLastHp;
  auto &savSiegeStallTicks = state_.savSiegeStallTicks;
  auto &savSiegeSuspendUntilTick = state_.savSiegeSuspendUntilTick;
  auto &bfsPortalPath = state_.bfsPortalPath;
  auto &bfsPortalGoal = state_.bfsPortalGoal;
  auto &bfsPortalRecomputeTick = state_.bfsPortalRecomputeTick;
  auto &bfsPortalReached = state_.bfsPortalReached;
  auto &didCheckpoint = state_.didCheckpoint;
  auto &startedZeroManaArmy = state_.startedZeroManaArmy;
  auto &marchingToFreshHugeBoss = state_.marchingToFreshHugeBoss;
  auto &prevLivingHostiles = state_.prevLivingHostiles;

  const unsigned currentStepTick = baseTick + tick;
  CriticalEventSets critSets{criticalEvents, exitGateEvents};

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
    if (!c.native.wizards || c.native.wizards->controllers.empty() ||
        spell >= c.native.wizards->controllers[0].learned.size() ||
        !c.native.wizards->controllers[0].learned[spell]) {
      return false;
    }
    if (c.native.wizards->controllers[0].pendingCast.has_value()) {
      return false;
    }
    if (c.native.wizards && spell > 23u && !c.world.creatures.empty()) {
      const std::optional<unsigned> tgtOpt =
          target ? std::optional<unsigned>(target->slot) : std::nullopt;
      const cs::model::Cell aimCell =
          cell ? cs::model::Cell{cell->x, cell->y, cell->z}
               : (tgtOpt && *tgtOpt < c.world.creatures.size()
                      ? c.world.creatures[*tgtOpt].ai.position
                      : c.world.creatures[0].ai.position);
      const int adm =
          enc::checkPe32CastAdmissible(c, session.profile(), 0u, spell, tgtOpt, aimCell);
      const bool infiniteRangeSupport =
          (spell == 41u || spell == 42u || spell == 60u || spell == 74u ||
           spell == 79u || spell == 82u || spell == 90u);
      if (adm != 0 && adm != 1 && !(adm == 5 && infiniteRangeSupport))
        return false;
      // Centralized Geometry & Friendly-Fire Casting Gate (bot_casting_controller)
      if (policy_.enableFriendlyFireGuard || policy_.skipImmuneBossCasts) {
        std::set<unsigned> protectedSlots;
        for (const auto &act : session.actors()) {
          if (act.slot != 0u && !act.exited && act.keyCharacter &&
              state_.deadRequiredForPortal.count(toLower(act.name)) == 0u) {
            protectedSlots.insert(act.slot);
          }
        }
        if (tgtOpt && *tgtOpt > 0u && *tgtOpt < c.world.creatures.size() &&
            !infiniteRangeSupport && spell != 55u && spell != 84u && spell != 40u) {
          if (!canSafelyCastOffensiveSpell(session, policy_, spell, *tgtOpt,
                                           c.world.creatures[0].ai.position, protectedSlots, 3)) {
            return false;
          }
        } else if (policy_.enableFriendlyFireGuard && spellAoESplashRadius(spell) > 0 &&
                   !isAoESafeFromFriendlyFire(session, aimCell, spell, protectedSlots)) {
          return false;
        }
      }
    }
    try {
      game::CreatureIntent intent{playerHandle(), game::CreatureOrderKind::cast,
                                  cell.value_or(game::Point{}), target};
      intent.spell = spell;
      if (tape.enabled()) {
        const auto contBefore = c;
        session.command(intent);
        tape.recordIntent(currentStepTick + 1u, contBefore, intent);
      } else {
        session.command(intent);
      }
      ++state_.castsIssued;
      return true;
    } catch (const std::exception &ex) {
      if (verbose && state_.tick % 200u == 1u) {
        std::cout << "    [cast fail sp=" << spell << "] " << ex.what() << "\n";
      }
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
      if (tape.enabled()) {
        const auto contBefore = c;
        session.command(intent);
        tape.recordIntent(currentStepTick + 1u, contBefore, intent);
      } else {
        session.command(intent);
      }
      if (slot == 0u)
        ++state_.movesIssued;
      return true;
    } catch (const std::exception &ex) {
      if (verbose && slot == 0u && state_.tick % 200u == 1u)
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
    {
      const auto &ac = c.world.creatures[slot];
      // orderTarget() is a mathematical no-op when already in behavior 3 on the same target
      // (with follow already -1 and type != 27); skip the expensive LiveSession::command backup/validate!
      if (ac.ai.type != 27u && ac.ai.behavior == 3 && ac.ai.target == int(targetSlot) &&
          slot < c.execution.size() && c.execution[slot].follow == -1) {
        return true;
      }
    }
    if (fromSav) {
      const auto &ac = c.world.creatures[slot];
      const auto &tc = c.world.creatures[targetSlot];
      // Retail Chaos.exe UI never lets a player click-attack a distant enemy
      // hidden in Fog of War (visible[0] == 0); injecting raw attack packets
      // across the map triggers Chaos.exe 0x0052b741's (incoming && target == b)
      // visibility leak and suppresses Illuminate = True dialogues (Greek R3).
      if (tc.ai.owner != 0 && tc.ai.visible[0] == 0u &&
          chebDistXY(ac.ai.position, tc.ai.position, c.world.dimensions) > 12) {
        return false;
      }
      if (ac.ai.target == int(targetSlot) &&
          (ac.ai.behavior == 3 || ac.ai.behavior == 9 ||
           ac.ai.behavior == 10 || ac.ai.behavior == 11))
        return false;
    }
    try {
      game::Handle h{slot, slot < c.generations.size() ? c.generations[slot] : 1u};
      game::Handle th{targetSlot, targetSlot < c.generations.size() ? c.generations[targetSlot] : 1u};
      game::CreatureIntent intent{h, game::CreatureOrderKind::attack, {}, th};
      if (tape.enabled()) {
        const auto contBefore = c;
        session.command(intent);
        tape.recordIntent(currentStepTick + 1u, contBefore, intent);
      } else {
        session.command(intent);
      }
      return true;
    } catch (const std::exception &) {
      return false;
    }
  };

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
    auto &contRef = const_cast<cs::Continuation &>(c);
    cs::NativeCreatureGeometry geom(contRef, session.profile().native);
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
    for (double stepLen : {std::min(10.0, len), std::min(7.0, len), std::min(4.0, len)}) {
      const int tx = ((cur.x + int(std::lround(double(dx) * stepLen / len))) % dims.x + dims.x) % dims.x;
      const int ty = ((cur.y + int(std::lround(double(dy) * stepLen / len))) % dims.y + dims.y) % dims.y;
      for (int tz : {dest.z, cur.z}) {
        if (auto stand = findLegalStandNearCell(session, 0u, {tx, ty, tz}, 3, false)) {
          if (stand->z <= int(loaded.profile.waterLevel) &&
              dest.z > int(loaded.profile.waterLevel))
            continue;
          if (dist3D(*stand, dest, dims) < dist3D(cur, dest, dims) && hasWalkableExits(*stand)) {
            if (tryCast(55u, std::nullopt, game::Point{stand->x, stand->y, stand->z}))
              return true;
          }
        }
        if (dest.z == cur.z)
          break;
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
          ++state_.doorsOpened;
      }
    }
  };

  auto countLivingHostiles = [&]() {
    const auto &c = session.continuation();
    std::set<unsigned> protectedKeySlots;
    for (const auto &act : session.actors()) {
      if (act.slot != 0u && !act.exited && act.keyCharacter &&
          deadRequiredForPortal.count(toLower(act.name)) == 0u) {
        protectedKeySlots.insert(act.slot);
      }
    }
    std::set<unsigned> s;
    for (unsigned i = 1u; i < c.world.creatures.size(); ++i) {
      if (protectedKeySlots.count(i))
        continue;
      const auto &a = c.world.creatures[i];
      if (!isLiving(a) || a.ai.type == 27u)
        continue;
      if (a.ai.owner != 0 && c.world.relation[0][unsigned(std::clamp(a.ai.owner, 0, 7))] == 0)
        s.insert(i);
    }
    return s;
  };

  {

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
          tape.recordIface(currentStepTick, tcmd, spArg, crArg);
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
        tape.recordIface(currentStepTick, *ev.conditions.interfaceCommand,
                         ev.conditions.tutorialSpell, ev.conditions.creatureSelected);
      }
      if (ev.conditions.tutorialCommand && !ev.conditions.tutorialCommand->empty()) {
        session.recordTutorialCommand(*ev.conditions.tutorialCommand);
        (void)session.dispatchInterfaceCommand(
            *ev.conditions.tutorialCommand, ev.conditions.tutorialSpell,
            ev.conditions.tutorialSelected);
        tape.recordIface(currentStepTick, *ev.conditions.tutorialCommand,
                         ev.conditions.tutorialSpell, ev.conditions.tutorialSelected);
      }
    }

    // 2. Mid-mission cold checkpoint save/reload round-trip at tick 200!
    if (!fromSav && !recordTape && !didCheckpoint && tick == 200u &&
        session.outcome() == enc::MissionOutcome::inProgress) {
      didCheckpoint = true;
      const std::string beforeDigest = missionStateDigest(session);
      const auto bytes = session.exportCheckpointBytes();
      auto restored = enc::CampaignMissionSession::fromCheckpointBytes(
          loaded.profile,
          game::ScenarioRunner(loaded.script, loaded.areas, loaded.diplomacy, loaded.runnerConfig),
          bytes);
      const std::string afterDigest = missionStateDigest(restored);
      if (beforeDigest != afterDigest) {
        state_.failureReason = "Mid-mission checkpoint digest mismatch at tick 200:\n  before=" +
                               beforeDigest + "\n  after =" + afterDigest;
        return false;
      }
      state_.checkpointOk = true;
      session = std::move(restored);
    }

    // 3. Step simulation 1 tick
    const auto rep = session.step();
    if (session.outcome() == enc::MissionOutcome::victory) {
      return false;
    }
    if (session.outcome() == enc::MissionOutcome::defeat) {
      state_.telemetry.lastDefeatReason = session.defeatReason();
      state_.failureReason = "Mission defeat at tick " + std::to_string(tick) + ": " +
                             session.defeatReason();
      return false;
    }

    // Track enemy kills
    const auto curHostiles = countLivingHostiles();
    for (unsigned s : prevLivingHostiles) {
      if (curHostiles.count(s) == 0u)
        ++state_.enemiesKilled;
    }
    prevLivingHostiles = curHostiles;

    if (session.continuation().world.creatures.empty() ||
        !isLiving(session.continuation().world.creatures[0]))
      return true;
    const auto wizPos = session.continuation().world.creatures[0].ai.position;
    if (wizPos.z >= 6) {
      ++surfaceTicks;
      lastSurfacePos = wizPos;
      if (surfaceTicks >= 60u) {
        dungeonFloorBreadcrumbs.clear();
        backtrackingDungeon = false;
      }
    } else if (wizPos.z <= 2) {
      surfaceTicks = 0u;
      // Record the FIRST walkable ramp transition (never overwrite with a 4-5 tile sheer cliff
      // drop when Cornelius steps off a z=5..6 parapet back into z=1 on Medieval R9!).
      if (!dungeonExitRampPos && lastWizPos.z >= 3 && lastSurfacePos) {
        dungeonExitRampPos = lastSurfacePos;
        dungeonRampBottomPos = wizPos;
      }
      if (lastWizPos.z >= 3 && dungeonFloorBreadcrumbs.empty()) {
        dungeonFloorBreadcrumbs.push_back(wizPos);
        backtrackingDungeon = false;
      } else if (!backtrackingDungeon &&
                 (dungeonFloorBreadcrumbs.empty() ||
                  chebDistXY(wizPos, dungeonFloorBreadcrumbs.back(), dims) >= 14)) {
        dungeonFloorBreadcrumbs.push_back(wizPos);
        if (dungeonFloorBreadcrumbs.size() > 16u)
          dungeonFloorBreadcrumbs.erase(dungeonFloorBreadcrumbs.begin() + 1);
      }
    } else {
      surfaceTicks = 0u;
    }
    if (wizPos == lastWizPos) {
      ++stagnantMoveTicks;
      ++state_.telemetry.stagnantTotalTicks;
      if (stagnantMoveTicks == 48u) {
        if (state_.telemetry.topStuckCells.size() < 16u)
          state_.telemetry.topStuckCells.push_back(wizPos);
        if (policy_.enableStuckCellBlacklist)
          recordStuckCellBlacklist(state_, wizPos, 240u);
      }
    } else {
      stagnantMoveTicks = 0u;
    }
    if (policy_.enableStuckCellBlacklist && tick % 64u == 1u)
      pruneExpiredCellBlacklists(state_);
    lastWizPos = wizPos;
    {
      const std::uint32_t cellKey =
          (static_cast<std::uint32_t>(std::max(0, wizPos.z) & 0xff) << 16u) |
          (static_cast<std::uint32_t>(std::max(0, wizPos.y) & 0xff) << 8u) |
          static_cast<std::uint32_t>(std::max(0, wizPos.x) & 0xff);
      state_.telemetry.visitedCellKeys.insert(cellKey);
      const auto &tc = session.continuation();
      if (tc.native.wizards && !tc.native.wizards->admission.resource.empty() &&
          !tc.native.wizards->controllers.empty()) {
        const unsigned curMp = tc.native.wizards->admission.resource[0] >> 8;
        const unsigned maxMp = std::max(1u, tc.native.wizards->controllers[0].maximumMana);
        if (curMp * 4u < maxMp)
          ++state_.telemetry.manaStarvedTicks;
      }
      if (tick % 16u == 1u) {
        for (const auto &act : session.actors()) {
          if (!act.isWizard || act.slot == 0u || act.slot >= tc.world.creatures.size() ||
              act.exited)
            continue;
          const auto &cr = tc.world.creatures[act.slot];
          if (cr.ai.owner <= 0 || cr.ai.owner >= 8 ||
              tc.world.relation[0][unsigned(cr.ai.owner)] != 0)
            continue;
          if (cr.ai.maximumHealth == 0u || cr.ai.maximumHealth >= 5000u)
            continue;
          const unsigned hp = isLiving(cr) ? cr.ai.health : 0u;
          state_.telemetry.bossMaxHp[act.slot] = cr.ai.maximumHealth;
          state_.telemetry.bossName[act.slot] = act.name;
          auto it = state_.telemetry.bossMinHp.find(act.slot);
          if (it == state_.telemetry.bossMinHp.end() || hp < it->second)
            state_.telemetry.bossMinHp[act.slot] = hp;
        }
      }
    }

    if (!recordTape)
      tryOpenNearbyDoors();

    // Only issue high-level bot decisions every 4 ticks to keep pathfinding/combat crisp & fast.
    if (tick == 2u) {
      const auto &sc = session.continuation();
      for (unsigned i = 1u; i < sc.world.creatures.size(); ++i) {
        const auto &cr = sc.world.creatures[i];
        if (isLiving(cr) && cr.ai.type == 0u && cr.ai.owner > 0 && cr.ai.owner < 8 &&
            sc.world.relation[0][unsigned(cr.ai.owner)] == 0) {
          hostileWizardAtStart = true;
          break;
        }
      }
    }
    if (recordTape && tick < 3u)
      return true;
    if (tick % 4u != 1u)
      return true;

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
    auto spellLearned = [&](unsigned sp) -> bool {
      const auto &sc = session.continuation();
      return sc.native.wizards && !sc.native.wizards->controllers.empty() &&
             sp < sc.native.wizards->controllers[0].learned.size() &&
             sc.native.wizards->controllers[0].learned[sp];
    };
    auto spellCost = [&](unsigned sp) -> unsigned {
      const auto &sc = session.continuation();
      if (sc.native.wizards && sp < sc.native.wizards->admission.spells.size())
        return sc.native.wizards->admission.spells[sp].cost;
      return 999u;
    };
    auto pickGroundSummonSpell = [&]() -> unsigned {
      if (spellLearned(1u))
        return 1u;
      unsigned bestSp = 0u;
      unsigned bestCost = UINT32_MAX;
      for (unsigned sp : {10u, 14u, 11u, 3u, 19u, 2u, 5u, 7u, 12u, 13u, 16u, 17u, 20u, 21u, 23u}) {
        if (!spellLearned(sp))
          continue;
        const unsigned cst = spellCost(sp);
        if (cst < bestCost) {
          bestCost = cst;
          bestSp = sp;
        }
      }
      return bestSp;
    };
    auto pickCombatSummonSpell = [&](bool avoidExplosive) -> unsigned {
      if (policy_.enablePlayguideControlSpells && spellLearned(13u) &&
          (avoidExplosive || (fromSav && !spellLearned(21u) && !spellLearned(6u))) &&
          curManaFn() >= spellCost(13u) + 30u) {
        return 13u; // Wraith (fast undead flanker/scout — non-explosive!)
      }
      if (fromSav) {
        if (spellLearned(21u))
          return 21u; // Dragon (420 HP flying fire powerhouse in Medieval ms_0.sav!)
        if (spellLearned(6u))
          return 6u; // Phoenix (flying fire artillery in Greek ms_0.sav!)
        if (spellLearned(14u))
          return 14u; // Zombie (90 HP tank!)
        if (!avoidExplosive && spellLearned(8u))
          return 8u;
        if (spellLearned(13u))
          return 13u;
        if (spellLearned(1u))
          return 1u;
      }
      const unsigned pref = avoidExplosive ? 3u : 6u;
      if (spellLearned(pref))
        return pref;
      unsigned bestSp = 0u;
      unsigned bestCost = UINT32_MAX;
      for (unsigned sp : {3u, 6u, 2u, 5u, 7u, 10u, 11u, 14u, 15u, 19u, 12u, 13u, 16u, 17u, 20u, 21u, 23u, 1u}) {
        if (avoidExplosive && (sp == 6u || sp == 8u))
          continue;
        if (!spellLearned(sp))
          continue;
        const unsigned cst = spellCost(sp);
        if (cst < bestCost) {
          bestCost = cst;
          bestSp = sp;
        }
      }
      return bestSp;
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
          if (tape.enabled()) {
            const auto contBefore = session.continuation();
            if (session.activateInventoryArtifact(0u, idx))
              tape.recordUseItem(currentStepTick + 1u, contBefore, 0u, idx);
          } else {
            (void)session.activateInventoryArtifact(0u, idx);
          }
          break;
        }
        if (item.kind <= 6u && wizCopy.ai.health * 10u < wizCopy.ai.maximumHealth * 7u) {
          if (tape.enabled()) {
            const auto contBefore = session.continuation();
            if (session.activateInventoryArtifact(0u, idx))
              tape.recordUseItem(currentStepTick + 1u, contBefore, 0u, idx);
          } else {
            (void)session.activateInventoryArtifact(0u, idx);
          }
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
        if (policy_.strictBossHoardFloor && isDinasEmrys &&
            (sc.world.creatures[h].mode == 1u || sc.world.creatures[h].mode == 2u))
          continue;
        const int hd = chebDistXY(wizPos, sc.world.creatures[h].ai.position, dims);
        if (hd < nearestHostileDist) {
          nearestHostileDist = hd;
          nearestHostile = h;
        }
      }
    }

    //    (c) Self-heal Cornelius whenever down >= 100 HP — UNLESS Cornelius is healthy (>= 65% HP)
    //        and an allied KeyCharacter within 10 tiles is critically injured (< 75% HP), in which
    //        case heal the allied KeyCharacter FIRST (never burn the last 30 mp healing Cornelius
    //        from 869 -> 997 while Lucan dies 2 tiles away at 168 HP in Medieval R2!).
    bool needUrgentSelfCure = false;
    bool nearbyCriticalAlly = false;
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
            (a.ai.owner > 0 && a.ai.owner < 8 &&
             sc.world.relation[0][unsigned(a.ai.owner)] != 0);
        if (allied &&
            ((a.ai.health * 100u < a.ai.maximumHealth * 75u &&
              chebDistXY(wizPos, a.ai.position, dims) <= 10) ||
             (!hasFlat5PoPKnightEscort &&
              a.ai.health * 100u < a.ai.maximumHealth * 60u && curManaFn() < 80u))) {
          nearbyCriticalAlly = true;
          break;
        }
      }
    }
    std::set<unsigned> keyCharacterSlots;
    for (const auto &act : session.actors()) {
      if (act.slot != 0u && !act.exited && act.keyCharacter)
        keyCharacterSlots.insert(act.slot);
    }
    {
      const auto wizCopy = session.continuation().world.creatures[0];
      const std::size_t earlyPopCount =
          loaded.profile.mps ? loaded.profile.mps->powerPoints.size() : 0u;
      const bool greekR10OrR11 =
          (maxManaFn() >= 500u && maxManaFn() <= 600u &&
           (earlyPopCount <= 2u || (!keyCharacterSlots.empty() && earlyPopCount == 5u)));
      const bool wizBelow50 = (wizCopy.ai.health * 2u < wizCopy.ai.maximumHealth);
      const bool wizBelow65 = (wizCopy.ai.health * 100u < wizCopy.ai.maximumHealth * 65u);
      const bool wizBelow75 = (wizCopy.ai.health * 100u < wizCopy.ai.maximumHealth * 75u);
      const unsigned cureCooldown =
          (maxManaFn() > 600u || greekR10OrR11)
              ? (wizBelow50 ? 6u : (wizBelow75 ? 16u : 32u))
              : (wizBelow50
                     ? 6u
                     : ((keyCharacterSlots.empty() && !rechargingMana &&
                         maxManaFn() >= 500u && maxManaFn() <= 600u)
                            ? 20u
                            : 10u));
      const bool heavyMeleeThreat =
          (nearestHostileDist <= 2 &&
           nearestHostile < session.continuation().world.creatures.size() &&
           session.continuation().world.creatures[nearestHostile].ai.maximumHealth >= 400u);
      const bool wizPoisoned =
          (!session.continuation().maintenance.empty() &&
           session.continuation().maintenance[0].status8d5 > 0u);
      const bool lowManaSafePoPCureHold =
          (rechargingMana && curManaFn() < 35u && !heavyMeleeThreat && !wizPoisoned &&
           wizCopy.ai.health * 100u >= wizCopy.ai.maximumHealth * 55u);
      const unsigned selfCureMinMissing =
          (fromSav && wizCopy.ai.maximumHealth <= 400u)
              ? std::max<unsigned>(25u, wizCopy.ai.maximumHealth * 18u / 100u)
              : (((maxManaFn() > 600u && wizCopy.ai.position.z <= 2 && curManaFn() < 70u &&
                   wizCopy.ai.health * 100u >= wizCopy.ai.maximumHealth * 60u) ||
                  (maxManaFn() > 600u && rechargingMana && curManaFn() < 45u &&
                   wizCopy.ai.health * 100u >= wizCopy.ai.maximumHealth * 65u) ||
                  lowManaSafePoPCureHold ||
                  (wizCopy.ai.motion && curManaFn() < 120u &&
                   wizCopy.ai.health * 100u >= wizCopy.ai.maximumHealth * 65u) ||
                  (!rechargingMana && hasFlat5PoPKnightEscort && curManaFn() < 260u &&
                   wizCopy.ai.health * 100u >= wizCopy.ai.maximumHealth * 70u) ||
                  (keyCharacterSlots.empty() && maxManaFn() > 600u &&
                   !isOverlordArena && curManaFn() < 30u &&
                   wizCopy.ai.health * 100u >= wizCopy.ai.maximumHealth * 65u))
                     ? (wizCopy.ai.maximumHealth * (maxManaFn() > 600u ? 40u : 35u) / 100u)
                     : ((policy_.strictBossHoardFloor && maxManaFn() <= 600u &&
                         ((earlyPopCount == 4u && keyCharacterSlots.size() >= 2u && tick < 900u) ||
                          (earlyPopCount == 5u && keyCharacterSlots.empty() && rechargingMana &&
                           curManaFn() < 225u && nearestHostileDist > 6)))
                            ? (wizCopy.ai.maximumHealth * 35u / 100u)
                            : ((!keyCharacterSlots.empty() && maxManaFn() <= 500u &&
                                curManaFn() < 80u &&
                                wizCopy.ai.health * 100u >= wizCopy.ai.maximumHealth * 80u)
                                   ? (wizCopy.ai.maximumHealth * 20u / 100u)
                                   : 100u)));
      const bool holdSelfCureForDinasGorgon = [&]() {
        if (!policy_.strictBossHoardFloor || !isDinasEmrys || !rechargingMana ||
            !spellLearned(46u) || nearestHostile == UINT32_MAX || nearestHostileDist > 12 ||
            wizCopy.ai.health * 100u < wizCopy.ai.maximumHealth * 45u ||
            curManaFn() >= spellCost(46u) * 2u || !loaded.profile.mps)
          return false;
        bool onExactPoP = false;
        for (const auto &pp : loaded.profile.mps->powerPoints) {
          if (wizPos == pp) {
            onExactPoP = true;
            break;
          }
        }
        if (!onExactPoP)
          return false;
        const auto &scG = session.continuation();
        if (nearestHostile >= scG.world.creatures.size())
          return false;
        const auto nhType = scG.world.creatures[nearestHostile].ai.type;
        if (nhType != 18u && nhType != 21u)
          return false;
        const bool alreadyPetrified =
            (scG.world.creatures[nearestHostile].mode == 1u ||
             scG.world.creatures[nearestHostile].mode == 2u ||
             (nearestHostile < scG.maintenance.size() &&
              scG.maintenance[nearestHostile].status8cd != 0));
        return !alreadyPetrified;
      }();
      needUrgentSelfCure =
          (!isTutorial && !holdSelfCureForDinasGorgon && curManaFn() >= spellCost(41u) &&
           wizCopy.ai.health + selfCureMinMissing <= wizCopy.ai.maximumHealth &&
           (!nearbyCriticalAlly || (maxManaFn() > 600u ? wizBelow50 : wizBelow65)) &&
           wizCopy.ai.health * 100u <
               wizCopy.ai.maximumHealth * (policy_.selfCureUrgentPct > 0u ? policy_.selfCureUrgentPct : 70u));
      if (fromSav && !isTutorial && spellLearned(84u) && wizCopy.ai.maximumHealth <= 400u &&
          !wizCopy.ai.flying && wizCopy.flag104 == 0u && wizCopy.mode == 0 &&
          (!policy_.enableRoofAwareFlight || hasOpenSkyAbove(session, wizPos, 4)) &&
          nearestHostileDist <= 4 && curManaFn() >= spellCost(84u) &&
          wizCopy.ai.health * 100u >= wizCopy.ai.maximumHealth * 45u &&
          (lastOrnithopterTick == 0u || tick >= lastOrnithopterTick + 120u)) {
        if (tryCast(84u, playerHandle(), std::nullopt))
          lastOrnithopterTick = tick;
      }
      const bool openPortalSaveGreekFlyMana =
          (!fromSav && maxManaFn() >= 500u && maxManaFn() <= 600u &&
           !session.portals().empty() && spellLearned(84u) && curManaFn() < 120u &&
           wizCopy.ai.health * 100u >= wizCopy.ai.maximumHealth * 75u);
      if (!isTutorial && !holdSelfCureForDinasGorgon && !openPortalSaveGreekFlyMana &&
          curManaFn() >= spellCost(41u) &&
          wizCopy.ai.health + selfCureMinMissing <= wizCopy.ai.maximumHealth &&
          (!nearbyCriticalAlly || (maxManaFn() > 600u ? wizBelow50 : wizBelow65)) &&
          tick >= lastCureTick + cureCooldown) {
        if (tryCast(41u, playerHandle(), std::nullopt)) {
          lastCureTick = tick;
          needUrgentSelfCure = false;
        }
      }
    }
    const unsigned ironSkinMinMana = hasFlat5PoPKnightEscort ? 340u : 220u;
    if (!isTutorial && !needUrgentSelfCure && !rechargingMana && curManaFn() >= ironSkinMinMana &&
        !(policy_.strictBossHoardFloor &&
          (maxManaFn() <= 600u ||
           (loaded.profile.mps && loaded.profile.mps->powerPoints.size() == 8u)) &&
          session.continuation().world.creatures[0].ai.health * 100u >=
              session.continuation().world.creatures[0].ai.maximumHealth * 60u) &&
        nearestHostileDist <= 5 &&
        (session.continuation().world.creatures[0].ai.health + 120u <=
             session.continuation().world.creatures[0].ai.maximumHealth ||
         (nearestHostile < session.continuation().world.creatures.size() &&
          session.continuation().world.creatures[nearestHostile].ai.type == 0u)) &&
        (lastIronSkinTick == 0u || tick >= lastIronSkinTick + 550u)) {
      if (tryCast(74u, playerHandle(), std::nullopt))
        lastIronSkinTick = tick; // Iron Skin (~600-tick duration!)
    }
    unsigned urgentAllyToHeal = UINT32_MAX;
    unsigned allyThreatToIntercept = UINT32_MAX;
    if (!isTutorial) {
      std::optional<game::Handle> healTarget;
      unsigned bestHealPct = 101u;
      int bestUrgentScore = INT32_MAX;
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
              (a.ai.owner > 0 && a.ai.owner < 8 &&
               sc.world.relation[0][unsigned(a.ai.owner)] != 0);
          if (!allied)
            continue;
          const bool poisoned =
              act.slot < sc.maintenance.size() && sc.maintenance[act.slot].status8d5 > 0u;
          auto &track = allyLastDamaged[act.slot];
          if (track.first == 0u)
            track = {a.ai.health, 0u};
          if (a.ai.health < track.first)
            track.second = tick;
          track.first = a.ai.health;
          const bool recentlyDamaged = (track.second != 0u && tick <= track.second + 120u);
          const int ad = chebDistXY(wizPos, a.ai.position, dims);
          const unsigned hpPct = (a.ai.maximumHealth > 0u)
                                     ? (a.ai.health * 100u / a.ai.maximumHealth)
                                     : 100u;
          const bool needMorePoPBrownies = [&]() {
            const std::size_t pc = loaded.profile.mps ? loaded.profile.mps->powerPoints.size() : 0u;
            const bool isMedR10 = (pc == 8u && !keyCharacterSlots.empty());
            if (maxManaFn() <= 600u || !rechargingMana ||
                curManaFn() >= (isMedR10 ? 45u : 30u))
              return false;
            unsigned bCount = 0u;
            for (unsigned s = 1u; s < sc.world.creatures.size(); ++s) {
              if (keyCharacterSlots.count(s))
                continue;
              const auto &sa = sc.world.creatures[s];
              if (isLiving(sa) && sa.ai.owner == 0 && sa.ai.type == 1u)
                ++bCount;
            }
            return bCount < (isMedR10 ? 4u : 1u);
          }();
          const bool isMed8PoP =
              (maxManaFn() > 600u && loaded.profile.mps &&
               loaded.profile.mps->powerPoints.size() == 8u);
          const bool lowManaPopRecovery =
              (policy_.strictBossHoardFloor && rechargingMana && maxManaFn() > 600u &&
               curManaFn() < 120u);
          const bool med10SquadLowManaRecharge =
              (isMed8PoP && policy_.enableSquadRallyBurst && !policy_.enableBossHoardBurst &&
               rechargingMana && curManaFn() < 260u);
          const unsigned allyHealPct =
              (policy_.prioritizeEscortHealing && !lowManaPopRecovery)
                  ? 90u
                  : (med10SquadLowManaRecharge
                         ? 70u
                         : ((isMed8PoP && policy_.strictBossHoardFloor && rechargingMana &&
                             curManaFn() < 160u)
                                ? 65u
                                : (needMorePoPBrownies
                                       ? (isMed8PoP ? 80u : 55u)
                                       : ((rechargingMana &&
                                           (hasFlat5PoPKnightEscort ||
                                            (maxManaFn() > 600u && curManaFn() < 120u)))
                                              ? (isMed8PoP ? 80u : 65u)
                                              : 85u))));
          const std::size_t earlyPopCount =
              loaded.profile.mps ? loaded.profile.mps->powerPoints.size() : 0u;
          const bool greekR11AllyPace =
              (maxManaFn() >= 500u && maxManaFn() <= 600u &&
               !keyCharacterSlots.empty() && earlyPopCount == 5u);
          const unsigned allyCureWait =
              (isMed8PoP && rechargingMana && curManaFn() < 260u)
                  ? ((hpPct < 45u) ? 24u : 48u)
                  : ((policy_.prioritizeEscortHealing && !(lowManaPopRecovery && hpPct >= 50u) &&
                      !(policy_.strictBossHoardFloor && isDinasEmrys && curManaFn() < 120u))
                         ? 8u
                         : ((maxManaFn() > 600u)
                                ? ((hpPct < 35u) ? 12u : ((hpPct < 70u) ? 28u : 32u))
                                : (greekR11AllyPace
                                       ? ((hpPct < 55u) ? 10u : ((hpPct < 75u) ? 18u : 32u))
                                       : 10u)));
          const bool dinasKeepFlightReturnMana = [&]() {
            if (!policy_.strictBossHoardFloor || !isDinasEmrys || hpPct < 35u ||
                curManaFn() >= spellCost(41u) + spellCost(84u))
              return false;
            for (unsigned h2 : curHostiles) {
              if (h2 < sc.world.creatures.size() && isLiving(sc.world.creatures[h2]) &&
                  sc.world.creatures[h2].ai.type == 0u &&
                  sc.world.creatures[h2].ai.maximumHealth >= 2800u &&
                  sc.world.creatures[h2].ai.maximumHealth < 5000u)
                return true;
            }
            return false;
          }();
          const bool highRoofKeepFlightMana =
              (!session.portals().empty() && spellLearned(84u) &&
               wizPos.z >= session.portals()[0].arenaPosition.z + 4 &&
               hpPct >= 45u && curManaFn() < spellCost(41u) + spellCost(84u));
          const bool allowPoisonCure =
              poisoned &&
              !(isMed8PoP && rechargingMana && curManaFn() < 260u && hpPct >= 65u) &&
              !(maxManaFn() > 600u && earlyPopCount != 4u && a.ai.type == 0u &&
                rechargingMana && curManaFn() < 120u && hpPct >= 80u);
          if (!needUrgentSelfCure && !dinasKeepFlightReturnMana && !highRoofKeepFlightMana &&
              curManaFn() >= spellCost(41u) &&
              (allowPoisonCure || hpPct < allyHealPct) && ad <= 10 &&
              tick >= lastCureTick + allyCureWait && hpPct < bestHealPct) {
            bool anotherKeyCritical = false;
            if (maxManaFn() > 600u && curManaFn() < 25u && hpPct >= 40u && !poisoned) {
              for (const auto &oact : session.actors()) {
                if (oact.slot == 0u || oact.slot == act.slot || oact.exited ||
                    !oact.keyCharacter || oact.slot >= sc.world.creatures.size())
                  continue;
                const auto &oa = sc.world.creatures[oact.slot];
                if (!isLiving(oa))
                  continue;
                const bool oAllied =
                    (oa.ai.owner == 0) ||
                    (oa.ai.owner > 0 && oa.ai.owner < 8 &&
                     sc.world.relation[0][unsigned(oa.ai.owner)] != 0);
                const unsigned oaHpPct = (oa.ai.maximumHealth > 0u)
                                             ? (oa.ai.health * 100u / oa.ai.maximumHealth)
                                             : 100u;
                if (oAllied && oaHpPct < 45u && hpPct > oaHpPct + 15u) {
                  anotherKeyCritical = true;
                  break;
                }
              }
            }
            if (!anotherKeyCritical) {
              bestHealPct = hpPct;
              healTarget = game::Handle{
                  act.slot, act.slot < sc.generations.size() ? sc.generations[act.slot] : 1u};
            }
          }
          // Check if a hostile is actively threatening this allied KeyCharacter!
          const bool skipFarWizardAllyDuringR10Recharge =
              (maxManaFn() > 600u && earlyPopCount == 8u && rechargingMana &&
               a.ai.owner != 0 && a.ai.type == 0u && ad > 20);
          int bestHd = 15;
          if (!skipFarWizardAllyDuringR10Recharge) {
            for (unsigned h : curHostiles) {
              if (h < sc.world.creatures.size() && isLiving(sc.world.creatures[h])) {
                const auto &hc = sc.world.creatures[h];
                if (hc.ai.maximumHealth >= 5000u)
                  continue; // Never suicide into unkillable 10k-HP scripted bosses (Celtic R8 Overlord)
                const int hd = chebDistXY(a.ai.position, hc.ai.position, dims);
                const int hdz = std::abs(a.ai.position.z - hc.ai.position.z);
                const bool hostileWizThreat = (hc.ai.type == 0u && hd <= 14 && hdz <= 4);
                const bool dinasPhase2Early = [&]() {
                  if (!isDinasEmrys)
                    return false;
                  for (const auto &act2 : session.actors()) {
                    if (act2.slot != 0u && act2.isWizard && !act2.exited &&
                        act2.slot < sc.world.creatures.size() &&
                        !isLiving(sc.world.creatures[act2.slot]) &&
                        sc.world.creatures[act2.slot].ai.maximumHealth >= 1200u)
                      return true;
                  }
                  return false;
                }();
                const bool dinasPhase3Early = [&]() {
                  if (!dinasPhase2Early)
                    return false;
                  for (unsigned h2 : curHostiles) {
                    if (h2 < sc.world.creatures.size() && isLiving(sc.world.creatures[h2]) &&
                        sc.world.creatures[h2].ai.type == 0u &&
                        sc.world.creatures[h2].ai.maximumHealth >= 2800u &&
                        sc.world.creatures[h2].ai.maximumHealth < 5000u)
                      return true;
                  }
                  return false;
                }();
                const bool closeThreat =
                    ((recentlyDamaged || hpPct < 85u) && hd < 12 && hdz <= 3 &&
                     !(policy_.enableBossHoardBurst && dinasPhase2Early && rechargingMana &&
                       hpPct >= 75u) &&
                     !(policy_.strictBossHoardFloor && dinasPhase3Early && !rechargingMana &&
                       curManaFn() >= 180u && hpPct >= 60u &&
                       chebDistXY(wizPos, hc.ai.position, dims) > 14));
                if ((hostileWizThreat || closeThreat) && hd < bestHd) {
                  bestHd = hd;
                  allyThreatToIntercept = h;
                }
              }
            }
          }
          bool r16LawOverlordActive = false;
          if (maxManaFn() > 600u && loaded.profile.mps &&
              loaded.profile.mps->powerPoints.size() >= 9u) {
            for (unsigned h : curHostiles) {
              if (h < sc.world.creatures.size() && isLiving(sc.world.creatures[h]) &&
                  sc.world.creatures[h].ai.type == 0u &&
                  sc.world.creatures[h].ai.maximumHealth >= 2800u &&
                  sc.world.creatures[h].ai.maximumHealth < 5000u) {
                r16LawOverlordActive = true;
                break;
              }
            }
          }
          // Rush Cornelius over to heal ONLY if we actually have Cure mana (>= 10 mp!) —
          // prefer nearby injured allies over distant ones; don't hike across the whole map
          // (> 16 tiles) unless an ally is genuinely below 65% HP (avoids Medieval R9 prison loop)!
          // On Medieval R10 recharge, don't abandon our PoP to commute 65 tiles for self-healing
          // AI wizard Ariadne unless she actually drops critically low (< 38% HP).
          const unsigned farUrgentCap =
              (maxManaFn() > 600u && (earlyPopCount == 8u || isDinasEmrys))
                  ? (skipFarWizardAllyDuringR10Recharge ? 38u : allyHealPct)
                  : 100u;
          const bool farSelfHealingWizardAlly =
              (policy_.safeFarWizardAllyThreshold && fromSav && a.ai.owner != 0 &&
               a.ai.type == 0u && ad > 16);
          const unsigned savUrgentPct =
              policy_.safeFarWizardAllyThreshold
                  ? (farSelfHealingWizardAlly ? 48u : (ad > 16 ? 65u : 82u))
                  : 82u;
          const bool dinasWaveDeferHealthyFarAlly =
              (policy_.strictBossHoardFloor && r16LawOverlordActive && !rechargingMana &&
               ad > 18 && hpPct >= 45u);
          if (curManaFn() >= spellCost(41u) && !dinasWaveDeferHealthyFarAlly &&
              ((fromSav && hpPct < savUrgentPct) ||
               (r16LawOverlordActive && ad <= 32 && hpPct < std::min(85u, farUrgentCap)) ||
               (recentlyDamaged && hpPct < std::min(ad > 16 ? 65u : (poisoned ? 75u : 85u), farUrgentCap)) ||
               hpPct < std::min(60u, farUrgentCap) ||
               (ad <= 14 && hpPct < std::min(80u, farUrgentCap)))) {
            const int score =
                ad + int(hpPct) - ((maxManaFn() > 600u && hpPct < 35u) ? 40 : 0);
            if (score < bestUrgentScore) {
              bestUrgentScore = score;
              urgentAllyToHeal = act.slot;
            }
          }
        }
      }
      if (healTarget) {
        if (tryCast(41u, *healTarget, std::nullopt))
          lastCureTick = tick;
      } else if (!needUrgentSelfCure && urgentAllyToHeal < session.continuation().world.creatures.size()) {
        const auto &sc = session.continuation();
        const auto &allyC = sc.world.creatures[urgentAllyToHeal];
        const int ad = chebDistXY(wizPos, allyC.ai.position, dims);
        if (ad <= 10 &&
            curManaFn() >= spellCost(74u) +
                               ((maxManaFn() > 600u && loaded.profile.mps &&
                                 loaded.profile.mps->powerPoints.size() >= 9u &&
                                 allyC.ai.maximumHealth >= 950u)
                                    ? (policy_.strictBossHoardFloor ? spellCost(84u) : 25u)
                                    : 80u) &&
            (lastAllyIronSkinTick == 0u || tick >= lastAllyIronSkinTick + 550u)) {
          const game::Handle ah{urgentAllyToHeal,
                                urgentAllyToHeal < sc.generations.size() ? sc.generations[urgentAllyToHeal] : 1u};
          if (tryCast(74u, ah, std::nullopt))
            lastAllyIronSkinTick = tick; // Iron Skin (66% dmg reduction for 600t!) — skip 90-mp Totem!
        }
      }
    }

    //    (d) Maintain player summons (NEVER draft named KeyCharacters like Lancelot or Ariadne
    //        into expendable PoP-holder or suicide-combat summon pools!):
    std::vector<unsigned> playerSummons;
    {
      const auto &sc = session.continuation();
      for (unsigned s = 1u; s < sc.world.creatures.size(); ++s) {
        if (keyCharacterSlots.count(s))
          continue;
        const auto &a = sc.world.creatures[s];
        if (isLiving(a) && a.ai.owner == 0 && a.ai.type != 27u) {
          if (maxManaFn() > 600u && loaded.profile.mps &&
              loaded.profile.mps->powerPoints.size() == 4u &&
              !session.portals().empty() && a.ai.position.z >= 12 &&
              a.ai.flying == 0u && a.flag104 == 0u) {
            // Keep upper-ledge castle switch Brownie (Medieval R4 E99 z=13..14) dedicated to the
            // switch puzzle — never divert it to outside PoPs or combat!
            continue;
          }
          playerSummons.push_back(s);
        }
      }
    }
    std::set<unsigned> popHolderSlots;
    auto isPoPContestedByHostile = [&](const cs::model::Cell &pp) -> bool {
      const auto &sc = session.continuation();
      for (unsigned h : curHostiles) {
        if (h < sc.world.creatures.size() && isLiving(sc.world.creatures[h])) {
          const auto &hc = sc.world.creatures[h];
          if (isOverlordArena && std::abs(pp.z - hc.ai.position.z) > 5)
            continue;
          if (policy_.enableBossHoardBurst && isDinasEmrys && hc.ai.flying == 0u &&
              pp.z >= hc.ai.position.z + 4)
            continue;
          if (policy_.strictBossHoardFloor &&
              (maxManaFn() <= 600u ||
               (loaded.profile.mps && loaded.profile.mps->powerPoints.size() >= 8u)) &&
              hc.ai.type == 15u)
            continue;
          if (policy_.strictBossHoardFloor && isDinasEmrys &&
              (hc.mode == 1u || hc.mode == 2u))
            continue;
          if (chebDistXY(pp, hc.ai.position, dims) <= 10)
            return true;
        }
      }
      return false;
    };
    auto isPoPInHostileDiplomacyTrigger = [&](const cs::model::Cell &pp) -> bool {
      const auto scriptPp = loaded.missionConfig.coordTransform.toScript(pp);
      for (const auto &ev : events) {
        if (!ev.valid || session.runner().isCompleted(ev.id) || !completeDepsReady(ev) ||
            ev.type != ScenarioEventType::diplomacy || !ev.diplomacy.hostileArmy ||
            !ev.conditions.triggerLocation || ev.conditions.triggerLocation->empty())
          continue;
        for (const auto &box : loaded.areas.findAreas(*ev.conditions.triggerLocation)) {
          if (box.contains(scriptPp, false))
            return true;
          const auto bc = box.center(dims.x, dims.y);
          if (chebDistXY({scriptPp.x, scriptPp.y, scriptPp.z}, {bc.x, bc.y, bc.z}, dims) <= 6)
            return true;
        }
      }
      return false;
    };
    auto isPoPGuardedByAnyNpc = [&](const cs::model::Cell &pp, bool dipTrapped) -> bool {
      const auto &sc = session.continuation();
      for (unsigned s = 1u; s < sc.world.creatures.size(); ++s) {
        const auto &a = sc.world.creatures[s];
        if (!isLiving(a) || a.ai.owner == 0 || a.ai.type == 27u)
          continue;
        // Skip friendly/allied NPCs (e.g. allied Redcaps in Greek R4 after E50!) unless
        // a diplomacy trap is still active on this PoP.
        const unsigned own = unsigned(std::clamp(a.ai.owner, 0, 7));
        if (sc.world.relation[0][own] != 0 && !dipTrapped)
          continue;
        if (chebDistXY(pp, a.ai.position, dims) <= 6)
          return true;
      }
      return false;
    };
    if (!startedZeroManaArmy && tick <= 220u && curManaFn() == 0u && playerSummons.size() >= 5u)
      startedZeroManaArmy = true;
    const bool extendedZeroManaPolicy =
        (policy_.enableEscortTether || policy_.enableBossHoardBurst || policy_.enableGoalDagPlanner);
    if (startedZeroManaArmy &&
        (curManaFn() >= (extendedZeroManaPolicy ? 30u : 20u) ||
         tick > (extendedZeroManaPolicy ? 4500u : 1800u) ||
         session.runner().isCompleted(57u)))
      startedZeroManaArmy = false;
    const bool predeployedZeroManaArmy =
        (startedZeroManaArmy && curManaFn() < (extendedZeroManaPolicy ? 30u : 20u) &&
         playerSummons.size() >= 3u);
    if (loaded.profile.mps &&
        !loaded.profile.mps->powerPoints.empty() && !playerSummons.empty()) {
      const std::size_t popCount = loaded.profile.mps->powerPoints.size();
      const std::size_t wantHolders = std::min<std::size_t>(
          (predeployedZeroManaArmy && !rechargingMana)
              ? 0u
              : (fromSav
                     ? (spellLearned(41u) ? 2u : 1u)
                     : (isTutorial ? 1u : (isOverlordArena ? 6u : (popCount >= 6u ? 5u : 3u)))),
          popCount);
      std::set<std::size_t> claimedPoPs;
      // Step 1: Lock any summon ALREADY standing directly on an uncontested PoP so it NEVER
      // abandons its mana-producing PoP as Cornelius walks across the map!
      {
        const auto &sc = session.continuation();
        for (unsigned s : playerSummons) {
          if (popHolderSlots.size() >= wantHolders || s >= sc.world.creatures.size())
            continue;
          const auto &a = sc.world.creatures[s];
          for (std::size_t pi = 0; pi < loaded.profile.mps->powerPoints.size(); ++pi) {
            if (blacklistedPoPs.count(pi) || claimedPoPs.count(pi))
              continue;
            if (rechargingMana && rechargePoPIdx == static_cast<std::uint32_t>(pi))
              continue;
            const auto &pp = loaded.profile.mps->powerPoints[pi];
            if (a.ai.position == pp && !isPoPContestedByHostile(pp)) {
              popHolderSlots.insert(s);
              claimedPoPs.insert(pi);
              break;
            }
          }
        }
      }
      // Step 2: Assign remaining PoP holders (Brownies!) to their OWN nearest unoccupied,
      // uncontested PoP (skip high-elevation sealed pillar PoPs pp.z >= minPoPz + 6!).
      int holderMinPoPz = INT32_MAX;
      for (const auto &pp : loaded.profile.mps->powerPoints)
        holderMinPoPz = std::min(holderMinPoPz, pp.z);
      while (popHolderSlots.size() < wantHolders &&
             (playerSummons.size() >= 2u ||
              (policy_.strictBossHoardFloor && rechargingMana &&
               (maxManaFn() <= 600u || popCount >= 8u) && !playerSummons.empty()))) {
        unsigned bestSlot = UINT32_MAX;
        std::size_t bestPi = SIZE_MAX;
        int bestScore = INT32_MAX;
        bool needMove = false;
        {
          const auto &sc = session.continuation();
          for (unsigned s : playerSummons) {
            if (popHolderSlots.count(s) || s >= sc.world.creatures.size())
              continue;
            const auto &a = sc.world.creatures[s];
            // Only GROUND creatures (Brownies type 1, or any ground summon during
            // predeployedZeroManaArmy / strictBossHoardFloor recharge) overlap exact pp.z on a PoP.
            const unsigned gHolderType = pickGroundSummonSpell();
            const bool allowStrictGroundHolder =
                ((policy_.strictBossHoardFloor ||
                  (policy_.enableSquadRallyBurst && !policy_.enableBossHoardBurst &&
                   maxManaFn() > 600u && popCount == 8u && !keyCharacterSlots.empty() &&
                   tick >= 5200u &&
                   std::find(loaded.profile.mps->powerPoints.begin(),
                             loaded.profile.mps->powerPoints.end(),
                             wizPos) != loaded.profile.mps->powerPoints.end())) &&
                 rechargingMana && popCount >= 6u &&
                 a.ai.flying == 0u && a.flag104 == 0u && a.ai.type != 5u &&
                 keyCharacterSlots.count(s) == 0u &&
                 playerSummons.size() > popHolderSlots.size() + 1u);
            if (!predeployedZeroManaArmy && !allowStrictGroundHolder && a.ai.type != 1u &&
                !(fromSav && gHolderType != 0u && a.ai.type == gHolderType &&
                  a.ai.flying == 0u && a.flag104 == 0u))
              continue;
            if (predeployedZeroManaArmy &&
                (a.ai.flying != 0u || keyCharacterSlots.count(s) > 0u))
              continue;
            const int typePenalty = 0;
            for (std::size_t pi = 0; pi < loaded.profile.mps->powerPoints.size(); ++pi) {
              if ((!(isOverlordArena ||
                     (maxManaFn() > 600u && popCount == 8u && !keyCharacterSlots.empty())) &&
                   blacklistedPoPs.count(pi)) ||
                  claimedPoPs.count(pi))
                continue;
              if (rechargingMana && rechargePoPIdx == static_cast<std::uint32_t>(pi))
                continue;
              const auto &pp = loaded.profile.mps->powerPoints[pi];
              if (pp.z >= holderMinPoPz + 6 && !provenWorkingPoPs.count(pi))
                continue;
              if (policy_.strictBossHoardFloor && isDinasEmrys && popCount >= 9u && pp.x < 70) {
                bool lawAlive = false;
                for (unsigned h : curHostiles) {
                  if (h < sc.world.creatures.size() && isLiving(sc.world.creatures[h]) &&
                      sc.world.creatures[h].ai.type == 0u &&
                      sc.world.creatures[h].ai.maximumHealth >= 2800u &&
                      sc.world.creatures[h].ai.maximumHealth < 5000u) {
                    lawAlive = true;
                    break;
                  }
                }
                if (lawAlive)
                  continue;
              }
              const bool ppContested = isPoPContestedByHostile(pp);
              const bool ppCloseHostile = [&]() {
                for (unsigned h : curHostiles) {
                  if (h < sc.world.creatures.size() && isLiving(sc.world.creatures[h]) &&
                      sc.world.creatures[h].ai.type != 15u &&
                      chebDistXY(pp, sc.world.creatures[h].ai.position, dims) <= 5)
                    return true;
                }
                return false;
              }();
              const bool ppGuarded =
                  isPoPGuardedByAnyNpc(pp, isPoPInHostileDiplomacyTrigger(pp));
              if (policy_.strictBossHoardFloor && (maxManaFn() <= 600u || popCount >= 8u) &&
                  rechargingMana && a.ai.type == 1u &&
                  (ppCloseHostile || (ppGuarded && (!popHolderSlots.empty() || curManaFn() >= 200u))))
                continue;
              const int contestPenalty = ppContested ? 200 : 0;
              const int score = dist3D(a.ai.position, pp, dims) + typePenalty + contestPenalty;
              if (score < bestScore) {
                bestScore = score;
                bestSlot = s;
                bestPi = pi;
              }
            }
          }
          if (bestSlot != UINT32_MAX && bestPi != SIZE_MAX) {
            const auto &holder = sc.world.creatures[bestSlot];
            const auto &pp = loaded.profile.mps->powerPoints[bestPi];
            needMove = !(holder.ai.position == pp) &&
                       (holder.ai.motion == 0 ||
                        (policy_.strictBossHoardFloor && rechargingMana && popCount >= 6u &&
                         !(holder.destination == pp) && (tick % 24u == 1u)));
          }
        }
        if (bestSlot == UINT32_MAX || bestPi == SIZE_MAX || bestScore > 160)
          break;
        popHolderSlots.insert(bestSlot);
        claimedPoPs.insert(bestPi);
        if (needMove)
          (void)tryMove(bestSlot, loaded.profile.mps->powerPoints[bestPi]);
      }
    }
    std::vector<unsigned> combatSummons;
    for (unsigned s : playerSummons) {
      // Reserve any ledge-switch summon (z >= 12 during hasPortalCollapseTrap open-portal switch)
      // from being pulled off the battlement switch to fight ground Trolls!
      if (fromSav && hasPortalCollapseTrap && !session.portals().empty() &&
          s < session.continuation().world.creatures.size() &&
          session.continuation().world.creatures[s].ai.position.z >= 12)
        continue;
      if (popHolderSlots.count(s) == 0u)
        combatSummons.push_back(s);
    }

    if (verbose && tick == 1u) {
      std::cout << "  [costs] sp1=" << spellCost(1u) << " sp3=" << spellCost(3u)
                << " sp4=" << spellCost(4u) << " sp6=" << spellCost(6u)
                << " sp12=" << spellCost(12u) << " sp15=" << spellCost(15u)
                << " sp18=" << spellCost(18u) << " sp34=" << spellCost(34u)
                << " sp41=" << spellCost(41u) << " sp46=" << spellCost(46u)
                << " sp69=" << spellCost(69u) << " sp72=" << spellCost(72u)
                << " sp88=" << spellCost(88u) << " sp89=" << spellCost(89u) << "\n";
      if (loaded.profile.mps) {
        std::cout << "  [PoPs]";
        for (const auto &pp : loaded.profile.mps->powerPoints) {
          std::cout << " (" << pp.x << "," << pp.y << "," << pp.z << ":g="
                    << (isPoPGuardedByAnyNpc(pp, isPoPInHostileDiplomacyTrigger(pp)) ? 1 : 0)
                    << ")";
        }
        std::cout << "\n";
      }
    }

    // Authentic mana-efficient summoning using real Spells.cfg costs:
    //  - Up to 3 ground Brownies (sp1 = 7 mp) stand at exact pp.z on 3 PoPs (+19 mp/200t!).
    //    (Flying Bats hover above pp.z and don't trigger PoP pulses!)
    //  - When an allied non-player creature is within 14 tiles: summon non-exploding ranged Elves
    //    (sp3 = 13 mp) so Phoenix death-explosions never trigger Army::RecordDamage betrayal!
    //  - Otherwise (no nearby ally, e.g. flying onto Evrain's island in Medieval R5!): summon
    //    3 flying Phoenixes (sp6 = 18 mp) that cross oceans/cliffs and pressure curing bosses!
    bool allyNearForSummon = false;
    {
      const auto &sc = session.continuation();
      for (unsigned s = 1u; s < sc.world.creatures.size(); ++s) {
        const auto &ac = sc.world.creatures[s];
        if (!isLiving(ac) || ac.ai.owner <= 0 || ac.ai.owner >= 8)
          continue;
        if (sc.world.relation[0][unsigned(ac.ai.owner)] != 0 &&
            chebDistXY(wizPos, ac.ai.position, dims) <= 14) {
          allyNearForSummon = true;
          break;
        }
      }
      if (!allyNearForSummon && maxManaFn() > 600u && isDinasEmrys) {
        // On Dinas Emrys (Medieval R16), NEVER summon exploding Phoenixes (SPELL_6) at all
        // so neither early nor late Phoenix death-explosions can ever splash Ariadne or her
        // summons and trigger Chaos.exe Army::RecordDamage alliance betrayal!
        allyNearForSummon = true;
      }
    }
    std::size_t popHolderSummonCount = 0u;
    {
      const auto &sc = session.continuation();
      const unsigned gHolderType = fromSav ? pickGroundSummonSpell() : 1u;
      for (unsigned s : playerSummons) {
        if (s < sc.world.creatures.size() &&
            (sc.world.creatures[s].ai.type == 1u ||
             (policy_.strictBossHoardFloor && popHolderSlots.count(s) > 0u) ||
             (fromSav && gHolderType != 0u && sc.world.creatures[s].ai.type == gHolderType)))
          ++popHolderSummonCount;
      }
    }
    const std::size_t mapPopCount =
        loaded.profile.mps ? loaded.profile.mps->powerPoints.size() : 0u;
    std::size_t unguardedPoPCount = 0u;
    std::size_t otherFreePoPCount = 0u;
    if (loaded.profile.mps) {
      for (std::size_t pi = 0u; pi < loaded.profile.mps->powerPoints.size(); ++pi) {
        const auto &pp = loaded.profile.mps->powerPoints[pi];
        if (!isPoPGuardedByAnyNpc(pp, isPoPInHostileDiplomacyTrigger(pp)) &&
            !isPoPContestedByHostile(pp)) {
          if (mapPopCount >= 6u || !blacklistedPoPs.count(pi))
            ++unguardedPoPCount;
          if (!blacklistedPoPs.count(pi) && !(wizPos == pp))
            ++otherFreePoPCount;
        }
      }
    }
    const bool balgurEncounter = [&]() {
      const auto &sc = session.continuation();
      for (unsigned h : curHostiles) {
        if (h < sc.world.creatures.size() && isLiving(sc.world.creatures[h]) &&
            sc.world.creatures[h].ai.type == 0u &&
            sc.world.creatures[h].ai.maximumHealth >= 2800u &&
            sc.world.creatures[h].ai.maximumHealth < 5000u)
          return true;
      }
      return false;
    }();
    const bool overlordEncounter = [&]() {
      const auto &sc = session.continuation();
      for (unsigned h : curHostiles) {
        if (h < sc.world.creatures.size() && sc.world.creatures[h].ai.type == 0u &&
            sc.world.creatures[h].ai.maximumHealth >= 1200u &&
            sc.world.creatures[h].ai.maximumHealth < 5000u)
          return true;
      }
      return false;
    }();
    const std::size_t strictMinHolders =
        policy_.strictBossHoardFloor
            ? ((maxManaFn() > 600u && mapPopCount == 8u && !keyCharacterSlots.empty())
                   ? 4u
                   : (maxManaFn() <= 600u ? std::min<std::size_t>(mapPopCount, 3u) : 1u))
            : 1u;
    const std::size_t wantHoldersCount =
        isTutorial ? 2u
                   : std::min<std::size_t>(
                         (isOverlordArena || overlordEncounter) ? 6u
                                                                : (mapPopCount >= 6u ? 5u : 3u),
                         std::max<std::size_t>(
                             std::max<std::size_t>(
                                 strictMinHolders,
                                 (maxManaFn() > 600u && mapPopCount == 8u &&
                                  !keyCharacterSlots.empty() && curManaFn() >= 180u)
                                     ? 3u
                                     : 1u),
                             unguardedPoPCount));
    const bool anyUnkillableOverlord = [&]() {
      if (isOverlordArena)
        return true;
      const auto &sc = session.continuation();
      for (unsigned h : curHostiles) {
        if (h < sc.world.creatures.size() && isLiving(sc.world.creatures[h]) &&
            sc.world.creatures[h].ai.maximumHealth >= 5000u)
          return true;
      }
      return false;
    }();
    const bool anyLivingHostileWizNow = [&]() {
      const auto &sc = session.continuation();
      for (unsigned h : curHostiles) {
        if (h < sc.world.creatures.size() && isLiving(sc.world.creatures[h]) &&
            sc.world.creatures[h].ai.type == 0u)
          return true;
      }
      return false;
    }();
    std::size_t maxSummons =
        isTutorial ? 3u
                   : ((isOverlordArena || overlordEncounter) ? 10u : (mapPopCount >= 6u ? 8u : 6u));
    if (policy_.conserveManaUntilBoss && fromSav && mapPopCount == 0u && !anyLivingHostileWizNow) {
      maxSummons = std::min<std::size_t>(maxSummons, 1u);
    }
    if (fromSav && session.continuation().native.wizards &&
        !session.continuation().native.wizards->controllers.empty()) {
      const unsigned ctrlLim =
          session.continuation().native.wizards->controllers[0].spellbook.controlLimit;
      const unsigned reserveCtrl =
          (hasPortalCollapseTrap && policy_.ledgeSwitchControlReserve > 0u)
              ? policy_.ledgeSwitchControlReserve
              : (mapPopCount == 0u ? 1u : 0u);
      if (ctrlLim >= 2u) {
        const std::size_t capped =
            (ctrlLim > reserveCtrl) ? std::size_t(ctrlLim - reserveCtrl) : 1u;
        maxSummons = std::min<std::size_t>(maxSummons, capped);
      }
      if (hasPortalCollapseTrap && !session.portals().empty() &&
          policy_.ledgeSwitchControlReserve >= 2u) {
        maxSummons = std::min<std::size_t>(maxSummons, 3u);
      }
    }
    if (policy_.popSniperClearHarasser && rechargingMana && playerSummons.empty())
      marchingToFreshHugeBoss = false;
    // Celtic ms_0.sav discipline: whenever Cornelius has 0 living summons and can afford
    // a Zombie (14) or Brownie (1), summon immediately (even while recharging!) so he never
    // walks solo across the map at mp=34 with 0 summons!
    if (policy_.celticZombieDiscipline && !isTutorial && playerSummons.empty() &&
        tick >= lastSummonTick + 20u) {
      const unsigned cmC = curManaFn();
      const unsigned zSp =
          (spellLearned(14u) && cmC >= spellCost(14u))
              ? 14u
              : ((spellLearned(1u) && cmC >= spellCost(1u)) ? 1u : 0u);
      if (zSp != 0u) {
        if (auto spCell = findLegalStandNearCell(session, 0u, wizPos, 3, false, 1)) {
          if (tryCast(zSp, std::nullopt, game::Point{spCell->x, spCell->y, spCell->z}))
            lastSummonTick = tick;
        }
      }
    }
    // Structural Capability #3a: Emergency bodyguard / Subversion invariant!
    // When Cornelius has zero combat summons and a lethal melee enemy is closing in,
    // immediately Subvert or summon a cheap fast blocker (even during rechargingMana!).
    if (policy_.emergencyBodyguard && !isTutorial && !needUrgentSelfCure &&
        !(policy_.enableSquadRallyBurst && !policy_.enableBossHoardBurst && rechargingMana &&
          maxManaFn() > 600u && mapPopCount == 8u && !keyCharacterSlots.empty() &&
          curManaFn() < 280u &&
          nearestHostile < session.continuation().world.creatures.size() &&
          (session.continuation().world.creatures[nearestHostile].ai.type == 15u ||
           session.continuation().world.creatures[0].ai.health * 100u >=
               session.continuation().world.creatures[0].ai.maximumHealth * 65u)) &&
        !(policy_.strictBossHoardFloor && maxManaFn() <= 600u && mapPopCount == 5u &&
          keyCharacterSlots.empty() &&
          session.continuation().world.creatures[0].ai.health * 100u >=
              session.continuation().world.creatures[0].ai.maximumHealth * 70u &&
          curManaFn() >= 120u) &&
        !(policy_.conserveManaUntilBoss && fromSav && mapPopCount == 0u && !anyLivingHostileWizNow &&
          !playerSummons.empty()) &&
        !(policy_.overlordManaReserve > 0u && (anyUnkillableOverlord || (!fromSav && !session.portals().empty())) &&
          curManaFn() < policy_.overlordManaReserve) &&
        combatSummons.empty() && nearestHostile != UINT32_MAX &&
        nearestHostileDist <= policy_.emergencyBodyguardDist &&
        nearestHostile < session.continuation().world.creatures.size() &&
        session.continuation().world.creatures[nearestHostile].ai.maximumHealth < 5000u &&
        tick >= lastSummonTick + 20u) {
      const auto &scEm = session.continuation();
      const auto &nhEm = scEm.world.creatures[nearestHostile];
      const unsigned cmEm = curManaFn();
      bool bodyguardDone = false;
      if (spellLearned(54u) && nhEm.ai.type != 0u && nhEm.ai.health >= 80u &&
          cmEm >= spellCost(54u) && tick >= lastCombatCastTick + 32u) {
        const game::Handle th{nearestHostile,
                              nearestHostile < scEm.generations.size() ? scEm.generations[nearestHostile] : 1u};
        if (tryCast(54u, th, std::nullopt)) {
          lastCombatCastTick = tick;
          lastSummonTick = tick;
          bodyguardDone = true;
        }
      }
      if (!bodyguardDone && playerSummons.size() < maxSummons) {
        unsigned emSp = 0u;
        const std::array<unsigned, 7> cheapOrder{8u, 14u, 19u, 1u, 3u, 6u, 21u};
        const std::array<unsigned, 7> strongOrder{21u, 6u, 14u, 8u, 3u, 19u, 1u};
        const auto &order = policy_.preferCheapBodyguardSpell ? cheapOrder : strongOrder;
        for (unsigned cand : order) {
          if (cand == 6u && allyNearForSummon)
            continue;
          if (spellLearned(cand) && cmEm >= spellCost(cand)) {
            emSp = cand;
            break;
          }
        }
        if (emSp != 0u) {
          if (auto spCell = findLegalStandNearCell(session, 0u, wizPos, 3, false, 1)) {
            if (tryCast(emSp, std::nullopt, game::Point{spCell->x, spCell->y, spCell->z})) {
              lastSummonTick = tick;
            }
          }
        }
      }
    }
    std::size_t nearCombatSummons = 0u;
    {
      const auto &sc = session.continuation();
      for (unsigned s : combatSummons) {
        if (s < sc.world.creatures.size() &&
            chebDistXY(wizPos, sc.world.creatures[s].ai.position, dims) <= 24) {
          ++nearCombatSummons;
        }
      }
    }
    const bool nearHostileWiz = [&]() {
      const auto &sc = session.continuation();
      for (unsigned h : curHostiles) {
        if (h < sc.world.creatures.size() && isLiving(sc.world.creatures[h]) &&
            sc.world.creatures[h].ai.type == 0u &&
            sc.world.creatures[h].ai.maximumHealth >= 950u &&
            chebDistXY(wizPos, sc.world.creatures[h].ai.position, dims) <= 22)
          return true;
      }
      return false;
    }();
    const bool hostileWizIronSkinned = [&]() {
      const auto &sc = session.continuation();
      for (unsigned h : curHostiles) {
        if (h < sc.world.creatures.size() && isLiving(sc.world.creatures[h]) &&
            sc.world.creatures[h].ai.type == 0u &&
            h < sc.execution.size() && sc.execution[h].mitigation90 > 0u)
          return true;
      }
      return false;
    }();
    const bool hasWoundedHostileWiz200 = [&]() {
      if (!(maxManaFn() < 500u || isDinasEmrys ||
            (maxManaFn() >= 500u && maxManaFn() <= 600u && mapPopCount == 5u &&
             keyCharacterSlots.size() == 1u)))
        return false;
      const auto &sc = session.continuation();
      for (unsigned h : curHostiles) {
        if (h < sc.world.creatures.size() && isLiving(sc.world.creatures[h]) &&
            sc.world.creatures[h].ai.type == 0u &&
            sc.world.creatures[h].ai.health <= 200u)
          return true;
      }
      return false;
    }();
    const bool carleonHoldSummonsForMordred =
        (maxManaFn() > 600u && mapPopCount == 5u && !hasFlat5PoPKnightEscort &&
         !keyCharacterSlots.empty() && !rechargingMana && curManaFn() < 340u &&
         nearHostileWiz);
    if (!needUrgentSelfCure && !carleonHoldSummonsForMordred &&
        !(policy_.overlordManaReserve > 0u &&
          (anyUnkillableOverlord || (!fromSav && !session.portals().empty())) &&
          curManaFn() < policy_.overlordManaReserve) &&
        !(policy_.savSurvivalManaReserve > 0u && fromSav && !combatSummons.empty() &&
          curManaFn() < policy_.savSurvivalManaReserve) &&
        !(maxManaFn() < 500u && !session.portals().empty() && curManaFn() < 120u) &&
        !(!policy_.celticZombieDiscipline && curManaFn() < 100u && hasWoundedHostileWiz200 &&
          !(rechargingMana && popHolderSummonCount == 0u)) &&
        !(urgentAllyToHeal != UINT32_MAX && maxManaFn() > 600u &&
          (isOverlordArena || mapPopCount >= 8u) && popHolderSummonCount > 0u &&
          !(policy_.strictBossHoardFloor && isDinasEmrys && balgurEncounter &&
            rechargingMana && popHolderSummonCount < 4u && curManaFn() >= 45u)) &&
        playerSummons.size() < maxSummons && tick >= lastSummonTick + 24u) {
      const unsigned cm = curManaFn();
      const bool woundedKeyNeedsCure = [&]() {
        const auto &sc = session.continuation();
        for (unsigned ks : keyCharacterSlots) {
          if (ks < sc.world.creatures.size() && isLiving(sc.world.creatures[ks]) &&
              sc.world.creatures[ks].ai.health * 100u < sc.world.creatures[ks].ai.maximumHealth * 75u)
            return true;
        }
        return false;
      }();
      const bool allKeysAbove45 = [&]() {
        const auto &sc = session.continuation();
        for (unsigned ks : keyCharacterSlots) {
          if (ks < sc.world.creatures.size() && isLiving(sc.world.creatures[ks]) &&
              sc.world.creatures[ks].ai.health * 100u < sc.world.creatures[ks].ai.maximumHealth * 45u)
            return false;
        }
        return true;
      }();
      const bool carleonSecondBrownie =
          (maxManaFn() > 600u && mapPopCount == 5u && !hasFlat5PoPKnightEscort &&
           !keyCharacterSlots.empty() && rechargingMana && popHolderSummonCount < 2u &&
           otherFreePoPCount > 0u && allKeysAbove45);
      unsigned summonSpell = 0u;
      const bool standingOnAnyPoPForSummon = [&]() {
        if (!loaded.profile.mps)
          return false;
        for (const auto &pp : loaded.profile.mps->powerPoints) {
          if (wizPos == pp)
            return true;
        }
        return false;
      }();
      const bool saveManaForElevatedPoPFlight =
          ((policy_.enableBossHoardBurst || policy_.enableEscortTether) &&
           rechargingMana && spellLearned(84u) &&
           cm < spellCost(84u) && loaded.profile.mps && !loaded.profile.mps->powerPoints.empty() &&
           std::all_of(loaded.profile.mps->powerPoints.begin(),
                       loaded.profile.mps->powerPoints.end(),
                       [&](const cs::model::Cell &pp) { return pp.z >= wizPos.z + 2; }));
      const bool dinasNeedEmergencyPoPBrownie =
          (policy_.strictBossHoardFloor && isDinasEmrys && balgurEncounter &&
           standingOnAnyPoPForSummon && otherFreePoPCount > 0u &&
           ((popHolderSummonCount < 2u && cm >= spellCost(1u)) ||
            (popHolderSummonCount < 4u && cm >= 25u)));
      const bool urgentDistantAllyNeedsLastMana =
          saveManaForElevatedPoPFlight ||
          (!dinasNeedEmergencyPoPBrownie &&
           maxManaFn() > 600u && urgentAllyToHeal != UINT32_MAX &&
           cm < spellCost(41u) + spellCost(1u) &&
           (!standingOnAnyPoPForSummon || !allKeysAbove45));
      const bool medSecondBrownie =
          (!policy_.strictBossHoardFloor &&
           maxManaFn() > 600u && mapPopCount == 8u && !keyCharacterSlots.empty() &&
           rechargingMana && popHolderSummonCount < (nearestHostileDist > 12 ? 5u : 3u) &&
           otherFreePoPCount > 0u && nearestHostileDist > 5 &&
           allKeysAbove45 && cm >= spellCost(1u) + (nearestHostileDist > 12 ? 6u : 20u));
      const bool med10HeavyHostileClose = [&]() {
        if (!(policy_.strictBossHoardFloor && rechargingMana && maxManaFn() > 600u &&
              mapPopCount == 8u && !keyCharacterSlots.empty()))
          return false;
        const auto &scM = session.continuation();
        for (unsigned h : curHostiles) {
          if (h < scM.world.creatures.size() && isLiving(scM.world.creatures[h]) &&
              scM.world.creatures[h].ai.type != 15u &&
              (scM.world.creatures[h].ai.maximumHealth >= 200u ||
               chebDistXY(wizPos, scM.world.creatures[h].ai.position, dims) <= 5) &&
              chebDistXY(wizPos, scM.world.creatures[h].ai.position, dims) <= 8)
            return true;
        }
        return false;
      }();
      const bool strictMed10SafeBrownie =
          (policy_.strictBossHoardFloor && rechargingMana && maxManaFn() > 600u &&
           mapPopCount == 8u && !keyCharacterSlots.empty() && standingOnAnyPoPForSummon &&
           allKeysAbove45 && !med10HeavyHostileClose && cm >= 20u &&
           popHolderSummonCount < 5u);
      const bool strictGreekSafeBrownie =
          (policy_.strictBossHoardFloor && rechargingMana && maxManaFn() <= 600u &&
           standingOnAnyPoPForSummon && nearestHostileDist > 8 &&
           cm >= 22u &&
           popHolderSummonCount <
               ((mapPopCount == 5u && keyCharacterSlots.empty()) ? 1u : wantHoldersCount));
      const bool strictMed10HoldBrownies =
          (policy_.strictBossHoardFloor && rechargingMana && maxManaFn() > 600u &&
           mapPopCount == 8u && !keyCharacterSlots.empty() && !strictMed10SafeBrownie &&
           (cm < 45u || nearestHostileDist <= 10 || popHolderSummonCount >= 2u));
      const bool knossosOpeningBlitz =
          (policy_.strictBossHoardFloor && maxManaFn() <= 600u && mapPopCount == 4u &&
           keyCharacterSlots.size() >= 2u && tick < 700u && cm >= 150u);
      const unsigned groundSummonSp = pickGroundSummonSpell();
      if (isTutorial) {
        if (groundSummonSp != 0u && cm >= std::max(15u, spellCost(groundSummonSp)))
          summonSpell = groundSummonSp;
      } else if (groundSummonSp != 0u && !strictMed10HoldBrownies && !knossosOpeningBlitz &&
                 !(policy_.enableBossHoardBurst && isDinasEmrys && rechargingMana &&
                   curManaFn() >= 120u &&
                   popHolderSummonCount >=
                       ((policy_.strictBossHoardFloor && balgurEncounter) ? 5u : 3u)) &&
                 ((!session.continuation().world.creatures[0].ai.flying &&
                   session.continuation().world.creatures[0].flag104 == 0u) ||
                  (maxManaFn() > 600u && rechargingMana && standingOnAnyPoPForSummon)) &&
                 !urgentDistantAllyNeedsLastMana &&
                 popHolderSummonCount <
                     (rechargingMana
                          ? (((isOverlordArena || overlordEncounter ||
                               (maxManaFn() > 600u && mapPopCount == 8u)) &&
                              cm >= (dinasNeedEmergencyPoPBrownie ? 25u : 90u) &&
                              !(maxManaFn() > 600u && mapPopCount >= 9u &&
                                nearestHostileDist <= 4 &&
                                nearestHostile < session.continuation().world.creatures.size() &&
                                session.continuation().world.creatures[nearestHostile].ai.type ==
                                    21u))
                                 ? wantHoldersCount
                                 : std::min<std::size_t>(wantHoldersCount, 3u))
                          : (balgurEncounter
                                 ? wantHoldersCount
                                 : (overlordEncounter ? std::min<std::size_t>(wantHoldersCount, 3u)
                                                      : wantHoldersCount))) &&
                 !(woundedKeyNeedsCure && cm < 35u &&
                   !(carleonSecondBrownie || medSecondBrownie || strictMed10SafeBrownie ||
                     dinasNeedEmergencyPoPBrownie ||
                     (maxManaFn() > 600u && wizPos.z >= 4 && rechargingMana &&
                      popHolderSummonCount == 0u && otherFreePoPCount > 0u))) &&
                 !((!rechargingMana || maxManaFn() <= 600u || hasFlat5PoPKnightEscort) &&
                   !((policy_.maxRechargeTicks > 0u || policy_.enableBossHoardBurst) &&
                     rechargingMana && popHolderSummonCount < 3u && otherFreePoPCount > 0u) &&
                   !(strictGreekSafeBrownie || strictMed10SafeBrownie) &&
                   marchingToFreshHugeBoss &&
                   cm < ((maxManaFn() > 600u && mapPopCount == 5u && !hasFlat5PoPKnightEscort &&
                          !keyCharacterSlots.empty())
                             ? 340u
                             : 240u)) &&
                 !(rechargingMana && nearestHostileDist <= 12 &&
                   !strictMed10SafeBrownie &&
                   popHolderSummonCount >= 2u && cm < 80u) &&
                 !(maxManaFn() > 600u && mapPopCount == 8u && !keyCharacterSlots.empty() &&
                   !rechargingMana && hostileWizIronSkinned) &&
                 !(rechargingMana && maxManaFn() <= 600u && cm < 55u &&
                   popHolderSummonCount >= 2u && !strictGreekSafeBrownie) &&
                 !(rechargingMana && maxManaFn() <= 600u && cm < 45u &&
                   popHolderSummonCount >= 1u && !strictGreekSafeBrownie) &&
                 !(rechargingMana && maxManaFn() <= 600u && cm < 55u &&
                   otherFreePoPCount == 0u && !strictGreekSafeBrownie) &&
                 !(overlordEncounter && cm < spellCost(groundSummonSp) + spellCost(84u) &&
                   (!loaded.profile.mps ||
                    std::find(loaded.profile.mps->powerPoints.begin(),
                              loaded.profile.mps->powerPoints.end(),
                              wizPos) == loaded.profile.mps->powerPoints.end())) &&
                 !(maxManaFn() > 600u && rechargingMana && nearestHostileDist <= 3 &&
                   !strictMed10SafeBrownie &&
                   cm < 35u && popHolderSummonCount >= 1u) &&
                 !(policy_.overlordFlyKite && rechargingMana && nearestHostileDist <= 2 &&
                   cm < 45u && session.continuation().world.creatures[0].ai.behavior == 9) &&
                 cm >= spellCost(groundSummonSp) +
                           (rechargingMana
                                ? ((!keyCharacterSlots.empty() && policy_.escortCureManaReserve > 0u)
                                       ? std::min<unsigned>(policy_.escortCureManaReserve, 25u)
                                       : ((carleonSecondBrownie || dinasNeedEmergencyPoPBrownie ||
                                           (popHolderSummonCount == 0u && otherFreePoPCount > 0u))
                                              ? 0u
                                              : (medSecondBrownie
                                                     ? (popHolderSummonCount < 2u ? 0u : 4u)
                                                     : 14u)))
                                : (balgurEncounter ? 30u : (fromSav ? 10u : 55u)))) {
        summonSpell = groundSummonSp; // Ground PoP holder (prefers Brownie 7 mp)!
      } else if ((!rechargingMana ||
                  (policy_.popSniperClearHarasser && combatSummons.empty() &&
                   !((policy_.strictBossHoardFloor ||
                      (policy_.enableSquadRallyBurst && !policy_.enableBossHoardBurst)) &&
                     maxManaFn() > 600u && mapPopCount == 8u && !keyCharacterSlots.empty() &&
                     cm < (policy_.strictBossHoardFloor ? 460u : 320u)) &&
                   !(policy_.strictBossHoardFloor && maxManaFn() <= 600u && mapPopCount == 5u &&
                     keyCharacterSlots.empty() && cm < 225u &&
                     session.continuation().world.creatures[0].ai.health * 100u >=
                         session.continuation().world.creatures[0].ai.maximumHealth * 70u) &&
                   tick >= rechargeStartTick + 200u && cm >= 45u) ||
                  (fromSav && mapPopCount > 0u &&
                   (popHolderSummonCount >= 1u || otherFreePoPCount == 0u))) &&
                 !(!overlordEncounter && maxManaFn() > 600u && keyCharacterSlots.empty() &&
                   mapPopCount == 5u &&
                   session.continuation().world.creatures[0].flag104 != 0u) &&
                 !(policy_.strictBossHoardFloor && maxManaFn() > 600u && mapPopCount == 8u &&
                   !keyCharacterSlots.empty() && cm < 560u) &&
                 !(maxManaFn() > 600u && mapPopCount == 8u && !keyCharacterSlots.empty() &&
                   (hostileWizIronSkinned || nearHostileWiz)) &&
                 !(!fromSav && marchingToFreshHugeBoss &&
                   cm < (hasFlat5PoPKnightEscort
                             ? 200u
                             : ((maxManaFn() > 600u && mapPopCount == 5u &&
                                 !keyCharacterSlots.empty())
                                    ? 460u
                                    : ((maxManaFn() > 600u && mapPopCount == 8u &&
                                        !keyCharacterSlots.empty())
                                           ? 560u
                                           : 320u)))) &&
                 !(policy_.strictBossHoardFloor && maxManaFn() <= 600u && mapPopCount == 5u &&
                   keyCharacterSlots.empty() && cm < 260u) &&
                 !(policy_.strictBossHoardFloor && maxManaFn() <= 600u && mapPopCount == 5u &&
                   keyCharacterSlots.empty() && playerSummons.size() >= 1u && cm < 450u) &&
                 !knossosOpeningBlitz &&
                 !(policy_.strictBossHoardFloor && isDinasEmrys &&
                   combatSummons.size() >= 2u && cm < 520u &&
                   [&]() {
                     const auto &scP2 = session.continuation();
                     for (const auto &act : session.actors()) {
                       if (act.slot != 0u && act.isWizard && !act.exited &&
                           act.slot < scP2.world.creatures.size() &&
                           !isLiving(scP2.world.creatures[act.slot]) &&
                           scP2.world.creatures[act.slot].ai.maximumHealth >= 1200u)
                         return true;
                     }
                     return false;
                   }()) &&
                 (fromSav ||
                  combatSummons.size() <
                      (hasFlat5PoPKnightEscort ? 3u : (unguardedPoPCount <= 1u ? 2u : 3u)) ||
                  (policy_.strictBossHoardFloor && !rechargingMana &&
                   (maxManaFn() <= 600u || mapPopCount == 8u) &&
                   cm >= 300u && combatSummons.size() < 4u) ||
                  (!allyNearForSummon && unguardedPoPCount > 1u &&
                   nearCombatSummons < 2u && combatSummons.size() < 5u))) {
        const unsigned combatSp = pickCombatSummonSpell(allyNearForSummon);
        if (combatSp != 0u) {
          const bool savOpenPortalReserve =
              (fromSav && !session.portals().empty() && spellLearned(84u));
          const unsigned savReserve =
              savOpenPortalReserve
                  ? 120u
                  : (spellLearned(84u)
                         ? (spellCost(84u) + (spellLearned(41u) ? spellCost(41u) : 0u) + 6u)
                         : (spellLearned(41u) ? (spellCost(41u) + 12u) : 6u));
          const unsigned escortReserve =
              (!keyCharacterSlots.empty() ? policy_.escortCureManaReserve : 0u);
          const unsigned openPortalEscortReserve =
              (!fromSav && !session.portals().empty() && !keyCharacterSlots.empty()) ? 55u : 0u;
          const unsigned survReserve =
              std::max({escortReserve, policy_.savSurvivalManaReserve, openPortalEscortReserve});
          const unsigned reserveNear =
              fromSav ? std::max(savReserve, survReserve) : (95u + survReserve);
          const unsigned reserveMore =
              fromSav ? (std::max(savReserve, survReserve) + 8u) : (150u + survReserve);
          if ((nearCombatSummons < 2u || fromSav) && cm >= spellCost(combatSp) + reserveNear &&
              (!savOpenPortalReserve || combatSummons.size() < 2u))
            summonSpell = combatSp;
          else if ((combatSummons.size() <
                        (hasFlat5PoPKnightEscort ? 3u : (unguardedPoPCount <= 1u ? 2u : 3u)) ||
                    (policy_.strictBossHoardFloor && !(isDinasEmrys && balgurEncounter) &&
                     !rechargingMana && cm >= 300u && combatSummons.size() < 4u)) &&
                   cm >= spellCost(combatSp) + reserveMore)
            summonSpell = combatSp;
        }
      }
      if (summonSpell != 0u) {
        bool nearBalgurNoSummon = false;
        if (balgurEncounter) {
          const auto &sc = session.continuation();
          for (unsigned h : curHostiles) {
            if (h < sc.world.creatures.size() && isLiving(sc.world.creatures[h]) &&
                sc.world.creatures[h].ai.type == 0u &&
                sc.world.creatures[h].ai.maximumHealth >= 2800u &&
                sc.world.creatures[h].ai.maximumHealth < 5000u &&
                chebDistXY(wizPos, sc.world.creatures[h].ai.position, dims) <= 14) {
              nearBalgurNoSummon = true;
              break;
            }
          }
        }
        const bool overlordSummonSpread =
            (isOverlordArena || balgurEncounter || policy_.overlordFlyKite);
        const int tryMinR =
            overlordSummonSpread ? (1 + static_cast<int>((tick / 24u) % 4u)) : 1;
        bool summonCastOk = false;
        if ((balgurEncounter || (maxManaFn() > 600u && isOverlordArena)) && !nearBalgurNoSummon) {
          for (int dzOff : {0, -2, -4, -6}) {
            const cs::model::Cell probeCenter{
                wizPos.x, wizPos.y, std::max(2, wizPos.z + dzOff)};
            for (int rTry = 0; rTry < 6 && !summonCastOk; ++rTry) {
              const int mr = 1 + ((tryMinR - 1 + rTry) % 6);
              if (auto sp = findLegalStandNearCell(session, 0u, probeCenter, 8, false,
                                                   /*minRadius=*/mr)) {
                if (tryCast(summonSpell, std::nullopt, game::Point{sp->x, sp->y, sp->z})) {
                  lastSummonTick = tick;
                  summonCastOk = true;
                }
              }
            }
            if (summonCastOk)
              break;
          }
        }
        if (!summonCastOk && !balgurEncounter && !(maxManaFn() > 600u && isOverlordArena)) {
          auto spot = findLegalStandNearCell(session, 0u, wizPos, isOverlordArena ? 5 : 4, false,
                                             /*minRadius=*/tryMinR);
          if (!spot && (isOverlordArena ||
                        (policy_.overlordFlyKite && !rechargingMana && cm >= 400u)))
            spot = findLegalStandNearCell(session, 0u, wizPos, 7, false, /*minRadius=*/1);
          if (!spot && (fromSav || (maxManaFn() > 600u && summonSpell == 1u && rechargingMana))) {
            for (int dzOff : {-2, -4, -6, -8}) {
              const cs::model::Cell probe{wizPos.x, wizPos.y, std::max(2, wizPos.z + dzOff)};
              if (auto s2 = findLegalStandNearCell(session, 0u, probe, 7, false, /*minRadius=*/1)) {
                spot = s2;
                break;
              }
            }
          }
          if (spot) {
            if (tryCast(summonSpell, std::nullopt, game::Point{spot->x, spot->y, spot->z})) {
              lastSummonTick = tick;
              summonCastOk = true;
            }
          }
          // Raised 1x1 PoP pedestals (Greek R4/R8/R10, Medieval R10) can reject the closest r=1
          // tile via pedestal/LOS checks ("Summon unavailable"). Probe surrounding lower z-layers
          // and radii so Brownie PoP-holder deployment never stalls indefinitely on a pedestal!
          if (!summonCastOk && (maxManaFn() <= 600u || mapPopCount >= 8u) &&
              (policy_.enableBossHoardBurst || policy_.enableStuckCellBlacklist ||
               policy_.popSniperClearHarasser)) {
            for (int dzOff : {0, -1, -2, -3}) {
              const cs::model::Cell probe{wizPos.x, wizPos.y, std::max(1, wizPos.z + dzOff)};
              for (int mr = 1; mr <= 5 && !summonCastOk; ++mr) {
                if (auto alt = findLegalStandNearCell(session, 0u, probe, 7, false,
                                                      /*minRadius=*/mr)) {
                  if (spot && *alt == *spot)
                    continue;
                  if (tryCast(summonSpell, std::nullopt, game::Point{alt->x, alt->y, alt->z})) {
                    lastSummonTick = tick;
                    summonCastOk = true;
                  }
                }
              }
              if (summonCastOk)
                break;
            }
          }
        }
      }
    }

    // Re-prune critical/exitGate sets whenever events complete so satisfied OR-branches
    // (e.g. Greek R4 Centaur branch E59 after Redcap branch E50->E109 already deployed Gaea!)
    // stop competing with the active main-quest objective!
    const std::size_t curCompletedCount = session.runner().completedEventCount();
    if (curCompletedCount != lastCompletedCountForCrit) {
      lastCompletedCountForCrit = curCompletedCount;
      // Only clear blacklistedPoPs on high-mountain Overlord arenas when events complete (clearing
      // an Overlord re-opens previously contested PoPs!); keep cliff PoPs blacklisted elsewhere.
      if (isOverlordArena || balgurEncounter)
        blacklistedPoPs.clear();
      blacklistedSprites.clear();
      // Extend portal bypass whenever a bunker/puzzle terrain switch completes on Celtic so
      // multi-switch chains (e.g. Celtic R7 E25->E91->E93->E100->E102) finish in one clean pass!
      if (maxManaFn() < 500u && tick < portalBypassUntilTick) {
        portalBypassUntilTick = std::max(portalBypassUntilTick, tick + 2600u);
      }
      critSets = computePortalCriticalEvents(loaded.script, opts.difficulty,
                                             loaded.missionConfig.playerName, &session.runner());
      criticalEvents = critSets.critical;
      exitGateEvents = critSets.exitGate;
      for (std::uint32_t dynEv : state_.dynamicTerrainUnlockEvents) {
        if (!session.runner().isCompleted(dynEv))
          criticalEvents.insert(dynEv);
      }
    }
    // Structural Capability #1: Proactive terrain-unlock dependency expansion
    // when switches are prioritized or when the portal / critical goal is sealed off.
    if (policy_.enableTerrainUnlockGraph && policy_.prioritizeSwitchesOverCombat && tick == 5u) {
      (void)augmentCriticalEventsForTerrainUnlock(
          loaded.script, opts.difficulty, loaded.missionConfig.playerName, session.runner(),
          criticalEvents, state_.dynamicTerrainUnlockEvents);
    }

    //    (d) Playguide Tactical Mission Artifacts (exact PE32 objects.cfg dispatch) — strictly opt-in!
    if (policy_.enableTacticalArtifacts) {
      const auto &sc = session.continuation();
      unsigned ctrlLim = 32u;
      if (sc.native.wizards && !sc.native.wizards->controllers.empty())
        ctrlLim = sc.native.wizards->controllers[0].spellbook.controlLimit;
      if (auto artChoice = chooseTacticalArtifactActivation(
              session, state_, policy_, wizPos, curManaFn(), maxManaFn(),
              static_cast<unsigned>(playerSummons.size()), ctrlLim, curHostiles, combatSummons,
              state_.squadBurstActive)) {
        if (tape.enabled()) {
          const auto contBefore = session.continuation();
          if (session.activateInventoryArtifact(0u, artChoice->inventoryIndex)) {
            tape.recordUseItem(currentStepTick + 1u, contBefore, 0u, artChoice->inventoryIndex);
            state_.lastTacticalArtifactTick = tick;
          }
        } else if (session.activateInventoryArtifact(0u, artChoice->inventoryIndex)) {
          state_.lastTacticalArtifactTick = tick;
        }
      }
    }

    //    (e) Playguide Control & Counter Spells (Disenchant 43, Tangle Vine 35,
    //        Unsummon 60, Totem of Life 69, Totem of Fear 91) — strictly opt-in!
    if (policy_.enablePlayguideControlSpells && !needUrgentSelfCure) {
      const auto &sc = session.continuation();
      unsigned ctrlLim = 32u;
      if (sc.native.wizards && !sc.native.wizards->controllers.empty())
        ctrlLim = sc.native.wizards->controllers[0].spellbook.controlLimit;
      std::set<unsigned> protectedSlots;
      for (const auto &act : session.actors()) {
        if (act.slot != 0u && !act.exited && act.keyCharacter &&
            state_.deadRequiredForPortal.count(toLower(act.name)) == 0u) {
          protectedSlots.insert(act.slot);
        }
      }
      const std::vector<cs::model::Cell> emptyPoPs;
      const auto &ppList = loaded.profile.mps ? loaded.profile.mps->powerPoints : emptyPoPs;
      if (auto ctrlAct = evaluatePlayguideControlCast(
              session, state_, policy_, wizPos, curManaFn(), maxManaFn(),
              static_cast<unsigned>(playerSummons.size()), ctrlLim, curHostiles, playerSummons,
              protectedSlots, rechargingMana, ppList)) {
        if (tryCast(ctrlAct->spellId, ctrlAct->targetHandle, ctrlAct->targetCell)) {
          if (ctrlAct->spellId == 43u)
            state_.lastDisenchantTick = tick;
          else if (ctrlAct->spellId == 35u)
            state_.lastTangleTick = tick;
          else if (ctrlAct->spellId == 60u)
            state_.lastUnsummonTick = tick;
          else if (ctrlAct->spellId == 69u || ctrlAct->spellId == 91u)
            state_.lastTotemTick = tick;
        }
      }
    }

    // Re-snapshot read-only continuation AFTER all Phase 4 mutations (ZERO dangling refs!)
    const unsigned curMana = curManaFn();
    const unsigned maxMana = maxManaFn();
    const auto &c = session.continuation();
    const auto wiz = c.world.creatures[0];

    // 5. Choose the highest-priority live 3D objective!
    enum class GoalKind {
      none,
      portal,
      moveCell,
      killActor,
      pickupObject,
      dropArtifact,
      interactDoor,
      rechargePoP
    };
    GoalKind goalKind = GoalKind::none;
    cs::model::Cell goalCell = wizPos;
    unsigned goalActorSlot = UINT32_MAX;
    std::uint32_t goalDoorId = 0u;
    std::uint32_t goalEventId = 0u;
    std::int32_t goalArtId = 0;
    bool goalNeedsCreature = false;

    const bool exitGateBlocked = isExitGatePending();

    // If a portal-wall COLLAPSE trap (e.g. Medieval R4 E113/E132 MS00 Shut In Portal) just
    // completed while portal bypass was active, stop bypassing immediately and walk into the portal!
    if ((maxMana > 600u || (fromSav && hasPortalCollapseTrap)) && !exitGateBlocked &&
        tick < portalBypassUntilTick) {
      for (const auto &ev : events) {
        if (ev.valid && session.runner().isCompleted(ev.id) &&
            ev.type == ScenarioEventType::trap && ev.trap.terrainEvent &&
            iequals(*ev.trap.terrainEvent, "collapse") && ev.trap.trapTargetLocation &&
            toLower(*ev.trap.trapTargetLocation).find("portal") != std::string::npos) {
          portalBypassUntilTick = 0u;
          portalStallTicks = 0u;
          bestPortalDist = INT32_MAX;
          break;
        }
      }
    }

    // Priority A: Open exit portal (unless exit gate is pending OR sealed gates stalled us,
    // e.g. Medieval R1 Carbonek where Super Croc/Wraith must die to unlock bridge gates)!
    // When multiple portals are open (e.g. Medieval R8 Salisbury Plain), choose the nearest
    // portal NOT guarded by an unkillable 5000+-HP scripted boss.
    if (!exitGateBlocked && tick >= portalBypassUntilTick) {
      int bestOpenScore = INT32_MAX;
      std::optional<cs::model::Cell> bestOpenStand;
      std::uint32_t bestOpenEvId = 0u;
      for (const auto &portal : session.portals()) {
        if (!portal.open)
          continue;
        auto stand = session.resolvePortalEntryStand(portal);
        if (policy_.strictBossHoardFloor &&
            portal.entryStarted && !portal.exitCharacter.empty() &&
            !iequals(portal.exitCharacter, playerLower) &&
            chebDistXY(wizPos, portal.arenaPosition, dims) >= 2 &&
            (!stand || stand->z < portal.arenaPosition.z)) {
          stand = portal.arenaPosition;
        }
        if (stand) {
          int score = dist3D(wizPos, *stand, dims) + std::abs(wizPos.z - stand->z) * 6;
          for (unsigned h : curHostiles) {
            if (h < c.world.creatures.size() && isLiving(c.world.creatures[h]) &&
                c.world.creatures[h].ai.maximumHealth >= 5000u &&
                chebDistXY(c.world.creatures[h].ai.position, *stand, dims) <= 14) {
              score += 250;
            }
          }
          if (score < bestOpenScore) {
            bestOpenScore = score;
            bestOpenStand = *stand;
            bestOpenEvId = portal.eventId;
          }
        }
      }
      if (bestOpenStand) {
        const auto stand = bestOpenStand;
        const int pd = dist3D(wizPos, *stand, dims) + std::abs(wizPos.z - stand->z) * 6;
        if (pd < bestPortalDist) {
          bestPortalDist = pd;
          portalStallTicks = 0u;
        } else if (stagnantMoveTicks >= 12u) {
          portalStallTicks += 4u;
        } else if (wiz.ai.motion != 0u && stagnantMoveTicks == 0u && portalStallTicks > 0u) {
          --portalStallTicks;
        }
        bool hasPortalSwitchTrap = false;
        for (const auto &ev : events) {
          if (!ev.valid || session.runner().isCompleted(ev.id) ||
              ev.type != ScenarioEventType::trap || ev.trap.trapSpell.has_value())
            continue;
          const auto &cond = ev.conditions;
          const std::optional<std::string> locOpt =
              (cond.triggerLocation && !cond.triggerLocation->empty())
                  ? cond.triggerLocation
                  : ((cond.dependentLocation && !cond.dependentLocation->empty() &&
                      !cond.notAtLocation.value_or(false))
                         ? cond.dependentLocation
                         : std::nullopt);
          if (!locOpt)
            continue;
          for (const auto &box : loaded.areas.findAreas(*locOpt)) {
            const auto center = box.center(dims.x, dims.y);
            if (chebDistXY({center.x, center.y, center.z}, *stand, dims) <= 32) {
              hasPortalSwitchTrap = true;
              break;
            }
          }
          if (hasPortalSwitchTrap)
            break;
        }
        const bool bypassPortalNow =
            !(fromSav && (wiz.ai.flying != 0 || wiz.flag104 != 0u)) &&
            !(policy_.strictBossHoardFloor && maxMana >= 500u && maxMana <= 600u &&
              mapPopCount == 4u && !keyCharacterSlots.empty()) &&
            ((hasPortalSwitchTrap && portalStallTicks >= (fromSav && !hasPortalCollapseTrap && spellLearned(84u) ? 360u : 160u) &&
              chebDistXY(wizPos, *stand, dims) >= 2) ||
             (fromSav && !spellLearned(84u) && !spellLearned(55u) &&
              portalStallTicks >= 160u && chebDistXY(wizPos, *stand, dims) >= 2) ||
             (portalStallTicks >= 160u && std::abs(wizPos.z - stand->z) >= 4 &&
              chebDistXY(wizPos, *stand, dims) <= 10) ||
             (portalStallTicks >= 360u && nearestHostileDist > 2 &&
              chebDistXY(wizPos, *stand, dims) > 5));
        if (bypassPortalNow) {
          portalBypassUntilTick = tick + (maxMana < 500u ? 2600u : 1200u);
          portalStallTicks = 0u;
          bestPortalDist = INT32_MAX;
          if (policy_.enableTerrainUnlockGraph) {
            (void)augmentCriticalEventsForTerrainUnlock(
                loaded.script, opts.difficulty, loaded.missionConfig.playerName, session.runner(),
                criticalEvents, state_.dynamicTerrainUnlockEvents);
          }
        } else {
          goalKind = GoalKind::portal;
          goalCell = *stand;
          goalEventId = bestOpenEvId;
        }
      }
    }

    // Priority A1.5: If Cornelius is already right next to (<= 12 XY tiles) a critical quest
    // artifact on the ground (e.g. Medieval R9 Emerald Tablet at (0,60,9) which immediately
    // opens the exit portal!), grab it BEFORE hiking back across the map to heal an ally!
    if (goalKind == GoalKind::none) {
      for (const auto &ev : events) {
        if (!ev.valid || !isDifficultyAllowed(ev, opts.difficulty) ||
            session.runner().isCompleted(ev.id) || criticalEvents.count(ev.id) == 0u ||
            ev.type == ScenarioEventType::diplomacy || !completeDepsReady(ev))
          continue;
        std::optional<std::int32_t> art;
        if (ev.conditions.dependentArtefact && *ev.conditions.dependentArtefact > 0 &&
            session.gainedItems().count(*ev.conditions.dependentArtefact) == 0u)
          art = *ev.conditions.dependentArtefact;
        else if (ev.command.charactersArtefact && *ev.command.charactersArtefact > 0 &&
                 session.gainedItems().count(*ev.command.charactersArtefact) == 0u)
          art = *ev.command.charactersArtefact;
        if (!art)
          continue;
        for (const auto &wo : c.native.worldObjects) {
          if (wo.active && static_cast<std::int32_t>(wo.objectType) == *art &&
              chebDistXY(wizPos, wo.position, dims) <= 12) {
            goalKind = GoalKind::pickupObject;
            goalCell = wo.position;
            goalEventId = ev.id;
            break;
          }
        }
        if (goalKind != GoalKind::none)
          break;
      }
    }

    // Priority A1.6: If an open exit portal is currently bypassed (sealed castle/bunker switch
    // walls, e.g. Medieval R4 Altaripa E101/E104/E112 or Celtic R7 bunker doors!), step on the
    // portal-local non-lethal terrain switches BEFORE Priority A2 (allyThreatToIntercept) can
    // lock onto a boss standing behind a sealed wall!
    if (goalKind == GoalKind::none && !exitGateBlocked && tick < portalBypassUntilTick) {
      std::optional<cs::model::Cell> blockedPortalPos;
      for (const auto &p : session.portals()) {
        if (p.open) {
          blockedPortalPos = p.arenaPosition;
          break;
        }
      }
      if (blockedPortalPos) {
        const bool groundedForSwitch = (!wiz.ai.flying && wiz.flag104 == 0u);
        for (int pass = 0; pass < 4 && goalKind == GoalKind::none; ++pass) {
          int bestSwDist = INT32_MAX;
          for (const auto &ev : events) {
            if (!ev.valid || !isDifficultyAllowed(ev, opts.difficulty) ||
                session.runner().isCompleted(ev.id))
              continue;
            if (ev.type != ScenarioEventType::trap || ev.trap.trapSpell.has_value())
              continue;
            if (!completeDepsReady(ev))
              continue;
            if (pass < 3 || fromSav) {
              const auto cdIt = triggerCooldownUntil.find(ev.id);
              if (cdIt != triggerCooldownUntil.end() && tick < cdIt->second)
                continue;
            }
            const auto &cond = ev.conditions;
            if ((maxMana > 600u || fromSav) && cond.triggerArmy && !cond.triggerArmy->empty() &&
                !iequals(*cond.triggerArmy, loaded.missionConfig.playerArmy))
              continue; // Skip enemy-only trap switches (e.g. Medieval R4 E131 KreepinSocks)!
            const std::optional<std::string> locOpt =
                (cond.triggerLocation && !cond.triggerLocation->empty())
                    ? cond.triggerLocation
                    : ((cond.dependentLocation && !cond.dependentLocation->empty() &&
                        !cond.notAtLocation.value_or(false))
                           ? cond.dependentLocation
                           : std::nullopt);
            if (!locOpt)
              continue;
            bool unlocksPortalWall = false;
            bool unlocksGateWall = false;
            bool unlocksPopGate = false;
            if (maxMana < 500u) {
              // Skip decoy switches that only spawn monster traps (e.g. Celtic R7 E96 Redcap trap!)
              // and do not open/destroy/collapse any bunker door!
              bool opensDoor =
                  (ev.trap.terrainEvent &&
                   (iequals(*ev.trap.terrainEvent, "collapse") ||
                    iequals(*ev.trap.terrainEvent, "destruction")));
              if (!opensDoor) {
                for (const auto &cev : events) {
                  if (!cev.valid || session.runner().isCompleted(cev.id) ||
                      cev.type != ScenarioEventType::trap || !cev.trap.terrainEvent ||
                      (!iequals(*cev.trap.terrainEvent, "collapse") &&
                       !iequals(*cev.trap.terrainEvent, "destruction")))
                    continue;
                  if (std::find(cev.completeIds.begin(), cev.completeIds.end(), ev.id) !=
                      cev.completeIds.end()) {
                    opensDoor = true;
                    break;
                  }
                }
              }
              if (!opensDoor)
                continue;
            }
            if (pass <= 1 && (maxMana > 600u || (fromSav && hasPortalCollapseTrap))) {
              // On Medieval switch puzzles (e.g. R4 Altaripa: E99 Floor Switch 3 -> E100 PoP Gate
              // frees KreepinSocks to hit E131 -> E132 Shut In Portal!), skip decoy switches
              // (E101/E104) and already-collapsed targets (e.g. E112/E113 after E132 collapsed Shut In Portal).
              bool unlocksCollapse =
                  (ev.trap.terrainEvent && iequals(*ev.trap.terrainEvent, "collapse"));
              if (!unlocksCollapse) {
                for (const auto &cev : events) {
                  if (!cev.valid || session.runner().isCompleted(cev.id) ||
                      cev.type != ScenarioEventType::trap || !cev.trap.terrainEvent ||
                      !iequals(*cev.trap.terrainEvent, "collapse"))
                    continue;
                  if (std::find(cev.completeIds.begin(), cev.completeIds.end(), ev.id) !=
                      cev.completeIds.end()) {
                    bool alreadyCollapsedByTwin = false;
                    if (cev.trap.trapTargetLocation) {
                      for (const auto &tev : events) {
                        if (tev.valid && session.runner().isCompleted(tev.id) &&
                            tev.type == ScenarioEventType::trap && tev.trap.terrainEvent &&
                            iequals(*tev.trap.terrainEvent, "collapse") &&
                            tev.trap.trapTargetLocation &&
                            iequals(*tev.trap.trapTargetLocation, *cev.trap.trapTargetLocation)) {
                          alreadyCollapsedByTwin = true;
                          break;
                        }
                      }
                    }
                    if (alreadyCollapsedByTwin)
                      continue;
                    unlocksCollapse = true;
                    if (cev.trap.trapTargetLocation) {
                      const std::string tl = toLower(*cev.trap.trapTargetLocation);
                      if (tl.find("pop gate") != std::string::npos)
                        unlocksPopGate = true;
                      if (tl.find("last gate") != std::string::npos)
                        unlocksGateWall = true;
                      if (tl.find("portal") != std::string::npos)
                        unlocksPortalWall = true;
                    }
                    break;
                  }
                }
              }
              if (!unlocksCollapse)
                continue;
            }
            if (pass == 0) {
              if (!(maxMana > 600u || (fromSav && hasPortalCollapseTrap))) {
                if (locOpt->find("Portal") == std::string::npos &&
                    locOpt->find("portal") == std::string::npos)
                  continue; // Always hit Portal Switches (E101/E104/E112) before optional gates!
              } else if (!unlocksPopGate && !unlocksGateWall && !unlocksPortalWall) {
                continue; // Pass 0: hit PoP Gate (E99), Portal Wall (E112), & Gate Out (E94) first!
              }
            }
            for (const auto &box : loaded.areas.findAreas(*locOpt)) {
              if (auto stand = findStandInBox(session, 0u, box, false)) {
                if (pass == 1 && groundedForSwitch && std::abs(stand->z - wizPos.z) > 2)
                  continue; // Try same-floor switches before z=14 battlements!
                if (chebDistXY(*stand, *blockedPortalPos, dims) <= 32) {
                  const int swDist =
                      chebDistXY(*stand, wizPos, dims) - (ev.id == lastGoalId ? 12 : 0) -
                      (unlocksGateWall ? 500
                                       : (unlocksPortalWall ? 300 : (unlocksPopGate ? 100 : 0)));
                  const bool scoreAllSwitches = (maxMana > 600u || (fromSav && hasPortalCollapseTrap));
                  if (!scoreAllSwitches || swDist < bestSwDist) {
                    bestSwDist = swDist;
                    goalKind = GoalKind::moveCell;
                    goalCell = *stand;
                    goalEventId = ev.id;
                    goalNeedsCreature =
                        (cond.excludeCreatureType && *cond.excludeCreatureType == 0) ||
                        (cond.triggerCreatureType && *cond.triggerCreatureType > 0);
                  }
                  if (!scoreAllSwitches)
                    break;
                }
              }
            }
            if (!(maxMana > 600u || (fromSav && hasPortalCollapseTrap)) && goalKind != GoalKind::none)
              break;
          }
        }
        if ((maxMana < 500u || fromSav) && goalKind == GoalKind::none) {
          // All portal-local bunker switches have completed or cooled down -> head straight into portal!
          portalBypassUntilTick = 0u;
          portalStallTicks = 0u;
          bestPortalDist = INT32_MAX;
        }
      }
    }

    // Composable Escort-Tether, Squad Rally-and-Burst, Boss Hoard-and-Burst & Pre-Aggro Staging
    BossHoardBurstPlan hoardBurstPlan;
    PreAggroStagingPlan preAggroPlan;
    {
      const auto &tc = session.continuation();
      const auto escortStatus =
          assessEscortStatus(session, state_, policy_, wizPos, spellLearned(41u), spellCost(41u));
      const auto squadStatus =
          assessSquadAndBoss(session, state_, policy_, wizPos, curManaFn(), maxManaFn(),
                             escortStatus.protectedKeySlots);
      hoardBurstPlan =
          assessBossHoardBurst(session, state_, policy_, squadStatus, wizPos, curManaFn(),
                               maxManaFn(), nearestHostileDist);
      preAggroPlan = assessPreAggroStaging(
          session, loaded.script, opts.difficulty, state_, policy_, curManaFn(), maxManaFn(),
          squadStatus.combatSummons.size(), squadStatus.focusTargetSlot != UINT32_MAX);

      if (policy_.enableEscortTether && goalKind == GoalKind::none) {
        if (escortStatus.escortThreatSlot != UINT32_MAX && escortStatus.escortThreatDist <= 8 &&
            escortStatus.escortThreatSlot < tc.world.creatures.size() &&
            tc.world.creatures[escortStatus.escortThreatSlot].ai.maximumHealth < 5000u) {
          goalKind = GoalKind::killActor;
          goalActorSlot = escortStatus.escortThreatSlot;
          goalCell = tc.world.creatures[escortStatus.escortThreatSlot].ai.position;
        } else if (escortStatus.shouldTetherToEscort && escortStatus.tetherCell) {
          goalKind = GoalKind::moveCell;
          goalCell = *escortStatus.tetherCell;
        }
      }

      if (policy_.enablePreAggroStaging && preAggroPlan.preferBossBeforeRescue &&
          goalKind == GoalKind::none && squadStatus.focusTargetSlot != UINT32_MAX &&
          squadStatus.focusTargetSlot < tc.world.creatures.size() &&
          !hoardBurstPlan.hoardMana && session.portals().empty()) {
        goalKind = GoalKind::killActor;
        goalActorSlot = squadStatus.focusTargetSlot;
        goalCell = tc.world.creatures[squadStatus.focusTargetSlot].ai.position;
      }

      if ((policy_.enableSquadRallyBurst || policy_.enableBossHoardBurst) &&
          squadStatus.focusTargetSlot != UINT32_MAX) {
        if ((squadStatus.shouldHoldAtRally || hoardBurstPlan.hoardMana) &&
            squadStatus.rallyCell && tick >= state_.squadLastRallyTick + 24u) {
          for (unsigned sSlot : squadStatus.combatSummons) {
            if (chebDistXY(tc.world.creatures[sSlot].ai.position, *squadStatus.rallyCell, dims) > 5)
              (void)tryMove(sSlot, *squadStatus.rallyCell);
          }
          state_.squadLastRallyTick = tick;
        } else if (squadStatus.burstWindowActive || hoardBurstPlan.burstWindowActive) {
          for (unsigned sSlot : squadStatus.combatSummons)
            (void)tryTarget(sSlot, squadStatus.focusTargetSlot);
        }
      }
    }

    // Priority A2: Rush to heal/protect an injured or threatened allied KeyCharacter (e.g. Lucan/Ariadne/Lancelot)!
    if (goalKind == GoalKind::none && urgentAllyToHeal < c.world.creatures.size() &&
        !(maxMana > 600u && mapPopCount >= 9u && balgurEncounter &&
          chebDistXY(wizPos, c.world.creatures[urgentAllyToHeal].ai.position, dims) <= 10)) {
      const auto &allyObj = c.world.creatures[urgentAllyToHeal];
      const auto allyPos = allyObj.ai.position;
      const bool allyCriticalHp =
          (allyObj.ai.health * 100u < allyObj.ai.maximumHealth * 60u);
      // If ally is critically low (< 60% HP), rush directly to Cure them FIRST! Otherwise clear
      // nearby threats attacking them.
      unsigned threatToAlly = UINT32_MAX;
      int bestThreatDist = 12;
      if (!allyCriticalHp &&
          !(maxMana > 600u && mapPopCount >= 9u && balgurEncounter &&
            (rechargingMana || curMana < 180u))) {
        for (unsigned h : curHostiles) {
          if (c.world.creatures[h].ai.maximumHealth >= 5000u)
            continue;
          if (hasFlat5PoPKnightEscort && h < c.maintenance.size() &&
              c.maintenance[h].status8cd > 0)
            continue;
          const int hd = chebDistXY(allyPos, c.world.creatures[h].ai.position, dims);
          if (hd < bestThreatDist) {
            bestThreatDist = hd;
            threatToAlly = h;
          }
        }
      }
      const bool sewerEscapeOpenPortal =
          (!fromSav && policy_.enableStaticTerrainBfsFallback && !session.portals().empty() &&
           !hasPortalCollapseTrap && exitGateBlocked &&
           (wizPos.z <= 3 || curMana < 40u));
      const bool skipWeakThreatDuringHoardRecharge =
          (rechargingMana && policy_.strictBossHoardFloor && maxMana > 600u &&
           mapPopCount == 8u && !keyCharacterSlots.empty() &&
           curMana < 460u && threatToAlly != UINT32_MAX &&
           threatToAlly < c.world.creatures.size() &&
           c.world.creatures[threatToAlly].ai.type != 0u &&
           (c.world.creatures[threatToAlly].ai.type == 15u ||
            c.world.creatures[threatToAlly].ai.maximumHealth <= 220u));
      if (!sewerEscapeOpenPortal && !skipWeakThreatDuringHoardRecharge &&
          threatToAlly != UINT32_MAX &&
          chebDistXY(wizPos, allyPos, dims) <= 14) {
        goalKind = GoalKind::killActor;
        goalActorSlot = threatToAlly;
        goalCell = c.world.creatures[threatToAlly].ai.position;
      } else if (!sewerEscapeOpenPortal && !skipWeakThreatDuringHoardRecharge) {
        goalKind = GoalKind::moveCell;
        goalCell = allyPos;
      }
    } else if (goalKind == GoalKind::none && allyThreatToIntercept != UINT32_MAX &&
               !(!fromSav && policy_.enableStaticTerrainBfsFallback &&
                 !session.portals().empty() && !hasPortalCollapseTrap && exitGateBlocked &&
                 (wizPos.z <= 3 || curMana < 40u)) &&
               allyThreatToIntercept < c.world.creatures.size() &&
               c.world.creatures[allyThreatToIntercept].ai.type == 0u &&
               !(policy_.strictBossHoardFloor && maxMana > 600u && mapPopCount == 8u &&
                 !keyCharacterSlots.empty() &&
                 c.world.creatures[allyThreatToIntercept].ai.maximumHealth < 950u) &&
               c.world.creatures[allyThreatToIntercept].ai.maximumHealth < 5000u) {
      // Proactively eliminate any hostile wizard closing in on an allied KeyCharacter (e.g. Percival in Greek R7)!
      goalKind = GoalKind::killActor;
      goalActorSlot = allyThreatToIntercept;
      goalCell = c.world.creatures[allyThreatToIntercept].ai.position;
    }

    std::optional<std::pair<unsigned, cs::model::Cell>> allyMoveOrder;

    // Immediately dispatch flying Phoenixes AND (when NOT escorting allies to an open exit
    // portal!) healthy player-owned KeyCharacter warriors (Lancelot in Medieval R9/R10/R14)
    // to intercept any hostile attacking an allied KeyCharacter! Pull wounded or post-gate
    // Lancelot back to Cornelius (Medieval R10), and step him aside if blocking Cornelius in
    // a narrow corridor (Medieval R9)!
    if (allyThreatToIntercept != UINT32_MAX && !predeployedZeroManaArmy) {
      for (unsigned s : combatSummons)
        (void)tryTarget(s, allyThreatToIntercept);
    }
    bool allyEscortPortalPending = false;
    if (!session.portals().empty() && exitGateBlocked) {
      for (const auto &ev : events) {
        if (!ev.valid || session.runner().isCompleted(ev.id) ||
            exitGateEvents.count(ev.id) == 0u)
          continue;
        if (ev.conditions.dependentCharacter && ev.conditions.dependentCharacterStatus &&
            !iequals(*ev.conditions.dependentCharacter, playerLower) &&
            toLower(*ev.conditions.dependentCharacterStatus) == "exited_from_battle") {
          allyEscortPortalPending = true;
          break;
        }
      }
    }
    if (!allyEscortPortalPending) {
      const auto &sc = session.continuation();
      bool wizStandingOnAnyPoP = false;
      if (loaded.profile.mps) {
        for (const auto &pp : loaded.profile.mps->powerPoints) {
          if (wizPos == pp) {
            wizStandingOnAnyPoP = true;
            break;
          }
        }
      }
      bool bossShieldedNow = false;
      if (startedZeroManaArmy && goalActorSlot < sc.execution.size() &&
          sc.execution[goalActorSlot].mitigation90 > 0u) {
        bossShieldedNow = true;
      }
      for (unsigned ks : keyCharacterSlots) {
        if (ks >= sc.world.creatures.size() || !isLiving(sc.world.creatures[ks]) ||
            sc.world.creatures[ks].ai.owner != 0)
          continue;
        const auto &ka = sc.world.creatures[ks];
        const bool woundedKey =
            (ka.ai.health * 100u < ka.ai.maximumHealth * 65u) || bossShieldedNow;
        if (stagnantMoveTicks >= 24u && !wizStandingOnAnyPoP &&
            chebDistXY(wizPos, ka.ai.position, dims) <= 2) {
          const int ox = std::clamp(ka.ai.position.x + 4, 1, dims.x - 2);
          const int oy = std::clamp(ka.ai.position.y + 4, 1, dims.y - 2);
          if (auto away = findLegalStandNearCell(session, ks, {ox, oy, ka.ai.position.z}, 3, false))
            (void)tryMove(ks, *away);
        } else if (woundedKey) {
          if (chebDistXY(ka.ai.position, wizPos, dims) > 4 &&
              (ka.ai.motion == 0u || ka.ai.behavior == 3u)) {
            if (auto spot = findLegalStandNearCell(session, ks, wizPos, 3, false))
              (void)tryMove(ks, *spot);
          }
        } else if (!predeployedZeroManaArmy && allyThreatToIntercept != UINT32_MAX &&
                   allyThreatToIntercept < sc.world.creatures.size() &&
                   (mapPopCount < 8u ||
                    (sc.world.creatures[allyThreatToIntercept].ai.type != 0u &&
                     chebDistXY(wizPos, sc.world.creatures[allyThreatToIntercept].ai.position,
                                dims) <= 10) ||
                    chebDistXY(wizPos, sc.world.creatures[allyThreatToIntercept].ai.position,
                               dims) <= 10) &&
                   std::abs(ka.ai.position.z - sc.world.creatures[allyThreatToIntercept].ai.position.z) <= 3 &&
                   ka.ai.target != int(allyThreatToIntercept)) {
          (void)tryTarget(ks, allyThreatToIntercept);
        } else if (!predeployedZeroManaArmy &&
                   std::abs(ka.ai.position.z - wizPos.z) <= 2 &&
                   chebDistXY(ka.ai.position, wizPos, dims) > ((mapPopCount == 8u && rechargingMana) ? 6 : 10) &&
                   (ka.ai.motion == 0u || (mapPopCount == 8u && rechargingMana &&
                                           chebDistXY(ka.destination, wizPos, dims) > 8))) {
          // Keep player-owned KeyCharacter warriors (Lancelot in Medieval R9/R10/R14) marching
          // with Cornelius instead of getting left behind or charging alone into hostile rooms!
          if (auto spot = findLegalStandNearCell(session, ks, wizPos, 3, false))
            (void)tryMove(ks, *spot);
        }
      }
    }

    // If any critical/exit-gate event requires a PLAYER-OWNED named actor (e.g. Lancelot in
    // Medieval R8!) to EXIT through an open portal, authentically walk them into the portal!
    if (!session.portals().empty()) {
      for (const auto &ev : events) {
        if (!ev.valid || !isDifficultyAllowed(ev, opts.difficulty) ||
            session.runner().isCompleted(ev.id))
          continue;
        if (criticalEvents.count(ev.id) == 0u && exitGateEvents.count(ev.id) == 0u)
          continue;
        if (!ev.conditions.dependentCharacter || !ev.conditions.dependentCharacterStatus)
          continue;
        if (iequals(*ev.conditions.dependentCharacter, playerLower) ||
            toLower(*ev.conditions.dependentCharacterStatus) != "exited_from_battle")
          continue;
        if (const auto *act = session.findActor(*ev.conditions.dependentCharacter);
            act && act->owner == 0 && !act->exited &&
            act->slot < session.continuation().world.creatures.size() &&
            isLiving(session.continuation().world.creatures[act->slot])) {
          const auto &ac = session.continuation().world.creatures[act->slot];
          if (ac.ai.motion == 0) {
            int bestPd = INT32_MAX;
            std::optional<cs::model::Cell> bestPortalCell;
            for (const auto &portal : session.portals()) {
              if (!portal.open)
                continue;
              if (auto stand = session.resolvePortalEntryStand(portal)) {
                const int pd = dist3D(ac.ai.position, *stand, dims);
                if (pd < bestPd) {
                  bestPd = pd;
                  bestPortalCell = *stand;
                }
              }
            }
            if (bestPortalCell)
              (void)tryMove(act->slot, *bestPortalCell);
          }
        }
      }
    }

    // If an open exit portal is currently bypassed (sealed castle/bunker exit switch doors,
    // e.g. Medieval R4 Altaripa E94/E101/E104 or Celtic R7 bunker doors!), immediately try
    // portal-local non-lethal terrain switches BEFORE wandering to alternate kill-boss paths!
    if (goalKind == GoalKind::none && !exitGateBlocked && tick < portalBypassUntilTick) {
      std::optional<cs::model::Cell> blockedPortalPos;
      for (const auto &p : session.portals()) {
        if (p.open) {
          blockedPortalPos = p.arenaPosition;
          break;
        }
      }
      if (blockedPortalPos) {
        const bool groundedForSwitch = (!wiz.ai.flying && wiz.flag104 == 0u);
        for (int pass = 0; pass < 4 && goalKind == GoalKind::none; ++pass) {
          int bestSwDist = INT32_MAX;
          for (const auto &ev : events) {
            if (!ev.valid || !isDifficultyAllowed(ev, opts.difficulty) ||
                session.runner().isCompleted(ev.id))
              continue;
            if (ev.type != ScenarioEventType::trap || ev.trap.trapSpell.has_value())
              continue;
            if (!completeDepsReady(ev))
              continue;
            if (pass < 3 || fromSav) {
              const auto cdIt = triggerCooldownUntil.find(ev.id);
              if (cdIt != triggerCooldownUntil.end() && tick < cdIt->second)
                continue;
            }
            const auto &cond = ev.conditions;
            if ((maxMana > 600u || fromSav) && cond.triggerArmy && !cond.triggerArmy->empty() &&
                !iequals(*cond.triggerArmy, loaded.missionConfig.playerArmy))
              continue; // Skip enemy-only trap switches (e.g. Medieval R4 E131 KreepinSocks)!
            const std::optional<std::string> locOpt =
                (cond.triggerLocation && !cond.triggerLocation->empty())
                    ? cond.triggerLocation
                    : ((cond.dependentLocation && !cond.dependentLocation->empty() &&
                        !cond.notAtLocation.value_or(false))
                           ? cond.dependentLocation
                           : std::nullopt);
            if (!locOpt)
              continue;
            bool unlocksPortalWall = false;
            bool unlocksGateWall = false;
            bool unlocksPopGate = false;
            if (maxMana < 500u) {
              // Skip decoy switches that only spawn monster traps (e.g. Celtic R7 E96 Redcap trap!)
              // and do not open/destroy/collapse any bunker door!
              bool opensDoor =
                  (ev.trap.terrainEvent &&
                   (iequals(*ev.trap.terrainEvent, "collapse") ||
                    iequals(*ev.trap.terrainEvent, "destruction")));
              if (!opensDoor) {
                for (const auto &cev : events) {
                  if (!cev.valid || session.runner().isCompleted(cev.id) ||
                      cev.type != ScenarioEventType::trap || !cev.trap.terrainEvent ||
                      (!iequals(*cev.trap.terrainEvent, "collapse") &&
                       !iequals(*cev.trap.terrainEvent, "destruction")))
                    continue;
                  if (std::find(cev.completeIds.begin(), cev.completeIds.end(), ev.id) !=
                      cev.completeIds.end()) {
                    opensDoor = true;
                    break;
                  }
                }
              }
              if (!opensDoor)
                continue;
            }
            if (pass <= 1 && (maxMana > 600u || (fromSav && hasPortalCollapseTrap))) {
              // On Medieval switch puzzles (e.g. R4 Altaripa: E99 Floor Switch 3 -> E100 PoP Gate
              // frees KreepinSocks to hit E131 -> E132 Shut In Portal!), skip decoy switches
              // (E101/E104) and already-collapsed targets (e.g. E112/E113 after E132 collapsed Shut In Portal).
              bool unlocksCollapse =
                  (ev.trap.terrainEvent && iequals(*ev.trap.terrainEvent, "collapse"));
              if (!unlocksCollapse) {
                for (const auto &cev : events) {
                  if (!cev.valid || session.runner().isCompleted(cev.id) ||
                      cev.type != ScenarioEventType::trap || !cev.trap.terrainEvent ||
                      !iequals(*cev.trap.terrainEvent, "collapse"))
                    continue;
                  if (std::find(cev.completeIds.begin(), cev.completeIds.end(), ev.id) !=
                      cev.completeIds.end()) {
                    bool alreadyCollapsedByTwin = false;
                    if (cev.trap.trapTargetLocation) {
                      for (const auto &tev : events) {
                        if (tev.valid && session.runner().isCompleted(tev.id) &&
                            tev.type == ScenarioEventType::trap && tev.trap.terrainEvent &&
                            iequals(*tev.trap.terrainEvent, "collapse") &&
                            tev.trap.trapTargetLocation &&
                            iequals(*tev.trap.trapTargetLocation, *cev.trap.trapTargetLocation)) {
                          alreadyCollapsedByTwin = true;
                          break;
                        }
                      }
                    }
                    if (alreadyCollapsedByTwin)
                      continue;
                    unlocksCollapse = true;
                    if (cev.trap.trapTargetLocation) {
                      const std::string tl = toLower(*cev.trap.trapTargetLocation);
                      if (tl.find("pop gate") != std::string::npos)
                        unlocksPopGate = true;
                      if (tl.find("last gate") != std::string::npos)
                        unlocksGateWall = true;
                      if (tl.find("portal") != std::string::npos)
                        unlocksPortalWall = true;
                    }
                    break;
                  }
                }
              }
              if (!unlocksCollapse)
                continue;
            }
            if (pass == 0) {
              if (!(maxMana > 600u || (fromSav && hasPortalCollapseTrap))) {
                if (locOpt->find("Portal") == std::string::npos &&
                    locOpt->find("portal") == std::string::npos)
                  continue; // Always hit Portal Switches (E101/E104/E112) before optional gates!
              } else if (!unlocksPopGate && !unlocksGateWall && !unlocksPortalWall) {
                continue; // Pass 0: hit PoP Gate (E99), Portal Wall (E112), & Gate Out (E94) first!
              }
            }
            for (const auto &box : loaded.areas.findAreas(*locOpt)) {
              if (auto stand = findStandInBox(session, 0u, box, false)) {
                if (pass == 1 && groundedForSwitch && std::abs(stand->z - wizPos.z) > 2)
                  continue; // Try same-floor switches before z=14 battlements!
                if (chebDistXY(*stand, *blockedPortalPos, dims) <= 32) {
                  const int swDist =
                      chebDistXY(*stand, wizPos, dims) - (ev.id == lastGoalId ? 12 : 0) -
                      (unlocksGateWall ? 500
                                       : (unlocksPortalWall ? 300 : (unlocksPopGate ? 100 : 0)));
                  const bool scoreAllSwitches = (maxMana > 600u || (fromSav && hasPortalCollapseTrap));
                  if (!scoreAllSwitches || swDist < bestSwDist) {
                    bestSwDist = swDist;
                    goalKind = GoalKind::moveCell;
                    goalCell = *stand;
                    goalEventId = ev.id;
                    goalNeedsCreature =
                        (cond.excludeCreatureType && *cond.excludeCreatureType == 0) ||
                        (cond.triggerCreatureType && *cond.triggerCreatureType > 0);
                  }
                  if (!scoreAllSwitches)
                    break;
                }
              }
            }
            if (!(maxMana > 600u || (fromSav && hasPortalCollapseTrap)) && goalKind != GoalKind::none)
              break;
          }
        }
      }
    }

    // Helper: pick best objective from ready incomplete events:
    //   Pass 0: exitGateEvents (free Lucan / rescue Ariadne / grab relic BEFORE killing boss!)
    //   Pass 1: criticalEvents — sub-pass A: Artefact pickups & Required kills FIRST;
    //           sub-pass B: Spatial triggers / approach character (skips satisfied Hostile=False triggers!)
    //   Pass 2: non-lethal terrain-switch TRAP puzzles (e.g. Celtic R7 bunker doors CF04 Trigger1..5!)
    //   Pass 3: all remaining ready events
    if (goalKind == GoalKind::none) {
      bool hasCooledDownCritTrigger = false;
      for (const auto &[evId, untilTick] : triggerCooldownUntil) {
        if (tick < untilTick && sameFloorStalledCritEvents.count(evId) > 0u) {
          hasCooledDownCritTrigger = true;
          break;
        }
      }
      for (int pass = 0; pass < 6 && goalKind == GoalKind::none; ++pass) {
        if (pass == 5 && !session.portals().empty() && exitGateBlocked) {
          // Portal is open and we are waiting on an allied KeyCharacter (e.g. Lucan in
          // Greek R7, Lucan/Ariadne/Lancelot in Medieval R2) to exit — escort them and
          // clear threats in their path rather than chasing optional side-events (e.g. Percival)!
          for (const auto &ev : events) {
            if (!ev.valid || !isDifficultyAllowed(ev, opts.difficulty) ||
                session.runner().isCompleted(ev.id) || exitGateEvents.count(ev.id) == 0u)
              continue;
            if (!ev.conditions.dependentCharacter || !ev.conditions.dependentCharacterStatus)
              continue;
            if (iequals(*ev.conditions.dependentCharacter, playerLower) ||
                toLower(*ev.conditions.dependentCharacterStatus) != "exited_from_battle")
              continue;
            if (const auto *act = session.findActor(*ev.conditions.dependentCharacter);
                act && !act->exited && act->slot < c.world.creatures.size() &&
                isLiving(c.world.creatures[act->slot])) {
              const auto &allyC = c.world.creatures[act->slot];
              const auto allyPos = allyC.ai.position;
              // If an unkillable 5000+-HP scripted Overlord is right next to the escorted ally
              // (e.g. Greek R7 Thebes) and the ally is ALREADY marching to the open exit portal,
              // wait safely near the open portal instead of suiciding into the Overlord!
              bool overlordNearAlly = false;
              for (unsigned h : curHostiles) {
                if (h < c.world.creatures.size() && isLiving(c.world.creatures[h]) &&
                    c.world.creatures[h].ai.maximumHealth >= 5000u &&
                    chebDistXY(allyPos, c.world.creatures[h].ai.position, dims) <= 18) {
                  overlordNearAlly = true;
                  break;
                }
              }
              std::optional<cs::model::Cell> openPortalStand;
              for (const auto &p : session.portals()) {
                if (p.open) {
                  openPortalStand = session.resolvePortalEntryStand(p);
                  break;
                }
              }
              if (overlordNearAlly && openPortalStand &&
                  chebDistXY(allyC.destination, *openPortalStand, dims) <= 4 &&
                  allyC.ai.health * 100u >= allyC.ai.maximumHealth * 50u) {
                static constexpr int kWaitOffs[5][2] = {
                    {0, -10}, {-10, 0}, {10, 0}, {0, 10}, {6, 6}};
                for (int wi = 0; wi < 5; ++wi) {
                  const int wx = std::clamp(openPortalStand->x + kWaitOffs[wi][0], 1, dims.x - 2);
                  const int wy = std::clamp(openPortalStand->y + kWaitOffs[wi][1], 1, dims.y - 2);
                  if (auto waitSpot = findLegalStandNearCell(
                          session, 0u, {wx, wy, openPortalStand->z}, 4, false, 3)) {
                    goalKind = GoalKind::moveCell;
                    goalCell = *waitSpot;
                    break;
                  }
                }
                break;
              }
              unsigned nearThreat = UINT32_MAX;
              int bestTd = 14;
              for (unsigned h : curHostiles) {
                if (h < c.world.creatures.size() && isLiving(c.world.creatures[h]) &&
                    c.world.creatures[h].ai.maximumHealth < 5000u) {
                  // Never walk Cornelius into an open portal chasing a trash minion while
                  // exitGateBlocked is true (Medieval R2)! Let summons kill portal-side trash.
                  if (c.world.creatures[h].ai.type != 0u && openPortalStand &&
                      chebDistXY(c.world.creatures[h].ai.position, *openPortalStand, dims) <= 5) {
                    continue;
                  }
                  const int td = chebDistXY(allyPos, c.world.creatures[h].ai.position, dims);
                  if (td < bestTd) {
                    bestTd = td;
                    nearThreat = h;
                  }
                }
              }
              if (nearThreat != UINT32_MAX) {
                goalKind = GoalKind::killActor;
                goalActorSlot = nearThreat;
                goalCell = c.world.creatures[nearThreat].ai.position;
              } else {
                goalKind = GoalKind::moveCell;
                goalCell = allyPos;
              }
              break;
            }
          }
          if (goalKind != GoalKind::none)
            break;
        }
        const bool hasOpenPortalNow = !session.portals().empty();
        const bool terrainSwitchOnly = hasCooledDownCritTrigger ? (pass == 0) : (pass == 4);
        const bool gateOnly = hasCooledDownCritTrigger
                                  ? (hasOpenPortalNow ? (pass == 1) : (pass == 2))
                                  : (hasOpenPortalNow ? (pass == 0) : (pass == 1));
        const bool criticalKillsOnly =
            !hasOpenPortalNow && (hasCooledDownCritTrigger ? (pass == 1) : (pass == 0));
        const bool criticalKillsAndItemsOnly =
            hasCooledDownCritTrigger ? (hasOpenPortalNow ? (pass == 2) : (pass == 3))
                                     : (hasOpenPortalNow ? (pass == 1) : (pass == 2));
        const bool criticalTriggersOnly = hasCooledDownCritTrigger ? (pass == 4) : (pass == 3);
        const bool anyRemaining = (pass == 5);
        if (terrainSwitchOnly) {
          // If an open exit portal is currently bypassed (sealed bunker/dungeon doors!), strongly
          // prefer switches within 32 XY tiles of the blocked portal in ascending event-ID order
          // (e.g. Celtic R7 bunker chain Trigger1..4). Otherwise, pick the NEAREST switch to any
          // stalled allied KeyCharacter (e.g. Medieval R14 E118 courtyard door beside Ariadne!)
          // or to Cornelius so we don't march across the map to distant optional hut doors first!
          std::optional<cs::model::Cell> blockedPortalPos;
          if (tick < portalBypassUntilTick) {
            for (const auto &p : session.portals()) {
              if (p.open) {
                blockedPortalPos = p.arenaPosition;
                break;
              }
            }
          }
          std::optional<cs::model::Cell> stalledAllyPos;
          if (!blockedPortalPos) {
            for (const auto &act : session.actors()) {
              if (act.slot == 0u || act.exited || !act.keyCharacter ||
                  act.slot >= c.world.creatures.size())
                continue;
              const auto &aa = c.world.creatures[act.slot];
              const bool allied =
                  (aa.ai.owner == 0) ||
                  (aa.ai.owner > 0 && aa.ai.owner < 8 &&
                   c.world.relation[0][unsigned(aa.ai.owner)] != 0);
              if (isLiving(aa) && allied && aa.ai.motion == 0u &&
                  !(aa.ai.position == aa.destination)) {
                stalledAllyPos = aa.ai.position;
                break;
              }
            }
          }
          int bestSwitchScore = INT32_MAX;
          for (int localPass = (blockedPortalPos ? 0 : 1); localPass < 2 && goalKind == GoalKind::none;
               ++localPass) {
            for (const auto &ev : events) {
              if (!ev.valid || !isDifficultyAllowed(ev, opts.difficulty) ||
                  session.runner().isCompleted(ev.id))
                continue;
              if (ev.type != ScenarioEventType::trap || ev.trap.trapSpell.has_value())
                continue;
              if (!completeDepsReady(ev))
                continue;
              const auto cdIt = triggerCooldownUntil.find(ev.id);
              if (cdIt != triggerCooldownUntil.end() && tick < cdIt->second)
                continue;
              const auto &cond = ev.conditions;
              if (cond.dependentCharacter && !cond.dependentCharacter->empty() &&
                  !iequals(*cond.dependentCharacter, playerLower))
                continue; // Never chase character-specific traps (e.g. Medieval R8 Ariadne/Lancelot cage seals) with Cornelius!
              const std::optional<std::string> locOpt =
                  (cond.triggerLocation && !cond.triggerLocation->empty())
                      ? cond.triggerLocation
                      : ((cond.dependentLocation && !cond.dependentLocation->empty() &&
                          !cond.notAtLocation.value_or(false))
                             ? cond.dependentLocation
                             : std::nullopt);
              if (!locOpt)
                continue;
              for (const auto &box : loaded.areas.findAreas(*locOpt)) {
                if (auto stand = findStandInBox(session, 0u, box, false)) {
                  if (localPass == 0 && blockedPortalPos &&
                      chebDistXY(*stand, *blockedPortalPos, dims) > 32) {
                    continue;
                  }
                  if ((maxMana < 500u || (maxMana > 600u && mapPopCount == 4u)) &&
                      !blockedPortalPos && std::abs(wizPos.z - stand->z) >= 4) {
                    continue;
                  }
                  if (hasCooledDownCritTrigger && !blockedPortalPos &&
                      std::abs(wizPos.z - stand->z) > 2) {
                    continue;
                  }
                  if (blockedPortalPos) {
                    goalKind = GoalKind::moveCell;
                    goalCell = *stand;
                    goalEventId = ev.id;
                    goalNeedsCreature =
                        (cond.excludeCreatureType && *cond.excludeCreatureType == 0) ||
                        (cond.triggerCreatureType && *cond.triggerCreatureType > 0);
                    break;
                  }
                  int sc = dist3D(wizPos, *stand, dims);
                  if (ev.id == lastGoalId)
                    sc -= 40; // Keep walking around courtyard walls instead of flipping mid-detour!
                  if (stalledAllyPos && chebDistXY(*stand, *stalledAllyPos, dims) <= 14)
                    sc -= 200; // Immediately open doors trapping an allied KeyCharacter!
                  if (sc < bestSwitchScore) {
                    bestSwitchScore = sc;
                    goalKind = GoalKind::moveCell;
                    goalCell = *stand;
                    goalEventId = ev.id;
                    goalNeedsCreature =
                        (cond.excludeCreatureType && *cond.excludeCreatureType == 0) ||
                        (cond.triggerCreatureType && *cond.triggerCreatureType > 0);
                  }
                  break;
                }
              }
              if (blockedPortalPos && goalKind != GoalKind::none)
                break;
            }
          }
          continue;
        }
        for (const auto &ev : events) {
          if (!ev.valid || !isDifficultyAllowed(ev, opts.difficulty) ||
              session.runner().isCompleted(ev.id))
            continue;
          if (gateOnly && exitGateEvents.count(ev.id) == 0u)
            continue;
          if ((criticalKillsOnly || criticalKillsAndItemsOnly || criticalTriggersOnly) &&
              criticalEvents.count(ev.id) == 0u)
            continue;
          if (!completeDepsReady(ev))
            continue;
          const auto &cond = ev.conditions;
          // Skip Hostile=False diplomacy/warning events once the two armies are ALREADY hostile!
          if (ev.diplomacy.hostile && !*ev.diplomacy.hostile && ev.diplomacy.firstArmy &&
              ev.diplomacy.secondArmy &&
              session.runner().diplomacy().areHostile(*ev.diplomacy.firstArmy,
                                                      *ev.diplomacy.secondArmy)) {
            continue;
          }
          // Skip optional DeathActivate side-quests (e.g. Celtic R3 church altar sacrifice)
          // and pruned rival-faction diplomacy artifact quests (e.g. Greek R4 E59 during E109's PostPause!).
          if (anyRemaining &&
              (cond.deathActivate.value_or(false) ||
               (ev.type == ScenarioEventType::diplomacy && cond.dependentArtefact)))
            continue;
          // In sav escort/survival policies, when an open portal is waiting for an allied
          // KeyCharacter to exit (e.g. Medieval R2 Lucan/Ariadne), don't get distracted by
          // infinite-respawn hunters or non-exitGate side bosses before escorting the allies!
          if (policy_.prioritizeEscortHealing && !session.portals().empty() && exitGateBlocked &&
              exitGateEvents.count(ev.id) == 0u &&
              (ev.numberOfActions < 0 || ev.type == ScenarioEventType::experience ||
               ev.type == ScenarioEventType::deployment))
            continue;
          if ((policy_.savSurvivalManaReserve > 0u || policy_.prioritizeEscortHealing) &&
              ev.numberOfActions < 0 && !session.portals().empty())
            continue;

          // (i) Required artefact pickup / drop (DependentArtefact / CharactersArtefact / ItemGained)
          std::optional<std::int32_t> wantArt;
          const std::string artSt = toLower(
              cond.artefactStatus.value_or(cond.dependentArtefactStatus.value_or("")));
          auto playerCarriesArt = [&](std::int32_t artId) -> bool {
            for (const auto &sl : wiz.inventory) {
              if (sl.available && sl.count > 0u && static_cast<std::int32_t>(sl.kind) == artId)
                return true;
            }
            return false;
          };
          if (cond.dependentArtefact && *cond.dependentArtefact > 0) {
            if (artSt == "at_location") {
              const auto &dropLoc =
                  (ev.command.artefactLocation && !ev.command.artefactLocation->empty())
                      ? ev.command.artefactLocation
                      : cond.dependentLocation;
              if (dropLoc && !dropLoc->empty() && playerCarriesArt(*cond.dependentArtefact)) {
                const auto boxes = loaded.areas.findAreas(*dropLoc);
                for (const auto &box : boxes) {
                  if (auto stand = findStandInBox(session, 0u, box, false, /*preferCenter=*/true)) {
                    goalKind = GoalKind::dropArtifact;
                    goalCell = *stand;
                    goalEventId = ev.id;
                    goalArtId = *cond.dependentArtefact;
                    break;
                  }
                }
                if (goalKind != GoalKind::none)
                  break;
              } else if (!playerCarriesArt(*cond.dependentArtefact)) {
                wantArt = *cond.dependentArtefact;
              }
            } else if (artSt != "not" && artSt != "not_at_location" &&
                       session.gainedItems().count(*cond.dependentArtefact) == 0u) {
              wantArt = *cond.dependentArtefact;
            }
          } else if (ev.command.charactersArtefact && *ev.command.charactersArtefact > 0) {
            if (artSt != "not" && session.gainedItems().count(*ev.command.charactersArtefact) == 0u)
              wantArt = *ev.command.charactersArtefact;
          } else if (cond.itemGained && *cond.itemGained > 0 &&
                     session.gainedItems().count(*cond.itemGained) == 0u) {
            wantArt = *cond.itemGained;
          }
          if (!criticalKillsOnly && wantArt &&
              !(ev.type == ScenarioEventType::experience && !session.portals().empty() &&
                exitGateBlocked && criticalEvents.count(ev.id) == 0u) &&
              !(policy_.enablePreAggroStaging && preAggroPlan.shouldDeferTrigger &&
                preAggroPlan.guardedArtifactIds.count(*wantArt) > 0u)) {
            // (a) Ground world object matching wantArt — for competing diplomacy OR-branches
            // (e.g. Greek R4 Centaur skull Art 14 vs Redcap jewel Art 20), pick the NEAREST
            // ground artifact rather than arbitrarily taking the lowest event ID!
            if (ev.type == ScenarioEventType::diplomacy && !anyRemaining) {
              int bestArtDist = INT32_MAX;
              for (const auto &dev : events) {
                if (!dev.valid || !isDifficultyAllowed(dev, opts.difficulty) ||
                    session.runner().isCompleted(dev.id) || criticalEvents.count(dev.id) == 0u ||
                    dev.type != ScenarioEventType::diplomacy || !completeDepsReady(dev) ||
                    !dev.conditions.dependentArtefact || *dev.conditions.dependentArtefact <= 0)
                  continue;
                if (playerCarriesArt(*dev.conditions.dependentArtefact))
                  continue;
                for (const auto &wo : c.native.worldObjects) {
                  if (wo.active &&
                      static_cast<std::int32_t>(wo.objectType) == *dev.conditions.dependentArtefact) {
                    const int d = dist3D(wizPos, wo.position, dims);
                    if (d < bestArtDist) {
                      bestArtDist = d;
                      goalKind = GoalKind::pickupObject;
                      goalCell = wo.position;
                      goalEventId = dev.id;
                    }
                  }
                }
              }
              if (goalKind != GoalKind::none)
                break;
            }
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
            // (b) Authored MPS Chest containing wantArt (magnitude == 1000 + wantArt, e.g. Celtic R4 Clover 106!)
            for (const auto &wo : c.native.worldObjects) {
              if (!wo.active || wo.category != cs::NativeWorldObjectKind::chest)
                continue;
              if (wo.magnitude != 1000u + static_cast<unsigned>(*wantArt))
                continue;
              const bool locked = (wo.owner != 1 && wo.health > 0u);
              bool hasKey = false;
              if (locked) {
                for (const auto &sl : wiz.inventory) {
                  if (sl.available && sl.count > 0u && (sl.kind == 16u || sl.kind == 52u)) {
                    hasKey = true;
                    break;
                  }
                }
              }
              if (locked && !hasKey) {
                // Seek any chest key (object 16 or 52) on the ground first!
                for (const auto &ko : c.native.worldObjects) {
                  if (ko.active && (ko.objectType == 16u || ko.objectType == 52u)) {
                    goalKind = GoalKind::pickupObject;
                    goalCell = ko.position;
                    goalEventId = ev.id;
                    break;
                  }
                }
                if (goalKind != GoalKind::none)
                  break;
              }
              goalKind = GoalKind::pickupObject;
              goalCell = wo.position;
              goalEventId = ev.id;
              break;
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
          // Skip alternate PORTAL-opening kill events (e.g. Medieval R4 E137) when an exit
          // portal is ALREADY open and exitGateBlocked is false, and skip optional DIALOGUE
          // kill side-events (e.g. Greek R7 E30 Percival) when an exit portal is ALREADY open
          // and we are only waiting for an allied KeyCharacter to exit!
          if (!(ev.type == ScenarioEventType::portal && !session.portals().empty() &&
                !exitGateBlocked) &&
              !(ev.type == ScenarioEventType::dialogue && !session.portals().empty() &&
                exitGateBlocked && exitGateEvents.count(ev.id) == 0u) &&
              cond.dependentCharacter && !cond.dependentCharacter->empty() &&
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
                // Skip unkillable 10,000-HP scripted bosses (e.g. Celtic R8 Overlord) when
                // an exit portal is already open or a non-boss exit gate is pending!
                const bool hasOpenPortal = !session.portals().empty();
                const bool unkillableScriptBoss =
                    (c.world.creatures[act->slot].ai.maximumHealth >= 5000u &&
                     (hasOpenPortal || exitGateBlocked)) ||
                    (act->slot < c.execution.size() &&
                     c.execution[act->slot].mitigation90 > 10000u);
                if (hostile && allowKey && !unkillableScriptBoss) {
                  goalKind = GoalKind::killActor;
                  goalActorSlot = act->slot;
                  goalCell = c.world.creatures[act->slot].ai.position;
                  goalEventId = ev.id;
                  break;
                }
              }
            }
          }

          // (iii) Spatial trigger / dependent location (skip during criticalKillsAndItemsOnly pass,
          // and skip if this event requires an unobtained artefact like Medieval R13 Sir Kay Wine!)
          const bool missingReqArt = wantArt.has_value();
          const bool isLethalTrap =
              (ev.type == ScenarioEventType::trap && ev.trap.trapSpell.has_value());
          const auto cdIt = triggerCooldownUntil.find(ev.id);
          const bool onCooldown = (cdIt != triggerCooldownUntil.end() && tick < cdIt->second);
          if (!criticalKillsOnly && !criticalKillsAndItemsOnly && !missingReqArt && !isLethalTrap && !onCooldown) {
            const std::optional<std::string> locOpt =
                (cond.triggerLocation && !cond.triggerLocation->empty())
                    ? cond.triggerLocation
                    : ((cond.dependentLocation && !cond.dependentLocation->empty() &&
                        !cond.notAtLocation.value_or(false))
                           ? cond.dependentLocation
                           : std::nullopt);
            if (locOpt) {
              // Skip spatial triggers that require a SPECIFIC non-player, non-player-owned
              // character (e.g. Greek R7 E44 TriggerCharacter=Cadmus — Cornelius standing there does nothing!).
              const std::optional<std::string> reqChar =
                  (cond.triggerCharacter && !cond.triggerCharacter->empty())
                      ? cond.triggerCharacter
                      : ((!cond.triggerLocation || cond.triggerLocation->empty()) &&
                         cond.dependentCharacter && !cond.dependentCharacter->empty()
                             ? cond.dependentCharacter
                             : std::nullopt);
              unsigned namedAllySlot = UINT32_MAX;
              bool foreignCharOnly = false;
              if (reqChar && !iequals(*reqChar, playerLower)) {
                if (const auto *act = session.findActor(*reqChar);
                    act && !act->exited && act->slot < c.world.creatures.size() &&
                    isLiving(c.world.creatures[act->slot])) {
                  if (act->owner == 0) {
                    namedAllySlot = act->slot;
                  } else if (!session.runner().diplomacy().areHostile(
                                 loaded.missionConfig.playerArmy, act->army)) {
                    // Allied NPC following Cornelius (e.g. Ariadne in Medieval R4 E64):
                    // ONLY treat them as self-navigating if an active script COMMAND sends them
                    // to a LOCATION/PORTAL (like Lucan in Greek R7 E80/E88!), NOT when their
                    // script COMMAND tells them to follow Cornelius (like Ariadne in R4 E51)!
                    bool hasActiveLocationCommand = false;
                    for (const auto &cev : events) {
                      if (!cev.valid || cev.type != ScenarioEventType::command ||
                          !cev.command.commandCharacter ||
                          !iequals(*cev.command.commandCharacter, act->name))
                        continue;
                      if (!completeDepsReady(cev))
                        continue;
                      const std::string dt = toLower(cev.command.destinationType.value_or(""));
                      if (dt == "location" || dt == "portal") {
                        hasActiveLocationCommand = true;
                        break;
                      }
                    }
                    if (pass == 0 || hasActiveLocationCommand ||
                        (ev.type == ScenarioEventType::trap && cond.dependentLocation &&
                         !cond.dependentLocation->empty()))
                      foreignCharOnly = true;
                    else
                      foreignCharOnly = false;
                  } else {
                    foreignCharOnly = true;
                  }
                } else {
                  foreignCharOnly = true;
                }
              }
              if (foreignCharOnly)
                continue;
              // Never enter a chamber trigger (e.g. Medieval R4 E63/E64 MS00 In Central Chamber)
              // that feeds a CREATION trap sealing a gate (e.g. E65 MS00 Main Gate) while the
              // matching COLLAPSE trap opening that same gate (e.g. E57) is still incomplete!
              bool waitingForGateOpenCollapse = false;
              for (const auto &ce : events) {
                if (!ce.valid || session.runner().isCompleted(ce.id) ||
                    ce.type != ScenarioEventType::trap || !ce.trap.terrainEvent ||
                    !iequals(*ce.trap.terrainEvent, "creation") || !ce.trap.trapTargetLocation)
                  continue;
                if (std::find(ce.completeIds.begin(), ce.completeIds.end(), ev.id) ==
                    ce.completeIds.end())
                  continue;
                for (const auto &oe : events) {
                  if (oe.valid && !session.runner().isCompleted(oe.id) &&
                      oe.type == ScenarioEventType::trap && oe.trap.terrainEvent &&
                      iequals(*oe.trap.terrainEvent, "collapse") && oe.trap.trapTargetLocation &&
                      iequals(*oe.trap.trapTargetLocation, *ce.trap.trapTargetLocation)) {
                    waitingForGateOpenCollapse = true;
                    break;
                  }
                }
                if (waitingForGateOpenCollapse)
                  break;
              }
              if (waitingForGateOpenCollapse)
                continue;
              const auto boxes = loaded.areas.findAreas(*locOpt);
              const bool excludesWizard =
                  (cond.excludeCreatureType && *cond.excludeCreatureType == 0) ||
                  (cond.triggerCreatureType && *cond.triggerCreatureType > 0);
              const bool useCenter = (ev.id == lastGoalId && goalStallTicks >= 40u);
              for (const auto &box : boxes) {
                std::optional<cs::model::Cell> stand;
                // If an exact Place of Power lies inside a trigger box (e.g. Greek R8 E20 PoP
                // capture at (64,34,4)!), target the PoP tile directly even if a friendly Brownie
                // currently sits on it (the execution phase steps our Brownie off the tile).
                if (namedAllySlot == UINT32_MAX && loaded.profile.mps) {
                  for (const auto &pp : loaded.profile.mps->powerPoints) {
                    if (box.contains(game::Point{pp.x, pp.y, pp.z},
                                     session.runner().config().strictAreaZ)) {
                      stand = pp;
                      break;
                    }
                  }
                }
                if (!stand) {
                  stand = findStandInBox(session, namedAllySlot != UINT32_MAX ? namedAllySlot : 0u,
                                         box, false, useCenter);
                }
                if (stand) {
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
          if (!criticalKillsOnly && !criticalKillsAndItemsOnly && !missingReqArt && nearChar &&
              !cond.outOfRange.value_or(false) && !onCooldown) {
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

    // Composable Mission Goal DAG Planner fallback & unlock surfacing (bot_planner)
    if (policy_.enableGoalDagPlanner && goalKind == GoalKind::none) {
      const auto dag = MissionGoalGraph::build(
          loaded.script, opts.difficulty, loaded.missionConfig.playerName, session.runner(),
          criticalEvents, exitGateEvents);
      if (const auto planned = selectNextActionableSubgoal(session, ctx_, state_, dag, wizPos)) {
        if (planned->blockingUnlockEventId != 0u) {
          criticalEvents.insert(planned->blockingUnlockEventId);
          state_.dynamicTerrainUnlockEvents.insert(planned->blockingUnlockEventId);
        }
        if (planned->targetCell) {
          goalKind = GoalKind::moveCell;
          if (planned->kind == GoalNodeKind::KillActor && !planned->targetActorName.empty()) {
            if (const auto *act = session.findActor(planned->targetActorName);
                act && !act->exited && act->slot < c.world.creatures.size() &&
                isLiving(c.world.creatures[act->slot])) {
              goalKind = GoalKind::killActor;
              goalActorSlot = act->slot;
              goalCell = c.world.creatures[act->slot].ai.position;
            } else {
              goalCell = *planned->targetCell;
            }
          } else {
            goalCell = *planned->targetCell;
          }
          goalEventId = planned->eventId;
        }
        if ((planned->recommendedTransport == TransportMode::Flight ||
             planned->recommendedTransport == TransportMode::WaterCrossing) &&
            planned->targetCell) {
          const auto tplan = evaluateTransportPlan(
              session, state_, policy_, wizPos, *planned->targetCell,
              planned->kind == GoalNodeKind::OpenPortal ||
                  planned->kind == GoalNodeKind::EnterPortal,
              spellLearned(84u), curManaFn(), spellCost(84u));
          if (tplan.shouldCastFlight &&
              !(rechargingMana && maxManaFn() > 600u && mapPopCount == 8u &&
                !keyCharacterSlots.empty() && curManaFn() < 260u) &&
              tryCast(84u, playerHandle(), std::nullopt)) {
            lastOrnithopterTick = tick;
            stagnantMoveTicks = 0u;
          } else if (tplan.shouldWalkToOpenSky && tplan.waypoint) {
            goalKind = GoalKind::moveCell;
            goalCell = *tplan.waypoint;
          } else if (tplan.useAirWaypoint && tplan.waypoint) {
            goalCell = *tplan.waypoint;
          }
        }
      }
    }

    // Priority B: If no specific event objective is pending, fight active hostile rival WIZARDS
    // only (never waste 500 mana chasing optional 660-HP roaming Giants/Dragons like Medieval R13
    // before Valerin deploys — charge on PoPs instead!).
    if (goalKind == GoalKind::none) {
      int bestDist = INT32_MAX;
      for (const auto &act : session.actors()) {
        if (act.exited || act.slot >= c.world.creatures.size() || !act.isWizard)
          continue;
        const auto &a = c.world.creatures[act.slot];
        if (!isLiving(a) || a.ai.owner == 0)
          continue;
        const unsigned ao = unsigned(std::clamp(a.ai.owner, 0, 7));
        if (c.world.relation[0][ao] != 0)
          continue; // Never attack converted/allied/reused player slots
        if (!session.runner().diplomacy().areHostile(loaded.missionConfig.playerArmy, act.army))
          continue;
        if (act.keyCharacter && deadRequiredForPortal.count(toLower(act.name)) == 0u)
          continue;
        if (a.ai.maximumHealth >= 5000u && (!session.portals().empty() || exitGateBlocked))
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

    // Priority B2 (oracle tape mode): engage the nearest living hostile creature so short
    // 220-tick differential tapes exercise authentic movement, summoning, and combat even
    // on opening regions before rival wizards deploy.
    if (recordTape && goalKind == GoalKind::none && nearestHostile != UINT32_MAX &&
        nearestHostile < c.world.creatures.size() && isLiving(c.world.creatures[nearestHostile])) {
      goalKind = GoalKind::killActor;
      goalActorSlot = nearestHostile;
      goalCell = c.world.creatures[nearestHostile].ai.position;
    }

    // Priority C: Open closed doors when no goal OR when walking toward our goal (OR a PoP!) is stalled!
    const bool needDoorDiversion =
        (goalKind == GoalKind::none) ||
        (goalKind != GoalKind::interactDoor &&
         (stagnantMoveTicks >= 20u || goalStallTicks >= 60u ||
          (rechargingMana && rechargePoPWalkTicks >= 40u)));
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
    const unsigned idleSelfDefenseMinMana =
        (policy_.enableBossHoardBurst || policy_.enableStuckCellBlacklist ||
         policy_.overlordFlyKite)
            ? 120u
            : 450u;
    if (goalKind == GoalKind::none && maxMana > 600u && curMana >= idleSelfDefenseMinMana &&
        nearestHostile != UINT32_MAX && nearestHostileDist <= 4 &&
        nearestHostile < c.world.creatures.size() &&
        c.world.creatures[nearestHostile].ai.maximumHealth < 5000u) {
      goalKind = GoalKind::killActor;
      goalActorSlot = nearestHostile;
      goalCell = c.world.creatures[nearestHostile].ai.position;
    }
    // Keep zero-mana pre-deployed arena armies (e.g. Medieval R10 Malduc pen duel) focused on
    // ground arena enemies & Malduc until the arena gate opens (E57) — NEVER waste 3,000 ticks
    // chasing 40-HP flying sprites (z=11..16) that ground units & Lancelot can't hit!
    if (extendedZeroManaPolicy && startedZeroManaArmy && combatSummons.size() >= 3u &&
        curMana < 30u && goalKind != GoalKind::portal) {
      unsigned arenaGroundThreat = UINT32_MAX;
      int arenaGroundDist = INT32_MAX;
      unsigned arenaBossSlot = UINT32_MAX;
      for (unsigned h : curHostiles) {
        if (h >= c.world.creatures.size() || !isLiving(c.world.creatures[h]))
          continue;
        const auto &hc = c.world.creatures[h];
        if (hc.ai.maximumHealth >= 5000u)
          continue;
        if (hc.ai.type == 0u) {
          arenaBossSlot = h;
          continue;
        }
        if (hc.ai.flying != 0 || hc.ai.position.z > 6)
          continue;
        const int hd = chebDistXY(wizPos, hc.ai.position, dims);
        if (hd <= 14 && hd < arenaGroundDist) {
          arenaGroundDist = hd;
          arenaGroundThreat = h;
        }
      }
      const unsigned pickArenaTarget =
          (arenaGroundThreat != UINT32_MAX) ? arenaGroundThreat : arenaBossSlot;
      if (pickArenaTarget != UINT32_MAX) {
        goalKind = GoalKind::killActor;
        goalActorSlot = pickArenaTarget;
        goalCell = c.world.creatures[pickArenaTarget].ai.position;
      }
    }

    // Priority D: Mana recharge hysteresis (never fight 500+ HP curing bosses with < 180 mana!
    // Never overwrite GoalKind::interactDoor so Cornelius opens temple/castle doors to reach PoPs!)
    const bool fightingOverlordBoss =
        (goalKind == GoalKind::killActor && goalActorSlot < c.world.creatures.size() &&
         c.world.creatures[goalActorSlot].ai.type == 0u &&
         c.world.creatures[goalActorSlot].ai.maximumHealth >= 1200u);
    const bool fightingHugeBoss =
        (goalKind == GoalKind::killActor && goalActorSlot < c.world.creatures.size() &&
         c.world.creatures[goalActorSlot].ai.maximumHealth >= 800u &&
         c.world.creatures[goalActorSlot].ai.health * 100u >=
             c.world.creatures[goalActorSlot].ai.maximumHealth *
                 ((hasFlat5PoPKnightEscort &&
                   c.world.creatures[goalActorSlot].protection8c9 == 0u)
                      ? 60u
                      : 35u));
    const bool approachingFreshHugeBoss =
        (fightingHugeBoss && !fightingOverlordBoss &&
         c.world.creatures[goalActorSlot].ai.type == 0u &&
         chebDistXY(wizPos, c.world.creatures[goalActorSlot].ai.position, dims) > 10 &&
         c.world.creatures[goalActorSlot].ai.health * 100u >=
             c.world.creatures[goalActorSlot].ai.maximumHealth * 85u);
    marchingToFreshHugeBoss = approachingFreshHugeBoss;
    const bool fightingMedBoss =
        (goalKind == GoalKind::killActor && goalActorSlot < c.world.creatures.size() &&
         c.world.creatures[goalActorSlot].ai.maximumHealth >= 500u &&
         c.world.creatures[goalActorSlot].ai.health >= 250u);
    bool untouchedManaSpriteNearby = false;
    for (std::size_t wi = 0; wi < c.native.worldObjects.size(); ++wi) {
      if (blacklistedSprites.count(wi))
        continue;
      const auto &wo = c.native.worldObjects[wi];
      if (wo.active && wo.objectType == 19u && std::abs(wizPos.z - wo.position.z) < 3 &&
          dist3D(wizPos, wo.position, dims) <= 60) {
        untouchedManaSpriteNearby = true;
        break;
      }
    }
    const unsigned flightSafeLow =
        (!fromSav && !isTutorial && mapPopCount > 0u && maxMana >= 500u && spellLearned(84u))
            ? 48u
            : 22u;
    const unsigned rechargeLow =
        isTutorial
            ? 10u
            : (goalKind == GoalKind::none
                   ? (maxMana * 45u / 100u)
                   : (fightingOverlordBoss
                          ? ((balgurEncounter &&
                              c.world.creatures[goalActorSlot].ai.health > 600u &&
                              chebDistXY(wizPos, c.world.creatures[goalActorSlot].ai.position, dims) >
                                  16)
                                 ? 260u
                                 : (c.world.creatures[goalActorSlot].ai.health > 150u ? 55u : 40u))
                          : (approachingFreshHugeBoss
                                 ? (maxMana <= 600u
                                        ? (untouchedManaSpriteNearby ? 320u : 140u)
                                        : ((mapPopCount == 5u && !hasFlat5PoPKnightEscort &&
                                            !keyCharacterSlots.empty())
                                               ? 260u
                                               : 120u))
                                 : (fightingHugeBoss ? flightSafeLow : flightSafeLow))));
    bool deadOverlordWizard = false;
    if (maxMana > 600u && mapPopCount >= 9u) {
      for (const auto &act : session.actors()) {
        if (act.slot != 0u && act.isWizard && !act.exited &&
            act.slot < c.world.creatures.size() &&
            !isLiving(c.world.creatures[act.slot]) &&
            c.world.creatures[act.slot].ai.maximumHealth >= 1200u) {
          deadOverlordWizard = true;
          break;
        }
      }
    }
    const unsigned overlordRechargeTarget =
        (overlordEncounter &&
         (balgurEncounter ||
          (fightingOverlordBoss && c.world.creatures[goalActorSlot].ai.health <= 1500u)))
            ? ((maxMana > 600u && mapPopCount >= 9u && deadOverlordWizard &&
                fightingOverlordBoss &&
                (c.world.creatures[goalActorSlot].ai.health <= 1500u || balgurEncounter))
                   ? ((balgurEncounter && c.world.creatures[goalActorSlot].ai.health <= 900u)
                          ? 460u
                          : 600u)
                   : 360u)
            : 480u;
    const unsigned rechargeHigh =
        isTutorial
            ? 36u
            : (goalKind == GoalKind::none
                   ? (maxMana * 85u / 100u)
                   : ((fightingOverlordBoss || (overlordEncounter && maxMana > 600u))
                          ? std::min<unsigned>(
                                maxMana *
                                    ((maxMana > 600u && mapPopCount >= 9u &&
                                      overlordRechargeTarget >= 550u)
                                         ? 88u
                                         : 75u) /
                                    100u,
                                overlordRechargeTarget)
                          : (fightingHugeBoss
                                 ? std::min<unsigned>(
                                       maxMana *
                                           ((c.world.creatures[goalActorSlot].protection8c9 > 0u &&
                                             maxMana >= 650u)
                                                ? 85u
                                                : (maxMana <= 600u
                                                       ? 80u
                                                       : ((keyCharacterSlots.empty() &&
                                                           !isOverlordArena)
                                                              ? 86u
                                                              : ((mapPopCount == 8u &&
                                                                  !keyCharacterSlots.empty())
                                                                     ? 92u
                                                                     : 75u)))) /
                                           100u,
                                       (c.world.creatures[goalActorSlot].protection8c9 > 0u &&
                                        maxMana >= 650u)
                                           ? 580u
                                           : (maxMana <= 600u
                                                  ? (untouchedManaSpriteNearby ? 440u : 360u)
                                                  : (hasFlat5PoPKnightEscort
                                                         ? 260u
                                                         : ((keyCharacterSlots.empty() &&
                                                             !isOverlordArena)
                                                                ? (fightingOverlordBoss ? 600u : 440u)
                                                                : (mapPopCount == 8u ? 640u
                                                                                     : 420u)))))
                                 : std::min<unsigned>(
                                       maxMana / 2u,
                                       fightingMedBoss
                                           ? ((goalActorSlot < c.world.creatures.size() &&
                                               c.world.creatures[goalActorSlot].ai.type == 0u)
                                                  ? (c.world.creatures[goalActorSlot].ai.health <= 400u
                                                         ? 160u
                                                         : 210u)
                                                  : 150u)
                                           : 110u))));
    const bool portalNeedsFlightMana =
        (goalKind == GoalKind::portal && spellLearned(84u) &&
         std::abs(goalCell.z - wizPos.z) >= (fromSav ? 3 : 4) && curMana < spellCost(84u) &&
         (stagnantMoveTicks >= 40u || (fromSav && goalStallTicks >= 120u)));
    const unsigned dinasUrgentAllyHpPct =
        (urgentAllyToHeal < c.world.creatures.size() &&
         c.world.creatures[urgentAllyToHeal].ai.maximumHealth > 0u)
            ? (c.world.creatures[urgentAllyToHeal].ai.health * 100u /
               c.world.creatures[urgentAllyToHeal].ai.maximumHealth)
            : 100u;
    const bool dinasActiveAllyRescue =
        (policy_.strictBossHoardFloor && isDinasEmrys && deadOverlordWizard &&
         balgurEncounter && goalKind == GoalKind::moveCell &&
         urgentAllyToHeal != UINT32_MAX &&
         ((chebDistXY(wizPos, goalCell, dims) <= 18)
              ? (curMana >= spellCost(41u))
              : (dinasUrgentAllyHpPct < 48u
                     ? ((wiz.ai.flying != 0 || wiz.flag104 != 0u)
                            ? (curMana >= spellCost(84u) + spellCost(41u))
                            : (curMana >= spellCost(84u) + 20u))
                     : (curMana >= 120u))));
    const bool moveCellNeedsVerticalMana =
        (!dinasActiveAllyRescue &&
         goalKind == GoalKind::moveCell && std::abs(goalCell.z - wizPos.z) >= 3 &&
         !(!fromSav && policy_.enableStaticTerrainBfsFallback && !session.portals().empty() &&
           !hasPortalCollapseTrap && wiz.ai.health * 100u >= wiz.ai.maximumHealth * 50u) &&
         (curMana < spellCost(1u) ||
          (spellLearned(84u) && curMana < spellCost(84u) && stagnantMoveTicks >= 80u)));
    const bool moveCellLowManaWithKeyAllies =
        (!dinasActiveAllyRescue &&
         goalKind == GoalKind::moveCell && !keyCharacterSlots.empty() && !fromSav &&
         (session.portals().empty() ||
          (exitGateBlocked && (policy_.overlordFlyKite || policy_.enableEscortTether ||
                               policy_.prioritizeEscortHealing) &&
           !(!hasPortalCollapseTrap && wiz.ai.health * 100u >= wiz.ai.maximumHealth * 50u) &&
           !(chebDistXY(wizPos, goalCell, dims) <= 14 && std::abs(wizPos.z - goalCell.z) <= 1 &&
             wiz.ai.health * 100u >= wiz.ai.maximumHealth * 60u))) &&
         wizPos.z >= 3 && curMana < 40u &&
         loaded.profile.mps && !loaded.profile.mps->powerPoints.empty());
    const bool zeroManaEmergency =
        (!isTutorial && curMana < 16u && (combatSummons.empty() || maxMana >= 400u) &&
         !dinasActiveAllyRescue);
    const bool ornithopterLowOverBoss =
        (fightingOverlordBoss && (wiz.ai.flying != 0u || wiz.flag104 != 0u) &&
         (curMana < 120u ||
          (policy_.strictBossHoardFloor && isDinasEmrys && deadOverlordWizard && balgurEncounter)) &&
         !c.maintenance.empty() && c.maintenance[0].flight809 > 0 &&
         c.maintenance[0].flight809 <
             ((policy_.strictBossHoardFloor && isDinasEmrys && deadOverlordWizard &&
               balgurEncounter)
                  ? 260
                  : ((maxMana > 600u && mapPopCount >= 9u) ? 160 : 140)) &&
         chebDistXY(wizPos, c.world.creatures[goalActorSlot].ai.position, dims) <= 14);
    const unsigned effectiveRechargeLow =
        policy_.rechargeLowOverride > 0u
            ? policy_.rechargeLowOverride
            : (fromSav
                   ? (maxMana >= 250u ? 65u : (maxMana >= 90u ? 26u : 12u))
                   : rechargeLow);
    const unsigned effectiveRechargeHigh =
        policy_.rechargeHighPct > 0u
            ? std::max<unsigned>(effectiveRechargeLow + 8u,
                                 std::min<unsigned>(maxMana, maxMana * policy_.rechargeHighPct / 100u))
            : (fromSav
                   ? (spellLearned(41u)
                          ? std::min<unsigned>(rechargeHigh, std::max<unsigned>(34u, maxMana * 82u / 100u))
                          : std::min<unsigned>(rechargeHigh, std::max<unsigned>(28u, maxMana * 72u / 100u)))
                   : rechargeHigh);
    const bool savFinishingWeakBoss =
        (fromSav && goalKind == GoalKind::killActor && goalActorSlot < c.world.creatures.size() &&
         c.world.creatures[goalActorSlot].ai.type == 0u &&
         c.world.creatures[goalActorSlot].ai.health <= 180u);
    const bool savUrgentAllySave =
        (fromSav && spellLearned(41u) &&
         !(!session.portals().empty() && !exitGateBlocked) &&
         urgentAllyToHeal < c.world.creatures.size() &&
         curMana >= spellCost(41u) &&
         c.world.creatures[urgentAllyToHeal].ai.health * 100u <
             c.world.creatures[urgentAllyToHeal].ai.maximumHealth *
                 (savFinishingWeakBoss ? 55u : (policy_.prioritizeEscortHealing ? 88u : 82u)));
    const bool savSiegeEligible =
        (!policy_.disableCommanderSiege &&
         fromSav && !isTutorial && !savUrgentAllySave && tick >= savSiegeSuspendUntilTick &&
         mapPopCount > 0u && wiz.ai.maximumHealth <= 400u &&
         (spellLearned(21u) || spellLearned(6u)) &&
         goalKind == GoalKind::killActor && goalActorSlot < c.world.creatures.size() &&
         c.world.creatures[goalActorSlot].ai.maximumHealth < 5000u &&
         (c.world.creatures[goalActorSlot].ai.type == 0u ||
          c.world.creatures[goalActorSlot].ai.health >= 150u) &&
         pickCombatSummonSpell(false) != 0u);
    const bool savCommanderSiege = savSiegeEligible;
    if (savCommanderSiege && (spellLearned(84u) || policy_.aggressiveSiegePush)) {
      const unsigned curTgtHp = c.world.creatures[goalActorSlot].ai.health;
      if (goalActorSlot == savSiegeLastTarget && curTgtHp >= savSiegeLastHp) {
        ++savSiegeStallTicks;
      } else {
        savSiegeLastTarget = goalActorSlot;
        savSiegeLastHp = curTgtHp;
        savSiegeStallTicks = 0u;
      }
      const std::uint32_t stallLimit = policy_.aggressiveSiegePush ? 160u : 360u;
      if (savSiegeStallTicks >= stallLimit &&
          (curTgtHp <= 180u || !combatSummons.empty()) &&
          curMana >= (spellLearned(84u) ? (spellCost(84u) + spellCost(34u) + 35u) : 40u) &&
          wiz.ai.health * 100u >= wiz.ai.maximumHealth * 75u) {
        savSiegeSuspendUntilTick = tick + 360u;
        savSiegeStallTicks = 0u;
        rechargingMana = false;
      }
    } else if (goalKind != GoalKind::killActor) {
      savSiegeStallTicks = 0u;
    }
    const bool playguideStageRecharge =
        (policy_.enableBossHoardBurst && hoardBurstPlan.hoardMana) ||
        (policy_.enablePreAggroStaging && preAggroPlan.shouldDeferTrigger &&
         curMana * 100u < maxMana * 65u);
    const bool dinasFlightRetreatMana =
        (policy_.enableBossHoardBurst && isDinasEmrys && fightingOverlordBoss &&
         !wiz.ai.flying && wiz.flag104 == 0u &&
         curMana < (deadOverlordWizard ? 65u : 42u));
    const bool strictLowHpBossExecute =
        (policy_.strictBossHoardFloor &&
         curMana >= (((!isDinasEmrys &&
                       wiz.ai.health * 100u >= wiz.ai.maximumHealth * 70u) ||
                      (isDinasEmrys && deadOverlordWizard))
                         ? 10u
                         : 40u) &&
         [&]() {
           for (unsigned h : curHostiles) {
             if (h < c.world.creatures.size() && isLiving(c.world.creatures[h])) {
               const auto &hc = c.world.creatures[h];
               if (hc.ai.type == 0u && hc.ai.maximumHealth < 5000u &&
                   ((!isDinasEmrys && hc.ai.health * 100u <= hc.ai.maximumHealth * 50u) ||
                    (isDinasEmrys && deadOverlordWizard && hc.ai.health <= 400u)) &&
                   chebDistXY(wizPos, hc.ai.position, dims) <= 22)
                 return true;
             }
           }
           return false;
         }());
    const bool strictBurstActiveSpend =
        (policy_.strictBossHoardFloor &&
         ((hoardBurstPlan.burstWindowActive &&
           curMana >= ((isDinasEmrys && deadOverlordWizard)
                           ? (balgurEncounter ? 110u : 65u)
                           : 40u)) ||
          (strictLowHpBossExecute &&
           curMana >= (((!isDinasEmrys &&
                         wiz.ai.health * 100u >= wiz.ai.maximumHealth * 70u) ||
                        (isDinasEmrys && deadOverlordWizard))
                           ? 10u
                           : 40u))));
    if (!rechargingMana &&
        ((!strictBurstActiveSpend && curMana < effectiveRechargeLow) || zeroManaEmergency ||
         ornithopterLowOverBoss || (!strictLowHpBossExecute && dinasFlightRetreatMana) ||
         savCommanderSiege || playguideStageRecharge)) {
      rechargingMana = true;
      rechargeStartTick = tick;
      rechargePoPIdx = UINT32_MAX;
      rechargePoPWalkTicks = 0u;
      rechargePoPChargeTicks = 0u;
      rechargePoPStartMana = curMana;
      rechargePoPStartHp = wiz.ai.health;
      rechargePoPStartCasts = state_.castsIssued;
      bestRechargePoPDist = INT32_MAX;
      rechargeSpriteIdx = UINT32_MAX;
      rechargeSpriteWalkTicks = 0u;
    } else if (rechargingMana && !savCommanderSiege && !playguideStageRecharge &&
               (curMana >= effectiveRechargeHigh ||
                (policy_.strictBossHoardFloor && isDinasEmrys && deadOverlordWizard &&
                 fightingOverlordBoss && c.world.creatures[goalActorSlot].ai.health <= 340u &&
                 curMana >= 340u)) &&
               !(maxMana > 600u && mapPopCount == 8u && !keyCharacterSlots.empty() &&
                 !fightingHugeBoss && curMana < 560u &&
                 [&]() {
                   for (unsigned h : curHostiles) {
                     if (h < c.world.creatures.size() && isLiving(c.world.creatures[h]) &&
                         c.world.creatures[h].ai.type == 0u &&
                         c.world.creatures[h].ai.maximumHealth >= 850u)
                       return true;
                   }
                   return false;
                 }())) {
      rechargingMana = false;
    } else if (rechargingMana && maxMana > 600u && mapPopCount >= 9u && fightingOverlordBoss &&
               curMana >= 410u && urgentAllyToHeal == UINT32_MAX &&
               (!loaded.profile.mps ||
                std::find(loaded.profile.mps->powerPoints.begin(),
                          loaded.profile.mps->powerPoints.end(),
                          wizPos) == loaded.profile.mps->powerPoints.end())) {
      rechargingMana = false;
    } else if (rechargingMana && !zeroManaEmergency && !fightingOverlordBoss &&
               !policy_.strictBossHoardFloor &&
               mapPopCount <= 2u && curMana >= 115u &&
               tick >= rechargeStartTick + 1200u) {
      // Break 2-PoP contested mana-plateau deadlocks (e.g. Greek R10 Ixion at d=7 keeping
      // Cornelius oscillating between 103..131 mp while spending Cure every 1000 ticks).
      rechargingMana = false;
    } else if (rechargingMana && !savCommanderSiege && !zeroManaEmergency &&
               !fightingOverlordBoss &&
               !(policy_.strictBossHoardFloor && isDinasEmrys && deadOverlordWizard &&
                 balgurEncounter) &&
               !(policy_.enableBossHoardBurst && hoardBurstPlan.hoardMana &&
                 (curMana > rechargePoPStartMana + 4u ||
                  (policy_.strictBossHoardFloor && (maxMana <= 600u || mapPopCount >= 8u) &&
                   !provenWorkingPoPs.empty() &&
                   curMana < std::min<unsigned>(
                                 hoardBurstPlan.burstManaFloor,
                                 (maxMana <= 600u && mapPopCount == 5u &&
                                  keyCharacterSlots.empty())
                                     ? 385u
                                     : ((maxMana > 600u && mapPopCount == 8u &&
                                         !keyCharacterSlots.empty())
                                            ? 440u
                                            : 310u)))) &&
                 tick < rechargeStartTick + policy_.maxRechargeTicks +
                            (policy_.strictBossHoardFloor
                                 ? ((maxMana <= 600u && mapPopCount == 5u &&
                                     keyCharacterSlots.empty())
                                        ? 12000u
                                        : ((maxMana > 600u && mapPopCount == 8u &&
                                            !keyCharacterSlots.empty())
                                               ? 9000u
                                               : 3600u))
                                 : 1200u)) &&
               !(policy_.overlordFlyKite && maxMana > 600u && keyCharacterSlots.empty() &&
                 mapPopCount == 5u && nearestHostileDist > 8 && curMana < 480u &&
                 curMana > rechargePoPStartMana + 4u &&
                 tick < rechargeStartTick + 4200u) &&
               policy_.maxRechargeTicks > 0u && tick >= rechargeStartTick + policy_.maxRechargeTicks &&
               curMana >= std::min<unsigned>(
                              effectiveRechargeHigh,
                              (policy_.strictBossHoardFloor && maxMana <= 600u &&
                               mapPopCount == 5u && keyCharacterSlots.empty())
                                  ? 385u
                                  : ((policy_.strictBossHoardFloor && maxMana > 600u &&
                                      mapPopCount == 8u && !keyCharacterSlots.empty())
                                         ? 440u
                                         : std::max<unsigned>(140u, maxMana * 34u / 100u)))) {
      // Break slow-PoP recharge stalls once enough burst mana (34%+ / 140+ mp) is banked!
      rechargingMana = false;
      if (policy_.strictBossHoardFloor) {
        state_.squadBurstActive = true;
        state_.squadBurstUntilTick = tick + 1200u;
        state_.bossHoardActive = false;
      }
    } else if (rechargingMana && !zeroManaEmergency && !fightingOverlordBoss &&
               provenWorkingPoPs.empty() && curMana >= 90u &&
               !(mapPopCount == 8u && untouchedManaSpriteNearby) &&
               tick >= rechargeStartTick + 1400u) {
      bool standingOnExactPoP = false;
      if (loaded.profile.mps) {
        for (const auto &pp : loaded.profile.mps->powerPoints) {
          if (wizPos == pp) {
            standingOnExactPoP = true;
            break;
          }
        }
      }
      if (!standingOnExactPoP)
        rechargingMana = false;
    }
    // Never overwrite GoalKind::interactDoor or 0-mana quest artifact fetch/drop (Greek R4!)
    // UNLESS Cornelius is injured (< 60% HP) or already unlocked a nearby safe uncontested PoP!
    const bool nonCombatGoal = (goalKind == GoalKind::portal || goalKind == GoalKind::moveCell ||
                                goalKind == GoalKind::pickupObject || goalKind == GoalKind::dropArtifact ||
                                goalKind == GoalKind::interactDoor);
    const bool openPortalWaiting = !session.portals().empty();
    const bool zeroManaQuestArtifact =
        (curMana == 0u &&
         (goalKind == GoalKind::dropArtifact ||
          (goalKind == GoalKind::pickupObject && goalEventId != 0u)));
    const bool policyBossExecuteOverride =
        ((policy_.overlordFlyKite || policy_.enableBossHoardBurst ||
          policy_.popSniperClearHarasser) &&
         goalKind == GoalKind::killActor && goalActorSlot < c.world.creatures.size() &&
         c.world.creatures[goalActorSlot].ai.type == 0u &&
         c.world.creatures[goalActorSlot].ai.maximumHealth < 5000u &&
         wiz.ai.health * 100u >= wiz.ai.maximumHealth * 35u &&
         curMana >= 15u &&
         chebDistXY(wizPos, c.world.creatures[goalActorSlot].ai.position, dims) <= 12 &&
         (c.world.creatures[goalActorSlot].ai.health <= 120u ||
          c.world.creatures[goalActorSlot].ai.health * 100u <=
              c.world.creatures[goalActorSlot].ai.maximumHealth * 16u ||
          (maxMana >= 650u && curMana >= 25u &&
           chebDistXY(wizPos, c.world.creatures[goalActorSlot].ai.position, dims) <= 8 &&
           c.world.creatures[goalActorSlot].ai.health <= 230u)));
    const bool woundedBossFinishing =
        policyBossExecuteOverride ||
        (!(policy_.strictBossHoardFloor && isDinasEmrys && deadOverlordWizard &&
           goalKind == GoalKind::killActor && goalActorSlot < c.world.creatures.size() &&
           chebDistXY(wizPos, c.world.creatures[goalActorSlot].ai.position, dims) > 16) &&
         goalKind == GoalKind::killActor && goalActorSlot < c.world.creatures.size() &&
         c.world.creatures[goalActorSlot].ai.type == 0u &&
         wiz.ai.health * 100u >= wiz.ai.maximumHealth * 50u &&
         ((c.world.creatures[goalActorSlot].ai.health <= 340u &&
           curMana >= ((fightingOverlordBoss && maxMana > 600u)
                           ? 160u
                           : ((!fromSav && maxMana >= 500u && spellLearned(84u)) ? 130u : 90u))) ||
          (c.world.creatures[goalActorSlot].ai.health <= 180u &&
           curMana >= (fightingOverlordBoss
                           ? 90u
                           : ((!fromSav && maxMana >= 500u && spellLearned(84u)) ? 90u : 70u))) ||
          (c.world.creatures[goalActorSlot].ai.health <= (mapPopCount > 2u ? 130u : 80u) &&
           c.world.creatures[goalActorSlot].ai.maximumHealth < 5000u &&
           chebDistXY(wizPos, c.world.creatures[goalActorSlot].ai.position, dims) <=
               (mapPopCount > 2u ? 10 : 8) &&
           curMana >= (fightingOverlordBoss ? 45u : (mapPopCount > 2u ? 15u : 25u)))));
    // Zero-mana pre-deployed army arena fights (e.g. Medieval R10 Malduc inside sealed arena):
    // let the pre-deployed army beat Malduc to 50% HP to open the arena gate instead of
    // slamming into locked walls trying to reach outside PoPs!
    const bool zeroManaArmyFight =
        (startedZeroManaArmy && curMana < (extendedZeroManaPolicy ? 30u : 20u) &&
         combatSummons.size() >= 3u && goalKind == GoalKind::killActor);
    // When an open exit portal is waiting for an allied KeyCharacter (e.g. Lucan in Greek R7
    // or Medieval R2), NEVER abandon the escorted ally to hike to a distant PoP while we still
    // have Cure mana (>= 10 mp)!
    bool exitGateRequiresAllyExit = false;
    if (!session.portals().empty() && exitGateBlocked) {
      for (const auto &ev : events) {
        if (!ev.valid || session.runner().isCompleted(ev.id) || exitGateEvents.count(ev.id) == 0u)
          continue;
        if (ev.conditions.dependentCharacter && ev.conditions.dependentCharacterStatus &&
            !iequals(*ev.conditions.dependentCharacter, playerLower) &&
            toLower(*ev.conditions.dependentCharacterStatus) == "exited_from_battle") {
          exitGateRequiresAllyExit = true;
          break;
        }
      }
    }
    const bool dungeonRescueNeedsMana =
        ((policy_.prioritizeEscortHealing || policy_.enableEscortTether ||
          (policy_.overlordFlyKite && exitGateBlocked)) &&
         !fromSav && !keyCharacterSlots.empty() && blacklistedPoPs.size() < 2u &&
         curMana < (rechargingMana ? 140u : 85u) &&
         goalKind == GoalKind::moveCell && wizPos.z >= 5 && goalCell.z <= 3);
    if (dungeonRescueNeedsMana && !rechargingMana) {
      rechargingMana = true;
      rechargeStartTick = tick;
      rechargePoPIdx = UINT32_MAX;
      rechargePoPWalkTicks = 0u;
      rechargePoPChargeTicks = 0u;
      rechargePoPStartMana = curMana;
      rechargePoPStartHp = wiz.ai.health;
      rechargePoPStartCasts = state_.castsIssued;
      bestRechargePoPDist = INT32_MAX;
    }
    const bool openPortalEscortSafeTopUp = [&]() {
      if (!exitGateRequiresAllyExit || fromSav || curMana >= 150u ||
          urgentAllyToHeal != UINT32_MAX || allyThreatToIntercept != UINT32_MAX ||
          !loaded.profile.mps || loaded.profile.mps->powerPoints.empty() ||
          blacklistedPoPs.size() >= loaded.profile.mps->powerPoints.size())
        return false;
      for (unsigned ks : keyCharacterSlots) {
        if (ks < c.world.creatures.size() && isLiving(c.world.creatures[ks])) {
          const auto &ka = c.world.creatures[ks];
          if (ka.ai.maximumHealth > 0u && ka.ai.health * 100u < ka.ai.maximumHealth * 92u)
            return false;
        }
      }
      return true;
    }();
    if (openPortalEscortSafeTopUp && !rechargingMana && curMana < 110u) {
      rechargingMana = true;
      rechargeStartTick = tick;
      rechargePoPIdx = UINT32_MAX;
      rechargePoPWalkTicks = 0u;
      rechargePoPChargeTicks = 0u;
      rechargePoPStartMana = curMana;
      rechargePoPStartHp = wiz.ai.health;
      rechargePoPStartCasts = state_.castsIssued;
      bestRechargePoPDist = INT32_MAX;
    }
    const bool escortingAllyToOpenPortal =
        (exitGateRequiresAllyExit && curMana >= 10u && !dungeonRescueNeedsMana &&
         !(openPortalEscortSafeTopUp && rechargingMana));
    const bool closeHostileWizardDuel =
        (goalKind == GoalKind::killActor && goalActorSlot < c.world.creatures.size() &&
         c.world.creatures[goalActorSlot].ai.type == 0u && curMana >= 120u &&
         !(maxMana > 600u && mapPopCount >= 9u && deadOverlordWizard && balgurEncounter &&
           rechargingMana) &&
         chebDistXY(wizPos, c.world.creatures[goalActorSlot].ai.position, dims) <=
             ((rechargingMana && (maxMana <= 600u || isOverlordArena || mapPopCount == 8u)) ? 6
                                                                                            : 10));
    bool holdPoPForFarAllyHeal = false;
    if (urgentAllyToHeal < c.world.creatures.size() && loaded.profile.mps) {
      const auto &ua = c.world.creatures[urgentAllyToHeal];
      const int uDist = chebDistXY(wizPos, ua.ai.position, dims);
      const unsigned uHpPct =
          ua.ai.maximumHealth > 0u ? (ua.ai.health * 100u / ua.ai.maximumHealth) : 100u;
      const bool uPoisoned =
          (urgentAllyToHeal < c.maintenance.size() && c.maintenance[urgentAllyToHeal].status8d5 > 0u);
      const bool balgurFarHold =
          (balgurEncounter && curMana < 60u && uDist > 20 &&
           !(policy_.strictBossHoardFloor && isDinasEmrys && deadOverlordWizard &&
             uHpPct < 48u && curMana >= spellCost(41u) + spellCost(84u)));
      const int mildFarDist =
          (isDinasEmrys && deadOverlordWizard && balgurEncounter) ? 18 : 12;
      const bool playguideMildFarHold =
          (policy_.strictBossHoardFloor &&
           rechargingMana && curMana < 340u &&
           !uPoisoned &&
           (uDist > mildFarDist
                ? uHpPct >=
                      (ua.ai.type == 0u
                           ? ((isDinasEmrys && deadOverlordWizard && balgurEncounter)
                                  ? ((curMana >= 120u && curMana < 480u)
                                         ? 42u
                                         : (curMana >= 480u
                                                ? 58u
                                                : ((curMana >=
                                                    ((wiz.ai.flying != 0 || wiz.flag104 != 0u)
                                                         ? (spellCost(41u) + spellCost(84u))
                                                         : (spellCost(84u) + 20u)))
                                                       ? 48u
                                                       : 0u)))
                                  : (curMana >= 100u ? 58u : 22u))
                           : 38u)
                : (curMana < 40u && uHpPct >= 65u)));
      if (playguideMildFarHold) {
        holdPoPForFarAllyHeal = true;
      } else if (balgurFarHold) {
        for (const auto &pp : loaded.profile.mps->powerPoints) {
          if (wizPos == pp) {
            holdPoPForFarAllyHeal = true;
            break;
          }
        }
      }
    }
    const bool openPortalNeedsManaHold =
        (policy_.conserveManaForOpenPortal && openPortalWaiting && !exitGateBlocked &&
         ((curMana < 24u && nearestHostileDist <= 10 && dist3D(wizPos, goalCell, dims) > 12) ||
          (tick < portalBypassUntilTick && curMana < 120u && combatSummons.empty())));
    // Celtic ms_0.sav discipline: never walk solo into combat with 0 combat summons!
    const bool celticSoloRetreat =
        (policy_.celticZombieDiscipline && combatSummons.empty() &&
         goalKind == GoalKind::killActor && curMana < (spellLearned(14u) ? spellCost(14u) + 8u : 22u));
    const bool skipRechargeForGoal =
        savUrgentAllySave ||
        (!savCommanderSiege && !holdPoPForFarAllyHeal && !portalNeedsFlightMana &&
         !moveCellNeedsVerticalMana && !moveCellLowManaWithKeyAllies &&
         !dungeonRescueNeedsMana &&
         !openPortalNeedsManaHold && !celticSoloRetreat &&
        ((goalKind == GoalKind::portal && (curMana >= 35u || stagnantMoveTicks < 20u)) ||
         (goalKind == GoalKind::interactDoor) || (goalKind == GoalKind::dropArtifact) ||
         ((maxMana < 500u || maxMana > 600u) && urgentAllyToHeal != UINT32_MAX &&
          (!(policy_.strictBossHoardFloor && isDinasEmrys && deadOverlordWizard &&
             balgurEncounter) ||
           goalKind == GoalKind::moveCell) &&
          (!popHolderSlots.empty() ||
           (policy_.strictBossHoardFloor && isDinasEmrys && deadOverlordWizard &&
            balgurEncounter && (wiz.ai.flying != 0 || wiz.flag104 != 0u) &&
            curMana >= spellCost(41u) + spellCost(84u)) ||
           (maxMana > 600u && curMana >= spellCost(41u) &&
            urgentAllyToHeal < c.world.creatures.size() &&
            c.world.creatures[urgentAllyToHeal].ai.health * 100u <
                c.world.creatures[urgentAllyToHeal].ai.maximumHealth *
                    ((isDinasEmrys && curMana >= 80u) ? 55u : 45u))) &&
          curMana >= 8u) ||
         (goalKind == GoalKind::moveCell && goalEventId != 0u &&
          criticalEvents.count(goalEventId) > 0u && wizPos.z <= 8 &&
          !(policy_.strictBossHoardFloor && rechargingMana && !openPortalWaiting &&
            curMana < 140u) &&
          (maxMana <= 600u || !zeroManaEmergency || wizPos.z >= 3) &&
          wiz.ai.health * 100u >= wiz.ai.maximumHealth * 70u) ||
         (!fromSav &&
          goalKind == GoalKind::moveCell && !session.portals().empty() &&
          !hasPortalCollapseTrap && wizPos.z <= 3 && goalCell.z >= 5 &&
          wiz.ai.health * 100u >= wiz.ai.maximumHealth * 35u) ||
         zeroManaQuestArtifact || woundedBossFinishing || zeroManaArmyFight ||
         escortingAllyToOpenPortal || closeHostileWizardDuel ||
         (nonCombatGoal && (!zeroManaEmergency || openPortalWaiting))));
    if (!rechargingMana && goalKind == GoalKind::killActor && hasFlat5PoPKnightEscort &&
        curMana < 340u && curMana + 30u <= maxMana &&
        chebDistXY(wizPos, goalCell, dims) > 10) {
      int bestOnWayDist = 13;
      std::optional<cs::model::Cell> onWaySprite;
      for (std::size_t wi = 0u; wi < c.native.worldObjects.size(); ++wi) {
        if (blacklistedSprites.count(wi))
          continue;
        const auto &wo = c.native.worldObjects[wi];
        if (!wo.active || wo.objectType != 19u || std::abs(wizPos.z - wo.position.z) > 2)
          continue;
        const int sd = chebDistXY(wizPos, wo.position, dims);
        if (sd < bestOnWayDist) {
          bestOnWayDist = sd;
          onWaySprite = wo.position;
        }
      }
      if (onWaySprite) {
        goalKind = GoalKind::pickupObject;
        goalCell = *onWaySprite;
      }
    }
    // In fromSav without Cure (Celtic ms_0.sav), grab nearby ground Food (0..6) when hurt!
    if (fromSav && !spellLearned(41u) && goalKind != GoalKind::portal &&
        goalKind != GoalKind::dropArtifact &&
        wiz.ai.health * 100u < wiz.ai.maximumHealth * (policy_.celticZombieDiscipline ? 88u : 75u)) {
      int bestFoodDist = 20;
      std::optional<cs::model::Cell> bestFoodCell;
      for (const auto &wo : c.native.worldObjects) {
        if (!wo.active || wo.objectType > 6u || std::abs(wizPos.z - wo.position.z) > 2)
          continue;
        const int fd = dist3D(wizPos, wo.position, dims);
        if (fd < bestFoodDist) {
          bestFoodDist = fd;
          bestFoodCell = wo.position;
        }
      }
      if (bestFoodCell) {
        goalKind = GoalKind::pickupObject;
        goalCell = *bestFoodCell;
      }
    }
    if (savUrgentAllySave && urgentAllyToHeal < c.world.creatures.size() &&
        chebDistXY(wizPos, c.world.creatures[urgentAllyToHeal].ai.position, dims) > 10) {
      goalKind = GoalKind::moveCell;
      goalCell = c.world.creatures[urgentAllyToHeal].ai.position;
    }
    if (rechargingMana && !skipRechargeForGoal) {
      // If a single mid-tier patrolling monster (<= 550 HP, e.g. Greek R8 Manticore!) is
      // actively contesting our recharge PoP within d <= 6 while we have >= 65 mp, eliminate
      // it immediately so the PoP stays peaceful forever instead of draining mana for 10k ticks!
      unsigned popClearMonster = UINT32_MAX;
      if (!isTutorial && maxMana > 600u && mapPopCount >= 9u &&
          !(policy_.strictBossHoardFloor && isDinasEmrys && deadOverlordWizard) &&
          nearestHostile != UINT32_MAX && nearestHostileDist <= 8 &&
          nearestHostile < c.world.creatures.size() &&
          urgentAllyToHeal == UINT32_MAX) {
        const auto &nhc = c.world.creatures[nearestHostile];
        if (nhc.ai.type == 21u && nhc.ai.maximumHealth <= 1000u &&
            ((curMana >= 150u && curMana < 360u) ||
             (curMana >= 45u && curMana < 360u &&
              nhc.ai.health * 100u < nhc.ai.maximumHealth * 92u))) {
          popClearMonster = nearestHostile;
        }
      }
      if (popClearMonster == UINT32_MAX && !isTutorial &&
          !(policy_.enableSquadRallyBurst && !policy_.enableBossHoardBurst &&
            maxMana > 600u && mapPopCount == 8u && !keyCharacterSlots.empty()) &&
          (maxMana <= 600u ||
           (maxMana > 600u && mapPopCount == 8u && !keyCharacterSlots.empty())) &&
          curMana >= ((policy_.strictBossHoardFloor && !keyCharacterSlots.empty())
                          ? std::max<unsigned>(80u, policy_.escortCureManaReserve + 40u)
                          : ((!keyCharacterSlots.empty() && policy_.escortCureManaReserve > 0u)
                                 ? (policy_.escortCureManaReserve + 40u)
                                 : ((maxMana > 600u && mapPopCount == 8u) ? 30u : 65u))) &&
          curMana < 150u &&
          nearestHostile != UINT32_MAX && nearestHostileDist <= 6 &&
          nearestHostile < c.world.creatures.size() &&
          !(nearestHostile < c.maintenance.size() && c.maintenance[nearestHostile].status8cd > 0)) {
        const auto &nhc = c.world.creatures[nearestHostile];
        if (nhc.ai.type != 0u &&
            nhc.ai.maximumHealth > ((maxMana > 600u && mapPopCount == 8u) ? 95u : 150u) &&
            nhc.ai.maximumHealth <= 550u &&
            (nhc.ai.maximumHealth < 300u || nearestHostileDist <= 2 ||
             wiz.ai.health * 100u < wiz.ai.maximumHealth * 85u) &&
            nhc.protection8c9 == 0u &&
            std::abs(nhc.ai.position.z - wizPos.z) <= 1 &&
            loaded.profile.mps && rechargePoPIdx < loaded.profile.mps->powerPoints.size() &&
            chebDistXY(nhc.ai.position, loaded.profile.mps->powerPoints[rechargePoPIdx], dims) <= 6) {
          popClearMonster = nearestHostile;
        }
      }
      // Policy-driven PoP sniper: shoot close PoP harassers (d<=4, or d<=8 when hurt) on the SAME
      // elevation directly FROM the PoP while preserving escortCureManaReserve. During active
      // Boss Hoard-and-Burst recharge, only snipe point-blank attackers (d<=2, or d<=3 when hurt)
      // so weak passersby never drain the boss burst bank!
      const bool med10HoldPoPCasts =
          ((policy_.strictBossHoardFloor ||
            (policy_.enableSquadRallyBurst && !policy_.enableBossHoardBurst)) &&
           maxMana > 600u && mapPopCount == 8u &&
           !keyCharacterSlots.empty() && goalKind == GoalKind::rechargePoP &&
           wizPos == goalCell && curMana < (policy_.strictBossHoardFloor ? 460u : 260u) &&
           wiz.ai.health * 100u >= wiz.ai.maximumHealth * 60u);
      const bool strictHoardSniper =
          (policy_.enableBossHoardBurst && (state_.bossHoardActive || curMana < 220u));
      if (policy_.popSniperClearHarasser && !isTutorial && !needUrgentSelfCure &&
          !med10HoldPoPCasts &&
          nearestHostile != UINT32_MAX &&
          (nearestHostileDist <= (strictHoardSniper ? 2 : 4) ||
           (nearestHostileDist <= (strictHoardSniper ? 3 : 8) &&
            wiz.ai.health * 100u < wiz.ai.maximumHealth * (strictHoardSniper ? 75u : 80u))) &&
          nearestHostile < c.world.creatures.size() &&
          c.world.creatures[nearestHostile].ai.type != 0u &&
          !((policy_.strictBossHoardFloor ||
             (policy_.enableSquadRallyBurst && !policy_.enableBossHoardBurst &&
              maxMana > 600u && mapPopCount == 8u && !keyCharacterSlots.empty())) &&
            c.world.creatures[nearestHostile].ai.type == 15u) &&
          c.world.creatures[nearestHostile].ai.maximumHealth < 450u &&
          std::abs(wizPos.z - c.world.creatures[nearestHostile].ai.position.z) <= 2 &&
          curMana >= std::max<unsigned>(34u, !keyCharacterSlots.empty() ? (policy_.escortCureManaReserve + 20u) : 34u) &&
          tick >= lastCombatCastTick + 28u) {
        const unsigned ng =
            nearestHostile < c.generations.size() ? c.generations[nearestHostile] : 1u;
        const game::Handle nh{nearestHostile, ng};
        const unsigned snipeSp =
            (spellLearned(89u) && !allyNearForSummon && curMana >= spellCost(89u) + 18u)
                ? 89u
                : (spellLearned(71u) ? 71u : (spellLearned(73u) ? 73u : 0u));
        if (snipeSp != 0u && tryCast(snipeSp, nh, std::nullopt))
          lastCombatCastTick = tick;
      }
      if (popClearMonster == UINT32_MAX && policy_.proactivePoPHarasserClear && !isTutorial &&
          tick >= rechargeStartTick + 320u && curMana >= 24u &&
          nearestHostile != UINT32_MAX && nearestHostileDist <= 9 &&
          nearestHostile < c.world.creatures.size() &&
          c.world.creatures[nearestHostile].ai.maximumHealth < 1200u) {
        popClearMonster = nearestHostile;
      }
      const unsigned dinasLawBossSlot = [&]() -> unsigned {
        if (goalKind == GoalKind::killActor && goalActorSlot < c.world.creatures.size())
          return goalActorSlot;
        if (policy_.strictBossHoardFloor && isDinasEmrys && deadOverlordWizard && balgurEncounter) {
          for (unsigned h : curHostiles) {
            if (h < c.world.creatures.size() && isLiving(c.world.creatures[h]) &&
                c.world.creatures[h].ai.type == 0u &&
                c.world.creatures[h].ai.maximumHealth >= 2800u &&
                c.world.creatures[h].ai.maximumHealth < 5000u)
              return h;
          }
        }
        return UINT32_MAX;
      }();
      if (popClearMonster != UINT32_MAX) {
        goalKind = GoalKind::killActor;
        goalActorSlot = popClearMonster;
        goalCell = c.world.creatures[popClearMonster].ai.position;
      } else if (!policy_.strictBossHoardFloor &&
                 maxMana > 600u && mapPopCount >= 9u && deadOverlordWizard && balgurEncounter &&
                 popHolderSummonCount >=
                     ((policy_.strictBossHoardFloor && isDinasEmrys) ? 1u : 2u) &&
                 loaded.profile.mps && dinasLawBossSlot < c.world.creatures.size() &&
                 chebDistXY(wizPos, c.world.creatures[dinasLawBossSlot].ai.position, dims) <= 32 &&
                 [&]() {
                   const auto &bp = c.world.creatures[dinasLawBossSlot].ai.position;
                   for (unsigned ks : keyCharacterSlots) {
                     if (ks < c.world.creatures.size() && isLiving(c.world.creatures[ks]) &&
                         chebDistXY(c.world.creatures[ks].ai.position, bp, dims) <= 24)
                       return true;
                   }
                   return false;
                 }()) {
        // Only hold the south-east slope near LawOverlord if Ariadne/UndeadLucan is fighting beside him;
        // when allies are safely back near our PoPs (e.g. (78,21,13)), recharge cleanly on a safe PoP!
        const auto &bossP = c.world.creatures[dinasLawBossSlot].ai.position;
        const int sx = ((bossP.x + 12) % dims.x + dims.x) % dims.x;
        const int sy = ((bossP.y + 14) % dims.y + dims.y) % dims.y;
        if (auto guardSpot = findLegalStandNearCell(session, 0u, {sx, sy, 9}, 4, false)) {
          goalKind = GoalKind::rechargePoP;
          goalCell = *guardSpot;
        }
      } else {
      if (savCommanderSiege && goalKind == GoalKind::killActor &&
          goalActorSlot < c.world.creatures.size()) {
        // Pure remote commander siege: ALWAYS keep 1 dedicated bodyguard beside Cornelius
        // (guarding d <= 10 and escorting him on foot) so 205-HP Cornelius is never chewed
        // down by Spiders/Trolls/Redcaps, while all other Dragons/Phoenixes hammer the boss!
        unsigned bodyguardSlot = UINT32_MAX;
        int bestBgDist = INT32_MAX;
        for (unsigned s : combatSummons) {
          if (s < c.world.creatures.size() && isLiving(c.world.creatures[s])) {
            const int bd = chebDistXY(wizPos, c.world.creatures[s].ai.position, dims);
            if (bd < bestBgDist) {
              bestBgDist = bd;
              bodyguardSlot = s;
            }
          }
        }
        if (bodyguardSlot != UINT32_MAX) {
          if (nearestHostile != UINT32_MAX && nearestHostileDist <= 10 &&
              c.world.creatures[nearestHostile].ai.maximumHealth < 5000u) {
            (void)tryTarget(bodyguardSlot, nearestHostile);
          } else if (bestBgDist > 5 &&
                     c.world.creatures[bodyguardSlot].ai.motion == 0u) {
            if (auto esc = findLegalStandNearCell(session, bodyguardSlot, wizPos, 3, false))
              (void)tryMove(bodyguardSlot, *esc);
          }
        }
        // Let Cornelius subvert/zap/tangle close PoP intruders (d <= 7) himself if mana allows!
        if (!needUrgentSelfCure && nearestHostile != UINT32_MAX && nearestHostileDist <= 7 &&
            c.world.creatures[nearestHostile].ai.maximumHealth < 5000u &&
            tick >= lastCombatCastTick + 16u) {
          const unsigned ng =
              nearestHostile < c.generations.size() ? c.generations[nearestHostile] : 1u;
          const game::Handle nh{nearestHostile, ng};
          bool defCast = false;
          if (spellLearned(54u) && c.world.creatures[nearestHostile].ai.type != 0u &&
              c.world.creatures[nearestHostile].ai.health >= 120u &&
              curMana >= spellCost(54u) + 12u && tick >= lastCombatCastTick + 48u) {
            defCast = tryCast(54u, nh, std::nullopt);
          } else if (nearestHostileDist <= 5 && spellLearned(73u) &&
                     curMana >= spellCost(73u) + 16u) {
            defCast = tryCast(73u, nh, std::nullopt);
          } else if (nearestHostileDist <= 5 && spellLearned(71u) &&
                     curMana >= spellCost(71u) + 10u) {
            defCast = tryCast(71u, nh, std::nullopt);
          }
          if (defCast)
            lastCombatCastTick = tick;
        }
        if (spellLearned(21u)) {
          auto orderSavSiegeSummon = [&](unsigned s, unsigned tgtSlot) {
            if (s >= c.world.creatures.size() || tgtSlot >= c.world.creatures.size())
              return;
            const auto &sa = c.world.creatures[s];
            const auto &ta = c.world.creatures[tgtSlot];
            if (!isLiving(sa) || !isLiving(ta))
              return;
            const int sd = chebDistXY(sa.ai.position, ta.ai.position, dims);
            if (sa.ai.target == int(tgtSlot) &&
                (sa.ai.behavior == 3 || sa.ai.behavior == 9 ||
                 sa.ai.behavior == 10 || sa.ai.behavior == 11))
              return;
            if (sa.ai.behavior == 2 && sa.ai.motion != 0 && sd > 10)
              return;
            if (sa.ai.target == int(tgtSlot) && sa.ai.behavior == 1 && sa.ai.motion == 0 &&
                sd > 14 && tick >= savSummonMarchUntil[s]) {
              savSummonMarchUntil[s] = tick + 32u;
              if (auto wp = findWalkableWaypointToward(session, s, sa.ai.position, ta.ai.position,
                                                       14, 15000, nullptr,
                                                       policy_.enableStaticTerrainBfsFallback)) {
                (void)tryMove(s, *wp);
                return;
              }
              // Flying Dragons / Phoenixes crossing oceans/cliffs (e.g. Medieval R5 St Michael's Mount):
              // ground BFS cannot cross water, so step halfway through open air toward the boss!
              if (policy_.flyToRechargePoP && (sa.ai.type == 21u || sa.ai.type == 6u || sa.ai.flying != 0)) {
                int adx = ta.ai.position.x - sa.ai.position.x;
                int ady = ta.ai.position.y - sa.ai.position.y;
                if (dims.x > 0) {
                  if (adx > dims.x / 2) adx -= dims.x;
                  else if (adx < -dims.x / 2) adx += dims.x;
                }
                if (dims.y > 0) {
                  if (ady > dims.y / 2) ady -= dims.y;
                  else if (ady < -dims.y / 2) ady += dims.y;
                }
                const int mx = ((sa.ai.position.x + adx / 2) % dims.x + dims.x) % dims.x;
                const int my = ((sa.ai.position.y + ady / 2) % dims.y + dims.y) % dims.y;
                const int mz = std::min(dims.z - 2, std::max(sa.ai.position.z, ta.ai.position.z) + 1);
                if (auto airWp = findLegalStandNearCell(session, s, {mx, my, mz}, 4, true)) {
                  (void)tryMove(s, *airWp);
                  return;
                }
              }
            }
            (void)tryTarget(s, tgtSlot);
          };
          unsigned siegeBlockerSlot = UINT32_MAX;
          if (savSiegeStallTicks >= 200u) {
            const auto &bp = c.world.creatures[goalActorSlot].ai.position;
            int bestBd = 5;
            for (unsigned h : curHostiles) {
              if (h == goalActorSlot || h >= c.world.creatures.size() || !isLiving(c.world.creatures[h]))
                continue;
              const auto &hc = c.world.creatures[h];
              if (hc.ai.maximumHealth >= 5000u)
                continue;
              const int bd = chebDistXY(bp, hc.ai.position, dims);
              if (bd < bestBd) {
                bestBd = bd;
                siegeBlockerSlot = h;
              }
            }
            if (savSiegeStallTicks >= 320u && (savSiegeStallTicks % 96u == 0u)) {
              for (unsigned s : playerSummons) {
                if (s >= c.world.creatures.size() || !isLiving(c.world.creatures[s]))
                  continue;
                const auto &sa = c.world.creatures[s];
                if (sa.ai.motion == 0 && (sa.ai.type == 19u || sa.ai.type == 1u || popHolderSlots.count(s) > 0u) &&
                    chebDistXY(sa.ai.position, bp, dims) <= 3) {
                  const int ox = ((bp.x + 5) % dims.x + dims.x) % dims.x;
                  const int oy = ((bp.y + 5) % dims.y + dims.y) % dims.y;
                  if (auto away = findLegalStandNearCell(session, s, {ox, oy, sa.ai.position.z}, 3, false))
                    (void)tryMove(s, *away);
                }
              }
            }
          }
          unsigned sentCount = 0u;
          const int localThreatRad = (bodyguardSlot != UINT32_MAX) ? 8 : 14;
          const bool localSiegeThreat =
              (policy_.clearLocalThreatsBeforeSiege && nearestHostile != UINT32_MAX &&
               nearestHostileDist <= localThreatRad &&
               nearestHostile < c.world.creatures.size() &&
               c.world.creatures[nearestHostile].ai.maximumHealth < 5000u);
          for (unsigned s : combatSummons) {
            if (s == bodyguardSlot)
              continue;
            const unsigned tgtForS =
                localSiegeThreat
                    ? nearestHostile
                    : ((siegeBlockerSlot != UINT32_MAX && (sentCount % 2u == 0u))
                           ? siegeBlockerSlot
                           : goalActorSlot);
            ++sentCount;
            orderSavSiegeSummon(s, tgtForS);
          }
        } else {
          const bool localSiegeThreat =
              (policy_.clearLocalThreatsBeforeSiege && nearestHostile != UINT32_MAX &&
               nearestHostileDist <= 14 &&
               nearestHostile < c.world.creatures.size() &&
               c.world.creatures[nearestHostile].ai.maximumHealth < 5000u);
          for (unsigned s : combatSummons) {
            if (s != bodyguardSlot)
              (void)tryTarget(s, localSiegeThreat ? nearestHostile : goalActorSlot);
          }
        }
      } else {
      // Defend Cornelius on his recharge PoP (and defend threatened allies!) FIRST before
      // sending combat summons far across the map to the boss (fixes Greek R8 & Medieval R16)!
      unsigned popGuardToClear = UINT32_MAX;
      if (nearestHostile != UINT32_MAX && nearestHostileDist <= 14 &&
          c.world.creatures[nearestHostile].ai.maximumHealth < 5000u) {
        popGuardToClear = nearestHostile;
      } else if (allyThreatToIntercept != UINT32_MAX &&
                 c.world.creatures[allyThreatToIntercept].ai.maximumHealth < 5000u) {
        popGuardToClear = allyThreatToIntercept;
      } else if (loaded.profile.mps && rechargePoPIdx < loaded.profile.mps->powerPoints.size()) {
        const auto &pp = loaded.profile.mps->powerPoints[rechargePoPIdx];
        int bestGd = 8;
        for (unsigned h : curHostiles) {
          if (h < c.world.creatures.size() && isLiving(c.world.creatures[h]) &&
              c.world.creatures[h].ai.maximumHealth < 5000u) {
            const int gd = chebDistXY(pp, c.world.creatures[h].ai.position, dims);
            if (gd < bestGd) {
              bestGd = gd;
              popGuardToClear = h;
            }
          }
        }
      }
      if (popGuardToClear != UINT32_MAX) {
        const bool keepBrowniesOnPoPs =
            (maxMana > 600u && mapPopCount == 8u && !keyCharacterSlots.empty());
        const auto &defenders =
            (combatSummons.empty() && !keepBrowniesOnPoPs) ? playerSummons : combatSummons;
        for (unsigned s : defenders)
          (void)tryTarget(s, popGuardToClear);
      } else if (goalKind == GoalKind::killActor && goalActorSlot < c.world.creatures.size()) {
        for (unsigned s : combatSummons)
          (void)tryTarget(s, goalActorSlot);
      }
      }
      int nearestSafePoPDist = INT32_MAX;
      if (loaded.profile.mps) {
        for (std::size_t pi = 0; pi < loaded.profile.mps->powerPoints.size(); ++pi) {
          if (blacklistedPoPs.count(pi))
            continue;
          const auto &pp = loaded.profile.mps->powerPoints[pi];
          if (maxMana > 600u && mapPopCount >= 9u && pp.z >= 15)
            continue;
          if (policy_.strictBossHoardFloor && maxMana <= 600u && mapPopCount == 4u &&
              !keyCharacterSlots.empty() && pp.z <= 4)
            continue;
          if (policy_.enableBossHoardBurst && isDinasEmrys && deadOverlordWizard) {
            bool overlordNearPoP = false;
            for (unsigned h : curHostiles) {
              if (h < c.world.creatures.size() && isLiving(c.world.creatures[h]) &&
                  c.world.creatures[h].ai.type == 0u &&
                  c.world.creatures[h].ai.maximumHealth >= 1200u &&
                  chebDistXY(pp, c.world.creatures[h].ai.position, dims) <= 18) {
                overlordNearPoP = true;
                break;
              }
            }
            if (overlordNearPoP)
              continue;
          }
          if (!isPoPContestedByHostile(pp) && !isPoPInHostileDiplomacyTrigger(pp))
            nearestSafePoPDist = std::min(nearestSafePoPDist, dist3D(wizPos, pp, dims));
        }
      }
      bool standingOnCurrentPoP = false;
      if (loaded.profile.mps) {
        for (const auto &pp : loaded.profile.mps->powerPoints) {
          if (wizPos == pp) {
            standingOnCurrentPoP = true;
            break;
          }
        }
      }
      bool anyKeyAllyHurtOrPoisoned = (urgentAllyToHeal != UINT32_MAX);
      if (!anyKeyAllyHurtOrPoisoned && !keyCharacterSlots.empty()) {
        for (unsigned ks : keyCharacterSlots) {
          if (ks >= c.world.creatures.size() || !isLiving(c.world.creatures[ks]))
            continue;
          const auto &ka = c.world.creatures[ks];
          const bool allied =
              (ka.ai.owner == 0) ||
              (ka.ai.owner > 0 && ka.ai.owner < 8 &&
               c.world.relation[0][unsigned(ka.ai.owner)] != 0);
          if (!allied)
            continue;
          const bool poisoned =
              (ks < c.maintenance.size() && c.maintenance[ks].status8d5 > 0u);
          if (poisoned || ka.ai.health * 100u < ka.ai.maximumHealth * 75u) {
            anyKeyAllyHurtOrPoisoned = true;
            break;
          }
        }
      }
      const bool preferSafePoPOverFarSprites =
          (policy_.enableBossHoardBurst || policy_.enablePlayguideControlSpells ||
           policy_.overlordFlyKite || policy_.enableEscortTether);
      int bestSpriteDist = (standingOnCurrentPoP ||
                            savCommanderSiege ||
                            (fightingOverlordBoss && nearestHostileDist <= 10) ||
                            (nearestHostileDist <= 4) ||
                            (curMana < 25u && anyKeyAllyHurtOrPoisoned) ||
                            (policy_.strictBossHoardFloor &&
                             (maxMana <= 600u || mapPopCount >= 8u) && curMana >= 45u &&
                             !provenWorkingPoPs.empty()) ||
                            (policy_.enableBossHoardBurst && mapPopCount <= 2u &&
                             nearestSafePoPDist <= 14) ||
                            (policy_.strictBossHoardFloor && curMana >= 60u &&
                             nearestSafePoPDist <= 18) ||
                            (maxMana > 600u && mapPopCount == 8u && !keyCharacterSlots.empty() &&
                             !provenWorkingPoPs.empty() && popHolderSummonCount >= 2u))
                               ? 0 // Never walk off an active PoP, chase sprites during commander siege, or delay ally Cure!
                               : ((policy_.enableBossHoardBurst && mapPopCount <= 2u)
                                      ? 10
                                      : (preferSafePoPOverFarSprites && nearestSafePoPDist < 60
                                      ? std::min(16, nearestSafePoPDist)
                                      : (fromSav
                                             ? 45
                                             : ((curMana < 10u && nearestSafePoPDist < 26)
                                                    ? std::min(16, nearestSafePoPDist)
                                                    : 60)))); // Grab nearby untouched Mana Sprites before grinding slow PoPs!
      std::size_t bestSpriteIdx = SIZE_MAX;
      for (std::size_t wi = 0; wi < c.native.worldObjects.size(); ++wi) {
        if (blacklistedSprites.count(wi))
          continue;
        const auto &wo = c.native.worldObjects[wi];
        if (wo.active && wo.objectType == 19u) {
          if (rechargeSpriteIdx != static_cast<std::uint32_t>(wi)) {
            if (std::abs(wizPos.z - wo.position.z) >= 3)
              continue; // Never start chasing unreachable high-cliff Mana Sprites (e.g. Medieval R16 z=12..15)!
            if (wo.position.z >= wizPos.z + 2 && nearestSafePoPDist <= 45)
              continue; // Don't chase cliffside Mana Sprites when an accessible safe PoP is nearby!
          }
          const int sd = dist3D(wizPos, wo.position, dims);
          if (sd < bestSpriteDist) {
            bestSpriteDist = sd;
            bestSpriteIdx = wi;
          }
        }
      }
      if (bestSpriteIdx != SIZE_MAX) {
        const auto &spObj = c.native.worldObjects[bestSpriteIdx];
        if (rechargeSpriteIdx == static_cast<std::uint32_t>(bestSpriteIdx)) {
          if (stagnantMoveTicks >= 8u)
            rechargeSpriteWalkTicks += 4u;
          else
            rechargeSpriteWalkTicks += 1u;
        } else {
          rechargeSpriteIdx = static_cast<std::uint32_t>(bestSpriteIdx);
          rechargeSpriteWalkTicks = 0u;
        }
        const bool cliffSpriteUnreachable =
            (std::abs(wizPos.z - spObj.position.z) >= 4 && rechargeSpriteWalkTicks >= 40u);
        const bool stalledOnSprite =
            (stagnantMoveTicks >= 24u && rechargeSpriteWalkTicks >= 24u);
        const std::uint32_t maxSpriteWalk = preferSafePoPOverFarSprites ? 120u : 400u;
        if (stalledOnSprite || rechargeSpriteWalkTicks >= maxSpriteWalk || cliffSpriteUnreachable) {
          blacklistedSprites.insert(bestSpriteIdx);
          rechargeSpriteIdx = UINT32_MAX;
          rechargeSpriteWalkTicks = 0u;
        } else {
          goalKind = GoalKind::pickupObject;
          goalCell = spObj.position;
        }
      } else if (loaded.profile.mps && !loaded.profile.mps->powerPoints.empty()) {
        if (blacklistedPoPs.size() >= loaded.profile.mps->powerPoints.size())
          blacklistedPoPs.clear();
        std::optional<cs::model::Cell> keyAllyPos;
        for (const auto &act : session.actors()) {
          if (act.slot == 0u || act.exited || !act.keyCharacter ||
              act.slot >= c.world.creatures.size())
            continue;
          const auto &aa = c.world.creatures[act.slot];
          const bool allied =
              (aa.ai.owner == 0) ||
              (aa.ai.owner > 0 && aa.ai.owner < 8 &&
               c.world.relation[0][unsigned(aa.ai.owner)] != 0);
          if (isLiving(aa) && allied && aa.ai.health * 100u < aa.ai.maximumHealth * 85u) {
            keyAllyPos = aa.ai.position;
            break;
          }
        }
        int minPoPz = INT32_MAX;
        for (const auto &pp : loaded.profile.mps->powerPoints)
          minPoPz = std::min(minPoPz, pp.z);
        int bestPoPScore = INT32_MAX;
        int bestPoPDist = INT32_MAX;
        std::size_t bestIdx = SIZE_MAX;
        struct PoPCand {
          int score = INT32_MAX;
          int dist = INT32_MAX;
          std::size_t idx = SIZE_MAX;
          bool safe = false;
        };
        std::vector<PoPCand> popCands;
        for (std::size_t pi = 0; pi < loaded.profile.mps->powerPoints.size(); ++pi) {
          if (blacklistedPoPs.count(pi))
            continue;
          const auto &pp = loaded.profile.mps->powerPoints[pi];
          if (maxMana > 600u && mapPopCount >= 9u && pp.z >= 15)
            continue;
          if (policy_.strictBossHoardFloor && maxMana <= 600u && mapPopCount == 4u &&
              !keyCharacterSlots.empty() && pp.z <= 4)
            continue;
          if (policy_.enableBossHoardBurst && isDinasEmrys && deadOverlordWizard) {
            bool overlordNearPoP = false;
            for (unsigned h : curHostiles) {
              if (h < c.world.creatures.size() && isLiving(c.world.creatures[h]) &&
                  c.world.creatures[h].ai.type == 0u &&
                  c.world.creatures[h].ai.maximumHealth >= 1200u &&
                  chebDistXY(pp, c.world.creatures[h].ai.position, dims) <= 18) {
                overlordNearPoP = true;
                break;
              }
            }
            if (overlordNearPoP)
              continue;
          }
          const int d = dist3D(wizPos, pp, dims);
          const bool contested =
              isPoPContestedByHostile(pp) &&
              !(policy_.strictBossHoardFloor &&
                (wizPos == pp || (!isDinasEmrys && d <= 2 && provenWorkingPoPs.count(pi))) &&
                wiz.ai.health * 100u >=
                    wiz.ai.maximumHealth * (provenWorkingPoPs.count(pi) ? 55u : 70u));
          const bool dipTrapped = isPoPInHostileDiplomacyTrigger(pp);
          const bool guarded = isPoPGuardedByAnyNpc(pp, dipTrapped);
          bool nearHostileWizard = false;
          bool veryNearHostileWizard = false;
          for (unsigned h : curHostiles) {
            if (h < c.world.creatures.size() && isLiving(c.world.creatures[h]) &&
                c.world.creatures[h].ai.type == 0u &&
                (!isOverlordArena || std::abs(pp.z - c.world.creatures[h].ai.position.z) <= 5)) {
              const int hwDist = chebDistXY(pp, c.world.creatures[h].ai.position, dims);
              if (hwDist <= 22)
                nearHostileWizard = true;
              if (hwDist <= 6 ||
                  (policy_.enableBossHoardBurst && isDinasEmrys && deadOverlordWizard &&
                   c.world.creatures[h].ai.maximumHealth >= 1200u && hwDist <= 18))
                veryNearHostileWizard = true;
            }
          }
          const int dipPenalty = (curMana < 80u && dipTrapped) ? 500 : 0;
          const int guardPenalty =
              ((policy_.strictBossHoardFloor && maxMana <= 600u && mapPopCount == 4u &&
                keyCharacterSlots.size() >= 2u && pp.z <= 4)
                   ? 1500
                   : ((curMana < 80u && guarded) ? 150 : 0));
          const int wizPenalty =
              veryNearHostileWizard
                  ? ((policy_.enableBossHoardBurst && isDinasEmrys && deadOverlordWizard &&
                      curMana < 120u)
                         ? 2400
                         : 1200)
                  : (nearHostileWizard ? 400 : 0);
          const int policyCliffPenalty =
              (policy_.extraCliffPenalty > 0 && std::abs(pp.z - wizPos.z) >= 2 &&
               !provenWorkingPoPs.count(pi))
                  ? policy_.extraCliffPenalty
                  : 0;
          const int undergroundPenalty =
              (wizPos.z >= 5 && pp.z <= 3 && !provenWorkingPoPs.count(pi)) ? 900 : 0;
          const int cliffPenalty =
              policyCliffPenalty + undergroundPenalty +
              ((policy_.enableBossHoardBurst && isDinasEmrys && !wiz.ai.flying &&
                wiz.flag104 == 0u && wizPos.z < 12 && pp.z >= 14 && curMana < spellCost(84u))
                   ? 800
                   : 0) +
              ((maxMana > 600u && mapPopCount >= 9u && pp.z >= 15 && !provenWorkingPoPs.count(pi))
                  ? 600
                  : ((pp.z >= minPoPz + (isOverlordArena ? 5 : 6) &&
                      !provenWorkingPoPs.count(pi) &&
                      !(maxMana > 600u && pp.z <= wizPos.z + 1))
                         ? ((pp.z >= minPoPz + 10 && !isOverlordArena) ? 1800 : 300)
                         : 0));
          const int clearBonus =
              (!contested && !dipTrapped && !guarded && !nearHostileWizard) ? -100 : 0;
          const int provenBonus =
              (provenWorkingPoPs.count(pi) && !dipTrapped && !contested && !nearHostileWizard &&
               wiz.ai.health * 100u >= wiz.ai.maximumHealth * 55u)
                  ? ((maxMana > 600u && mapPopCount >= 9u)
                         ? -400
                         : (mapPopCount <= 2u ? -80 : -220))
                  : 0;
          const int standingBonus =
              (wizPos == pp)
                  ? -1000
                  : (((curMana < 20u ||
                       (maxMana > 600u && mapPopCount == 8u && !keyCharacterSlots.empty() &&
                        d <= 6)) &&
                      provenWorkingPoPs.count(pi) &&
                      d <= ((maxMana <= 600u || isOverlordArena || mapPopCount == 8u) ? 12 : 4) &&
                      !((maxMana <= 600u || isOverlordArena || mapPopCount == 8u)
                            ? veryNearHostileWizard
                            : nearHostileWizard))
                         ? -900
                         : ((mapPopCount > 2u &&
                             rechargePoPIdx == static_cast<std::uint32_t>(pi) &&
                             !veryNearHostileWizard && !contested)
                                ? -60
                                : 0));
          const bool keyAllyStandingOnPoP = [&]() {
            for (unsigned ks : keyCharacterSlots) {
              if (ks < c.world.creatures.size() && isLiving(c.world.creatures[ks]) &&
                  c.world.creatures[ks].ai.position == pp)
                return true;
            }
            return false;
          }();
          const int allyPenalty =
              (keyAllyPos ? std::min(30, dist3D(pp, *keyAllyPos, dims) / 2) : 0) +
              (keyAllyStandingOnPoP ? 500 : 0) +
              ((policy_.enableBossHoardBurst && isDinasEmrys && deadOverlordWizard &&
                [&]() {
                  for (unsigned ks : keyCharacterSlots) {
                    if (ks < c.world.creatures.size() && isLiving(c.world.creatures[ks]) &&
                        chebDistXY(pp, c.world.creatures[ks].ai.position, dims) <= 1)
                      return true;
                  }
                  return false;
                }())
                   ? 1400
                   : 0);
          const int dinasNorthEastBonus =
              (policy_.strictBossHoardFloor && isDinasEmrys && deadOverlordWizard &&
               balgurEncounter && pp.x >= 75 && pp.y <= 25 && !veryNearHostileWizard)
                  ? -850
                  : 0;
          const int med10SafeCornerPoPBonus =
              (maxMana > 600u && mapPopCount == 8u && !keyCharacterSlots.empty() &&
               session.runner().isCompleted(57u) &&
               pp.x <= 25 && pp.y >= 65 && !veryNearHostileWizard && !contested)
                  ? -850
                  : 0;
          const int score = d + (contested ? 450 : 0) + dipPenalty + guardPenalty + wizPenalty +
                            cliffPenalty + clearBonus + provenBonus + standingBonus + allyPenalty +
                            dinasNorthEastBonus + med10SafeCornerPoPBonus;
          popCands.push_back(PoPCand{score, d, pi, !contested && !dipTrapped && !veryNearHostileWizard});
          if (score < bestPoPScore) {
            bestPoPScore = score;
            bestPoPDist = d;
            bestIdx = pi;
          }
        }
        // Policy-driven PoP diversity (for alternate-PoP / farthest-safe-PoP search arms),
        // with commitment hysteresis so Cornelius commits to his chosen safe PoP instead of
        // oscillating at the midpoint between two opposite PoPs!
        if (!popCands.empty() && (policy_.popPreferenceRank > 0u || policy_.preferFarthestSafePoP) &&
            !(bestIdx < loaded.profile.mps->powerPoints.size() &&
              wizPos == loaded.profile.mps->powerPoints[bestIdx])) {
          const PoPCand *stickyCand = nullptr;
          if (rechargePoPIdx < loaded.profile.mps->powerPoints.size()) {
            for (const auto &pc : popCands) {
              if (pc.idx == static_cast<std::size_t>(rechargePoPIdx) && pc.safe && pc.dist <= 120) {
                stickyCand = &pc;
                break;
              }
            }
          }
          if (stickyCand != nullptr) {
            bestIdx = stickyCand->idx;
            bestPoPDist = stickyCand->dist;
            bestPoPScore = stickyCand->score;
          } else if (policy_.preferFarthestSafePoP) {
            std::vector<PoPCand> safeCands;
            for (const auto &pc : popCands) {
              if (pc.safe && pc.dist <= 110)
                safeCands.push_back(pc);
            }
            if (!safeCands.empty()) {
              auto farIt = std::max_element(safeCands.begin(), safeCands.end(),
                                            [](const PoPCand &a, const PoPCand &b) {
                                              return a.dist < b.dist;
                                            });
              bestIdx = farIt->idx;
              bestPoPDist = farIt->dist;
              bestPoPScore = farIt->score;
            }
          } else if (policy_.popPreferenceRank > 0u && popCands.size() > 1u) {
            std::sort(popCands.begin(), popCands.end(),
                      [](const PoPCand &a, const PoPCand &b) { return a.score < b.score; });
            const std::size_t pick =
                std::min<std::size_t>(policy_.popPreferenceRank, popCands.size() - 1u);
            if (popCands[pick].dist <= 120) {
              bestIdx = popCands[pick].idx;
              bestPoPDist = popCands[pick].dist;
              bestPoPScore = popCands[pick].score;
            }
          }
        }
        if (bestIdx == SIZE_MAX && !blacklistedPoPs.empty()) {
          blacklistedPoPs.clear();
        }
        if (bestIdx != SIZE_MAX && bestPoPDist <= 140) {
          const auto pp = loaded.profile.mps->powerPoints[bestIdx];
          if (rechargePoPIdx == static_cast<std::uint32_t>(bestIdx)) {
            if (wizPos == pp) {
              rechargePoPWalkTicks = 0u;
              bestRechargePoPDist = 0;
              // Reset baseline if we cast Cure/Fireball (so defensive casts never blacklist a working PoP!),
              // and require at least +1 mp (savSlowPoPPatience) or +2 mp (default) within chargeLimit ticks.
              const unsigned minManaGain =
                  (policy_.savSlowPoPPatience ||
                   (mapPopCount > 2u && provenWorkingPoPs.count(bestIdx)))
                      ? 1u
                      : 2u;
              if (curMana >= rechargePoPStartMana + minManaGain)
                provenWorkingPoPs.insert(bestIdx);
              const bool r16DragonCampedPoP =
                  (maxMana > 600u && mapPopCount >= 9u && nearestHostileDist <= 2 &&
                   (wiz.ai.behavior == 8 || wiz.ai.behavior == 9) &&
                   nearestHostile < c.world.creatures.size() &&
                   c.world.creatures[nearestHostile].ai.type == 21u &&
                   state_.castsIssued != rechargePoPStartCasts && curMana >= 80u);
              if (curMana >= maxMana || state_.castsIssued != rechargePoPStartCasts ||
                  curMana >= rechargePoPStartMana + minManaGain ||
                  (savCommanderSiege && provenWorkingPoPs.count(bestIdx) &&
                   nearestHostileDist <= 6 && !combatSummons.empty())) {
                rechargePoPStartMana = curMana;
                rechargePoPStartCasts = state_.castsIssued;
                rechargePoPChargeTicks = 0u;
              } else {
                rechargePoPChargeTicks += 4u;
              }
              // Abandon an unsafe PoP if taking sustained fire while low on mana (e.g. Greek R4
              // Centaurs shooting Cornelius down on (73,7,9)), or if generating 0 mana under fire!
              // On tiny 2-PoP maps (Greek R10) when curMana is 1..11, stay 1 pulse to reach Cure!
              const bool twoPopHoldForCure =
                  (loaded.profile.mps->powerPoints.size() <= 2u && curMana >= 1u && curMana < 12u);
              if (!twoPopHoldForCure &&
                  (r16DragonCampedPoP ||
                   (curMana == 0u && wiz.ai.health + 240u <= rechargePoPStartHp &&
                    rechargePoPChargeTicks >= 64u) ||
                   (maxMana >= 500u && maxMana <= 600u && mapPopCount == 4u && curMana < 40u &&
                    tick >= rechargeStartTick + 2400u) ||
                   (curMana < 45u && nearestHostileDist <= 6 &&
                    !(policy_.strictBossHoardFloor && maxMana > 600u && mapPopCount == 8u &&
                      !keyCharacterSlots.empty() &&
                      wiz.ai.health * 100u >= wiz.ai.maximumHealth * 45u) &&
                    wiz.ai.health + 180u <= rechargePoPStartHp &&
                    wiz.ai.health * 100u < wiz.ai.maximumHealth * 70u))) {
                provenWorkingPoPs.erase(bestIdx);
                rechargePoPChargeTicks = 600u;
                rechargeStartTick = tick;
              }
            } else if ((((policy_.enableBossHoardBurst &&
                          (maxMana <= 600u || mapPopCount >= 8u)) ||
                         policy_.overlordFlyKite)
                            ? (dist3D(wizPos, pp, dims) >= 1 && dist3D(wizPos, pp, dims) <= 2)
                            : (dist3D(wizPos, pp, dims) <= 2)) &&
                       nearestHostileDist <= 2 &&
                       stagnantMoveTicks >= 16u &&
                       !(loaded.profile.mps->powerPoints.size() <= 2u && curMana >= 1u &&
                         curMana < 12u) &&
                       wiz.ai.health * 100u < wiz.ai.maximumHealth * 50u) {
              // Blocked 1-2 tiles off a PoP while taking heavy melee damage (e.g. Greek R10
              // hostile standing directly on the PoP tile): abandon immediately!
              provenWorkingPoPs.erase(bestIdx);
              rechargePoPWalkTicks = 600u;
            } else if (wiz.ai.behavior == 6) {
              // Webbed / tangled in place — never blacklist a PoP while immobilized!
            } else if ((fromSav ||
                        ((policy_.popSniperClearHarasser || policy_.enableBossHoardBurst) &&
                         bestPoPDist <= 1)) &&
                       (state_.castsIssued != rechargePoPStartCasts ||
                        (fromSav && savCommanderSiege && (wiz.ai.flying != 0u || wiz.flag104 != 0u) &&
                         popHolderSummonCount >= 1u && curMana >= 65u))) {
              // Casting summons/Cure/sniper shots while standing on a PoP: don't falsely blacklist!
              rechargePoPStartCasts = state_.castsIssued;
              rechargePoPStartMana = curMana;
              rechargePoPWalkTicks = 0u;
              rechargePoPChargeTicks = 0u;
            } else if (bestPoPDist < bestRechargePoPDist) {
              bestRechargePoPDist = bestPoPDist;
              rechargePoPWalkTicks = 0u;
              rechargePoPChargeTicks = 0u;
              rechargePoPStartMana = curMana;
              rechargePoPStartHp = wiz.ai.health;
              rechargePoPStartCasts = state_.castsIssued;
            } else if (stagnantMoveTicks >= 8u &&
                       (!provenWorkingPoPs.count(bestIdx) || nearestHostileDist > 4)) {
              rechargePoPWalkTicks += 4u;
            } else if (!provenWorkingPoPs.count(bestIdx) || nearestHostileDist > 4) {
              rechargePoPWalkTicks += 1u;
            }
          } else {
            if (rechargePoPIdx < loaded.profile.mps->powerPoints.size() &&
                curMana <= 10u && nearestHostileDist <= 8 &&
                dist3D(wizPos, loaded.profile.mps->powerPoints[rechargePoPIdx], dims) <= 8 &&
                !provenWorkingPoPs.count(rechargePoPIdx)) {
              blacklistedPoPs.insert(rechargePoPIdx);
            }
            rechargePoPIdx = static_cast<std::uint32_t>(bestIdx);
            bestRechargePoPDist = bestPoPDist;
            rechargePoPWalkTicks = 0u;
            rechargePoPChargeTicks = 0u;
            rechargePoPStartMana = curMana;
            rechargePoPStartHp = wiz.ai.health;
            rechargePoPStartCasts = state_.castsIssued;
          }
          // If standing on pp and a summon sits on it, step them aside; blacklist if unreachable or
          // standing on it for 96 ticks yields 0 mana (contested). Give provenWorkingPoPs 2x patience
          // so a single wandering monster bumping Cornelius 1 tile off doesn't abandon a cleared PoP!
          const std::uint32_t walkLimit =
              (provenWorkingPoPs.count(bestIdx) || fightingOverlordBoss ||
               (policy_.strictBossHoardFloor && maxMana <= 600u && mapPopCount == 4u &&
                !keyCharacterSlots.empty()))
                  ? 480u
                  : (((maxMana < 500u || isDinasEmrys ||
                       (policy_.enableStuckCellBlacklist && bestPoPDist > 16))
                          ? (stagnantMoveTicks < 16u)
                          : (wiz.ai.motion != 0u))
                         ? 320u
                         : 160u);
          const std::uint32_t chargeLimit =
              provenWorkingPoPs.count(bestIdx)
                  ? ((curMana < 20u ||
                      (policy_.strictBossHoardFloor && (maxMana <= 600u || mapPopCount >= 8u)))
                         ? 600u
                         : (mapPopCount <= 2u ? 192u : 400u))
                  : (policy_.savSlowPoPPatience ? 220u : 96u);
          if (rechargePoPWalkTicks >= walkLimit || rechargePoPChargeTicks >= chargeLimit) {
            if (rechargePoPChargeTicks >= chargeLimit && !fightingOverlordBoss && curMana >= 260u) {
              // PoP ran dry with >= 260 mana already banked — go fight immediately!
              rechargingMana = false;
            } else {
              if (verbose) {
                std::cout << "  [blacklist PoP " << bestIdx << " t=" << tick
                          << " w=" << rechargePoPWalkTicks << "/" << walkLimit
                          << " c=" << rechargePoPChargeTicks << "/" << chargeLimit
                          << " proven=" << provenWorkingPoPs.count(bestIdx) << "]\n";
              }
              blacklistedPoPs.insert(bestIdx);
              rechargePoPIdx = UINT32_MAX;
              rechargePoPWalkTicks = 0u;
              rechargePoPChargeTicks = 0u;
              bestRechargePoPDist = INT32_MAX;
              goalKind = GoalKind::rechargePoP;
              goalCell = wizPos;
            }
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
    }

    // Universal Anti-Melee-Pin Unstick (strictly opt-in via policy flags; Arm 0 pure):
    // Prevents Cornelius from standing body-blocked at d<=2 for 1500+ ticks by a single
    // Basilisk/Vampire/Wraith/Griffon while marching to a distant boss or contested PoP!
    // Never divert Cornelius's last mana away from executing a <= 150 HP wizard boss in range!
    const bool executingNearDeadBoss =
        (goalKind == GoalKind::killActor && goalActorSlot < c.world.creatures.size() &&
         c.world.creatures[goalActorSlot].ai.type == 0u &&
         c.world.creatures[goalActorSlot].ai.maximumHealth < 5000u &&
         c.world.creatures[goalActorSlot].ai.health <= 150u &&
         chebDistXY(wizPos, c.world.creatures[goalActorSlot].ai.position, dims) <= 10);
    if ((policy_.enableStuckCellBlacklist || policy_.enablePlayguideControlSpells ||
         policy_.popSniperClearHarasser) &&
        !isTutorial && !executingNearDeadBoss && nearestHostile != UINT32_MAX &&
        nearestHostileDist <= 2 && stagnantMoveTicks >= 24u && !wiz.ai.flying &&
        wiz.flag104 == 0u && nearestHostile < c.world.creatures.size() &&
        c.world.creatures[nearestHostile].ai.maximumHealth < 5000u) {
      const auto &pinHostile = c.world.creatures[nearestHostile];
      const unsigned pinGen =
          nearestHostile < c.generations.size() ? c.generations[nearestHostile] : 1u;
      const game::Handle pinHandle{nearestHostile, pinGen};
      const int pinDz = std::abs(wizPos.z - pinHostile.ai.position.z);

      // 1) Redirect nearby combat summons to peel the pinner immediately
      if (tick % 16u == 0u) {
        for (unsigned s : combatSummons) {
          if (s < c.world.creatures.size() && isLiving(c.world.creatures[s]) &&
              chebDistXY(wizPos, c.world.creatures[s].ai.position, dims) <= 14) {
            (void)tryTarget(s, nearestHostile);
          }
        }
      }
      // 2) Blast the pinning creature immediately (6-mp Fireball 1-shots 21-HP Basilisks!)
      //    On strictBossHoardFloor with key allies, preserve a 40-mp Cure reserve while recharging
      //    and never spam ground Fireballs at hovering flying Sprites (ai.flying != 0).
      const bool med10HoldPoPPinCast =
          (policy_.strictBossHoardFloor && maxMana > 600u && mapPopCount == 8u &&
           !keyCharacterSlots.empty() && goalKind == GoalKind::rechargePoP &&
           wizPos == goalCell && curMana < 160u &&
           wiz.ai.health * 100u >= wiz.ai.maximumHealth * 65u);
      const unsigned pinReserve =
          (!keyCharacterSlots.empty() && rechargingMana)
              ? std::max<unsigned>(40u, policy_.escortCureManaReserve)
              : 0u;
      if (!needUrgentSelfCure && !med10HoldPoPPinCast && tick >= lastCombatCastTick + 8u &&
          !(policy_.strictBossHoardFloor && pinHostile.ai.type == 15u) &&
          curMana >= spellCost(71u) + pinReserve) {
        bool pinCastOk = false;
        if (pinHostile.protection8c9 > 0u && spellLearned(72u) &&
            curMana >= spellCost(72u) + std::max<unsigned>(10u, pinReserve)) {
          pinCastOk = tryCast(72u, pinHandle, std::nullopt);
        } else if (pinDz <= 2 && pinHostile.ai.health > 75u && spellLearned(89u) &&
                   curMana >= spellCost(89u) + std::max<unsigned>(15u, pinReserve) &&
                   wiz.ai.health * 100u >= wiz.ai.maximumHealth * 70u) {
          pinCastOk = tryCast(89u, pinHandle, std::nullopt);
        } else if (pinDz <= 2 && spellLearned(71u)) {
          pinCastOk = tryCast(71u, pinHandle, std::nullopt);
        }
        if (pinCastOk)
          lastCombatCastTick = tick;
      }
      // 3) If STILL pinned after 64 stagnant ticks: blacklist contested PoP + Fly/Teleport out!
      //    NEVER blacklist a PoP Cornelius is actively standing on while healthy (>= 50% HP)!
      if (stagnantMoveTicks >= 64u) {
        if (goalKind == GoalKind::rechargePoP && rechargePoPIdx != UINT32_MAX &&
            loaded.profile.mps && rechargePoPIdx < loaded.profile.mps->powerPoints.size() &&
            !((maxMana <= 600u || mapPopCount >= 8u) &&
              wizPos == loaded.profile.mps->powerPoints[rechargePoPIdx] &&
              wiz.ai.health * 100u >= wiz.ai.maximumHealth * 50u)) {
          blacklistedPoPs.insert(rechargePoPIdx);
          rechargePoPIdx = UINT32_MAX;
          rechargePoPWalkTicks = 0u;
          rechargePoPChargeTicks = 0u;
        }
        if (spellLearned(84u) && curMana >= spellCost(84u) && wiz.mode == 0 &&
            !((policy_.strictBossHoardFloor ||
               (policy_.enableSquadRallyBurst && !policy_.enableBossHoardBurst)) &&
              maxMana > 600u && mapPopCount == 8u && !keyCharacterSlots.empty() &&
              goalKind == GoalKind::rechargePoP && wizPos == goalCell &&
              wiz.ai.health * 100u >= wiz.ai.maximumHealth * 65u) &&
            (lastOrnithopterTick == 0u || tick >= lastOrnithopterTick + 90u) &&
            (!policy_.enableRoofAwareFlight || hasOpenSkyAbove(session, wizPos, 4))) {
          if (tryCast(84u, playerHandle(), std::nullopt))
            lastOrnithopterTick = tick;
        } else if (spellLearned(55u) && curMana >= spellCost(55u) &&
                   (lastTeleportTick == 0u || tick >= lastTeleportTick + 120u)) {
          int dx = wizPos.x - pinHostile.ai.position.x;
          int dy = wizPos.y - pinHostile.ai.position.y;
          if (dx == 0 && dy == 0)
            dx = 1;
          const int tx = std::clamp(wizPos.x + dx * 6, 2, dims.x - 3);
          const int ty = std::clamp(wizPos.y + dy * 6, 2, dims.y - 3);
          if (auto tpCell = findLegalStandNearCell(session, 0u, {tx, ty, wizPos.z}, 5, false, 1)) {
            if (tryCast(55u, std::nullopt, game::Point{tpCell->x, tpCell->y, tpCell->z}))
              lastTeleportTick = tick;
          }
        }
      }
    }

    // Track goal stall ONLY when stuck — allow full 3D detours around hills, bunkers, and walls!
    // Evade any unkillable 5000+-HP scripted boss (e.g. Overlord in Greek R7 / Celtic R8!)
    // ALWAYS keep >= 13 tiles of distance from a 5000+-HP Overlord so Cornelius never gets
    // chopped down in 200 ticks while escorting Lucan!
    if (goalKind != GoalKind::portal ||
        (maxMana >= 500u && maxMana <= 600u && curMana < 30u &&
         chebDistXY(wizPos, goalCell, dims) > 12 &&
         !(mapPopCount == 6u && wizPos.x < 45 && wizPos.y < 45))) {
      for (unsigned h : curHostiles) {
        if (h >= c.world.creatures.size())
          continue;
        const auto &hc = c.world.creatures[h];
        if (!isLiving(hc) || hc.ai.maximumHealth < 5000u)
          continue;
        const int od = chebDistXY(wizPos, hc.ai.position, dims);
        if (maxMana < 500u && goalKind == GoalKind::portal &&
            wiz.ai.health * 100u >= wiz.ai.maximumHealth * 45u && od > 6)
          continue;
        const bool vulnerable =
            (wiz.ai.health * 100u < wiz.ai.maximumHealth * 75u) || (curMana < 30u);
        const bool rushingCriticalAlly =
            (urgentAllyToHeal < c.world.creatures.size() &&
             c.world.creatures[urgentAllyToHeal].ai.health * 100u <
                 c.world.creatures[urgentAllyToHeal].ai.maximumHealth * 65u);
        const bool nearOpenPortalWaitingAlly =
            (exitGateRequiresAllyExit && !session.portals().empty() &&
             chebDistXY(wizPos, session.portals()[0].arenaPosition, dims) <= 22);
        const int evadeRadius =
            policy_.overlordFlyKite
                ? ((rushingCriticalAlly && wiz.ai.health * 100u >= wiz.ai.maximumHealth * 55u) ? 5
                                                                                              : 20)
                : ((rushingCriticalAlly && wiz.ai.health * 100u >= wiz.ai.maximumHealth * 55u)
                       ? 0
                       : (nearOpenPortalWaitingAlly
                              ? 18
                              : ((hc.ai.flying != 0u) ? (vulnerable ? 17 : 13) : 9)));
        if (od <= evadeRadius) {
          if (!fromSav && !wiz.ai.flying && wiz.flag104 == 0u && wiz.mode == 0 &&
              spellLearned(84u) && curMana >= spellCost(84u) &&
              (policy_.overlordFlyKite || exitGateRequiresAllyExit || od <= 8 ||
               stagnantMoveTicks >= 8u) &&
              (lastOrnithopterTick == 0u || tick >= lastOrnithopterTick + 120u)) {
            if (tryCast(84u, playerHandle(), std::nullopt))
              lastOrnithopterTick = tick;
          }
          int ex = wizPos.x;
          int ey = wizPos.y;
          bool foundSafeSpot = false;
          cs::model::Cell chosenSafeSpot = wizPos;
          if (exitGateRequiresAllyExit && !session.portals().empty()) {
            // Steer cleanly away from the unkillable Overlord toward a safe ground-level spot
            // near the open exit portal without ever landing on a high temple roof (z > pPos.z+2)
            // where Cornelius could be stranded once Fly expires (Greek_R7 Thebes!).
            const auto pPos = session.portals()[0].arenaPosition;
            const int maxGroundZ = pPos.z + 2;
            const bool needGroundLanding = !policy_.overlordFlyKite;
            int pdx = pPos.x - wizPos.x;
            int pdy = pPos.y - wizPos.y;
            if (dims.x > 0) {
              if (pdx > dims.x / 2) pdx -= dims.x;
              else if (pdx < -dims.x / 2) pdx += dims.x;
            }
            if (dims.y > 0) {
              if (pdy > dims.y / 2) pdy -= dims.y;
              else if (pdy < -dims.y / 2) pdy += dims.y;
            }
            const int sdx = (pdx > 8) ? 14 : ((pdx < -8) ? -14 : 0);
            const int sdy = (pdy > 8) ? 14 : ((pdy < -8) ? -14 : 0);
            if (sdx != 0 || sdy != 0) {
              ex = ((wizPos.x + sdx) % dims.x + dims.x) % dims.x;
              ey = ((wizPos.y + sdy) % dims.y + dims.y) % dims.y;
              if (needGroundLanding) {
                if (auto direct = findLegalStandNearCell(session, 0u, {ex, ey, pPos.z}, 4, false);
                    direct && direct->z <= maxGroundZ) {
                  chosenSafeSpot = *direct;
                  foundSafeSpot = true;
                }
              }
            }
            if (!foundSafeSpot) {
              // Pick the flat-ground open direction that maximizes clearance from the Overlord
              // and hostile wizards while moving toward the portal without climbing temple walls
              // or stepping into the portal early.
              static constexpr int kOrbitDirs[8][2] = {
                  {0, -1}, {0, 1}, {-1, 0}, {1, 0}, {-1, -1}, {1, -1}, {-1, 1}, {1, 1}};
              int bestOrbitScore = INT32_MIN;
              const int refZ = std::min(wizPos.z, pPos.z);
              for (int di = 0; di < 8; ++di) {
                const int cx = ((wizPos.x + kOrbitDirs[di][0] * 12) % dims.x + dims.x) % dims.x;
                const int cy = ((wizPos.y + kOrbitDirs[di][1] * 12) % dims.y + dims.y) % dims.y;
                auto end = findLegalStandNearCell(session, 0u, {cx, cy, refZ}, 3, false, 1);
                if (!end || end->z > maxGroundZ)
                  continue;
                if (chebDistXY(*end, pPos, dims) <= 3)
                  continue;
                int minWizDist = chebDistXY(*end, hc.ai.position, dims);
                for (unsigned h2 : curHostiles) {
                  if (h2 < c.world.creatures.size() && isLiving(c.world.creatures[h2]) &&
                      c.world.creatures[h2].ai.type == 0u) {
                    minWizDist = std::min(
                        minWizDist, chebDistXY(*end, c.world.creatures[h2].ai.position, dims));
                  }
                }
                const int score = minWizDist * 10 - chebDistXY(*end, pPos, dims) * 2;
                if (score > bestOrbitScore) {
                  bestOrbitScore = score;
                  chosenSafeSpot = *end;
                  foundSafeSpot = true;
                  ex = end->x;
                  ey = end->y;
                }
              }
            }
          } else {
            int dx = wizPos.x - hc.ai.position.x;
            int dy = wizPos.y - hc.ai.position.y;
            if (dx == 0 && dy == 0)
              dx = 1;
            if (stagnantMoveTicks >= 8u || wizPos.x <= 4 || wizPos.x >= dims.x - 5 ||
                wizPos.y <= 4 || wizPos.y >= dims.y - 5) {
              const int tmp = dx;
              dx = ((tick / 16u) % 2u == 0u) ? -dy : dy;
              dy = ((tick / 16u) % 2u == 0u) ? tmp : -tmp;
            }
            ex = std::clamp(wizPos.x + (dx >= 0 ? 14 : -14), 2, dims.x - 3);
            ey = std::clamp(wizPos.y + (dy >= 0 ? 14 : -14), 2, dims.y - 3);
          }
          const bool preferAirEscape =
              (policy_.overlordFlyKite && (wiz.ai.flying != 0u || wiz.flag104 != 0u));
          int escapeZ = wizPos.z;
          if (preferAirEscape && !session.portals().empty()) {
            escapeZ = std::min(dims.z - 2, std::max(wizPos.z, session.portals()[0].arenaPosition.z));
          }
          if (foundSafeSpot) {
            goalKind = GoalKind::moveCell;
            goalCell = chosenSafeSpot;
            goalEventId = 0u;
          } else if (auto safeSpot = findLegalStandNearCell(session, 0u, {ex, ey, escapeZ}, 4,
                                                            preferAirEscape)) {
            goalKind = GoalKind::moveCell;
            goalCell = *safeSpot;
            goalEventId = 0u;
          }
          break;
        }
      }
    }
    if (policy_.overlordFlyKite && !fromSav && !session.portals().empty() &&
        session.portals()[0].open) {
      if (!wiz.ai.flying && wiz.flag104 == 0u && wiz.mode == 0 &&
          spellLearned(84u) && curMana >= spellCost(84u) + 10u &&
          (lastOrnithopterTick == 0u || tick >= lastOrnithopterTick + 120u)) {
        if (tryCast(84u, playerHandle(), std::nullopt))
          lastOrnithopterTick = tick;
      }
      // Once the portal is open and we are only waiting for an escort ally (e.g. Greek R7 Lucan
      // walking up to (72,72,18)) while an unkillable Overlord patrols, fly onto a SOLID high-ground
      // PoP/plateau beside the portal (e.g. (71,71,19)!) so Cornelius NEVER falls when flight ends
      // and recharges full mana to keep Phoenixes/Cure active for Lucan!
      if (exitGateBlocked && goalKind == GoalKind::killActor &&
          (wiz.ai.flying != 0u || wiz.flag104 != 0u || curMana >= spellCost(84u) + 10u)) {
        const auto pp = session.portals()[0].arenaPosition;
        std::optional<cs::model::Cell> refugeSpot;
        if (loaded.profile.mps) {
          int bestPd = 10;
          for (const auto &pop : loaded.profile.mps->powerPoints) {
            const int pd = chebDistXY(pop, pp, dims);
            if (pd < bestPd && pop.z >= pp.z - 2) {
              bestPd = pd;
              refugeSpot = pop;
            }
          }
        }
        if (!refugeSpot) {
          const int hx = ((pp.x - 4) % dims.x + dims.x) % dims.x;
          const int hy = ((pp.y - 4) % dims.y + dims.y) % dims.y;
          refugeSpot = findLegalStandNearCell(session, 0u, {hx, hy, pp.z}, 5, false);
        }
        if (refugeSpot) {
          goalKind = GoalKind::rechargePoP;
          goalCell = *refugeSpot;
          goalEventId = 0u;
        }
      }
    }

    if (goalKind == GoalKind::moveCell && tick < followerRescueUntilTick &&
        followerRescueSlot < c.world.creatures.size() &&
        isLiving(c.world.creatures[followerRescueSlot])) {
      const auto &fa = c.world.creatures[followerRescueSlot];
      if (chebDistXY(wizPos, fa.ai.position, dims) <= 1 &&
          std::abs(wizPos.z - fa.ai.position.z) <= 1) {
        followerRescueUntilTick = 0u;
      } else if (stagnantMoveTicks >= 24u && std::abs(wizPos.z - fa.ai.position.z) >= 1) {
        // Separated from follower by an indoor chamber wall (e.g. Medieval R4 Ariadne at
        // (98,87,7) outside the north wall while Cornelius stands inside at (99,85,6)):
        // walk out the west/south entrance to lead them around the wall!
        const int wx = ((goalCell.x - 14) % dims.x + dims.x) % dims.x;
        const int wy = ((goalCell.y - 6) % dims.y + dims.y) % dims.y;
        if (auto outSpot = findLegalStandNearCell(session, 0u, {wx, wy, 6}, 5, false))
          goalCell = *outSpot;
        else
          goalCell = fa.ai.position;
      } else {
        goalCell = fa.ai.position;
      }
    }

    const int curGoalDist = dist3D(wizPos, goalCell, dims);
    const std::uint32_t goalTrackKey =
        (goalEventId != 0u &&
         !((maxMana < 500u || (maxMana > 600u && mapPopCount == 4u)) &&
           goalKind == GoalKind::moveCell))
            ? goalEventId
            : (0x80000000u | (unsigned(goalCell.x & 0xff) << 16) |
               (unsigned(goalCell.y & 0xff) << 8) | unsigned(goalCell.z & 0xff));
    if (goalTrackKey == lastGoalId) {
      if (curGoalDist < bestGoalDist) {
        bestGoalDist = curGoalDist;
        goalStallTicks = 0u;
      } else if (stagnantMoveTicks >= 8u) {
        goalStallTicks += 4u;
      } else {
        goalStallTicks += 1u; // Actively walking a 3D detour -> 4x longer patience!
      }
    } else {
      lastGoalId = goalTrackKey;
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
                << " casts=" << state_.castsIssued << " moves=" << state_.movesIssued;
      if (nearestHostile < c.world.creatures.size()) {
        const auto &nh = c.world.creatures[nearestHostile];
        std::cout << " nh=" << nearestHostile << "(t" << nh.ai.type << ",o" << nh.ai.owner
                  << ",d" << nearestHostileDist << ",hp" << nh.ai.health << ")";
      }
      if (goalActorSlot < c.world.creatures.size()) {
        const auto &ta = c.world.creatures[goalActorSlot];
        const unsigned mit =
            goalActorSlot < c.execution.size() ? c.execution[goalActorSlot].mitigation90 : 0u;
        const unsigned sh =
            goalActorSlot < c.maintenance.size() ? c.maintenance[goalActorSlot].status821 : 0u;
        std::cout << " tgtHp=" << ta.ai.health << "/" << ta.ai.maximumHealth
                  << " tgtPos=(" << ta.ai.position.x << "," << ta.ai.position.y << ","
                  << ta.ai.position.z << ")"
                  << " mit=" << mit << " pf=" << ta.protection8c9 << " st821=" << sh;
      }
      for (const auto &act : session.actors()) {
        if (act.slot != 0u && !act.exited && act.keyCharacter &&
            act.slot < c.world.creatures.size() && isLiving(c.world.creatures[act.slot])) {
          const auto &aa = c.world.creatures[act.slot];
          std::cout << " key[" << act.name << " hp=" << aa.ai.health << "/" << aa.ai.maximumHealth
                    << "@(" << aa.ai.position.x << "," << aa.ai.position.y << ","
                    << aa.ai.position.z << ")->(" << aa.destination.x << "," << aa.destination.y
                    << "," << aa.destination.z << ")b=" << aa.ai.behavior << "m=" << aa.ai.motion
                    << "rp=" << aa.routePhase << "cd=" << aa.cooldown
                    << "blk=" << aa.block7c << aa.block71c << aa.block723 << "]";
        }
      }
      if (fromSav && !playerSummons.empty()) {
        std::cout << " sum=[";
        for (unsigned s : playerSummons) {
          if (s < c.world.creatures.size()) {
            const auto &sa = c.world.creatures[s];
            std::cout << s << ":t" << sa.ai.type << "@(" << sa.ai.position.x << ","
                      << sa.ai.position.y << "," << sa.ai.position.z << ")b" << sa.ai.behavior
                      << "t" << sa.ai.target << " ";
          }
        }
        std::cout << "]";
      }
      if (!session.portals().empty()) {
        std::cout << " portals=[";
        for (const auto &p : session.portals()) {
          std::cout << "(" << p.arenaPosition.x << "," << p.arenaPosition.y << ","
                    << p.arenaPosition.z << ":open=" << p.open << ",ent=" << p.entryStarted
                    << ",ch=" << p.exitCharacter << ")";
        }
        std::cout << "]";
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
      // Celtic/fragile formation discipline inside killActor: NEVER sprint 30 tiles ahead
      // of slow Zombies/Phoenixes into a rival wizard's face! Wait until at least 1-2 combat
      // summons are closer to the target than Cornelius, and fire Magic Arrow (71) from range!
      if (policy_.kiteBehindSummons && fromSav && !combatSummons.empty() &&
          tgt.ai.maximumHealth < 5000u) {
        const auto &scK = session.continuation();
        int closerSummons = 0;
        for (unsigned s : combatSummons) {
          if (s < scK.world.creatures.size() && isLiving(scK.world.creatures[s])) {
            (void)tryTarget(s, goalActorSlot);
            if (chebDistXY(scK.world.creatures[s].ai.position, tgt.ai.position, dims) <= d + 4)
              ++closerSummons;
          }
        }
        if (policy_.celticZombieDiscipline && spellLearned(71u) &&
            curMana >= spellCost(71u) && d <= 10 && tick >= lastCombatCastTick + 16u) {
          const game::Handle th{goalActorSlot, tgtGen};
          if (tryCast(71u, th, std::nullopt))
            lastCombatCastTick = tick;
        }
        if (d <= 14 && closerSummons == 0) {
          int kdx = wizPos.x - tgt.ai.position.x;
          int kdy = wizPos.y - tgt.ai.position.y;
          if (dims.x > 0) {
            if (kdx > dims.x / 2) kdx -= dims.x;
            else if (kdx < -dims.x / 2) kdx += dims.x;
          }
          if (dims.y > 0) {
            if (kdy > dims.y / 2) kdy -= dims.y;
            else if (kdy < -dims.y / 2) kdy += dims.y;
          }
          if (kdx == 0 && kdy == 0)
            kdx = 1;
          const int kx = ((wizPos.x + (kdx >= 0 ? 7 : -7)) % dims.x + dims.x) % dims.x;
          const int ky = ((wizPos.y + (kdy >= 0 ? 7 : -7)) % dims.y + dims.y) % dims.y;
          if (tick >= lastGoalMoveTick + 16u) {
            if (auto back = findLegalStandNearCell(session, 0u, {kx, ky, wizPos.z}, 3, false)) {
              (void)tryMove(0u, *back);
              lastGoalMoveTick = tick;
            }
          }
          return true;
        }
      }
      // Direct combat summons to attack target — in pre-deployed zero-mana pit fights
      // (Medieval R10), let ranged Elves (type 3) target Malduc directly while melee Fauns
      // clear reachable pit minions near our units, and print army status in verbose mode.
      unsigned arenaMinionTarget = UINT32_MAX;
      if (zeroManaArmyFight) {
        int bestScore = INT32_MAX;
        const auto &sc = session.continuation();
        for (unsigned h : curHostiles) {
          if (h == goalActorSlot || h >= sc.world.creatures.size())
            continue;
          const auto &hc = sc.world.creatures[h];
          if (!isLiving(hc) || hc.ai.type == 0u || hc.ai.maximumHealth >= 300u)
            continue;
          if (hc.ai.position.z > 6 || (extendedZeroManaPolicy && hc.ai.flying != 0))
            continue;
          const int md = chebDistXY(wizPos, hc.ai.position, dims);
          if (md > 24)
            continue;
          if (md < bestScore) {
            bestScore = md;
            arenaMinionTarget = h;
          }
        }
      }
      {
        const auto &sc = session.continuation();
        auto list = combatSummons.empty() ? playerSummons : combatSummons;
        // In pre-deployed zero-mana army fights (Medieval R10), also command healthy
        // player-owned KeyCharacter warriors (Lancelot, 600 HP KING!) to fight alongside
        // the army until Malduc triggers his 50%-HP arena-gate collapse (mit > 0) or
        // Lancelot drops below 65% HP!
        const bool bossShieldedPostGate =
            (goalActorSlot < sc.execution.size() && sc.execution[goalActorSlot].mitigation90 > 0u);
        const bool keyWarriorAssist =
            (zeroManaArmyFight && !bossShieldedPostGate) ||
            (hasFlat5PoPKnightEscort && tgt.ai.type == 0u && d <= 12);
        if (keyWarriorAssist) {
          for (unsigned ks : keyCharacterSlots) {
            if (ks < sc.world.creatures.size() && isLiving(sc.world.creatures[ks]) &&
                sc.world.creatures[ks].ai.owner == 0 &&
                sc.world.creatures[ks].ai.health * 100u >=
                    sc.world.creatures[ks].ai.maximumHealth * 65u) {
              list.push_back(ks);
            }
          }
        }
        for (unsigned s : list) {
          if (s >= sc.world.creatures.size())
            continue;
          const auto &scA = sc.world.creatures[s];
          const bool isRangedUnit = (scA.ai.ranged != 0u || scA.ai.type == 3u);
          const unsigned wantTgt =
              (zeroManaArmyFight && !isRangedUnit && arenaMinionTarget != UINT32_MAX)
                  ? arenaMinionTarget
                  : goalActorSlot;
          if (scA.ai.target != int(wantTgt)) {
            (void)tryTarget(s, wantTgt);
          }
        }
      }

      // Cast high-efficiency boss-killing spells, ALWAYS deferring to Cure (41) when HP < 70%!
      // Avoid AoE splash spells (88/34/89) when ANY living allied non-player creature (wizard OR
      // allied minion!) is within 6 tiles of the target so we NEVER trigger Chaos.exe
      // Army::RecordDamage (>= 100 friendly fire) alliance betrayal!
      bool allyNearTarget = false;
      bool allyNearSfSplash = false;
      {
        const auto &sc = session.continuation();
        const int splashGuardRadius =
            (maxMana > 600u && mapPopCount >= 9u && deadOverlordWizard) ? 9 : 6;
        for (unsigned s = 1u; s < sc.world.creatures.size(); ++s) {
          const auto &ac = sc.world.creatures[s];
          if (!isLiving(ac) || ac.ai.owner <= 0 || ac.ai.owner >= 8)
            continue;
          if (sc.world.relation[0][unsigned(ac.ai.owner)] != 0) {
            const int adxy = chebDistXY(tgt.ai.position, ac.ai.position, dims);
            const int adz = std::abs(tgt.ai.position.z - ac.ai.position.z);
            if (adxy <= splashGuardRadius)
              allyNearTarget = true;
            if (adxy <= 3 && adz <= 2)
              allyNearSfSplash = true;
          }
        }
      }
      bool castOk = false;
      const int dz = std::abs(wizPos.z - tgt.ai.position.z);
      const bool isGreekKnossos =
          (maxMana <= 600u && mapPopCount == 4u && keyCharacterSlots.size() >= 2u);
      const unsigned freshFlightFloor =
          (!fromSav && !isTutorial && mapPopCount > 0u && maxMana >= 500u && spellLearned(84u))
              ? ((policy_.strictBossHoardFloor &&
                  ((isDinasEmrys && deadOverlordWizard && fightingOverlordBoss &&
                    tgt.ai.type == 0u && tgt.ai.health <= 400u) ||
                   (isGreekKnossos && tgt.ai.type == 0u && tick < 900u)))
                     ? 0u
                     : ((policy_.strictBossHoardFloor && isDinasEmrys && deadOverlordWizard &&
                         fightingOverlordBoss && balgurEncounter && tgt.ai.health > 400u)
                            ? 100u
                            : ((policy_.strictBossHoardFloor && isDinasEmrys && deadOverlordWizard &&
                                fightingOverlordBoss && !wiz.ai.flying && wiz.flag104 == 0u &&
                                tgt.ai.health > 300u)
                                   ? 60u
                                   : ((policy_.strictBossHoardFloor && !isDinasEmrys && tgt.ai.type == 0u &&
                                       (!isGreekKnossos || tgt.ai.health <= 240u) &&
                                       (tgt.ai.health * 100u <= tgt.ai.maximumHealth * 50u ||
                                        (maxMana > 600u && mapPopCount == 8u && !keyCharacterSlots.empty())) &&
                                       wiz.ai.health * 100u >= wiz.ai.maximumHealth * 70u)
                                          ? 10u
                                          : ((tgt.ai.type == 0u && tgt.ai.health <= 140u &&
                                              wiz.ai.health * 100u >= wiz.ai.maximumHealth * 80u)
                                                 ? 30u
                                                 : 40u)))))
              : 0u;
      const bool dinasLowHpBossExecute =
          (policy_.strictBossHoardFloor && isDinasEmrys && deadOverlordWizard &&
           fightingOverlordBoss && tgt.ai.type == 0u && tgt.ai.health <= 400u &&
           wiz.ai.health * 100u >= wiz.ai.maximumHealth * 50u);
      const unsigned cureReserve =
          (fromSav && !spellLearned(41u))
              ? 0u
              : std::max(
                    std::max(freshFlightFloor,
                             (!keyCharacterSlots.empty() && tgt.ai.type != 0u)
                                 ? policy_.escortCureManaReserve
                                 : 0u),
                    (isTutorial || tgt.ai.health <= 30u || dinasLowHpBossExecute ||
                     (tgt.ai.type == 0u && tgt.ai.health <= 340u &&
                      wiz.ai.health * 100u >= wiz.ai.maximumHealth * 80u))
                        ? 0u
                        : ((maxMana >= 500u && playerSummons.size() >= 4u &&
                            wiz.ai.health * 100u < wiz.ai.maximumHealth * 85u)
                               ? 30u
                               : 10u));
      // Save mana on weak non-wizard trash minions (<= 150 HP Goblins/Fauns in Greek R7 &
      // Medieval R2): when combatSummons are alive, let summons kill them for 0 mana; even
      // without summons, use 6-mp Fireball (71), NEVER 30-mp Lightning (72) on flat ground!
      const bool weakTrashMinion =
          (!isTutorial && tgt.ai.type != 0u && tgt.ai.maximumHealth <= 150u &&
           !(maxMana < 500u && !keyCharacterSlots.empty() && goalEventId != 0u) &&
           !combatSummons.empty());
      const bool lowHpGroundMinion =
          (!isTutorial && tgt.ai.type != 0u && tgt.ai.maximumHealth <= 150u && dz <= 2);
      const bool needUrgentAllyCure =
          (!isTutorial && urgentAllyToHeal < session.continuation().world.creatures.size() &&
           session.continuation().world.creatures[urgentAllyToHeal].ai.health * 100u <
               session.continuation().world.creatures[urgentAllyToHeal].ai.maximumHealth * 60u &&
           curMana < 90u);
      const bool bossHighGroundApproach =
          (!isTutorial && tgt.ai.type == 0u && tgt.protection8c9 == 0u && d > 5 &&
           tgt.ai.position.z >= wizPos.z + 2 && stagnantMoveTicks < 36u);
      const bool escortingSaveMana =
          (escortingAllyToOpenPortal && tgt.ai.type != 0u && curMana < 140u);
      const bool targetFireImmune = (tgt.protection8c9 > 0u);
      const bool dinasLawNoHealPush =
          (policy_.strictBossHoardFloor && isDinasEmrys && deadOverlordWizard &&
           balgurEncounter && tgt.ai.type == 0u && tgt.ai.maximumHealth >= 2800u &&
           tgt.ai.health <= 400u);
      const bool targetIronSkinnedMinion =
          (goalActorSlot < session.continuation().execution.size() &&
           session.continuation().execution[goalActorSlot].mitigation90 > 0u &&
           ((tgt.ai.type != 0u && curMana < 220u) ||
            (tgt.ai.type == 0u && !fightingOverlordBoss &&
             tgt.ai.health * 100u > tgt.ai.maximumHealth * 25u) ||
            (!dinasLawNoHealPush && balgurEncounter && tgt.ai.type == 0u &&
             tgt.ai.health * 100u > tgt.ai.maximumHealth * 20u) ||
            (fightingOverlordBoss && tgt.ai.type == 0u &&
             tgt.ai.health * 100u > tgt.ai.maximumHealth * 35u &&
             tick < lastCombatCastTick + (dinasLawNoHealPush ? 8u : 24u))));
      const bool summonsCanFinishBoss =
          (!isTutorial && tgt.ai.type == 0u && tgt.ai.health > 100u &&
           (fightingOverlordBoss || !(maxMana <= 600u && keyCharacterSlots.size() == 1u) ||
            tgt.ai.health > 60u) &&
           tgt.ai.health <= 150u &&
           combatSummons.size() >= (fightingOverlordBoss ? 2u : 3u) && curMana <= 40u);
      const bool overlordFlightReserve =
          (fightingOverlordBoss && maxMana > 600u && !wiz.ai.flying && wiz.flag104 == 0u &&
           tgt.ai.health >
               ((policy_.strictBossHoardFloor && isDinasEmrys && deadOverlordWizard) ? 400u
                                                                                     : 150u) &&
           curMana < spellCost(84u) + 25u);
      const bool r10WaitForAirMatch =
          (maxMana > 600u && mapPopCount == 8u && !keyCharacterSlots.empty() &&
           tgt.ai.type == 0u && tgt.ai.position.z >= wizPos.z + 3 &&
           spellLearned(84u) && curMana >= 150u &&
           ((!wiz.ai.flying && wiz.flag104 == 0u) || stagnantMoveTicks < 64u));
      const bool skipPolicyImmuneBoss =
          (policy_.skipImmuneBossCasts && !dinasLawNoHealPush && tgt.ai.type == 0u &&
           goalActorSlot < session.continuation().execution.size() &&
           session.continuation().execution[goalActorSlot].mitigation90 > 0u);
      const bool skipOverlordManaReserveCast =
          (policy_.overlordManaReserve > 0u &&
           (anyUnkillableOverlord || (!fromSav && !session.portals().empty())) &&
           curMana < policy_.overlordManaReserve);
      const bool skipEarlyRechargeFloorCast =
          (!fromSav && policy_.rechargeLowOverride > 0u && policy_.flyToRechargePoP &&
           curMana < policy_.rechargeLowOverride && tgt.ai.health > 140u);
      const bool holdForBossHoard =
          (policy_.enableBossHoardBurst && hoardBurstPlan.hoardMana &&
           goalActorSlot == hoardBurstPlan.focusBossSlot);
      const bool activeBossBurst =
          (policy_.enableBossHoardBurst && hoardBurstPlan.burstWindowActive &&
           goalActorSlot == hoardBurstPlan.focusBossSlot);
      const bool allowAttackCast =
          !needUrgentSelfCure && !needUrgentAllyCure && !bossHighGroundApproach &&
          !escortingSaveMana && !targetIronSkinnedMinion && !skipPolicyImmuneBoss &&
          !skipOverlordManaReserveCast && !skipEarlyRechargeFloorCast && !summonsCanFinishBoss &&
          !overlordFlightReserve && !r10WaitForAirMatch && !holdForBossHoard &&
          tgt.ai.maximumHealth < 5000u && d <= 8 &&
          (weakTrashMinion ? (curMana >= 220u && tick >= lastCombatCastTick + 24u)
                           : (tick >= lastCombatCastTick + (activeBossBurst ? 1u : 4u)));
      // In Medieval ms_0.sav (205 HP!), fly on Ornithopter (84) during Phase 2 pushes so
      // Cornelius drops Meteor Shower safely from above while his Dragons roast the target!
      if (fromSav && !needUrgentSelfCure && wiz.ai.maximumHealth <= 400u && spellLearned(84u) &&
          curMana >= spellCost(84u) + 30u && wiz.mode == 0 && !wiz.ai.flying &&
          wiz.flag104 == 0u && d <= 24 &&
          (lastOrnithopterTick == 0u || tick >= lastOrnithopterTick + 120u)) {
        if (tryCast(84u, playerHandle(), std::nullopt))
          lastOrnithopterTick = tick;
      }
      // Against 1200+ HP Overlords (Medieval R16), take off on Ornithopter (84) before running
      // dry on mana so post-kill Demon packs cannot pin Cornelius in melee on retreat!
      // On LawOverlord Phase 3 launch with >= 340 mp, also take off immediately so Cornelius
      // hovers over the z=13 castle courtyard immune to ground Law melee!
      // Note: under originalRules (0x0057b710), brief melee knockback (beh==8 && mode==0) does NOT block casting.
      if (!needUrgentSelfCure && fightingOverlordBoss &&
          ((curMana >= 50u && curMana <= 200u) ||
           (policy_.strictBossHoardFloor && isDinasEmrys && deadOverlordWizard &&
            balgurEncounter && !rechargingMana && curMana >= 340u)) &&
          wiz.mode == 0 && !wiz.ai.flying && wiz.flag104 == 0u && spellLearned(84u) &&
          (lastOrnithopterTick == 0u || tick >= lastOrnithopterTick + 120u)) {
        if (tryCast(84u, playerHandle(), std::nullopt))
          lastOrnithopterTick = tick;
      }
      if (!needUrgentSelfCure && !targetIronSkinnedMinion && maxMana > 600u &&
          mapPopCount == 8u && !keyCharacterSlots.empty() && tgt.ai.type == 0u &&
          tgt.ai.position.z >= wizPos.z + 2 && d <= 12 && curMana >= 80u &&
          wiz.mode == 0 && !wiz.ai.flying && wiz.flag104 == 0u && spellLearned(84u) &&
          (lastOrnithopterTick == 0u || tick >= lastOrnithopterTick + 120u)) {
        if (tryCast(84u, playerHandle(), std::nullopt))
          lastOrnithopterTick = tick;
      }
      if (allowAttackCast) {
        game::Handle th{goalActorSlot, tgtGen};
        if (weakTrashMinion || lowHpGroundMinion) {
          if (!targetFireImmune && dz <= 2 && curMana >= spellCost(71u) + cureReserve)
            castOk = tryCast(71u, th, std::nullopt);
        } else {
        // NOTE: In Chaos.exe (0x0048c49a), Gorgon Stare (46) is a no-op on wizards (type 0)!
        // Only cast Gorgon Stare on high-HP non-wizard monsters (>= 300 HP).
        const bool tgtPetrified =
            (goalActorSlot < session.continuation().maintenance.size() &&
             session.continuation().maintenance[goalActorSlot].status8cd > 0);
        const bool tgtMovingWiz = (tgt.ai.type == 0u && tgt.ai.motion != 0u);
        if (!isTutorial && tgt.ai.health >= 300u && tgt.ai.type != 0u && !tgtPetrified &&
            spellLearned(46u) && curMana >= spellCost(46u) + cureReserve + 25u &&
            (lastGorgonTick == 0u || tick >= lastGorgonTick + 80u)) {
          if (tryCast(46u, th, std::nullopt)) {
            castOk = true;
            lastGorgonTick = tick; // Gorgon Stare (15 mp, petrifies tough non-wizard monsters!)
          }
        }
        const bool skipNonQuestTankDrain =
            (hasFlat5PoPKnightEscort && goalEventId == 0u && tgt.ai.type != 0u &&
             tgt.ai.maximumHealth >= 300u && (tgtPetrified || curMana < 220u));
        if (!skipNonQuestTankDrain) {
        bool hasSolidRoofAboveTarget = false;
        if (tgt.ai.type == 0u &&
            ((maxMana <= 600u && mapPopCount <= 2u) ||
             (maxMana > 600u && mapPopCount == 5u && !hasFlat5PoPKnightEscort &&
              !keyCharacterSlots.empty()))) {
          for (int rz = tgt.ai.position.z + 3; rz < dims.z; ++rz) {
            const std::size_t ridx =
                (std::size_t(rz) * std::size_t(dims.y) + std::size_t(tgt.ai.position.y)) *
                    std::size_t(dims.x) +
                std::size_t(tgt.ai.position.x);
            if (ridx < c.native.cells.size() && c.native.cells[ridx].kind != 0u) {
              hasSolidRoofAboveTarget = true;
              break;
            }
          }
        }
        const bool aboveRoofBlocked =
            hasSolidRoofAboveTarget ||
            (maxMana > 600u && mapPopCount == 5u && !hasFlat5PoPKnightEscort &&
             !keyCharacterSlots.empty() && wizPos.z >= tgt.ai.position.z + 3 &&
             tgt.ai.type == 0u) ||
            ((maxMana < 500u || mapPopCount <= 2u ||
              (!keyCharacterSlots.empty() && mapPopCount == 6u)) &&
             wizPos.z >= tgt.ai.position.z + 3 && tgt.ai.type == 0u && maxMana <= 600u);
        if (!castOk && !isTutorial && !allyNearTarget && !aboveRoofBlocked &&
            !targetFireImmune && !tgtMovingWiz && d >= 4 &&
            tgt.ai.health >= 300u && tgt.ai.type == 0u && spellLearned(34u) &&
            tgt.ai.maximumHealth >= 850u &&
            !(hasFlat5PoPKnightEscort && curMana < 360u) &&
            !(maxMana > 600u && (mapPopCount == 5u || mapPopCount == 8u) &&
              !hasFlat5PoPKnightEscort && !keyCharacterSlots.empty()) &&
            (lastMeteorTick == 0u || tick >= lastMeteorTick + 120u) &&
            curMana >= 220u) {
          const game::Point tp{tgt.ai.position.x, tgt.ai.position.y, tgt.ai.position.z};
          if (tryCast(34u, std::nullopt, tp)) {
            castOk = true;
            lastMeteorTick = tick; // Meteor Shower (40 mp, fire sky bombardment on stationary bosses!)
          }
        }
        const unsigned stormMinHp = targetFireImmune ? 60u : 200u;
        const unsigned stormCooldown =
            tgt.ai.maximumHealth >= 1200u
                ? 36u
                : (tgt.ai.type == 0u
                       ? (targetFireImmune ? (tgt.ai.health <= 450u ? 24u : 32u) : 42u)
                       : 160u);
        const unsigned stormManaReq =
            spellCost(88u) +
            (((targetFireImmune && wiz.ai.health * 10u >= wiz.ai.maximumHealth * 7u) ||
              dinasLowHpBossExecute)
                 ? 0u
                 : (cureReserve + 10u));
        if (!castOk && !isTutorial && !allyNearTarget && !tgtMovingWiz && !aboveRoofBlocked &&
            tgt.ai.health >= stormMinHp && spellLearned(88u) &&
            (lastBombardTick == 0u || tick >= lastBombardTick + stormCooldown) &&
            curMana >= stormManaReq) {
          const game::Point tp{tgt.ai.position.x, tgt.ai.position.y, tgt.ai.position.z};
          if (tryCast(88u, std::nullopt, tp)) {
            castOk = true;
            lastBombardTick = tick; // Storm Lightning (16 mp -> multiple 90 NON-FIRE strikes!)
          }
        }
        // When target has Protection from Fire (protection8c9 > 0) OR sits on a high cliff (dz > 2),
        // blast with NON-FIRE Chain Lightning (87) / Lightning (72) — pace 30-mp Lightning (72)
        // when Storm Lightning (88) is active so we don't drain 360 mp before Storm finishes!
        const bool paceExpensiveLightning =
            (targetFireImmune && !allyNearTarget && spellLearned(88u) &&
             tgt.ai.health > 400u && tick < lastCombatCastTick + 16u);
        const bool allowCliffLightning =
            (!aboveRoofBlocked && dz > 2 &&
             (stagnantMoveTicks >= 36u ||
              (d <= 2 && !(hasFlat5PoPKnightEscort && !targetFireImmune && spellLearned(89u)))));
        const bool isGreekR8 =
            (maxMana >= 500u && maxMana <= 600u && mapPopCount == 5u &&
             keyCharacterSlots.size() == 1u);
        const bool isMedR16 = isDinasEmrys;
        const bool isCeltic = (maxMana < 500u);
        const bool r10SkipExpensiveAirLightning =
            (maxMana > 600u && !keyCharacterSlots.empty() && !targetFireImmune &&
             tgt.ai.type == 0u && dz > 2 &&
             (mapPopCount == 8u || (mapPopCount == 5u && !hasFlat5PoPKnightEscort)));
        if (!castOk && !isTutorial && !isCeltic && !isGreekR8 && !isMedR16 &&
            !r10SkipExpensiveAirLightning &&
            !(policy_.strictBossHoardFloor && maxMana <= 600u && !targetFireImmune && dz <= 3) &&
            (targetFireImmune ||
             (!aboveRoofBlocked &&
              (!hasFlat5PoPKnightEscort ? (dz > 2) : allowCliffLightning))) &&
            spellLearned(87u) && !allyNearTarget &&
            curMana >= spellCost(87u) + cureReserve) {
          castOk = tryCast(87u, th, std::nullopt); // Chain Lightning (70 NON-FIRE dmg!)
        }
        if (!castOk && !isTutorial && !r10SkipExpensiveAirLightning &&
            (targetFireImmune || allowCliffLightning) &&
            !paceExpensiveLightning && spellLearned(72u) &&
            curMana >= spellCost(72u) + cureReserve) {
          castOk = tryCast(72u, th, std::nullopt); // Lightning (90 NON-FIRE instant hitscan!)
        }
        // Against rival wizards, NEVER spam straight-line Super Fireball (89) from d > 4 while
        // the wizard is actively moving (motion != 0)!
        const bool fastMovingFarWizard =
            (tgtMovingWiz &&
             !(fromSav && !spellLearned(89u) && spellLearned(71u)) &&
             d > ((maxMana > 600u && mapPopCount == 8u &&
                   (wiz.ai.flying != 0 || wiz.flag104 != 0u))
                      ? 7
                      : ((policy_.strictBossHoardFloor &&
                          ((maxMana <= 600u && (wiz.ai.flying != 0 || wiz.flag104 != 0u)) ||
                           (maxMana > 600u && mapPopCount == 8u)) &&
                          activeBossBurst)
                             ? 6
                             : ((isCeltic || isGreekR8 || isMedR16) ? 3 : 4))));
        while (!recentSuperFireballs.empty() && tick >= recentSuperFireballs.front() + 16u)
          recentSuperFireballs.pop_front();
        const bool greekR11SfWindow =
            ((maxMana >= 500u && maxMana <= 600u &&
              (mapPopCount <= 2u || (keyCharacterSlots.size() >= 2u && mapPopCount == 5u))) ||
             (maxMana > 600u && !keyCharacterSlots.empty() && mapPopCount == 8u));
        const bool greekR11SfWait =
            (!activeBossBurst && greekR11SfWindow && !isTutorial && !allyNearTarget &&
             !targetFireImmune && !fastMovingFarWizard && dz <= 2 && spellLearned(89u) &&
             curMana >= spellCost(89u) + cureReserve &&
             recentSuperFireballs.size() >= 2u);
        const bool paceMedievalEarlyWizSf =
            (!activeBossBurst && maxMana > 600u && keyCharacterSlots.empty() &&
             mapPopCount == 5u && hostileWizardAtStart && lastSuperFireballTick != 0u &&
             tick < lastSuperFireballTick + 14u);
        const bool skipPointBlankSfSelfSplash =
            ((isCeltic || isGreekR8 || isMedR16) && d <= 1 && wiz.protection8c9 == 0u &&
             wiz.ai.health * 100u < wiz.ai.maximumHealth * 80u && tgt.ai.health > 150u);
        const int fbMaxDz =
            (policy_.strictBossHoardFloor && isDinasEmrys && deadOverlordWizard &&
             (wiz.ai.flying != 0 || wiz.flag104 != 0u ||
              (dinasLowHpBossExecute && wizPos.z >= tgt.ai.position.z)))
                ? 4
                : ((policy_.enableRoofAwareFlight && (wiz.ai.flying != 0 || wiz.flag104 != 0u))
                       ? 3
                       : 2);
        const bool sfBlockedByAlly =
            (policy_.strictBossHoardFloor && isDinasEmrys && deadOverlordWizard &&
             balgurEncounter && tgt.ai.type == 0u && tgt.ai.maximumHealth >= 2800u)
                ? allyNearSfSplash
                : allyNearTarget;
        if (!castOk && !isTutorial && !sfBlockedByAlly && !targetFireImmune &&
            !fastMovingFarWizard && !skipPointBlankSfSelfSplash && dz <= fbMaxDz &&
            spellLearned(89u) && !greekR11SfWait && !paceMedievalEarlyWizSf &&
            curMana >= spellCost(89u) + cureReserve) {
          castOk = tryCast(89u, th, std::nullopt); // Super Fireball (10 mp, 75 dmg!)
          if (castOk) {
            lastSuperFireballTick = tick;
            recentSuperFireballs.push_back(tick);
          }
        }
        if (!castOk && !greekR11SfWait && !targetFireImmune && !fastMovingFarWizard &&
            dz <= fbMaxDz && curMana >= spellCost(71u) + cureReserve)
          castOk = tryCast(71u, th, std::nullopt); // Single-target Fireball (6 mp, safe near allies!)
        if (!castOk && policy_.enableBossHoardBurst && !targetFireImmune &&
            tgt.ai.type == 0u && tgt.ai.health <= 80u && d <= 8 && dz <= fbMaxDz &&
            curMana >= spellCost(71u))
          castOk = tryCast(71u, th, std::nullopt); // Execute near-dead wizard boss with 6-mp Fireball!
        if (!castOk && !greekR11SfWait && !isTutorial && tgt.ai.type == 0u && !allyNearTarget &&
            !tgtMovingWiz && spellLearned(88u) && tick >= lastBombardTick + 20u &&
            !(maxMana > 600u && mapPopCount == 5u && !hasFlat5PoPKnightEscort &&
              !keyCharacterSlots.empty() && !targetFireImmune && dz > 2) &&
            !((isCeltic || isMedR16 || isGreekR8) && !targetFireImmune &&
              tgt.ai.health <= 160u && curMana < 55u) &&
            curMana >= stormManaReq) {
          const game::Point tp{tgt.ai.position.x, tgt.ai.position.y, tgt.ai.position.z};
          if (tryCast(88u, std::nullopt, tp)) {
            castOk = true;
            lastBombardTick = tick; // Sky-strike Storm Lightning when terrace/wall blocks Fireball LOS!
          }
        }
        if (!castOk && !greekR11SfWait && !isTutorial && !r10SkipExpensiveAirLightning &&
            (targetFireImmune ||
             (tgt.ai.type == 0u && d <= 3 && !tgtMovingWiz &&
              (!hasFlat5PoPKnightEscort || dz <= 2 || stagnantMoveTicks >= 36u)) ||
             allowCliffLightning) &&
            spellLearned(72u) && curMana >= spellCost(72u) + cureReserve)
          castOk = tryCast(72u, th, std::nullopt); // Non-fire / LOS-blocked Lightning fallback!
        if (!castOk && fromSav && !fastMovingFarWizard) {
          // Authentic .sav spellbook fallback: cast any learned offensive spell available.
          // NEVER drop Meteor Shower (34) closer than d >= 5 (would self-nuke 205-HP Cornelius!)
          if (!allyNearTarget && !targetFireImmune && !tgtMovingWiz && d >= 5 &&
              tgt.ai.type == 0u && spellLearned(34u) &&
              curMana >= spellCost(34u) + 40u &&
              (lastMeteorTick == 0u || tick >= lastMeteorTick + 120u)) {
            const game::Point tp{tgt.ai.position.x, tgt.ai.position.y, tgt.ai.position.z};
            if (tryCast(34u, std::nullopt, tp)) {
              lastMeteorTick = tick;
              castOk = true;
            }
          }
          if (!castOk && !allyNearTarget && spellLearned(65u) && tgt.ai.health >= 120u &&
              curMana >= spellCost(65u) + 20u && tick >= lastCombatCastTick + 32u) {
            const game::Point tp{tgt.ai.position.x, tgt.ai.position.y, tgt.ai.position.z};
            if (tryCast(65u, std::nullopt, tp))
              castOk = true;
          }
          if (!castOk && spellLearned(35u) && tgt.ai.behavior != 6 && curMana >= spellCost(35u) + 20u &&
              tick >= lastCombatCastTick + 48u) {
            if (tryCast(35u, th, std::nullopt))
              castOk = true;
          }
          for (unsigned altSp : {73u, 87u, 72u, 62u, 75u, 81u, 50u}) {
            if (castOk)
              break;
            if (!spellLearned(altSp) || curMana < spellCost(altSp) + (spellLearned(41u) ? 10u : 0u))
              continue;
            if ((altSp == 62u || altSp == 75u) && (targetFireImmune || allyNearTarget))
              continue;
            if (tryCast(altSp, th, std::nullopt)) {
              castOk = true;
              break;
            }
          }
        }
        }
        }
        if (castOk)
          lastCombatCastTick = tick;
      }

      // Defend against OTHER hostiles right in melee (<= 3 tiles) ONLY when grounded and
      // actually threatened — NEVER dump 200+ mp on random trash monsters while flying/marching
      // to a boss (Medieval R5/R13, Greek R8), and ALWAYS use single-target Fireball (71) so
      // self-defense NEVER splashes allies and breaks alliances (Medieval R2)!
      if (!needUrgentSelfCure && !castOk && !wiz.ai.flying && wiz.flag104 == 0u &&
          !escortingAllyToOpenPortal && nearestHostile != UINT32_MAX &&
          nearestHostile != goalActorSlot &&
          !(policy_.strictBossHoardFloor && isDinasEmrys && deadOverlordWizard &&
            balgurEncounter && !rechargingMana && d > 8 && curMana >= 150u &&
            wiz.ai.health * 100u >= wiz.ai.maximumHealth * 60u) &&
          !(policy_.strictBossHoardFloor && (maxMana <= 600u || mapPopCount == 8u) &&
            activeBossBurst && d > 8 &&
            wiz.ai.health * 100u >= wiz.ai.maximumHealth * 70u &&
            nearestHostile < session.continuation().world.creatures.size() &&
            session.continuation().world.creatures[nearestHostile].ai.type != 0u) &&
          !((maxMana < 500u || isDinasEmrys ||
             (maxMana >= 500u && maxMana <= 600u && mapPopCount == 5u &&
              keyCharacterSlots.size() == 1u)) &&
            tgt.ai.type == 0u && tgt.ai.health <= 200u && curMana < 120u &&
            wiz.ai.health * 100u >= wiz.ai.maximumHealth * 60u)) {
        const auto &sc = session.continuation();
        const auto &nhc = sc.world.creatures[nearestHostile];
        const unsigned ng =
            nearestHostile < sc.generations.size() ? sc.generations[nearestHostile] : 1u;
        game::Handle nh{nearestHostile, ng};
        if (nhc.ai.maximumHealth >= 5000u) {
          // Never dump mana on unkillable scripted Overlords (Celtic R8 / Greek R7).
        } else if (d > 10 && tgt.ai.type == 0u && nhc.ai.type != 0u &&
                   !(maxMana > 600u && mapPopCount == 5u && !hasFlat5PoPKnightEscort &&
                     !keyCharacterSlots.empty() &&
                     wiz.ai.health * 100u >= wiz.ai.maximumHealth * 80u) &&
                   (nhc.ai.health >= 250u || (nearestHostileDist <= 2 && stagnantMoveTicks >= 16u))) {
          if (!isTutorial && nearestHostileDist <= 3 && stagnantMoveTicks >= 16u &&
              !allyNearTarget && nhc.protection8c9 == 0u &&
              std::abs(wizPos.z - nhc.ai.position.z) <= 1 &&
              curMana >= spellCost(71u) + 30u && tick >= lastCombatCastTick + 8u) {
            const unsigned clearSpell =
                (spellLearned(89u) && curMana >= spellCost(89u) + 40u) ? 89u : 71u;
            if (tryCast(clearSpell, nh, std::nullopt))
              lastCombatCastTick = tick; // Clear bridge/tower blocker fast!
          } else if (!isTutorial && nearestHostileDist <= 4 &&
                     nhc.ai.health >= 250u &&
                     curMana >= spellCost(46u) + 80u &&
                     (lastGorgonTick == 0u || tick >= lastGorgonTick + 180u)) {
            if (tryCast(46u, nh, std::nullopt)) {
              lastGorgonTick = tick;
              lastCombatCastTick = tick;
            }
          }
        } else if (nearestHostileDist <= 2 &&
                   !(maxMana > 600u && mapPopCount == 8u && !keyCharacterSlots.empty() &&
                     tgt.ai.type == 0u && tgt.ai.maximumHealth >= 950u &&
                     wiz.ai.health * 100u >= wiz.ai.maximumHealth * 65u) &&
                   (combatSummons.empty() || wiz.ai.health * 100u < wiz.ai.maximumHealth * 80u) &&
                   curMana >= spellCost(71u) + 40u &&
                   tick >= lastCombatCastTick + 24u) {
          if (tryCast(71u, nh, std::nullopt))
            lastCombatCastTick = tick;
        }
      }

      // Kite away if a melee enemy is right in Cornelius's face (or pinned in melee beh=8 while
      // injured so Cure isn't blocked by "Wizard busy"!), OR when fighting a boss at 0 mana with
      // a pre-deployed army (e.g. Medieval R10 Malduc inside sealed arena)!
      if (((wiz.ai.behavior == 8 &&
            (wiz.ai.health * 10u < wiz.ai.maximumHealth * 75u / 10u || needUrgentAllyCure ||
             (urgentAllyToHeal != UINT32_MAX && curMana >= 10u))) ||
           (d <= 2 && tgt.ai.type != 0u && wiz.ai.health * 10u < wiz.ai.maximumHealth * 8u) ||
           (zeroManaArmyFight && d <= 7)) &&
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
      } else if (!zeroManaArmyFight) {
        auto avoidBlockedPortal = [&](cs::model::Cell dest) -> cs::model::Cell {
          if (!exitGateBlocked)
            return dest;
          for (const auto &p : session.portals()) {
            if (!p.open)
              continue;
            if (chebDistXY(dest, p.arenaPosition, dims) <= 4) {
              int dx = wizPos.x - p.arenaPosition.x;
              int dy = wizPos.y - p.arenaPosition.y;
              if (dx == 0 && dy == 0)
                dx = 1;
              const int sx = std::clamp(p.arenaPosition.x + (dx >= 0 ? 6 : -6), 1, dims.x - 2);
              const int sy = std::clamp(p.arenaPosition.y + (dy >= 0 ? 6 : -6), 1, dims.y - 2);
              if (auto safe = findLegalStandNearCell(session, 0u, {sx, sy, dest.z}, 3, false))
                return *safe;
            }
          }
          return dest;
        };
        const bool alreadyWalkingToward =
            wiz.ai.motion != 0 && (!keyCharacterSlots.empty() || maxMana <= 600u || stagnantMoveTicks < 16u) && dist3D(wiz.destination, tgt.ai.position, dims) <= 3;
        const bool overlordShielded =
            (fightingOverlordBoss && goalActorSlot < session.continuation().execution.size() &&
             session.continuation().execution[goalActorSlot].mitigation90 > 0u);
        const int wantCombatDist =
            overlordShielded ? 6 : ((tgt.ai.type == 0u && !isTutorial) ? 3 : 7);
        const bool canFlyNow = (wiz.ai.flying != 0 || wiz.flag104 != 0u);
        const bool needAirAltitudeClimb =
            (canFlyNow && tgt.ai.type == 0u &&
             ((maxMana > 600u && mapPopCount == 8u && !keyCharacterSlots.empty() &&
               std::abs(tgt.ai.position.z - wizPos.z) >= 3) ||
              (policy_.overlordFlyKite && policy_.enableRoofAwareFlight &&
               std::abs(tgt.ai.position.z - wizPos.z) >= 3)));
        if ((d > wantCombatDist || needAirAltitudeClimb || (d > 4 && !castOk && curMana >= 6u)) &&
            !alreadyWalkingToward && tick >= lastGoalMoveTick + 16u) {
          auto stand = findLegalStandNearCell(session, 0u, tgt.ai.position, 2, canFlyNow);
          if (!stand && canFlyNow && tgt.ai.position.z >= 10) {
            // Target is flying near the sky ceiling (e.g. Medieval R10 Malduc at z=26): hover 1-2
            // layers underneath in open air instead of diving all the way back down to the ground!
            stand = findLegalStandNearCell(
                session, 0u,
                {tgt.ai.position.x, tgt.ai.position.y,
                 std::max(wizPos.z, std::min(dims.z - 3, tgt.ai.position.z - 1))},
                4, true);
          }
          if (!stand && std::abs(tgt.ai.position.z - wizPos.z) >= 3) {
            // Target is flying high in mid-air (e.g. Medieval R10 Malduc at z=22): walk directly
            // underneath their XY column at wizPos.z so Lightning / Storm Lightning / Ornithopter
            // can bring them down instead of freezing out of range!
            stand = findLegalStandNearCell(
                session, 0u, {tgt.ai.position.x, tgt.ai.position.y, wizPos.z}, 4, false);
          }
          if (canFlyNow && d > 10 && tgt.ai.position.z + 2 < dims.z - 1 &&
              (!fightingOverlordBoss ||
               (maxMana > 600u && mapPopCount >= 9u && deadOverlordWizard &&
                stagnantMoveTicks >= 48u))) {
            // If melee-pinned on the ground with Ornithopter active (e.g. Medieval R13 Gargoyle
            // clearing at z=7..8), climb straight up 3 layers first to clear melee blockers, then
            // cruise over the canopy toward the boss!
            const int cruiseZ = std::min(
                dims.z - 2,
                std::max(std::max(wizPos.z, tgt.ai.position.z),
                         (maxMana > 600u && mapPopCount >= 9u && deadOverlordWizard) ? 15 : 0) +
                    2);
            const bool meleeBlockerAtMyHeight =
                (nearestHostileDist <= 2 && nearestHostile < c.world.creatures.size() &&
                 std::abs(wizPos.z - c.world.creatures[nearestHostile].ai.position.z) <= 3);
            if ((maxMana < 500u || maxMana > 600u) && wizPos.z < cruiseZ &&
                meleeBlockerAtMyHeight) {
              if (auto liftStand = findLegalStandNearCell(
                      session, 0u, {wizPos.x, wizPos.y, std::min(dims.z - 2, wizPos.z + 3)}, 3, true)) {
                stand = liftStand;
              }
            } else if (auto airStand = findLegalStandNearCell(
                           session, 0u, {tgt.ai.position.x, tgt.ai.position.y, cruiseZ}, 3, true)) {
              stand = airStand;
            }
          }
          bool usedBfsDetour = false;
          if (stand) {
            cs::model::Cell moveDst = avoidBlockedPortal(*stand);
            if (policy_.enableStaticTerrainBfsFallback && !canFlyNow &&
                stagnantMoveTicks >= 24u && chebDistXY(wizPos, moveDst, dims) > 4) {
              if (auto wp = findWalkableWaypointToward(
                      session, 0u, wizPos, moveDst,
                      policy_.enableStuckCellBlacklist ? 12 : 8, 25000, nullptr,
                      /*ignoreCreatures=*/true)) {
                moveDst = *wp;
                usedBfsDetour = true;
              }
            }
            (void)tryMove(0u, moveDst);
          }
          lastGoalMoveTick =
              (usedBfsDetour && policy_.enableStuckCellBlacklist) ? (tick + 48u) : tick;
        }
      }
      const bool strandedHighRoofKill =
          (wizPos.z >= tgt.ai.position.z + 2 &&
           (stagnantMoveTicks >= 48u ||
            (policy_.enableStuckCellBlacklist && goalStallTicks >= 200u)));
      const bool surroundedFullManaLaunch =
          ((approachingFreshHugeBoss && nearestHostileDist <= 2 && curMana >= 400u) ||
           (policy_.strictBossHoardFloor && (maxMana <= 600u || mapPopCount >= 8u) &&
            tgt.ai.type == 0u && tgt.ai.maximumHealth >= 800u &&
            nearestHostileDist <= 4 && curMana >= 380u) ||
           (policy_.enableBossHoardBurst && isDinasEmrys && fightingOverlordBoss &&
            d > 20 && curMana >= 340u)) &&
          d > 15 && !wiz.ai.flying && wiz.flag104 == 0u && spellLearned(84u);
      const bool greek2PopKeepGrounded =
          (policy_.strictBossHoardFloor && maxMana <= 600u && mapPopCount <= 2u &&
           std::abs(wizPos.z - tgt.ai.position.z) <= 1 && d <= 16);
      if (!needUrgentSelfCure && !greek2PopKeepGrounded &&
          (surroundedFullManaLaunch || strandedHighRoofKill || d > 8 ||
           (d > 4 && stagnantMoveTicks >= 36u)) &&
          (surroundedFullManaLaunch || strandedHighRoofKill || stagnantMoveTicks >= 28u ||
           goalStallTicks >= 160u)) {
        // Authentic mobility over rivers/fences/walls/islands: Ornithopter (84, 30 mp, 900-tick flight!)
        // Never waste Ornithopter chasing weak 21-HP flying minions (Medieval R2 bats -> treetop strand!).
        // Only spend 50 mp on Teleport (55) if ALREADY flying or Ornithopter unavailable.
        bool mobilityUsed = false;
        const bool strandedHighRoof = strandedHighRoofKill;
        if (!isTutorial && !wiz.ai.flying && wiz.flag104 == 0u && spellLearned(84u) &&
            !(maxMana > 600u && mapPopCount == 5u && !hasFlat5PoPKnightEscort &&
              !keyCharacterSlots.empty() && wizPos.z >= tgt.ai.position.z) &&
            (surroundedFullManaLaunch || strandedHighRoof ||
             (fightingOverlordBoss && stagnantMoveTicks >= 48u && curMana >= 240u) ||
             (!fightingOverlordBoss &&
              ((tgt.ai.maximumHealth >= 900u &&
                (goalStallTicks >= 120u ||
                 !(wizPos.z >= 7 && std::abs(wizPos.z - tgt.ai.position.z) <= 1 &&
                   stagnantMoveTicks < 48u))) ||
               (tgt.ai.maximumHealth > 150u && tgt.ai.maximumHealth < 900u &&
                (wizPos.z <= int(loaded.profile.waterLevel) ||
                 std::abs(wizPos.z - tgt.ai.position.z) >= 3 || stagnantMoveTicks >= 48u))))) &&
            curMana >= (wizPos.z <= int(loaded.profile.waterLevel) || strandedHighRoof
                            ? (spellCost(84u) +
                               ((maxMana >= 500u && maxMana <= 600u && mapPopCount == 5u &&
                                 keyCharacterSlots.size() == 1u)
                                    ? 35u
                                    : 0u))
                            : (approachingFreshHugeBoss ? 220u : 80u)) &&
            !(maxMana > 600u && hasPortalCollapseTrap && openPortalWaiting) &&
            (lastOrnithopterTick == 0u || tick >= lastOrnithopterTick + 120u)) {
          if (tryCast(84u, playerHandle(), std::nullopt)) {
            lastOrnithopterTick = tick;
            stagnantMoveTicks = 0u;
            mobilityUsed = true;
          }
        }
        if (!mobilityUsed && !isTutorial &&
            (strandedHighRoof || tgt.ai.maximumHealth > 150u) &&
            !(policy_.strictBossHoardFloor &&
              !(strandedHighRoof &&
                (!isGreekKnossos || wizPos.z >= tgt.ai.position.z + 5)) &&
              (wiz.ai.flying || maxMana <= 600u)) &&
            (wiz.ai.flying ||
             (maxMana > 600u && mapPopCount >= 9u && deadOverlordWizard && wiz.flag104 != 0u) ||
             !spellLearned(84u) || std::abs(wizPos.z - tgt.ai.position.z) >= 4) &&
            stagnantMoveTicks >= 56u &&
            curMana >= (approachingFreshHugeBoss ? 240u : 150u) &&
            tick >= lastTeleportTick + 160u) {
          if (tryTeleportToward(tgt.ai.position)) {
            lastTeleportTick = tick;
            stagnantMoveTicks = 0u;
            mobilityUsed = true;
          }
        }
        if (!mobilityUsed && stagnantMoveTicks >= 24u && wiz.ai.motion == 0u &&
            tick >= lastGoalMoveTick + 16u) {
          // Intermediate waypoint step at wizPos.z to bypass long-distance pathfinding dead-ends!
          int dx = tgt.ai.position.x - wizPos.x;
          int dy = tgt.ai.position.y - wizPos.y;
          if (dx > dims.x / 2) dx -= dims.x;
          if (dx < -dims.x / 2) dx += dims.x;
          if (dy > dims.y / 2) dy -= dims.y;
          if (dy < -dims.y / 2) dy += dims.y;
          const int sx = (dx > 0 ? 10 : (dx < 0 ? -10 : 0));
          const int sy = (dy > 0 ? 10 : (dy < 0 ? -10 : 0));
          const int kSteps[5][2] = {
              {sx, sy}, {-sy, sx}, {sy, -sx}, {sx / 2, sy / 2}, {-sx, -sy}};
          const unsigned si = (tick / 24u) % 5u;
          const int wx = ((wizPos.x + kSteps[si][0]) % dims.x + dims.x) % dims.x;
          const int wy = ((wizPos.y + kSteps[si][1]) % dims.y + dims.y) % dims.y;
          if (auto wp = findLegalStandNearCell(session, 0u, {wx, wy, wizPos.z}, 3, wiz.ai.flying != 0)) {
            (void)tryMove(0u, *wp);
            lastGoalMoveTick = tick;
          }
        }
      }
    } else if (goalKind == GoalKind::portal || goalKind == GoalKind::moveCell ||
               goalKind == GoalKind::pickupObject || goalKind == GoalKind::dropArtifact ||
               goalKind == GoalKind::interactDoor || goalKind == GoalKind::rechargePoP) {
      const int d = dist3D(wizPos, goalCell, dims);

      // Self-defense: let combat summons engage nearby hostiles; while recharging on a PoP:
      //  - If pinned in melee/ranged (beh=8/9) at d <= 3 by a patrolling monster (< 600 HP) and
      //    we have >= 80 mp + Storm Lightning (88) + no nearby ally, drop 1 Storm Lightning (16 mp)
      //    every 64 ticks to wipe the harasser in 1 cast instead of bleeding mana!
      //  - Otherwise only spend a 6-mp Fireball (71) if a weak (< 260 HP) melee harasser pins us.
      if (nearestHostile != UINT32_MAX && nearestHostileDist <= 11) {
        for (unsigned s : combatSummons)
          (void)tryTarget(s, nearestHostile);
        const auto &scDef = session.continuation();
        bool popStormCast = false;
        const bool r16GorgonDragon =
            (!needUrgentSelfCure && !isTutorial && maxMana > 600u && mapPopCount >= 9u &&
             goalKind == GoalKind::rechargePoP &&
             nearestHostileDist <= ((policy_.strictBossHoardFloor && isDinasEmrys &&
                                     wizPos == goalCell)
                                        ? 6
                                        : 2) &&
             nearestHostile < scDef.world.creatures.size() &&
             scDef.world.creatures[nearestHostile].ai.maximumHealth <= 1000u &&
             (urgentAllyToHeal == UINT32_MAX ||
              (policy_.strictBossHoardFloor && isDinasEmrys && wizPos == goalCell)) &&
             (((wiz.ai.behavior == 8 || wiz.ai.behavior == 9) &&
               wiz.ai.health < wiz.ai.maximumHealth &&
               scDef.world.creatures[nearestHostile].ai.type == 21u &&
               curMana >= 110u) ||
              (policy_.enableBossHoardBurst && isDinasEmrys &&
               (stagnantMoveTicks >= 16u || wizPos == goalCell) &&
               (scDef.world.creatures[nearestHostile].ai.type == 18u ||
                scDef.world.creatures[nearestHostile].ai.type == 21u) &&
               curMana >= spellCost(46u))));
        if (r16GorgonDragon && spellLearned(46u) &&
            scDef.world.creatures[nearestHostile].mode != 1u &&
            scDef.world.creatures[nearestHostile].mode != 2u &&
            !(nearestHostile < scDef.maintenance.size() &&
              scDef.maintenance[nearestHostile].status8cd != 0) &&
            (lastGorgonTick == 0u || tick >= lastGorgonTick + 96u)) {
          const unsigned ng =
              nearestHostile < scDef.generations.size() ? scDef.generations[nearestHostile] : 1u;
          if (tryCast(46u, game::Handle{nearestHostile, ng}, std::nullopt)) {
            lastGorgonTick = tick;
            lastCombatCastTick = tick;
            popStormCast = true;
          }
        }
        if (!popStormCast && policy_.enableBossHoardBurst && isDinasEmrys &&
            goalKind == GoalKind::rechargePoP &&
            (nearestHostileDist <= 2 || d > 20) &&
            !wiz.ai.flying && wiz.flag104 == 0u && spellLearned(84u) &&
            curMana >= (d > 20 ? spellCost(84u) : (spellCost(84u) + spellCost(46u))) &&
            curMana <= 120u &&
            (lastOrnithopterTick == 0u || tick >= lastOrnithopterTick + 120u)) {
          if (tryCast(84u, playerHandle(), std::nullopt)) {
            lastOrnithopterTick = tick;
            popStormCast = true;
          }
        }
        const bool med10SquadPoPHold =
            (policy_.enableSquadRallyBurst && !policy_.enableBossHoardBurst &&
             maxMana > 600u && mapPopCount == 8u && !keyCharacterSlots.empty() &&
             goalKind == GoalKind::rechargePoP && wizPos == goalCell &&
             curMana < 260u && wiz.ai.health * 100u >= wiz.ai.maximumHealth * 60u);
        if (!popStormCast && !needUrgentSelfCure && !isTutorial && !med10SquadPoPHold &&
            goalKind == GoalKind::rechargePoP &&
            !(policy_.strictBossHoardFloor && isDinasEmrys && !(wizPos == goalCell) &&
              wiz.ai.health * 100u >= wiz.ai.maximumHealth * 80u) &&
            !(policy_.enableBossHoardBurst && isDinasEmrys && curMana < 120u &&
              nearestHostile < scDef.world.creatures.size() &&
              scDef.world.creatures[nearestHostile].ai.maximumHealth <= 100u) &&
            !(policy_.strictBossHoardFloor && (maxMana <= 600u || mapPopCount >= 8u) &&
              wizPos == goalCell &&
              wiz.ai.health * 100u >= wiz.ai.maximumHealth * 75u && nearestHostileDist > 2) &&
            !(policy_.strictBossHoardFloor && (maxMana <= 600u || mapPopCount >= 8u) &&
              !keyCharacterSlots.empty() && wizPos == goalCell &&
              wiz.ai.health * 100u >= wiz.ai.maximumHealth * 70u &&
              curMana < (mapPopCount == 8u ? 460u : 120u)) &&
            nearestHostileDist <= (maxMana > 600u ? 4 : 7) &&
            wiz.ai.health + 40u <= wiz.ai.maximumHealth &&
            (wiz.ai.behavior == 8 || wiz.ai.behavior == 9 ||
             (maxMana > 600u && nearestHostileDist <= 2)) &&
            nearestHostile < scDef.world.creatures.size() &&
            scDef.world.creatures[nearestHostile].ai.type != 0u &&
            !(policy_.strictBossHoardFloor && (maxMana <= 600u || mapPopCount >= 8u) &&
              scDef.world.creatures[nearestHostile].ai.type == 15u) &&
            scDef.world.creatures[nearestHostile].ai.maximumHealth <= 600u &&
            curMana >= ((policy_.strictBossHoardFloor && (maxMana <= 600u || mapPopCount >= 8u) &&
                         !keyCharacterSlots.empty())
                            ? 60u
                            : (maxMana > 600u ? 30u : 70u))) {
          const auto &nhc = scDef.world.creatures[nearestHostile];
          const unsigned ng =
              nearestHostile < scDef.generations.size() ? scDef.generations[nearestHostile] : 1u;
          const game::Handle nh{nearestHostile, ng};
          const bool nhPetrified =
              (nearestHostile < scDef.maintenance.size() &&
               scDef.maintenance[nearestHostile].status8cd > 0);
          if (!nhPetrified) {
            if (spellLearned(46u) &&
                (lastGorgonTick == 0u || tick >= lastGorgonTick + 96u)) {
              if (tryCast(46u, nh, std::nullopt)) {
                lastGorgonTick = tick;
                lastCombatCastTick = tick;
                popStormCast = true;
              }
            } else if (!allyNearForSummon && spellLearned(88u) &&
                       (lastBombardTick == 0u || tick >= lastBombardTick + 80u)) {
              if (tryCast(88u, std::nullopt,
                          game::Point{nhc.ai.position.x, nhc.ai.position.y, nhc.ai.position.z})) {
                lastBombardTick = tick;
                lastCombatCastTick = tick;
                popStormCast = true;
              }
            } else if (!allyNearForSummon && spellLearned(89u) && nhc.protection8c9 == 0u &&
                       std::abs(wizPos.z - nhc.ai.position.z) <= 2 &&
                       tick >= lastCombatCastTick + 24u) {
              if (tryCast(89u, nh, std::nullopt)) {
                lastCombatCastTick = tick;
                popStormCast = true;
              }
            }
          }
        }
        if (!popStormCast && !needUrgentSelfCure && !isTutorial && maxMana <= 600u &&
            goalKind == GoalKind::rechargePoP && wizPos == goalCell &&
            nearestHostileDist <= 8 && wiz.ai.health + 40u <= wiz.ai.maximumHealth &&
            nearestHostile < scDef.world.creatures.size() &&
            scDef.world.creatures[nearestHostile].ai.type == 22u &&
            scDef.world.creatures[nearestHostile].protection8c9 == 0u &&
            curMana >= 26u && tick >= lastCombatCastTick + 24u) {
          const auto &nhc = scDef.world.creatures[nearestHostile];
          const unsigned ng =
              nearestHostile < scDef.generations.size() ? scDef.generations[nearestHostile] : 1u;
          const game::Handle nh{nearestHostile, ng};
          const unsigned sp = (!allyNearForSummon && spellLearned(89u) &&
                               std::abs(wizPos.z - nhc.ai.position.z) <= 2)
                                  ? 89u
                                  : 71u;
          if (tryCast(sp, nh, std::nullopt)) {
            lastCombatCastTick = tick;
            popStormCast = true;
          }
        }
        const bool oneShotPoPHarasser =
            (((rechargingMana && nearestHostileDist <= 2 &&
               nearestHostile < scDef.world.creatures.size() &&
               (!isOverlordArena || scDef.world.creatures[nearestHostile].ai.flying == 0u) &&
               ((scDef.world.creatures[nearestHostile].ai.health <= 45u &&
                 curMana < spellCost(41u)) ||
                (wizPos == goalCell && nearestHostileDist <= 1 && rechargePoPChargeTicks >= 120u &&
                 scDef.world.creatures[nearestHostile].ai.health <= 60u &&
                 curMana < spellCost(71u) + 14u))) ||
              (!isOverlordArena && stagnantMoveTicks >= 32u && nearestHostileDist <= 1 &&
               nearestHostile < scDef.world.creatures.size() &&
               scDef.world.creatures[nearestHostile].ai.maximumHealth < 200u &&
               curMana < spellCost(41u))) &&
             curMana >= spellCost(71u));
        const bool weakPoPHarasser =
            !med10SquadPoPHold &&
            !(policy_.strictBossHoardFloor && (maxMana <= 600u || mapPopCount >= 8u) &&
              !keyCharacterSlots.empty() && wizPos == goalCell &&
              wiz.ai.health * 100u >= wiz.ai.maximumHealth * 70u &&
              curMana < (mapPopCount == 8u ? 460u : 120u)) &&
            (oneShotPoPHarasser ||
            (maxMana > 600u && hasPortalCollapseTrap && openPortalWaiting &&
             nearestHostileDist <= 2 && nearestHostile < scDef.world.creatures.size() &&
             scDef.world.creatures[nearestHostile].ai.type == 12u &&
             curMana >= spellCost(89u) + 10u) ||
            (rechargingMana && nearestHostileDist <= 2 &&
             nearestHostile < scDef.world.creatures.size() &&
             (!isOverlordArena || scDef.world.creatures[nearestHostile].ai.flying == 0u) &&
             scDef.world.creatures[nearestHostile].ai.maximumHealth < 260u &&
             ((wiz.ai.health * 100u < wiz.ai.maximumHealth * 92u &&
               (combatSummons.empty() || wiz.ai.behavior == 8)) ||
              (hasFlat5PoPKnightEscort && nearestHostileDist <= 1 && curMana >= 40u) ||
              (maxMana > 600u && !hasFlat5PoPKnightEscort && stagnantMoveTicks >= 24u &&
               nearestHostileDist <= 1 && curMana >= spellCost(71u) + 10u)) &&
             curMana >= spellCost(71u) + ((maxMana > 600u && stagnantMoveTicks >= 24u &&
                                           nearestHostileDist <= 1 && !(wizPos == goalCell))
                                              ? 10u
                                              : 14u)));
        const bool saveForCure = (!isTutorial && rechargingMana && !weakPoPHarasser);
        const bool r4ReserveForLedgeSummon =
            (maxMana > 600u && hasPortalCollapseTrap && openPortalWaiting &&
             tick < portalBypassUntilTick && goalKind == GoalKind::moveCell &&
             goalCell.z >= 12 && std::abs(goalCell.z - wizPos.z) >= 3 &&
             curMana < spellCost(1u) + 12u &&
             wiz.ai.health * 100u >= wiz.ai.maximumHealth * 70u);
        const bool celticCorridorBlocker =
            (maxMana < 500u && openPortalWaiting && stagnantMoveTicks >= 16u &&
             nearestHostileDist <= 1 && curMana >= spellCost(71u));
        const bool celticPortalRunSaveMana =
            (maxMana < 500u && openPortalWaiting && !celticCorridorBlocker && curMana < 80u &&
             wiz.ai.health * 100u >= wiz.ai.maximumHealth * 65u &&
             !(wiz.ai.behavior == 8 && curMana >= 30u));
        const bool strictSkipPoPTrash =
            (rechargingMana && !keyCharacterSlots.empty() &&
             ((policy_.escortCureManaReserve > 0u &&
               curMana < spellCost(71u) + std::min<unsigned>(policy_.escortCureManaReserve, 30u)) ||
              (policy_.strictBossHoardFloor &&
               ((nearestHostile < scDef.world.creatures.size() &&
                 scDef.world.creatures[nearestHostile].ai.type == 15u) ||
                curMana < 40u)))) ||
            (escortingAllyToOpenPortal && curMana < 55u &&
             wiz.ai.health * 100u >= wiz.ai.maximumHealth * 50u);
        if (!popStormCast && !needUrgentSelfCure && !saveForCure && !r4ReserveForLedgeSummon &&
            !celticPortalRunSaveMana && !wiz.ai.flying && !strictSkipPoPTrash &&
            !(maxMana > 600u && mapPopCount >= 9u &&
              nearestHostile < scDef.world.creatures.size() &&
              (scDef.world.creatures[nearestHostile].ai.type == 21u ||
               scDef.world.creatures[nearestHostile].ai.type == 23u)) &&
            nearestHostileDist <= 2 &&
            (isTutorial || weakPoPHarasser || celticCorridorBlocker || combatSummons.empty() ||
             ((maxMana <= 600u || mapPopCount == 8u) && stagnantMoveTicks >= 24u &&
              nearestHostileDist <= 1 && !rechargingMana) ||
             wiz.ai.health * 10u < wiz.ai.maximumHealth * 75u / 10u) &&
            curMana >= spellCost(71u) + ((isTutorial || oneShotPoPHarasser || celticCorridorBlocker) ? 0u : 10u) &&
            tick >= lastCombatCastTick + (celticCorridorBlocker ? 12u : 24u)) {
          const unsigned ng =
              nearestHostile < scDef.generations.size() ? scDef.generations[nearestHostile] : 1u;
          game::Handle th{nearestHostile, ng};
          const unsigned defSp =
              (((maxMana > 600u && hasPortalCollapseTrap && openPortalWaiting &&
                 scDef.world.creatures[nearestHostile].ai.type == 12u) ||
                (celticCorridorBlocker && scDef.world.creatures[nearestHostile].ai.health >= 55u &&
                 wiz.ai.health * 100u >= wiz.ai.maximumHealth * 65u)) &&
               !allyNearForSummon && spellLearned(89u) && curMana >= spellCost(89u))
                  ? 89u
                  : 71u;
          // Single-target Fireball (71) ONLY in self-defense (6 mp, NEVER splashes allied armies!),
          // except Super Fireball (89) against regenerating Trolls (type 12) blocking R4 portal switches.
          if (tryCast(defSp, th, std::nullopt))
            lastCombatCastTick = tick;
        }
      }

      // Structural Capability #3b: Break PoP-blocker Cure/Fireball deadlock (e.g. Medieval R14
      // 70-HP Goblin blocking Cornelius on a PoP while nearbyCriticalAlly suppresses Cure/Fireball).
      if (policy_.breakPoPBlockerDeadlock && !isTutorial && rechargingMana &&
          nearestHostile != UINT32_MAX && nearestHostileDist <= 1 && stagnantMoveTicks >= 16u &&
          nearestHostile < c.world.creatures.size() &&
          c.world.creatures[nearestHostile].ai.health <= 120u &&
          std::abs(wizPos.z - c.world.creatures[nearestHostile].ai.position.z) <= 1 &&
          !(goalKind == GoalKind::rechargePoP && wizPos == goalCell &&
            !keyCharacterSlots.empty() && curMana < policy_.escortCureManaReserve + 15u) &&
          tick >= lastCombatCastTick + 20u) {
        const unsigned ng =
            nearestHostile < c.generations.size() ? c.generations[nearestHostile] : 1u;
        const game::Handle th{nearestHostile, ng};
        const unsigned clrSp = (spellLearned(71u) && curMana >= spellCost(71u))
                                   ? 71u
                                   : ((spellLearned(73u) && curMana >= spellCost(73u)) ? 73u : 0u);
        if (clrSp != 0u && tryCast(clrSp, th, std::nullopt))
          lastCombatCastTick = tick;
      }
      // Celtic ms_0.sav local threat defense: keep Zombie/Brownie defending Cornelius against
      // nearby monsters (d<=10) instead of marching 50 tiles away to the enemy wizard!
      if (policy_.celticZombieDiscipline && !isTutorial && nearestHostile != UINT32_MAX &&
          nearestHostileDist <= 10 && nearestHostile < c.world.creatures.size() &&
          c.world.creatures[nearestHostile].ai.maximumHealth < 5000u) {
        for (unsigned s : playerSummons)
          (void)tryTarget(s, nearestHostile);
      }
      // Structural Capability #3c: Fragile kiting behind summons (Celtic/Greek/Medieval ms_0.sav)!
      if (policy_.kiteBehindSummons && !isTutorial && goalKind != GoalKind::portal &&
          !(goalKind == GoalKind::rechargePoP && wizPos == goalCell &&
            (curMana < 45u || wiz.ai.health * 100u >= wiz.ai.maximumHealth * 65u)) &&
          !(policy_.conserveManaUntilBoss && mapPopCount == 0u && goalKind == GoalKind::moveCell &&
            (nearestHostileDist > 3 || wiz.ai.health * 100u >= wiz.ai.maximumHealth * 70u)) &&
          nearestHostile != UINT32_MAX && nearestHostileDist <= policy_.kiteStandOffDist &&
          nearestHostile < c.world.creatures.size() &&
          c.world.creatures[nearestHostile].ai.maximumHealth < 5000u) {
        const auto &nhK = c.world.creatures[nearestHostile];
        const unsigned ng =
            nearestHostile < c.generations.size() ? c.generations[nearestHostile] : 1u;
        const game::Handle th{nearestHostile, ng};
        // Send available summons onto our pursuer immediately
        for (unsigned s : combatSummons)
          (void)tryTarget(s, nearestHostile);
        const bool holdKiteCastForReserve =
            (rechargingMana &&
             curMana < std::max<unsigned>(35u, policy_.savSurvivalManaReserve + 16u)) ||
            (policy_.overlordManaReserve > 0u && anyUnkillableOverlord &&
             curMana < policy_.overlordManaReserve) ||
            (policy_.conserveManaUntilBoss && mapPopCount == 0u && !anyLivingHostileWizNow) ||
            (policy_.celticZombieDiscipline && playerSummons.empty() &&
             spellLearned(14u) && curMana >= spellCost(14u)) ||
            (policy_.savSurvivalManaReserve > 0u && mapPopCount == 0u &&
             curMana < policy_.savSurvivalManaReserve + 16u);
        if (!needUrgentSelfCure && tick >= lastCombatCastTick + 20u && !holdKiteCastForReserve) {
          unsigned kSp = 0u;
          for (unsigned cand : {35u, 73u, 71u, 65u}) {
            if (spellLearned(cand) &&
                curMana >= spellCost(cand) + (spellLearned(41u) ? spellCost(41u) : 0u)) {
              kSp = cand;
              break;
            }
          }
          if (kSp != 0u && tryCast(kSp, th, std::nullopt))
            lastCombatCastTick = tick;
        }
        if (!(goalKind == GoalKind::rechargePoP && wizPos == goalCell &&
              nearestHostileDist > 2) &&
            nearestHostileDist <= std::max(3, policy_.kiteStandOffDist - 1) &&
            tick >= lastGoalMoveTick + 12u) {
          int kdx = wizPos.x - nhK.ai.position.x;
          int kdy = wizPos.y - nhK.ai.position.y;
          if (dims.x > 0) {
            if (kdx > dims.x / 2) kdx -= dims.x;
            else if (kdx < -dims.x / 2) kdx += dims.x;
          }
          if (dims.y > 0) {
            if (kdy > dims.y / 2) kdy -= dims.y;
            else if (kdy < -dims.y / 2) kdy += dims.y;
          }
          if (kdx == 0 && kdy == 0)
            kdx = 1;
          const int kx = ((wizPos.x + (kdx >= 0 ? 6 : -6)) % dims.x + dims.x) % dims.x;
          const int ky = ((wizPos.y + (kdy >= 0 ? 6 : -6)) % dims.y + dims.y) % dims.y;
          if (auto kiteCell = findLegalStandNearCell(session, 0u, {kx, ky, wizPos.z}, 3,
                                                     wiz.ai.flying != 0u)) {
            if (std::abs(kiteCell->z - wizPos.z) <= 1) {
              (void)tryMove(0u, *kiteCell);
              lastGoalMoveTick = tick;
            }
          }
        }
      }
      const bool realThreatForOrni =
          (nearestHostileDist <= 6 &&
           (!policy_.savSurvivalManaReserve ||
            (wiz.ai.health * 100u < wiz.ai.maximumHealth * 80u &&
             nearestHostile < c.world.creatures.size() &&
             c.world.creatures[nearestHostile].ai.health > 40u) ||
            (nearestHostileDist <= 3 && nearestHostile < c.world.creatures.size() &&
             c.world.creatures[nearestHostile].ai.health >= 100u)));
      const bool allowPoPSiegeOrni =
          (policy_.savSurvivalManaReserve == 0u &&
           goalKind == GoalKind::rechargePoP && savCommanderSiege && curMana >= 85u);
      if (fromSav && !isTutorial && !wiz.ai.flying && wiz.flag104 == 0u &&
          wiz.mode == 0 && spellLearned(84u) && curMana >= spellCost(84u) + 12u &&
          (realThreatForOrni ||
           (!needUrgentSelfCure &&
            (savUrgentAllySave ||
             (goalKind == GoalKind::portal && bfsPortalPath.empty() &&
              ((stagnantMoveTicks >= 36u && wizPos.z >= 2) || std::abs(goalCell.z - wizPos.z) >= 3)) ||
             ((goalKind == GoalKind::pickupObject || goalKind == GoalKind::dropArtifact) && d >= 10) ||
             allowPoPSiegeOrni))) &&
          (lastOrnithopterTick == 0u || tick >= lastOrnithopterTick + 120u)) {
        if (!policy_.enableRoofAwareFlight || hasOpenSkyAbove(session, wizPos, 4)) {
          if (tryCast(84u, playerHandle(), std::nullopt))
            lastOrnithopterTick = tick;
        } else if (auto takeoff = findOpenSkyTakeoffCell(session, 0u, wizPos, 28)) {
          if (tick >= lastGoalMoveTick + 12u) {
            (void)tryMove(0u, *takeoff);
            lastGoalMoveTick = tick;
          }
        }
      }
      if (fromSav && goalKind == GoalKind::rechargePoP && d <= 5 && d > 0 &&
          !playerSummons.empty()) {
        const auto &sc = session.continuation();
        for (unsigned s : playerSummons) {
          if (s < sc.world.creatures.size() && isLiving(sc.world.creatures[s]) &&
              sc.world.creatures[s].ai.position == goalCell) {
            const int ox = ((goalCell.x + 3) % dims.x + dims.x) % dims.x;
            const int oy = ((goalCell.y + 3) % dims.y + dims.y) % dims.y;
            if (auto away = findLegalStandNearCell(session, s, {ox, oy, goalCell.z}, 3, false))
              (void)tryMove(s, *away);
          }
        }
      }
      if ((fightingOverlordBoss ||
           (policy_.flyToRechargePoP && d > 8 &&
            curMana >= spellCost(84u) + (fromSav ? 24u : 20u) &&
            (!policy_.enableRoofAwareFlight || hasOpenSkyAbove(session, wizPos, 4))) ||
           (!fromSav && !isTutorial && !(maxMana > 600u && hasPortalCollapseTrap && openPortalWaiting) &&
            (stagnantMoveTicks >= 24u ||
             (nearestHostileDist <= 3 && dist3D(wizPos, goalCell, dims) >= 6)))) &&
          !(policy_.strictBossHoardFloor && isDinasEmrys && deadOverlordWizard &&
            balgurEncounter && d <= 8 && nearestHostileDist > 2) &&
          goalKind == GoalKind::rechargePoP &&
          (policy_.flyToRechargePoP || nearestHostileDist <= 4 || stagnantMoveTicks >= 24u) &&
          wiz.ai.behavior != 8 &&
          !wiz.ai.flying && wiz.flag104 == 0u && spellLearned(84u) &&
          curMana >= spellCost(84u) +
                         ((maxMana > 600u && mapPopCount >= 9u &&
                           wiz.ai.health * 100u >= wiz.ai.maximumHealth * 65u)
                              ? 15u
                              : 10u) &&
          (lastOrnithopterTick == 0u || tick >= lastOrnithopterTick + 120u)) {
        if (tryCast(84u, playerHandle(), std::nullopt))
          lastOrnithopterTick = tick;
      }

      if (isOverlordArena && stagnantMoveTicks >= 32u && wiz.ai.motion == 0u &&
          !(goalKind == GoalKind::rechargePoP && wizPos == goalCell) &&
          !playerSummons.empty()) {
        const auto &sc = session.continuation();
        for (unsigned s : playerSummons) {
          if (popHolderSlots.count(s) > 0u || s >= sc.world.creatures.size() ||
              !isLiving(sc.world.creatures[s]))
            continue;
          const auto &sa = sc.world.creatures[s];
          if (chebDistXY(wizPos, sa.ai.position, dims) <= 2 && sa.ai.motion == 0u) {
            const int ox = ((sa.ai.position.x + 5) % dims.x + dims.x) % dims.x;
            const int oy = ((sa.ai.position.y + 5) % dims.y + dims.y) % dims.y;
            if (auto away = findLegalStandNearCell(session, s, {ox, oy, sa.ai.position.z}, 4, false))
              (void)tryMove(s, *away);
          }
        }
      }

      if (goalKind == GoalKind::dropArtifact && wizPos == goalCell && goalArtId > 0) {
        const auto &sc = session.continuation();
        for (unsigned idx = 0u; idx < sc.world.creatures[0].inventory.size(); ++idx) {
          const auto &sl = sc.world.creatures[0].inventory[idx];
          if (sl.available && sl.count > 0u && static_cast<std::int32_t>(sl.kind) == goalArtId) {
            if (session.dropInventoryArtifact(0u, idx)) {
              if (goalEventId != 0u)
                triggerCooldownUntil[goalEventId] = tick + 24u;
              // Step 2 tiles away so Cornelius doesn't accidentally walk back over the heirloom!
              if (auto stepOut = findLegalStandNearCell(
                      session, 0u,
                      {std::clamp(wizPos.x + 2, 1, dims.x - 2),
                       std::clamp(wizPos.y + 2, 1, dims.y - 2), wizPos.z},
                      2, false)) {
                (void)tryMove(0u, *stepOut);
              }
            }
            break;
          }
        }
      } else if (goalKind == GoalKind::interactDoor && d <= 2) {
        const auto ir = session.interactDoor(goalDoorId, 0u);
        if (ir == game::DoorInteractionResult::opened ||
            ir == game::DoorInteractionResult::unlockedAndOpened) {
          ++state_.doorsOpened;
          openedDoorIds.insert(goalDoorId);
        } else {
          openedDoorIds.insert(goalDoorId);
        }
      } else if (goalKind == GoalKind::rechargePoP && wizPos == goalCell &&
                 ((curMana < std::max<unsigned>(10u, spellLearned(41u) ? spellCost(41u) : 7u) &&
                   wiz.ai.health * 100u >= wiz.ai.maximumHealth * 35u) ||
                  !((wiz.ai.behavior == 8 || wiz.ai.behavior == 9) &&
                    nearestHostileDist <= 2 &&
                    wiz.ai.health * 100u <
                        wiz.ai.maximumHealth *
                            ((maxMana <= 600u && curMana < spellCost(41u))
                                 ? 45u
                                 : ((hasFlat5PoPKnightEscort && wiz.ai.behavior == 8)
                                        ? 85u
                                        : 65u)) &&
                    (maxMana > 600u || curMana >= spellCost(41u) || wiz.ai.behavior == 8)))) {
        // Standing directly ON the Place of Power (d == 0) — wait cleanly for PoP pulse,
        // UNLESS a melee attacker is actively beating us down right on the PoP (< 65% HP)!
      } else if ((goalKind == GoalKind::rechargePoP ||
                  (goalKind == GoalKind::pickupObject && rechargingMana)) &&
                 ((wiz.ai.behavior == 8 && nearestHostileDist <= 2 &&
                   (fightingOverlordBoss ||
                    wiz.ai.health * 100u < wiz.ai.maximumHealth * 85u)) ||
                  ((wiz.ai.behavior == 8 || wiz.ai.behavior == 9) &&
                   wiz.ai.health * 100u < wiz.ai.maximumHealth * 70u)) &&
                 nearestHostile != UINT32_MAX && tick >= lastGoalMoveTick + 8u) {
        // Escape melee surround with Ornithopter (84) while NOT busy (behavior != 8), or kite away!
        bool escaped = false;
        if (wiz.ai.behavior == 8 && stagnantMoveTicks >= 20u &&
            spellLearned(55u) && curMana >= spellCost(55u) + spellCost(41u) &&
            tick >= lastTeleportTick + 64u) {
          if (tryTeleportToward(goalCell)) {
            lastTeleportTick = tick;
            stagnantMoveTicks = 0u;
            escaped = true;
          }
        }
        if (!escaped && wiz.ai.behavior != 8 && (wizPos.z < 7 || fightingOverlordBoss) &&
            nearestHostileDist <= 4 && !wiz.ai.flying && spellLearned(84u) &&
            curMana >= spellCost(84u) &&
            !(maxMana > 600u && hasPortalCollapseTrap && openPortalWaiting) &&
            (lastOrnithopterTick == 0u || tick >= lastOrnithopterTick + 120u)) {
          if (tryCast(84u, playerHandle(), std::nullopt)) {
            lastOrnithopterTick = tick;
            escaped = true;
          }
        }
        if (!escaped) {
          for (unsigned s : combatSummons)
            (void)tryTarget(s, nearestHostile);
          const auto &nhPos = session.continuation().world.creatures[nearestHostile].ai.position;
          int dx = wizPos.x - nhPos.x;
          int dy = wizPos.y - nhPos.y;
          if (dx == 0 && dy == 0)
            dx = 1;
          const int sx = (dx >= 0 ? 6 : -6);
          const int sy = (dy >= 0 ? 6 : -6);
          const int kEscape[8][2] = {{sx, sy}, {sx, 0}, {0, sy}, {-sx, sy},
                                     {sx, -sy}, {-sx, 0}, {0, -sy}, {-sx, -sy}};
          const unsigned startIdx = (wiz.ai.behavior == 8 && stagnantMoveTicks >= 16u)
                                        ? ((tick / 16u) % 8u)
                                        : 0u;
          for (unsigned k = 0u; k < 8u; ++k) {
            const auto &step = kEscape[(startIdx + k) % 8u];
            const int kx = ((wizPos.x + step[0]) % dims.x + dims.x) % dims.x;
            const int ky = ((wizPos.y + step[1]) % dims.y + dims.y) % dims.y;
            if (auto kiteSpot = findLegalStandNearCell(session, 0u, {kx, ky, wizPos.z}, 3,
                                                       wiz.ai.flying != 0 || wiz.flag104 != 0)) {
              if (!(*kiteSpot == wizPos) && tryMove(0u, *kiteSpot)) {
                lastGoalMoveTick = tick;
                break;
              }
            }
          }
        }
      } else if (goalKind == GoalKind::moveCell &&
                 (((maxMana > 600u || (fromSav && hasPortalCollapseTrap)) && openPortalWaiting &&
                   tick < portalBypassUntilTick)
                      ? (wizPos == goalCell)
                      : (d <= 1 && (maxMana <= 600u || std::abs(wizPos.z - goalCell.z) <= 2))) &&
                 goalEventId != 0u) {
        if (goalNeedsCreature && !playerSummons.empty()) {
          (void)tryMove(playerSummons.front(), goalCell);
        }
        // If Cornelius is already standing inside a moveCell trigger waiting for a following
        // allied KeyCharacter (e.g. Ariadne in Medieval R4 E64) who has stalled far away (> 10
        // tiles) or is actively walking toward the trigger, wait / pull her along BEFORE the
        // 48-tick cooldown kicks Cornelius off the trigger!
        bool rescuingFollower = false;
        if (maxMana > 600u && goalStallTicks < (hasPortalCollapseTrap ? 800u : 240u)) {
          std::optional<std::string> reqFollower;
          for (const auto &ev : events) {
            if (ev.id == goalEventId) {
              if (ev.conditions.triggerCharacter && !ev.conditions.triggerCharacter->empty() &&
                  !iequals(*ev.conditions.triggerCharacter, playerLower))
                reqFollower = ev.conditions.triggerCharacter;
              else if (ev.conditions.dependentCharacter &&
                       !ev.conditions.dependentCharacter->empty() &&
                       !iequals(*ev.conditions.dependentCharacter, playerLower))
                reqFollower = ev.conditions.dependentCharacter;
              break;
            }
          }
          if (reqFollower) {
            const auto &sc = session.continuation();
            if (const auto *act = session.findActor(*reqFollower);
                act && act->slot != 0u && !act->exited &&
                act->slot < sc.world.creatures.size() &&
                isLiving(sc.world.creatures[act->slot])) {
              const auto &aa = sc.world.creatures[act->slot];
              const bool allied =
                  (aa.ai.owner == 0) ||
                  (aa.ai.owner > 0 && aa.ai.owner < 8 &&
                   sc.world.relation[0][unsigned(aa.ai.owner)] != 0);
              if (allied && dist3D(aa.ai.position, goalCell, dims) > 2) {
                const int ad = chebDistXY(wizPos, aa.ai.position, dims);
                // If this chamber trigger feeds a gate-sealing CREATION trap (e.g. Medieval R4 E65
                // MS00 Main Gate), NEVER walk back outside the gate to "rescue" the follower —
                // wait inside so the gate seals with BOTH Cornelius and the follower inside!
                bool feedsGateSeal = false;
                for (const auto &ce : events) {
                  if (ce.valid && !session.runner().isCompleted(ce.id) &&
                      ce.type == ScenarioEventType::trap && ce.trap.terrainEvent &&
                      iequals(*ce.trap.terrainEvent, "creation") &&
                      std::find(ce.completeIds.begin(), ce.completeIds.end(), goalEventId) !=
                          ce.completeIds.end()) {
                    feedsGateSeal = true;
                    break;
                  }
                }
                if ((feedsGateSeal && ad <= 20) ||
                    (aa.ai.motion != 0u && std::abs(wizPos.z - aa.ai.position.z) <= 1 && ad <= 8)) {
                  goalStallTicks = 0u;
                } else if ((ad > 6 || (hasPortalCollapseTrap &&
                                       std::abs(wizPos.z - aa.ai.position.z) >= 2)) &&
                           goalStallTicks >= 40u) {
                  if (hasPortalCollapseTrap) {
                    followerRescueSlot = act->slot;
                    followerRescueUntilTick = tick + 240u;
                  }
                  if (auto spot = findLegalStandNearCell(session, 0u, aa.ai.position, 3, false))
                    (void)tryMove(0u, *spot);
                }
                rescuingFollower = true;
              }
            }
          }
        }
        if (!rescuingFollower && goalStallTicks >= 160u) {
          const auto &sc = session.continuation();
          for (const auto &act : session.actors()) {
            if (act.slot == 0u || act.exited || !act.keyCharacter ||
                act.slot >= sc.world.creatures.size())
              continue;
            const auto &aa = sc.world.creatures[act.slot];
            if (!isLiving(aa))
              continue;
            const bool allied =
                (aa.ai.owner == 0) ||
                (aa.ai.owner > 0 && aa.ai.owner < 8 &&
                 sc.world.relation[0][unsigned(aa.ai.owner)] != 0);
            if (!allied)
              continue;
            const int ad = chebDistXY(wizPos, aa.ai.position, dims);
            if (ad > 12 && aa.ai.motion == 0u) {
              if (auto spot = findLegalStandNearCell(session, 0u, aa.ai.position, 3, false))
                (void)tryMove(0u, *spot);
              rescuingFollower = true;
              break;
            }
          }
        }
        if (!rescuingFollower && goalStallTicks >= 48u) {
          const bool isCrit =
              criticalEvents.count(goalEventId) > 0u || exitGateEvents.count(goalEventId) > 0u;
          bool isTerrainSwitch = false;
          bool isCritRangeChar = false;
          for (const auto &ev : events) {
            if (ev.id == goalEventId) {
              isTerrainSwitch = (ev.type == ScenarioEventType::trap && !ev.trap.trapSpell.has_value());
              isCritRangeChar = (isCrit && ev.conditions.rangeCharacter.has_value());
              break;
            }
          }
          const bool shortCritRangeCd =
              (isCritRangeChar &&
               (policy_.overlordFlyKite || policy_.enableGoalDagPlanner ||
                policy_.enableEscortTether));
          const bool sameFloor = (wizPos.z >= 4 && std::abs(wizPos.z - goalCell.z) <= 1);
          if (isCrit && sameFloor && !shortCritRangeCd)
            sameFloorStalledCritEvents.insert(goalEventId);
          triggerCooldownUntil[goalEventId] =
              tick + (shortCritRangeCd
                          ? 80u
                          : (isCrit ? (sameFloor ? 600u : 120u)
                                    : (isTerrainSwitch ? 400u : 999999u)));
        }
      } else {
        if (goalNeedsCreature && !playerSummons.empty()) {
          (void)tryMove(playerSummons.front(), goalCell);
        }
        // Clear any player summon sitting directly on/beside the open exit portal, target PoP,
        // or exact moveCell trigger cell (e.g. Greek R8 E20 PoP (64,34,4))!
        if (goalKind == GoalKind::portal || goalKind == GoalKind::rechargePoP ||
            goalKind == GoalKind::moveCell) {
          for (unsigned s : playerSummons) {
            const auto &sc = session.continuation();
            if (s >= sc.world.creatures.size())
              continue;
            const auto sPos = sc.world.creatures[s].ai.position;
            const bool blocking = (goalKind == GoalKind::portal)
                                      ? (chebDistXY(sPos, goalCell, dims) <= 1)
                                      : (sPos == goalCell);
            if (blocking) {
              const int ox = ((goalCell.x + 3) % dims.x + dims.x) % dims.x;
              const int oy = ((goalCell.y + 3) % dims.y + dims.y) % dims.y;
              if (auto away = findLegalStandNearCell(session, s, {ox, oy, goalCell.z}, 3, false))
                (void)tryMove(s, *away);
            }
          }
        }
        // Never walk Cornelius within <= 4 tiles of an open exit portal while exitGateBlocked
        // is true (e.g. Medieval R2 waiting for Lucan & Ariadne, Greek R7 waiting for Lucan)!
        cs::model::Cell moveGoal = goalCell;
        // Multi-floor dungeon breadcrumb: if Cornelius descended into an underground dungeon
        // (z <= 2, e.g. Camelot prison in Medieval R9) and now needs to reach a surface goal
        // (z >= 5) but is stalled beneath it, backtrack along our z<=2 dungeon floor breadcrumbs
        // back to the bottom of the ramp, THEN climb onto dungeonExitRampPos!
        if (wizPos.z <= 2 && goalCell.z >= 5 &&
            (goalStallTicks >= 24u || stagnantMoveTicks >= 12u ||
             chebDistXY(wizPos, goalCell, dims) <= 14)) {
          backtrackingDungeon = true;
          while (dungeonFloorBreadcrumbs.size() > 1u &&
                 chebDistXY(wizPos, dungeonFloorBreadcrumbs.back(), dims) <= 5) {
            dungeonFloorBreadcrumbs.pop_back();
          }
          if (dungeonRampBottomPos && chebDistXY(wizPos, *dungeonRampBottomPos, dims) <= 6 &&
              dungeonExitRampPos) {
            moveGoal = *dungeonExitRampPos;
          } else if (!dungeonFloorBreadcrumbs.empty() &&
                     chebDistXY(wizPos, dungeonFloorBreadcrumbs.front(), dims) > 6) {
            moveGoal = dungeonFloorBreadcrumbs.back();
          } else if (dungeonRampBottomPos &&
                     chebDistXY(wizPos, *dungeonRampBottomPos, dims) > 6) {
            moveGoal = *dungeonRampBottomPos;
          } else if (dungeonExitRampPos) {
            moveGoal = *dungeonExitRampPos;
          }
        }
        bool portalSkirtTriggered = false;
        if (goalKind != GoalKind::portal && exitGateBlocked) {
          auto wrapDelta = [](int from, int to, int span) {
            int d = to - from;
            if (span > 0) {
              if (d > span / 2) d -= span;
              else if (d < -span / 2) d += span;
            }
            return d;
          };
          for (const auto &p : session.portals()) {
            if (!p.open)
              continue;
            const int dGoal = chebDistXY(moveGoal, p.arenaPosition, dims);
            const int dWiz = chebDistXY(wizPos, p.arenaPosition, dims);
            const bool greekPortalSkirt = (maxMana >= 500u && maxMana <= 600u);
            const int portalAvoidRadius = greekPortalSkirt ? 12 : 10;
            const long long portalCrossSq = greekPortalSkirt ? 25LL : 16LL;
            bool pathCrossesPortal = false;
            if (dWiz <= portalAvoidRadius && dGoal > 4) {
              const int gx = wrapDelta(wizPos.x, moveGoal.x, dims.x);
              const int gy = wrapDelta(wizPos.y, moveGoal.y, dims.y);
              const int px = wrapDelta(wizPos.x, p.arenaPosition.x, dims.x);
              const int py = wrapDelta(wizPos.y, p.arenaPosition.y, dims.y);
              const int gLen2 = gx * gx + gy * gy;
              const int dot = gx * px + gy * py;
              if (gLen2 > 0 && dot > 0 && dot < gLen2) {
                const long long cross = std::llabs(1LL * gx * py - 1LL * gy * px);
                if (cross * cross <= portalCrossSq * gLen2)
                  pathCrossesPortal = true;
              }
            }
            if (dGoal <= 4 || pathCrossesPortal || (greekPortalSkirt && dWiz <= 5)) {
              portalSkirtTriggered = true;
              int dx = wrapDelta(p.arenaPosition.x, wizPos.x, dims.x);
              int dy = wrapDelta(p.arenaPosition.y, wizPos.y, dims.y);
              if (dx == 0 && dy == 0)
                dx = 1;
              if (pathCrossesPortal || (greekPortalSkirt && dWiz <= 5)) {
                if (maxMana >= 500u) {
                  // Step perpendicularly from wizPos toward whichever side is closer to moveGoal
                  // (e.g. Greek R11 wiz=(28,10,5), portal=(24,10,5), goal=(12,94,13) -> skirt NORTH!).
                  std::optional<cs::model::Cell> bestSkirt;
                  int bestSkirtDist = INT32_MAX;
                  for (int sgn : {1, -1}) {
                    const int stepX = (dy == 0) ? 0 : (sgn * (-dy > 0 ? 8 : -8));
                    const int stepY = (dx == 0) ? 0 : (sgn * (dx > 0 ? 8 : -8));
                    const int sx = ((wizPos.x + stepX) % dims.x + dims.x) % dims.x;
                    const int sy = ((wizPos.y + stepY) % dims.y + dims.y) % dims.y;
                    if (auto safe = findLegalStandNearCell(session, 0u, {sx, sy, wizPos.z}, 3, false)) {
                      if (chebDistXY(*safe, p.arenaPosition, dims) >= 5) {
                        const int sd = chebDistXY(*safe, moveGoal, dims);
                        if (sd < bestSkirtDist) {
                          bestSkirtDist = sd;
                          bestSkirt = *safe;
                        }
                      }
                    }
                  }
                  if (bestSkirt)
                    moveGoal = *bestSkirt;
                } else {
                  const int stepX = (dy == 0) ? 0 : (-dy > 0 ? 8 : -8);
                  const int stepY = (dx == 0) ? 0 : (dx > 0 ? 8 : -8);
                  const int sx = ((wizPos.x + stepX) % dims.x + dims.x) % dims.x;
                  const int sy = ((wizPos.y + stepY) % dims.y + dims.y) % dims.y;
                  if (auto safe = findLegalStandNearCell(session, 0u, {sx, sy, wizPos.z}, 3, false))
                    moveGoal = *safe;
                }
              } else {
                const int sx = std::clamp(p.arenaPosition.x + (dx >= 0 ? 6 : -6), 1, dims.x - 2);
                const int sy = std::clamp(p.arenaPosition.y + (dy >= 0 ? 6 : -6), 1, dims.y - 2);
                if (auto safe = findLegalStandNearCell(session, 0u, {sx, sy, moveGoal.z}, 3, false))
                  moveGoal = *safe;
              }
              break;
            }
          }
        }
        // Melee escape while walking to a portal, surface puzzle switch, or critically pinned PoP
        // with low mana: probe all 8 directions and pick the legal stand farthest from the blocker!
        // Never flee 10 tiles away from an open exit portal when already right beside it with
        // enough HP to step inside and finish the mission (e.g. Greek R12 Knossos after Medea)!
        const bool nearOpenPortalPush =
            (policy_.strictBossHoardFloor && goalKind == GoalKind::portal &&
             chebDistXY(wizPos, goalCell, dims) <= 6 &&
             std::abs(wizPos.z - goalCell.z) <= 2 &&
             wiz.ai.health * 100u >= wiz.ai.maximumHealth * 25u);
        const bool portalMeleeEscape =
            !nearOpenPortalPush &&
            ((goalKind == GoalKind::portal ||
              (goalKind == GoalKind::moveCell &&
               (wizPos.z >= 5 || (stagnantMoveTicks >= 24u && wiz.ai.motion == 0u)))) &&
             !(maxMana > 600u && hasPortalCollapseTrap && openPortalWaiting) &&
             (wiz.ai.motion == 0u || wiz.ai.behavior == 8 ||
              (goalKind == GoalKind::portal &&
               wiz.ai.health * 100u < wiz.ai.maximumHealth * 80u)));
        const bool popMeleeEscape =
            (goalKind == GoalKind::rechargePoP && !(wizPos == goalCell) &&
             ((stagnantMoveTicks >= 16u &&
               wiz.ai.health * 100u < wiz.ai.maximumHealth * (mapPopCount <= 2u ? 85u : 55u)) ||
              stagnantMoveTicks >= 32u));
        if ((portalMeleeEscape || popMeleeEscape) &&
            curMana < 25u &&
            nearestHostile != UINT32_MAX && nearestHostileDist <= 2 &&
            nearestHostile < c.world.creatures.size()) {
          const auto &blk = c.world.creatures[nearestHostile].ai.position;
          static constexpr int kEscDirs[8][2] = {
              {1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {1, -1}, {-1, 1}, {-1, -1}};
          int bestEscDist = chebDistXY(wizPos, blk, dims);
          std::optional<cs::model::Cell> bestEsc;
          for (int rad : {3, 6, 10}) {
            for (int di = 0; di < 8; ++di) {
              const int kx = ((wizPos.x + kEscDirs[di][0] * rad) % dims.x + dims.x) % dims.x;
              const int ky = ((wizPos.y + kEscDirs[di][1] * rad) % dims.y + dims.y) % dims.y;
              if (auto esc = findLegalStandNearCell(session, 0u, {kx, ky, wizPos.z}, 3, false)) {
                const int ed = chebDistXY(*esc, blk, dims);
                if (ed > bestEscDist) {
                  bestEscDist = ed;
                  bestEsc = *esc;
                }
              }
            }
          }
          if (bestEsc)
            moveGoal = *bestEsc;
        }
        // Persistent full-map 3D walkable BFS route follower for stalled fromSav open-portal walks
        // AND fresh multi-floor dungeon/sewer moveCell descents (e.g. Medieval R9 Camelot sewer)!
        const bool freshDungeonExitBfs =
            (!fromSav && goalKind == GoalKind::moveCell && wizPos.z <= 3 && goalCell.z >= 5);
        const bool freshDungeonMoveBfs =
            freshDungeonExitBfs ||
            (!fromSav && policy_.overlordFlyKite && policy_.enableStaticTerrainBfsFallback &&
             goalKind == GoalKind::moveCell &&
             ((goalCell.z <= 3 && (wizPos.z >= 4 || chebDistXY(wizPos, goalCell, dims) > 6)) ||
              (wizPos.z <= 3 && goalCell.z >= 5) ||
              (!session.portals().empty() && !hasPortalCollapseTrap &&
               (stagnantMoveTicks >= 20u || goalStallTicks >= 48u))));
        if (((goalKind == GoalKind::portal &&
              (fromSav ||
               (policy_.strictBossHoardFloor && !hasPortalCollapseTrap &&
                (stagnantMoveTicks >= 12u || portalStallTicks >= 48u)) ||
               (maxMana >= 500u && maxMana <= 600u && curMana < 30u && !hasPortalCollapseTrap &&
                (stagnantMoveTicks >= 12u || portalStallTicks >= 48u ||
                 chebDistXY(wizPos, moveGoal, dims) <= 25)))) ||
             freshDungeonMoveBfs) &&
            !wiz.ai.flying && wiz.flag104 == 0u) {
          if (!(bfsPortalGoal == moveGoal) ||
              (chebDistXY(wizPos, moveGoal, dims) <= 2 && std::abs(wizPos.z - moveGoal.z) <= 1)) {
            bfsPortalPath.clear();
            bfsPortalReached = false;
          }
          while (!bfsPortalPath.empty() &&
                 chebDistXY(wizPos, bfsPortalPath.front(), dims) <= 3 &&
                 std::abs(wizPos.z - bfsPortalPath.front().z) <= 1) {
            bfsPortalPath.erase(bfsPortalPath.begin());
          }
          if (!bfsPortalPath.empty() && stagnantMoveTicks >= 36u &&
              tick >= bfsPortalRecomputeTick + 48u) {
            bfsPortalPath.clear();
            bfsPortalReached = false;
          }
          if (bfsPortalPath.empty() &&
              (freshDungeonMoveBfs || stagnantMoveTicks >= 24u || goalStallTicks >= 48u ||
               (goalKind == GoalKind::portal && maxMana >= 500u && maxMana <= 600u &&
                curMana < 30u &&
                (stagnantMoveTicks >= 12u || chebDistXY(wizPos, moveGoal, dims) <= 25)) ||
               (policy_.enableRoofAwareFlight && !hasOpenSkyAbove(session, wizPos, 4))) &&
              tick >= bfsPortalRecomputeTick + 48u) {
            bool reachedBfs = false;
            auto fullPath = findWalkablePath(session, 0u, wizPos, moveGoal, 25000, &reachedBfs, false);
            if (!reachedBfs && (policy_.enableStaticTerrainBfsFallback || freshDungeonExitBfs ||
                                (goalKind == GoalKind::portal && maxMana >= 500u &&
                                 maxMana <= 600u && curMana < 30u))) {
              bool staticReached = false;
              auto staticPath = findWalkablePath(session, 0u, wizPos, moveGoal, 25000, &staticReached, true);
              if (staticReached && !staticPath.empty()) {
                fullPath = std::move(staticPath);
                reachedBfs = true;
              }
            }
            bfsPortalRecomputeTick = tick;
            bfsPortalReached = reachedBfs;
            if (!fullPath.empty() &&
                (reachedBfs ||
                 (!(policy_.enableRoofAwareFlight && !hasOpenSkyAbove(session, wizPos, 4)) &&
                  fullPath.size() >= 6u &&
                  dist3D(fullPath.back(), moveGoal, dims) + 6 < dist3D(wizPos, moveGoal, dims)))) {
              bfsPortalPath = std::move(fullPath);
              bfsPortalGoal = moveGoal;
            } else {
              // If we are inside an indoor chamber with Ornithopter ready and an open-sky
              // exit is reachable (e.g. Medieval R15 Stonehenge), walk out to open sky
              // instead of triggering portalBypass back inside the chamber!
              const bool walkingOutToFly =
                  (policy_.enableRoofAwareFlight && spellLearned(84u) &&
                   curMana >= spellCost(84u) && !hasOpenSkyAbove(session, wizPos, 4) &&
                   findOpenSkyTakeoffCell(session, 0u, wizPos, 32).has_value());
              if (!walkingOutToFly) {
                portalStallTicks += 80u;
                if (policy_.enableTerrainUnlockGraph) {
                  (void)augmentCriticalEventsForTerrainUnlock(
                      loaded.script, opts.difficulty, loaded.missionConfig.playerName,
                      session.runner(), criticalEvents, state_.dynamicTerrainUnlockEvents);
                }
              }
            }
          }
          if (!bfsPortalPath.empty()) {
            const std::size_t look = std::min<std::size_t>(bfsPortalPath.size() - 1u, 10u);
            moveGoal = bfsPortalPath[look];
          } else if (policy_.enableRoofAwareFlight && !bfsPortalReached &&
                     spellLearned(84u) && curMana >= spellCost(84u) &&
                     !hasOpenSkyAbove(session, wizPos, 4)) {
            // Walk cleanly out through an indoor doorway (e.g. Medieval R15 Stonehenge
            // chamber) using short 3-tile doorway steps to open sky before casting Ornithopter!
            if (auto takeoff = findOpenSkyTakeoffCell(session, 0u, wizPos, 28)) {
              if (auto wp = findWalkableWaypointToward(session, 0u, wizPos, *takeoff, 3, 15000,
                                                       nullptr, true))
                moveGoal = *wp;
              else
                moveGoal = *takeoff;
            }
          }
        } else {
          bfsPortalPath.clear();
          bfsPortalReached = false;
        }
        // Zero-PoP escort formation discipline (e.g. SAV Greek_R3 Elysian Fields):
        // never march 45 tiles ahead of Phoenixes/Zombies into a boss room alone!
        if (policy_.kiteBehindSummons && fromSav && mapPopCount == 0u &&
            (goalKind == GoalKind::moveCell || goalKind == GoalKind::killActor) &&
            !combatSummons.empty() && nearestHostileDist > 4) {
          int nearCount = 0;
          for (unsigned s : combatSummons) {
            if (s < c.world.creatures.size() && isLiving(c.world.creatures[s]) &&
                chebDistXY(wizPos, c.world.creatures[s].ai.position, dims) <= 12) {
              ++nearCount;
            }
          }
          if (nearCount < std::min<int>(2, int(combatSummons.size()))) {
            moveGoal = wizPos; // Hold position until our summons catch up!
            for (unsigned s : combatSummons) {
              if (s < c.world.creatures.size() && isLiving(c.world.creatures[s]) &&
                  chebDistXY(wizPos, c.world.creatures[s].ai.position, dims) > 12) {
                if (nearestHostile != UINT32_MAX && nearestHostileDist <= 14)
                  (void)tryTarget(s, nearestHostile);
                else if (auto rally = findLegalStandNearCell(session, s, wizPos, 4, true))
                  (void)tryMove(s, *rally);
              }
            }
          }
        }
        // On Dinas Emrys Phase 3 (LawOverlord), the x=99->0 ocean seam is blocked by a
        // z=18 coastal cliff around y=20..45, whereas the northeast sea corner (95,5)->(5,93)
        // is wide open! Route East->West flying ally rescues through (95,5)->(5,93).
        if (dinasActiveAllyRescue && (wiz.ai.flying != 0 || wiz.flag104 != 0u) &&
            wizPos.x >= 72 && moveGoal.x <= 32 &&
            chebDistXY(wizPos, moveGoal, dims) > 16) {
          const cs::model::Cell seaGate =
              (wizPos.y >= 12 && wizPos.y <= 80)
                  ? cs::model::Cell{95, 5, 9}
                  : (moveGoal.y > 60 ? cs::model::Cell{8, 92, 9}
                                     : cs::model::Cell{12, 12, 9});
          if (auto hop = findLegalStandNearCell(session, 0u, seaGate, 5, true))
            moveGoal = *hop;
          else
            moveGoal = seaGate;
        }
        bool exactPoPTrigger = false;
        if (goalKind == GoalKind::moveCell && loaded.profile.mps) {
          for (const auto &pp : loaded.profile.mps->powerPoints) {
            if (moveGoal == pp) {
              exactPoPTrigger = true;
              break;
            }
          }
        }
        const bool alreadyWalking =
            wiz.ai.motion != 0 && (!keyCharacterSlots.empty() || maxMana <= 600u || stagnantMoveTicks < 16u) &&
            ((goalKind == GoalKind::rechargePoP || exactPoPTrigger)
                 ? (wiz.destination == moveGoal)
                 : (dist3D(wiz.destination, moveGoal, dims) <= 2));
        const bool exactSwitchGround =
            ((maxMana > 600u || (fromSav && hasPortalCollapseTrap)) && hasPortalCollapseTrap &&
             openPortalWaiting && tick < portalBypassUntilTick && goalKind == GoalKind::moveCell);
        // Medieval R4 (Altaripa) authentic 3D puzzle (Hermes Tip, EVENT_84):
        // High z=14 floor switches (E99 -> E100 PoP Gate -> KreepinSocks -> E132 Shut In Portal)
        // have no stairs from z=4; summon a 7-mp Brownie (SPELL_1) from the z=8 podium onto the
        // z=13..14 ledge and walk it onto goalCell!
        if (exactSwitchGround &&
            goalCell.z >= 12 && std::abs(goalCell.z - wizPos.z) >= 3) {
          // ALWAYS hold Cornelius on the z=7..8 central podium (MS00 Hermes Tip) so he never
          // drags Ariadne back into the ground-floor Troll pit while our ledge Brownie walks!
          for (const auto &pbox : loaded.areas.findAreas("MS00 Hermes Tip")) {
            if (auto pstand = findStandInBox(session, 0u, pbox, false)) {
              moveGoal = *pstand;
              break;
            }
          }
          unsigned ledgeSummon = UINT32_MAX;
          for (unsigned s = 1u; s < c.world.creatures.size(); ++s) {
            if (keyCharacterSlots.count(s))
              continue;
            const auto &sa = c.world.creatures[s];
            if (isLiving(sa) && sa.ai.owner == 0 && sa.ai.type != 27u &&
                sa.ai.flying == 0u && sa.flag104 == 0u &&
                std::abs(sa.ai.position.z - goalCell.z) <= 2) {
              ledgeSummon = s;
              break;
            }
          }
          if (ledgeSummon != UINT32_MAX) {
            const auto &lsa = c.world.creatures[ledgeSummon];
            if (!(lsa.destination == goalCell) || lsa.ai.motion == 0u)
              (void)tryMove(ledgeSummon, goalCell);
            goalStallTicks = 0u;
            portalBypassUntilTick = std::max(portalBypassUntilTick, tick + 600u);
            if (verbose && (tick % 200u == 1u)) {
              std::cout << "  [r4-ledge t=" << tick << "] slot=" << ledgeSummon << " pos=("
                        << lsa.ai.position.x << "," << lsa.ai.position.y << ","
                        << lsa.ai.position.z << ")->(" << goalCell.x << "," << goalCell.y << ","
                        << goalCell.z << ") mot=" << int(lsa.ai.motion) << "\n";
            }
          } else {
            const unsigned ledgeSp =
                (fromSav && spellLearned(21u) && curMana >= spellCost(21u) + 20u)
                    ? 21u
                    : ((fromSav && spellLearned(8u) && curMana >= spellCost(8u) + 20u)
                           ? 8u
                           : pickGroundSummonSpell());
            if (ledgeSp != 0u && curMana >= spellCost(ledgeSp) && tick >= lastSummonTick + 48u) {
              bool castLedgeOk = false;
              cs::model::Cell castTarget{};
              if (chebDistXY(wizPos, goalCell, dims) <= 9) {
                castLedgeOk = tryCast(ledgeSp, std::nullopt,
                                      game::Point{goalCell.x, goalCell.y, goalCell.z});
                castTarget = goalCell;
              }
              if (!castLedgeOk) {
                // Probe every cell in all MS00 Check Creature Cast ledge boxes (z=13..14 catwalk),
                // handling both raw toroidal wrap (min>max) and normalized wrap (min=1,max=99)!
                std::vector<cs::model::Cell> ledgeCands;
                for (const char *areaName :
                     {"MS00 Check Creature Cast", "MS00 Check Creature Cast North",
                      "MS00 Check Creature Cast West"}) {
                  for (const auto &lbox : loaded.areas.findAreas(areaName)) {
                    std::vector<int> lxs, lys;
                    if (lbox.minPoint.x <= lbox.maxPoint.x &&
                        (lbox.maxPoint.x - lbox.minPoint.x) <= dims.x / 2) {
                      for (int x = lbox.minPoint.x; x <= lbox.maxPoint.x && lxs.size() < 16u; ++x)
                        lxs.push_back(x);
                    } else {
                      const int hi = std::max(lbox.minPoint.x, lbox.maxPoint.x);
                      const int lo = std::min(lbox.minPoint.x, lbox.maxPoint.x);
                      for (int x = hi; x < dims.x && lxs.size() < 8u; ++x)
                        lxs.push_back(x);
                      for (int x = 0; x <= lo && lxs.size() < 16u; ++x)
                        lxs.push_back(x);
                    }
                    if (lbox.minPoint.y <= lbox.maxPoint.y &&
                        (lbox.maxPoint.y - lbox.minPoint.y) <= dims.y / 2) {
                      for (int y = lbox.minPoint.y; y <= lbox.maxPoint.y && lys.size() < 16u; ++y)
                        lys.push_back(y);
                    } else {
                      const int hi = std::max(lbox.minPoint.y, lbox.maxPoint.y);
                      const int lo = std::min(lbox.minPoint.y, lbox.maxPoint.y);
                      for (int y = hi; y < dims.y && lys.size() < 8u; ++y)
                        lys.push_back(y);
                      for (int y = 0; y <= lo && lys.size() < 16u; ++y)
                        lys.push_back(y);
                    }
                    for (int ly : lys) {
                      for (int lx : lxs) {
                        if (goalCell.y <= 70 && ly > 70)
                          continue; // North balcony connects directly to E94 (88,66,14)!
                        ledgeCands.push_back({lx, ly, lbox.minPoint.z});
                        ledgeCands.push_back({lx, ly, std::min(dims.z - 1, lbox.minPoint.z + 1)});
                      }
                    }
                  }
                }
                std::sort(ledgeCands.begin(), ledgeCands.end(),
                          [&](const cs::model::Cell &a, const cs::model::Cell &b) {
                            return dist3D(goalCell, a, dims) < dist3D(goalCell, b, dims);
                          });
                for (const auto &lc : ledgeCands) {
                  if (chebDistXY(wizPos, lc, dims) <= 9 &&
                      tryCast(ledgeSp, std::nullopt, game::Point{lc.x, lc.y, lc.z})) {
                    castLedgeOk = true;
                    castTarget = lc;
                    break;
                  }
                }
              }
              if (castLedgeOk) {
                lastSummonTick = tick;
                goalStallTicks = 0u;
                if (verbose) {
                  std::cout << "  [r4-summon t=" << tick << "] wiz=(" << wizPos.x << ","
                            << wizPos.y << "," << wizPos.z << ") -> (" << castTarget.x << ","
                            << castTarget.y << "," << castTarget.z << ")\n";
                }
              }
            }
          }
        }
        // Generalized summon-onto-unreachable-trigger puzzle solver (e.g. Celtic R5
        // CF01 Creature Outside Hut, Greek R9 GM01 Button trigger on z=10 ledge):
        // when walking to a moveCell trigger stalls within summon range (<= 9 XY tiles)
        // behind a wall or elevated ledge, summon a ground creature directly onto the
        // trigger cell (or direct an existing nearby summon onto it).
        if (goalKind == GoalKind::moveCell && goalEventId != 0u &&
            !(exactSwitchGround && goalCell.z >= 12 && std::abs(goalCell.z - wizPos.z) >= 3) &&
            chebDistXY(wizPos, goalCell, dims) <= 9 &&
            (stagnantMoveTicks >= 24u || goalStallTicks >= 80u) &&
            (std::abs(goalCell.z - wizPos.z) >= 2 || goalStallTicks >= 80u)) {
          unsigned trigSummon = UINT32_MAX;
          int bestTrigDist = 7;
          for (unsigned s = 1u; s < c.world.creatures.size(); ++s) {
            if (keyCharacterSlots.count(s))
              continue;
            const auto &sa = c.world.creatures[s];
            if (isLiving(sa) && sa.ai.owner == 0 && sa.ai.type != 27u &&
                std::abs(sa.ai.position.z - goalCell.z) <= 1) {
              const int sd = chebDistXY(sa.ai.position, goalCell, dims);
              if (sd < bestTrigDist) {
                bestTrigDist = sd;
                trigSummon = s;
              }
            }
          }
          if (trigSummon != UINT32_MAX && goalStallTicks < 120u) {
            const auto &tsa = c.world.creatures[trigSummon];
            if (!(tsa.destination == goalCell) || tsa.ai.motion == 0u)
              (void)tryMove(trigSummon, goalCell);
          } else {
            if (trigSummon != UINT32_MAX) {
              const auto &tsa = c.world.creatures[trigSummon];
              if (!(tsa.destination == goalCell) || tsa.ai.motion == 0u)
                (void)tryMove(trigSummon, goalCell);
            }
            const unsigned trigSp = pickGroundSummonSpell();
            if (trigSp != 0u && curMana >= spellCost(trigSp) && tick >= lastSummonTick + 48u) {
              bool castTrigOk =
                  tryCast(trigSp, std::nullopt, game::Point{goalCell.x, goalCell.y, goalCell.z});
              if (!castTrigOk) {
                if (auto alt = findLegalStandNearCell(session, 0u, goalCell, 2, false)) {
                  if (chebDistXY(wizPos, *alt, dims) <= 9)
                    castTrigOk = tryCast(trigSp, std::nullopt, game::Point{alt->x, alt->y, alt->z});
                }
              }
              if (castTrigOk) {
                lastSummonTick = tick;
                goalStallTicks = 0u;
              }
            }
          }
        }
        // If stranded off-ground near a PoP with < 30 mp and 0 PoP holders, summon a ground
        // PoP holder directly onto the PoP so mana climbs to flight cost (30 mp) and unsticks Cornelius!
        if (goalKind == GoalKind::rechargePoP && stagnantMoveTicks >= 32u && wiz.ai.motion == 0u &&
            !(wizPos == goalCell) && chebDistXY(wizPos, goalCell, dims) <= 9 &&
            popHolderSummonCount == 0u && tick >= lastSummonTick + 48u) {
          const unsigned popSp = pickGroundSummonSpell();
          if (popSp != 0u && curMana >= spellCost(popSp)) {
            if (tryCast(popSp, std::nullopt, game::Point{goalCell.x, goalCell.y, goalCell.z}))
              lastSummonTick = tick;
          }
        }
        const bool zeroManaStaffClearingBlocker =
            (curMana < 6u && nearestHostileDist <= 1 && stagnantMoveTicks >= 16u &&
             wiz.ai.motion == 0u &&
             nearestHostile < c.world.creatures.size() &&
             c.world.creatures[nearestHostile].ai.health <= 100u);
        const bool r4UnstickActive =
            (maxMana > 600u && hasPortalCollapseTrap && openPortalWaiting &&
             lastUnstickTick != 0u && tick < lastUnstickTick + 24u);
        if (!alreadyWalking && !r4UnstickActive &&
            (zeroManaStaffClearingBlocker
                 ? (tick >= lastGoalMoveTick + 80u)
                 : (portalSkirtTriggered || tick >= lastGoalMoveTick + 16u ||
                    stagnantMoveTicks >= 12u))) {
          if (goalKind == GoalKind::portal || goalKind == GoalKind::rechargePoP ||
              exactPoPTrigger || exactSwitchGround) {
            // Exact tile required: portal stand, Place of Power overlap, or ground floor switch!
            (void)tryMove(0u, moveGoal);
          } else if (auto stand = findLegalStandNearCell(session, 0u, moveGoal, 2, wiz.ai.flying))
            (void)tryMove(0u, *stand);
          else
            (void)tryMove(0u, moveGoal);
          lastGoalMoveTick = tick;
        }
        // On Dinas Emrys Phase 3 (LawOverlord), UndeadLucan fights across the toroidal ocean
        // wrap (~25-36 tiles from safe East PoP (79,20,14)): walking overland takes ~1,500t
        // around the continent, whereas Ornithopter (84) crosses the wrap in ~200t!
        if (dinasActiveAllyRescue && !wiz.ai.flying && wiz.flag104 == 0u && wiz.mode == 0 &&
            spellLearned(84u) && chebDistXY(wizPos, goalCell, dims) >= 12 &&
            curMana >= spellCost(84u) + 20u &&
            (lastOrnithopterTick == 0u || tick >= lastOrnithopterTick + 120u)) {
          if (tryCast(84u, playerHandle(), std::nullopt)) {
            lastOrnithopterTick = tick;
            stagnantMoveTicks = 0u;
            lastGoalMoveTick = 0u;
          }
        }
        // Trigger Ornithopter (84) / Teleport (55) on EITHER stationary stall OR oscillating
        // island/cliff pacing (goalStallTicks >= 48) — NEVER cast flight/teleport when already
        // directly inside a moveCell trigger waiting for an ally (Medieval R4 E64 Ariadne)!
        const bool alreadyAtMoveTrigger =
            (goalKind == GoalKind::moveCell &&
             (exactPoPTrigger ? (wizPos == goalCell)
                              : (chebDistXY(wizPos, goalCell, dims) <= 1 &&
                                 std::abs(wizPos.z - goalCell.z) <= 2)));
        const bool portalNeedsClimb =
            ((goalKind == GoalKind::portal ||
              (goalKind == GoalKind::pickupObject && goalEventId != 0u)) &&
             chebDistXY(wizPos, goalCell, dims) <= 6 &&
             std::abs(wizPos.z - goalCell.z) >= 2);
        const bool popCliffRidgeStuck =
            (!isOverlordArena && !overlordEncounter && goalKind == GoalKind::rechargePoP &&
             wizPos.z >= goalCell.z + 3 && rechargePoPWalkTicks >= 40u);
        const bool dungeonExitFlight = (wizPos.z <= 2 && goalCell.z >= 5);
        const bool lowerFloorOscillating =
            ((maxMana < 500u || (maxMana > 600u && hasPortalCollapseTrap)) &&
             goalKind == GoalKind::moveCell && goalStallTicks >= 200u &&
             wizPos.z >= goalCell.z + 3);
        if (!alreadyAtMoveTrigger &&
            (portalNeedsClimb || popCliffRidgeStuck || lowerFloorOscillating ||
             stagnantMoveTicks >= 32u ||
             (dungeonExitFlight && backtrackingDungeon && curMana >= spellCost(84u)) ||
             (goalKind != GoalKind::rechargePoP && goalKind != GoalKind::moveCell &&
              goalStallTicks >= 96u && stagnantMoveTicks >= 8u))) {
          const bool portalGoal = (goalKind == GoalKind::portal);
          const bool optionalMoveTrap =
              ((maxMana < 500u || maxMana > 600u) && goalKind == GoalKind::moveCell &&
               goalEventId != 0u && criticalEvents.count(goalEventId) == 0u &&
               exitGateEvents.count(goalEventId) == 0u && tick >= portalBypassUntilTick);
          const bool overlordHighArena = (isOverlordArena || (maxMana > 600u && mapPopCount >= 9u));
          const bool overlordShortPoPHop =
              (overlordHighArena && maxMana > 600u && goalKind == GoalKind::rechargePoP &&
               wizPos.z >= 14 && goalCell.z < 15 && stagnantMoveTicks >= 36u &&
               chebDistXY(wizPos, goalCell, dims) <= 12);
          const bool overlordFarLowManaPoP =
              (overlordHighArena && maxMana > 600u && goalKind == GoalKind::rechargePoP &&
               wizPos.z >= 14 && chebDistXY(wizPos, goalCell, dims) > 25 &&
               curMana < spellCost(84u) + 15u);
          const bool strandedHighRoof =
              (wizPos.z >= goalCell.z + 2 && stagnantMoveTicks >= 48u && !overlordFarLowManaPoP);
          // Avoid flying casually from z >= 6 flat/downhill ground (Medieval R2 forest / R4 mountains -> z=9..18 strand!)
          // unless climbing uphill to a higher goal, climbing to a portal, or escaping a stranded roof!
          const bool r4IndoorCastleNoFly =
              (maxMana > 600u && mapPopCount == 4u && hasPortalCollapseTrap &&
               (goalKind == GoalKind::moveCell ||
                (openPortalWaiting && goalKind == GoalKind::portal)));
          const bool overlordClimbPoP =
              (overlordHighArena && maxMana > 600u && goalKind == GoalKind::rechargePoP &&
               goalCell.z >= wizPos.z + 2 && stagnantMoveTicks >= 48u &&
               curMana >= spellCost(84u) + (policy_.overlordFlyKite ? 0u : 20u));
          bool hasSolidCeilingAboveWiz = false;
          if ((maxMana < 500u || policy_.enableRoofAwareFlight) && !hasOpenSkyAbove(session, wizPos, 4))
            hasSolidCeilingAboveWiz = true;
          if (policy_.enableRoofAwareFlight && hasSolidCeilingAboveWiz && !wiz.ai.flying &&
              wiz.flag104 == 0u && spellLearned(84u) && curMana >= spellCost(84u) &&
              (portalGoal || strandedHighRoof ||
               (policy_.flyToRechargePoP && (maxMana <= 600u || policy_.overlordFlyKite) &&
                goalKind == GoalKind::rechargePoP)) &&
              tick >= lastGoalMoveTick + 16u) {
            if (auto takeoff = findOpenSkyTakeoffCell(session, 0u, wizPos, 14)) {
              (void)tryMove(0u, *takeoff);
              lastGoalMoveTick = tick;
            }
          }
          const bool inDungeonToDungeon = (maxMana < 500u && wizPos.z <= 2 && goalCell.z <= 3);
          const bool camelotRoofCritFlight =
              (maxMana > 600u && mapPopCount == 9u && !isOverlordArena &&
               goalKind == GoalKind::moveCell &&
               stagnantMoveTicks >= 36u && wizPos.z >= 7);
          const bool safeHeightForFlight =
              !r4IndoorCastleNoFly && !inDungeonToDungeon && !hasSolidCeilingAboveWiz &&
              ((wizPos.z <= 5) || portalGoal || strandedHighRoof || camelotRoofCritFlight ||
               overlordShortPoPHop || overlordClimbPoP ||
              (!fightingOverlordBoss &&
               ((goalKind != GoalKind::rechargePoP && goalCell.z >= wizPos.z + 2) ||
                (goalKind == GoalKind::rechargePoP && goalCell.z < wizPos.z + 4 &&
                 ((stagnantMoveTicks >= 96u && curMana >= 80u) ||
                  (policy_.flyToRechargePoP && policy_.enableStuckCellBlacklist &&
                   (maxMana <= 600u || policy_.overlordFlyKite) &&
                   stagnantMoveTicks >= 24u && curMana >= spellCost(84u)))))));
          bool mobilityUsed = false;
          const unsigned celticFlyReserve =
              (maxMana < 500u && !dungeonExitFlight)
                  ? ((openPortalWaiting || (portalGoal && std::abs(wizPos.z - goalCell.z) >= 4))
                         ? 60u
                         : 25u)
                  : 0u;
          if (!mobilityUsed && !isTutorial && !wiz.ai.flying && wiz.flag104 == 0u && spellLearned(84u) &&
              safeHeightForFlight &&
              !((policy_.strictBossHoardFloor ||
                 (policy_.enableSquadRallyBurst && !policy_.enableBossHoardBurst)) &&
                rechargingMana && maxMana > 600u && mapPopCount == 8u &&
                !keyCharacterSlots.empty() && wizPos.z >= 7 && curMana < 220u) &&
              !(dinasActiveAllyRescue && curMana < spellCost(84u) + 20u) &&
              curMana >= ((dungeonExitFlight || overlordShortPoPHop || camelotRoofCritFlight ||
                           (!optionalMoveTrap &&
                            (wizPos.z <= int(loaded.profile.waterLevel) || strandedHighRoof)))
                              ? (spellCost(84u) + celticFlyReserve)
                              : (portalGoal
                                     ? (spellCost(84u) + celticFlyReserve)
                                     : (goalKind == GoalKind::moveCell &&
                                                (optionalMoveTrap ||
                                                 wizPos.z > int(loaded.profile.waterLevel))
                                            ? 340u
                                            : (goalKind == GoalKind::rechargePoP
                                                   ? (spellCost(84u) +
                                                      ((overlordClimbPoP ||
                                                        policy_.flyToRechargePoP) &&
                                                               (policy_.overlordFlyKite ||
                                                                (policy_.enableStuckCellBlacklist &&
                                                                 maxMana <= 600u))
                                                           ? 0u
                                                           : 5u))
                                                   : (spellCost(84u) + 20u))))) &&
              (lastOrnithopterTick == 0u || tick >= lastOrnithopterTick + 120u)) {
            if (tryCast(84u, playerHandle(), std::nullopt)) {
              lastOrnithopterTick = tick;
              stagnantMoveTicks = 0u;
              if (maxMana > 600u && goalKind == GoalKind::rechargePoP)
                rechargePoPWalkTicks = 0u;
              mobilityUsed = true;
            }
          }
          const bool dinasStuckRechargeTeleport =
              (policy_.strictBossHoardFloor && isDinasEmrys && deadOverlordWizard &&
               balgurEncounter && goalKind == GoalKind::rechargePoP && !(wizPos == goalCell) &&
               stagnantMoveTicks >= 80u && curMana >= spellCost(55u) + 30u);
          if (!mobilityUsed && !isTutorial && !r4IndoorCastleNoFly && !inDungeonToDungeon &&
              !(dinasActiveAllyRescue && curMana < 120u) &&
              !(maxMana > 600u && !keyCharacterSlots.empty() && mapPopCount == 5u &&
                !hasFlat5PoPKnightEscort && goalKind == GoalKind::moveCell &&
                !portalGoal && wizPos.z > int(loaded.profile.waterLevel) &&
                stagnantMoveTicks < 96u) &&
              (goalKind != GoalKind::rechargePoP || wizPos.z <= int(loaded.profile.waterLevel) ||
               dinasStuckRechargeTeleport) &&
              stagnantMoveTicks >= (portalGoal ? 28u : 48u) &&
              curMana >= ((portalGoal || camelotRoofCritFlight || dinasStuckRechargeTeleport ||
                           (!optionalMoveTrap && wizPos.z <= int(loaded.profile.waterLevel)))
                              ? (spellCost(55u) + (maxMana < 500u ? 25u : 5u))
                              : 280u) &&
              tick >= lastTeleportTick + (portalGoal ? 64u : 180u)) {
            if (tryTeleportToward(goalCell)) {
              lastTeleportTick = tick;
              stagnantMoveTicks = 0u;
              mobilityUsed = true;
            }
          }
          if (!mobilityUsed &&
              ((!isOverlordArena && !overlordEncounter &&
                (popCliffRidgeStuck || lowerFloorOscillating ||
                 ((maxMana < 500u || maxMana > 600u || mapPopCount <= 2u ||
                   (policy_.enableStuckCellBlacklist && maxMana <= 600u) ||
                   (goalKind == GoalKind::moveCell && !exitGateBlocked)) &&
                  stagnantMoveTicks >= 24u && wiz.ai.motion == 0u))) ||
               (overlordEncounter && maxMana > 600u &&
                (wizPos.z <= 5 ||
                 (policy_.overlordFlyKite && stagnantMoveTicks >= 36u)) &&
                stagnantMoveTicks >= 24u && wiz.ai.motion == 0u)) &&
              tick >= lastUnstickTick + 24u) {
            // Waypoint unsticker when stuck on a cliff ridge (Greek R10 z=11 above z=7 PoP)
            // or pinned in a pit/corridor (Medieval R4/R9)!
            std::optional<cs::model::Cell> unstickWp;
            if (policy_.enableStuckCellBlacklist &&
                !(maxMana > 600u && hasPortalCollapseTrap && goalKind == GoalKind::portal)) {
              unstickWp = selectSafeUnstickWaypoint(
                  session, state_, policy_, wizPos, goalCell,
                  wiz.ai.flying != 0 || wiz.flag104 != 0u, lowerFloorOscillating,
                  popCliffRidgeStuck);
            } else {
              static constexpr int kDirs[8][2] = {
                  {0, -8}, {8, 0}, {0, 8}, {-8, 0}, {6, -6}, {6, 6}, {-6, 6}, {-6, -6}};
              const int scale = lowerFloorOscillating ? 3 : (popCliffRidgeStuck ? 2 : 1);
              const unsigned di = (tick / 24u) % 8u;
              int wx = ((wizPos.x + kDirs[di][0] * scale) % dims.x + dims.x) % dims.x;
              int wy = ((wizPos.y + kDirs[di][1] * scale) % dims.y + dims.y) % dims.y;
              if (maxMana > 600u && hasPortalCollapseTrap && goalKind == GoalKind::portal) {
                static constexpr int kR4PortalDirs[8][2] = {
                    {0, 5}, {-2, 5}, {-5, -1}, {-3, -1}, {3, 4}, {-4, 4}, {-8, -1}, {-2, 0}};
                const unsigned rdi = (tick / 24u) % 8u;
                wx = ((wizPos.x + kR4PortalDirs[rdi][0]) % dims.x + dims.x) % dims.x;
                wy = ((wizPos.y + kR4PortalDirs[rdi][1]) % dims.y + dims.y) % dims.y;
              }
              if (auto wp = findLegalStandNearCell(session, 0u, {wx, wy, wizPos.z}, 3,
                                                   wiz.ai.flying != 0 || wiz.flag104 != 0u);
                  wp && (wizPos.z >= 14 || wp->z >= wizPos.z - 1 ||
                         (wizPos.z > goalCell.z + 1 && wp->z >= goalCell.z - 1))) {
                unstickWp = *wp;
              }
            }
            if (unstickWp) {
              (void)tryMove(0u, *unstickWp);
              const std::uint32_t dwell =
                  lowerFloorOscillating
                      ? 96u
                      : ((policy_.enableStuckCellBlacklist &&
                          (maxMana <= 600u || policy_.overlordFlyKite))
                             ? 64u
                             : 0u);
              lastGoalMoveTick = tick + dwell;
              lastUnstickTick = tick + dwell;
            }
          }
        }
        if (goalKind == GoalKind::moveCell && goalEventId != 0u) {
          const bool isCrit =
              criticalEvents.count(goalEventId) > 0u || exitGateEvents.count(goalEventId) > 0u;
          bool isTerrainSwitch = false;
          bool isCritRangeChar = false;
          for (const auto &ev : events) {
            if (ev.id == goalEventId) {
              isTerrainSwitch = (ev.type == ScenarioEventType::trap && !ev.trap.trapSpell.has_value());
              isCritRangeChar = (isCrit && ev.conditions.rangeCharacter.has_value());
              break;
            }
          }
          const bool shortCritRangeCd =
              (isCritRangeChar &&
               (policy_.overlordFlyKite || policy_.enableGoalDagPlanner ||
                policy_.enableEscortTether));
          const bool portalBypassSwitch =
              ((maxMana > 600u || maxMana < 500u) && openPortalWaiting &&
               tick < portalBypassUntilTick && isTerrainSwitch);
          const std::uint32_t movingStallLimit =
              portalBypassSwitch ? 1400u : ((!isCrit && isTerrainSwitch) ? 900u : 320u);
          const std::uint32_t stagnantLimit = portalBypassSwitch ? 160u : 40u;
          const std::uint32_t stallWithStagnantLimit = portalBypassSwitch ? 400u : 160u;
          if (goalStallTicks >= movingStallLimit ||
              (stagnantMoveTicks >= stagnantLimit && goalStallTicks >= stallWithStagnantLimit)) {
            const bool sameFloor = (wizPos.z >= 4 && std::abs(wizPos.z - goalCell.z) <= 1);
            if (isCrit && sameFloor && !shortCritRangeCd)
              sameFloorStalledCritEvents.insert(goalEventId);
            if (isCrit && policy_.enableTerrainUnlockGraph) {
              bool staticOk = false;
              (void)findWalkablePath(session, 0u, wizPos, goalCell, 20000, &staticOk, true);
              if (!staticOk) {
                (void)augmentCriticalEventsForTerrainUnlock(
                    loaded.script, opts.difficulty, loaded.missionConfig.playerName,
                    session.runner(), criticalEvents, state_.dynamicTerrainUnlockEvents);
              }
            }
            triggerCooldownUntil[goalEventId] =
                tick + (shortCritRangeCd
                            ? 80u
                            : (isCrit ? (sameFloor ? 600u : 120u)
                                      : (portalBypassSwitch ? 120u
                                                            : (isTerrainSwitch ? 400u : 999999u))));
          }
        }
      }
    }

  }
  return true;
}

} // namespace mnm::completion_bot
