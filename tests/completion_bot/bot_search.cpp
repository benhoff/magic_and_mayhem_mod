#include "bot_search.hpp"

#include <algorithm>
#include <chrono>
#include <iostream>
#include <map>
#include <sstream>
#include <vector>

namespace mnm::completion_bot {

namespace {

struct ParsedTapeCmd {
  std::string op;
  unsigned execTick = 0u;
  int a0 = 0;
  int a1 = 0;
  int a2 = 0;
  int a3 = 0;
  int a4 = 0;
  int a5 = 0;
  int a6 = 0;
  int a7 = 0;
  int a8 = 0;
};

int resolveNativeSlotFromLogical(const cs::Continuation &c,
                                 int logicalSlot,
                                 bool directSlotIndices,
                                 std::optional<unsigned> &cachedDormantPrefix) {
  if (logicalSlot <= 0)
    return logicalSlot;
  if (!c.native.pe32PhaseSlots.empty()) {
    int fallbackDead = -1;
    for (unsigned s = 1u; s < c.native.pe32PhaseSlots.size(); ++s) {
      if (c.native.pe32PhaseSlots[s] == static_cast<unsigned>(logicalSlot)) {
        if (s < c.world.creatures.size() && isLiving(c.world.creatures[s]))
          return static_cast<int>(s);
        if (fallbackDead < 0)
          fallbackDead = static_cast<int>(s);
      }
    }
    if (fallbackDead >= 0)
      return fallbackDead;
  }
  if (directSlotIndices)
    return logicalSlot;
  if (!cachedDormantPrefix.has_value()) {
    unsigned prefix = 0u;
    for (unsigned s = 1u; s < c.world.creatures.size(); ++s) {
      const auto &r = c.world.creatures[s].ai;
      if (!r.active && r.health == 0u && !r.corpseA && !r.corpseB && !r.history && !r.recent) {
        ++prefix;
      } else {
        cachedDormantPrefix = prefix;
        break;
      }
    }
  }
  return static_cast<int>(cachedDormantPrefix.value_or(0u)) + logicalSlot;
}

std::string ifaceNameFromId(int id) {
  switch (id) {
  case 1: return "SPELL_SELECTED";
  case 2: return "SPELL_CAST";
  case 3: return "CREATURE_SELECTED";
  case 4: return "MOVEMENT_ORDER";
  case 5: return "FLYING_ORDER";
  case 6: return "ATTACK_ORDER";
  case 7: return "DRAG_SELECTION";
  case 8: return "ROOF_REMOVAL";
  case 9: return "MAP_ROTATED";
  default: return "";
  }
}

} // namespace

TapeReplayVerification verifyOracleTapeReplay(const BotMissionContext &ctx,
                                              const std::string &tapeScript,
                                              std::uint32_t maxTicks) {
  TapeReplayVerification out;
  constexpr unsigned kDelay = 2u;
  std::map<unsigned, std::vector<ParsedTapeCmd>> schedule;
  std::optional<std::uint32_t> initialReseed;

  std::istringstream iss(tapeScript);
  std::string line;
  while (std::getline(iss, line)) {
    if (line.empty() || line[0] == '#')
      continue;
    std::istringstream ls(line);
    ParsedTapeCmd cmd;
    unsigned rawTick = 0u;
    if (!(ls >> cmd.op >> rawTick))
      continue;
    if (cmd.op == "reseed") {
      std::uint32_t seedVal = 0u;
      if (ls >> seedVal)
        initialReseed = seedVal;
      continue;
    }
    if (cmd.op == "iface") {
      cmd.execTick = rawTick;
      ls >> cmd.a0 >> cmd.a1 >> cmd.a2;
    } else if (cmd.op == "move") {
      cmd.execTick = rawTick + kDelay;
      ls >> cmd.a0 >> cmd.a1 >> cmd.a2 >> cmd.a3;
    } else if (cmd.op == "attack") {
      cmd.execTick = rawTick + kDelay;
      ls >> cmd.a0 >> cmd.a1;
    } else if (cmd.op == "stop") {
      cmd.execTick = rawTick + kDelay;
      ls >> cmd.a0;
    } else if (cmd.op == "use_item") {
      cmd.execTick = rawTick + kDelay;
      ls >> cmd.a0 >> cmd.a1;
    } else if (cmd.op == "cast") {
      cmd.execTick = rawTick + kDelay;
      ls >> cmd.a0 >> cmd.a1 >> cmd.a2 >> cmd.a3 >> cmd.a4 >> cmd.a5 >> cmd.a6 >> cmd.a7 >> cmd.a8;
    } else {
      continue;
    }
    schedule[cmd.execTick].push_back(cmd);
  }

  auto session = ctx.createInitialSession();
  if (initialReseed)
    session.reseedSimulationRandom(*initialReseed);
  std::optional<unsigned> cachedDormantPrefix;

  for (std::uint32_t tick = 1u; tick <= maxTicks; ++tick) {
    out.ticks = tick;
    const unsigned simTick = ctx.baseTick + tick;

    if (session.pausedForDialogue()) {
      if (const auto dlg = session.pendingDialogue()) {
        if (!dlg->action.tutorialCommand.empty()) {
          session.recordTutorialCommand(dlg->action.tutorialCommand);
          std::optional<std::int32_t> spArg;
          std::optional<std::int32_t> crArg;
          for (const auto &ev : ctx.loaded.script.events) {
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
          (void)session.dispatchInterfaceCommand(dlg->action.tutorialCommand, spArg, crArg);
        }
        if (session.pausedForDialogue())
          (void)session.acknowledgeDialogueAndChain(dlg->eventId, false);
      }
    }

    if (const auto it = schedule.find(simTick); it != schedule.end()) {
      for (const auto &cmd : it->second) {
        const auto &c = session.continuation();
        try {
        if (cmd.op == "iface") {
          const std::string name = ifaceNameFromId(cmd.a0);
          if (!name.empty()) {
            const auto sp = cmd.a1 >= 0 ? std::optional<std::int32_t>(cmd.a1) : std::nullopt;
            const auto cr = cmd.a2 >= 0 ? std::optional<std::int32_t>(cmd.a2) : std::nullopt;
            if (sp)
              session.setSelectedTutorialSpell(*sp);
            if (cr)
              session.setSelectedCreatureType(*cr);
            (void)session.dispatchInterfaceCommand(name, sp, cr);
            ++out.commandsApplied;
          }
        } else if (cmd.op == "move") {
          const int ns = resolveNativeSlotFromLogical(c, cmd.a0, ctx.fromSav, cachedDormantPrefix);
          if (ns >= 0 && static_cast<unsigned>(ns) < c.world.creatures.size()) {
            game::CreatureIntent in;
            in.kind = game::CreatureOrderKind::move;
            in.actor = {static_cast<unsigned>(ns),
                        static_cast<unsigned>(ns) < c.generations.size()
                            ? c.generations[static_cast<unsigned>(ns)]
                            : 1u};
            in.position = {cmd.a1, cmd.a2, cmd.a3};
            session.command(in);
            ++out.commandsApplied;
          }
        } else if (cmd.op == "attack") {
          const int ns = resolveNativeSlotFromLogical(c, cmd.a0, ctx.fromSav, cachedDormantPrefix);
          const int ts = resolveNativeSlotFromLogical(c, cmd.a1, ctx.fromSav, cachedDormantPrefix);
          if (ns >= 0 && ts >= 0 &&
              static_cast<unsigned>(ns) < c.world.creatures.size() &&
              static_cast<unsigned>(ts) < c.world.creatures.size()) {
            game::CreatureIntent in;
            in.kind = game::CreatureOrderKind::attack;
            in.actor = {static_cast<unsigned>(ns),
                        static_cast<unsigned>(ns) < c.generations.size()
                            ? c.generations[static_cast<unsigned>(ns)]
                            : 1u};
            in.target = game::Handle{static_cast<unsigned>(ts),
                                     static_cast<unsigned>(ts) < c.generations.size()
                                         ? c.generations[static_cast<unsigned>(ts)]
                                         : 1u};
            session.command(in);
            ++out.commandsApplied;
          }
        } else if (cmd.op == "cast") {
          const int ns = resolveNativeSlotFromLogical(c, cmd.a1, ctx.fromSav, cachedDormantPrefix);
          if (ns >= 0 && static_cast<unsigned>(ns) < c.world.creatures.size()) {
            game::CreatureIntent in;
            in.kind = game::CreatureOrderKind::cast;
            in.actor = {static_cast<unsigned>(ns),
                        static_cast<unsigned>(ns) < c.generations.size()
                            ? c.generations[static_cast<unsigned>(ns)]
                            : 1u};
            in.spell = static_cast<unsigned>(cmd.a0);
            if (cmd.a2 >= 0) {
              const int ts = resolveNativeSlotFromLogical(c, cmd.a2, ctx.fromSav, cachedDormantPrefix);
              if (ts >= 0 && static_cast<unsigned>(ts) < c.world.creatures.size()) {
                in.target = game::Handle{static_cast<unsigned>(ts),
                                         static_cast<unsigned>(ts) < c.generations.size()
                                             ? c.generations[static_cast<unsigned>(ts)]
                                             : 1u};
              }
            }
            in.position = {cmd.a6, cmd.a7, cmd.a8};
            session.command(in);
            ++out.commandsApplied;
          }
        } else if (cmd.op == "use_item") {
          const int ns = resolveNativeSlotFromLogical(c, cmd.a0, ctx.fromSav, cachedDormantPrefix);
          if (ns >= 0 && static_cast<unsigned>(ns) < c.world.creatures.size()) {
            (void)session.activateInventoryArtifact(static_cast<unsigned>(ns),
                                                    static_cast<unsigned>(cmd.a1));
            ++out.commandsApplied;
          }
        } else if (cmd.op == "stop") {
          const int ns = resolveNativeSlotFromLogical(c, cmd.a0, ctx.fromSav, cachedDormantPrefix);
          if (ns >= 0 && static_cast<unsigned>(ns) < c.world.creatures.size()) {
            const game::Handle h{static_cast<unsigned>(ns),
                                 static_cast<unsigned>(ns) < c.generations.size()
                                     ? c.generations[static_cast<unsigned>(ns)]
                                     : 1u};
            (void)session.stopPlayerGroup({h});
            ++out.commandsApplied;
          }
        }
        } catch (const std::exception &ex) {
          std::ostringstream err;
          err << "Replay command failed at simTick=" << simTick << " op=" << cmd.op
              << " a0=" << cmd.a0 << " a1=" << cmd.a1 << " prefix="
              << (cachedDormantPrefix ? int(*cachedDormantPrefix) : -1) << ": " << ex.what();
          out.detail = err.str();
          return out;
        }
      }
    }

    (void)session.step();
    if (session.outcome() == enc::MissionOutcome::victory) {
      out.ok = true;
      out.victory = true;
      out.detail = "Replay verified VICTORY at tick " + std::to_string(tick);
      return out;
    }
    if (session.outcome() == enc::MissionOutcome::defeat) {
      out.detail = "Replay hit DEFEAT at tick " + std::to_string(tick) + ": " +
                   session.defeatReason();
      return out;
    }
  }
  out.detail = "Replay timed out at tick " + std::to_string(maxTicks);
  return out;
}

RegionRunResult runCompletionBotWithSearch(const fs::path &installRoot,
                                           const RegionSpec &spec,
                                           std::uint32_t maxTicks,
                                           bool verbose,
                                           std::optional<std::int32_t> difficultyOverride,
                                           const BotOracleOptions &oracleOpts) {
  const auto wallStart = std::chrono::steady_clock::now();
  auto elapsedMs = [&]() -> double {
    return std::chrono::duration<double, std::milli>(
               std::chrono::steady_clock::now() - wallStart)
        .count();
  };

  const BotMissionContext ctx =
      BotMissionContext::load(installRoot, spec, difficultyOverride, oracleOpts);
  const bool recordTape = !oracleOpts.dumpOracleScriptPath.empty();
  const auto arms = makeSearchArms(ctx.basePolicy);

  std::size_t branchesExplored = 1u;

  auto finalizeWinner = [&](const BotRunner &winner) -> RegionRunResult {
    if (recordTape) {
      winner.tape().writeToFile(oracleOpts.dumpOracleScriptPath);
      std::cout << "[TAPE] wrote " << winner.tape().commandCount() << " oracle commands to "
                << oracleOpts.dumpOracleScriptPath.string()
                << " (baseTick=" << ctx.baseTick << ", arm=" << winner.policy().armName << ")\n";
      if (oracleOpts.verifyTapeReplay && winner.isVictory()) {
        const auto vr = verifyOracleTapeReplay(ctx, winner.tape().render(), maxTicks);
        std::cout << "[TAPE-VERIFY] " << (vr.ok ? "PASS" : "FAIL") << " (" << vr.commandsApplied
                  << " cmds): " << vr.detail << "\n";
      }
    }
    return winner.buildResult(maxTicks, elapsedMs(), branchesExplored);
  };

  if (!oracleOpts.forceArmName.empty()) {
    const BotPolicy *picked = &arms[0];
    for (const auto &a : arms) {
      if (a.armName == oracleOpts.forceArmName) {
        picked = &a;
        break;
      }
    }
    auto runner = BotRunner::create(ctx, *picked, recordTape, verbose);
    (void)runner.stepUntil(maxTicks, maxTicks);
    return finalizeWinner(runner);
  }

  // Run one arm while capturing milestone-pinned + logarithmically spaced checkpoints.
  struct ArmTrace {
    BotRunner runner;
    std::vector<BotCheckpoint> checkpoints;
    std::int64_t peakScore = INT64_MIN;
    std::size_t armIndex = 0u;
    std::uint32_t lastProgressTick = 0u;
  };

  auto retainCheckpoint = [](std::vector<BotCheckpoint> &ckpts, BotCheckpoint cp) {
    if (!ckpts.empty() && ckpts.back().tick == cp.tick) {
      if (cp.milestonePinned && !ckpts.back().milestonePinned)
        ckpts.back() = std::move(cp);
      return;
    }
    ckpts.push_back(std::move(cp));
    constexpr std::size_t kMaxCkpts = 24u;
    if (ckpts.size() <= kMaxCkpts)
      return;
    // Prefer evicting the non-pinned interior checkpoint with the smallest gap to its neighbors,
    // preserving both early turning points and dense recent snapshots plus all milestones.
    std::size_t evictIdx = ckpts.size();
    std::uint32_t bestGap = UINT32_MAX;
    for (std::size_t i = 1u; i + 2u < ckpts.size(); ++i) {
      if (ckpts[i].milestonePinned)
        continue;
      const std::uint32_t gap = ckpts[i + 1u].tick - ckpts[i - 1u].tick;
      if (gap < bestGap) {
        bestGap = gap;
        evictIdx = i;
      }
    }
    if (evictIdx < ckpts.size()) {
      ckpts.erase(ckpts.begin() + static_cast<std::ptrdiff_t>(evictIdx));
    } else if (ckpts.size() > kMaxCkpts) {
      ckpts.erase(ckpts.begin() + 1);
    }
  };

  const std::uint32_t ckptStep = 500u;
  const bool captureCkpts =
      oracleOpts.enableSearch && oracleOpts.searchBudgetTicks > 0u && oracleOpts.searchBudgetMs > 0u;
  const std::uint64_t effectiveTickBudget =
      std::max<std::uint64_t>(oracleOpts.searchBudgetTicks,
                              static_cast<std::uint64_t>(maxTicks) * 12u);
  std::uint64_t searchTicksUsed = 0u;
  auto hasSearchBudget = [&](double wallDeadlineMs) -> bool {
    return searchTicksUsed < effectiveTickBudget &&
           (wallDeadlineMs <= 0.0 || elapsedMs() < wallDeadlineMs);
  };

  auto runArmWithCheckpoints = [&](BotRunner runner,
                                   std::size_t armIndex,
                                   std::uint32_t stopTick,
                                   bool saveCheckpoints,
                                   double budgetDeadlineMs,
                                   std::uint32_t stallPruneTicks,
                                   bool chargeTickBudget,
                                   double hardPhaseDeadlineMs = 0.0) -> ArmTrace {
    std::vector<BotCheckpoint> ckpts;
    std::int64_t peak = runner.evaluateScore();
    std::uint32_t lastProgressTick = runner.state().tick;
    std::size_t lastCrit = runner.completedCriticalCount();
    unsigned bestBossPct = runner.lowestBossHpPct();
    std::size_t lastVisited = runner.uniqueVisitedCells();
    std::size_t lastSavedCrit = lastCrit;
    unsigned lastSavedBossPct = bestBossPct;
    std::size_t lastSavedPortals = 0u;
    for (const auto &p : runner.session().portals()) {
      if (p.open)
        ++lastSavedPortals;
    }

    if (saveCheckpoints) {
      auto initCp = runner.captureCheckpoint();
      initCp.label = "start";
      retainCheckpoint(ckpts, std::move(initCp));
    }

    std::uint32_t nextCkpt = ((runner.state().tick / ckptStep) + 1u) * ckptStep;

    while (runner.state().tick < stopTick && !runner.isVictory() && !runner.isDefeat() &&
           !runner.hasError()) {
      const std::uint32_t startT = runner.state().tick;
      const std::uint32_t chunkEnd = std::min<std::uint32_t>(
          stopTick, saveCheckpoints ? nextCkpt : (startT + 250u));
      const bool alive = runner.stepUntil(chunkEnd, maxTicks);
      if (chargeTickBudget && runner.state().tick > startT)
        searchTicksUsed += static_cast<std::uint64_t>(runner.state().tick - startT);
      if (!alive)
        break;

      const std::int64_t sc = runner.evaluateScore();
      const std::size_t curCrit = runner.completedCriticalCount();
      const unsigned curBossPct = runner.lowestBossHpPct();
      const std::size_t curVisited = runner.uniqueVisitedCells();
      std::size_t curOpenPortals = 0u;
      for (const auto &p : runner.session().portals()) {
        if (p.open)
          ++curOpenPortals;
      }

      if (sc > peak + 1200) {
        peak = sc;
        lastProgressTick = runner.state().tick;
      } else if (sc > peak) {
        peak = sc;
      }
      if (curCrit > lastCrit) {
        lastCrit = curCrit;
        lastProgressTick = runner.state().tick;
      }
      if (curBossPct + 5u <= bestBossPct) {
        bestBossPct = curBossPct;
        lastProgressTick = runner.state().tick;
      }
      if (curVisited >= lastVisited + 15u) {
        lastVisited = curVisited;
        lastProgressTick = runner.state().tick;
      }
      if (maxTicks >= 26000u && runner.state().rechargingMana &&
          runner.policy().strictBossHoardFloor) {
        lastProgressTick = std::max(lastProgressTick, runner.state().tick);
      }

      const bool critMilestone = (curCrit > lastSavedCrit);
      const bool portalMilestone = (curOpenPortals > lastSavedPortals);
      const bool bossMilestone = (curBossPct + 20u <= lastSavedBossPct);
      const bool isMilestone = critMilestone || portalMilestone || bossMilestone;
      if (saveCheckpoints && (runner.state().tick >= nextCkpt || isMilestone)) {
        auto cp = runner.captureCheckpoint();
        cp.milestonePinned = isMilestone;
        if (portalMilestone)
          cp.label = "portal";
        else if (critMilestone)
          cp.label = "crit";
        else if (bossMilestone)
          cp.label = "boss";
        else
          cp.label = "tick";
        retainCheckpoint(ckpts, std::move(cp));
        if (critMilestone)
          lastSavedCrit = curCrit;
        if (portalMilestone)
          lastSavedPortals = curOpenPortals;
        if (bossMilestone)
          lastSavedBossPct = curBossPct;
        if (runner.state().tick >= nextCkpt)
          nextCkpt = runner.state().tick + ckptStep;
      }

      // Never stall-prune while a timed mission event (e.g. Medieval R12 Morgause at t=5800
      // or Medieval R13 Valerin at t=8000) or an unspawned critical boss is still pending!
      bool waitingForScriptSpawn = false;
      if (stallPruneTicks > 0u && runner.state().tick >= 4000u) {
        for (const auto &ev : ctx.loaded.script.events) {
          if (!ev.valid || !isDifficultyAllowed(ev, ctx.opts.difficulty) ||
              runner.session().runner().isCompleted(ev.id))
            continue;
          if (ev.timeElapsed &&
              runner.state().tick < static_cast<std::uint32_t>(*ev.timeElapsed) + 2000u) {
            waitingForScriptSpawn = true;
            break;
          }
          if (runner.state().criticalEvents.count(ev.id) > 0u &&
              ev.conditions.dependentCharacter && !ev.conditions.dependentCharacter->empty() &&
              !runner.session().findActor(*ev.conditions.dependentCharacter)) {
            waitingForScriptSpawn = true;
            break;
          }
        }
      }
      const std::uint32_t effectiveStallPrune =
          (stallPruneTicks > 0u)
              ? std::max<std::uint32_t>(stallPruneTicks,
                                        runner.policy().maxRechargeTicks + 600u)
              : 0u;
      const bool hardRechargeStall =
          (armIndex == 0u && maxTicks <= 18000u && runner.state().rechargingMana &&
           runner.state().tick >= lastProgressTick + 5500u);
      if (effectiveStallPrune > 0u && !waitingForScriptSpawn &&
          runner.session().portals().empty() &&
          (!runner.state().rechargingMana || hardRechargeStall) &&
          runner.state().tick >= lastProgressTick + effectiveStallPrune &&
          runner.state().tick >= 4000u) {
        break;
      }
      const double extendedDeadlineMs = std::min(
          hardPhaseDeadlineMs,
          budgetDeadlineMs +
              ((runner.policy().strictBossHoardFloor && maxTicks >= 26000u) ? 75000.0 : 60000.0));
      const double activeDeadlineMs =
          (hardPhaseDeadlineMs > budgetDeadlineMs &&
           (curOpenPortals > 0u || bestBossPct < 35u ||
            (runner.policy().strictBossHoardFloor &&
             ((maxTicks >= 26000u && runner.state().rechargingMana) ||
              (runner.state().tick >= 12000u && bestBossPct < 65u)))))
              ? extendedDeadlineMs
              : budgetDeadlineMs;
      if (chargeTickBudget && !hasSearchBudget(activeDeadlineMs))
        break;
    }
    return ArmTrace{std::move(runner), std::move(ckpts), peak, armIndex, lastProgressTick};
  };

  RegionRunResult bestResult;
  std::int64_t bestOverallScore = INT64_MIN;
  std::optional<mnm::test_oracle::OracleTapeRecorder> bestTape;
  auto recordBest = [&](const ArmTrace &tr) {
    if (tr.peakScore > bestOverallScore || bestResult.regionName.empty()) {
      bestOverallScore = tr.peakScore;
      bestResult = tr.runner.buildResult(maxTicks, elapsedMs(), branchesExplored);
      if (recordTape)
        bestTape = tr.runner.tape();
    }
  };

  // Optional Hint-Arm Fast-Path (--hint-arm): try last known winning arm first
  // without altering Arm 0 purity when no hint is provided.
  std::size_t skippedHintArmIdx = arms.size();
  std::vector<ArmTrace> phase1Traces;
  if (!oracleOpts.hintArmName.empty()) {
    std::string targetHint = oracleOpts.hintArmName;
    if (const auto arrowPos = targetHint.find("->"); arrowPos != std::string::npos)
      targetHint = targetHint.substr(0u, arrowPos);
    for (std::size_t ai = 0u; ai < arms.size(); ++ai) {
      if (arms[ai].armName == targetHint) {
        skippedHintArmIdx = ai;
        auto hintTrace = runArmWithCheckpoints(
            BotRunner::create(ctx, arms[ai], recordTape, verbose),
            ai,
            maxTicks,
            captureCkpts,
            /*budgetDeadlineMs=*/0.0,
            /*stallPruneTicks=*/0u,
            /*chargeTickBudget=*/false);
        if (hintTrace.runner.isVictory() || !captureCkpts)
          return finalizeWinner(hintTrace.runner);
        recordBest(hintTrace);
        if (hintTrace.runner.state().tick >= 600u)
          phase1Traces.push_back(std::move(hintTrace));
        break;
      }
    }
  }

  // Phase 0: Proven Baseline (Arm 0) — zero overhead on already-passing maps, with a
  // generous 5500-tick stagnation cap when search is enabled so hopelessly stalled Arm 0
  // traces don't burn 180s before Phase 1b specialist arms can run.
  std::optional<ArmTrace> baseTraceOpt;
  if (skippedHintArmIdx != 0u) {
    if (skippedHintArmIdx < arms.size())
      ++branchesExplored;
    auto baseTrace = runArmWithCheckpoints(
        BotRunner::create(ctx, arms[0], recordTape, verbose),
        0u,
        maxTicks,
        captureCkpts,
        /*budgetDeadlineMs=*/0.0,
        /*stallPruneTicks=*/(captureCkpts && arms.size() > 1u && maxTicks <= 18000u) ? 6000u : 0u,
        /*chargeTickBudget=*/false);
    if (baseTrace.runner.isVictory() || !captureCkpts || arms.size() <= 1u)
      return finalizeWinner(baseTrace.runner);
    recordBest(baseTrace);
    baseTraceOpt.emplace(std::move(baseTrace));
  } else if (!captureCkpts || arms.size() <= 1u) {
    bestResult.branchesExplored = branchesExplored;
    bestResult.wallMs = elapsedMs();
    return bestResult;
  }

  const double searchStartMs = elapsedMs();
  const double totalBudgetMs = static_cast<double>(oracleOpts.searchBudgetMs);
  // Keep total wall-clock (Phase 0 + search) safely within budget + 120s (well below the
  // 420s subprocess timeout) while giving rank-0 specialist arms enough time under 16-way load.
  const double searchDeadlineMs =
      std::min(searchStartMs + totalBudgetMs, totalBudgetMs + 120000.0);

  // Failure-Category-Guided Arm Ordering: prioritize specialist arms matching Arm 0's
  // observed FailureCategory so high-leverage arms (7..10) never starve behind early indices!
  auto buildGuidedArmOrder = [&](FailureCategory cat) -> std::vector<std::size_t> {
    std::vector<std::size_t> order;
    order.reserve(arms.size());
    for (std::size_t ai = 0u; ai < arms.size(); ++ai)
      order.push_back(ai);
    auto armPriority = [&](std::size_t ai) -> int {
      if (ai == 0u)
        return 100; // Arm 0 is kept last in non-parent switching unless explicitly needed
      const auto &p = arms[ai];
      switch (cat) {
      case FailureCategory::BossRegenStall:
        if (maxTicks <= 18000u && p.enableSquadRallyBurst && !p.enableBossHoardBurst) return 0;
        if (p.strictBossHoardFloor) return 1;
        if (p.enableSquadRallyBurst && !p.enableBossHoardBurst) return 2;
        if (p.enableBossHoardBurst && p.enablePlayguideControlSpells && !p.strictBossHoardFloor &&
            !p.enablePreAggroStaging) return 3;
        if (p.enableBossHoardBurst && p.enablePlayguideControlSpells) return 4;
        if (p.overlordFlyKite) return 5;
        if (p.popSniperClearHarasser) return 6;
        return 10 + int(ai);
      case FailureCategory::EscortDied:
        if (p.strictBossHoardFloor) return 0;
        if (p.enableEscortTether) return 1;
        if (p.prioritizeEscortHealing && p.enablePreAggroStaging) return 2;
        if (p.prioritizeEscortHealing) return 3;
        if (p.enableBossHoardBurst) return 4;
        return 10 + int(ai);
      case FailureCategory::NavStuck:
      case FailureCategory::PortalUnreachable:
        if (p.strictBossHoardFloor) return 0;
        if (p.enableGoalDagPlanner && p.enableStuckCellBlacklist) return 1;
        if (p.overlordFlyKite) return 2;
        if (p.enablePreAggroStaging && p.enableGoalDagPlanner) return 3;
        if (p.enableTerrainUnlockGraph && p.prioritizeSwitchesOverCombat) return 4;
        if (p.enableStuckCellBlacklist) return 5;
        return 10 + int(ai);
      case FailureCategory::WizardDied:
        if (p.strictBossHoardFloor) return 0;
        if (p.overlordFlyKite) return 1;
        if (p.enableSquadRallyBurst && !p.enableBossHoardBurst) return 2;
        if (p.enablePreAggroStaging && p.enableTacticalArtifacts) return 3;
        if (p.enableBossHoardBurst && p.enablePlayguideControlSpells) return 4;
        if (p.preferFarthestSafePoP) return 5;
        return 10 + int(ai);
      case FailureCategory::ManaStarved:
        if (p.strictBossHoardFloor) return 0;
        if (p.enableBossHoardBurst) return 1;
        if (p.popSniperClearHarasser) return 2;
        if (p.preferFarthestSafePoP) return 3;
        return 10 + int(ai);
      default:
        return int(ai);
      }
    };
    std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
      return armPriority(a) < armPriority(b);
    });
    return order;
  };
  const auto guidedOrder = buildGuidedArmOrder(bestResult.failureCategory);

  // Select up to 3 distinct branch points from a failed/stalled trace:
  //   1) Near lookback (-350..-700t) for acute tactical recovery
  //   2) Mid lookback (-1500..-2200t) for escort/mana trajectory recovery
  //   3) Latest milestone/peak checkpoint (or -3200t) for phase policy switching
  auto pickBranchCheckpoints = [&](const ArmTrace &trace) -> std::vector<const BotCheckpoint *> {
    std::vector<const BotCheckpoint *> picked;
    if (trace.checkpoints.empty())
      return picked;
    const std::uint32_t endTick = trace.runner.state().tick;
    auto addUnique = [&](const BotCheckpoint *cp) {
      if (!cp)
        return;
      for (const auto *existing : picked) {
        if (existing->tick == cp->tick ||
            (existing->tick > cp->tick ? existing->tick - cp->tick : cp->tick - existing->tick) <
                300u) {
          return;
        }
      }
      picked.push_back(cp);
    };
    auto findBeforeOffset = [&](std::uint32_t offset) -> const BotCheckpoint * {
      if (endTick <= offset)
        return nullptr;
      const std::uint32_t target = endTick - offset;
      const BotCheckpoint *best = nullptr;
      for (const auto &ck : trace.checkpoints) {
        if (ck.tick <= target)
          best = &ck;
      }
      return best;
    };

    if (trace.runner.isDefeat()) {
      addUnique(findBeforeOffset(350u));
      if (oracleOpts.enableMilestoneBeam)
        addUnique(findBeforeOffset(1500u));
    } else {
      // Stalled / timed-out trace: branch from latest milestone or peak before stall
      const BotCheckpoint *lastMilestone = nullptr;
      const BotCheckpoint *peakCkpt = &trace.checkpoints.front();
      for (const auto &ck : trace.checkpoints) {
        if (ck.milestonePinned && ck.tick + 250u <= endTick)
          lastMilestone = &ck;
        if (ck.score > peakCkpt->score + 1000 && ck.tick + 250u <= endTick)
          peakCkpt = &ck;
      }
      addUnique(lastMilestone);
      addUnique(peakCkpt);
      if (oracleOpts.enableMilestoneBeam && trace.lastProgressTick > 400u)
        addUnique(findBeforeOffset(endTick > trace.lastProgressTick + 300u
                                       ? (endTick - trace.lastProgressTick)
                                       : 1500u));
    }
    if (oracleOpts.enableMilestoneBeam)
      addUnique(findBeforeOffset(3000u));
    if (picked.empty())
      picked.push_back(&trace.checkpoints.front());
    return picked;
  };

  // Milestone-Switched Beam Backtracking: tries multi-offset + milestone checkpoints
  // and allows switching to ANY orthogonal arm (including Arm 0 from non-Arm-0 parents),
  // capped to the top `maxArmsPerCkpt` guided arms per checkpoint so low-priority legacy
  // arms never starve Phase 1b / Phase 2 under 16-way parallel contention.
  auto tryMilestoneBeamBacktrack = [&](const ArmTrace &parentTrace,
                                       int maxDepth,
                                       double phaseDeadlineMs,
                                       std::size_t maxArmsPerCkpt = 4u) -> std::optional<BotRunner> {
    const auto branchCks = pickBranchCheckpoints(parentTrace);
    const std::uint32_t refTick = parentTrace.runner.state().tick;
    const bool parentDefeat = parentTrace.runner.isDefeat();
    const double effDeadline = std::min(searchDeadlineMs, phaseDeadlineMs);

    for (const BotCheckpoint *ck : branchCks) {
      if (!hasSearchBudget(effDeadline))
        break;
      const std::uint32_t horizon =
          parentDefeat ? std::min<std::uint32_t>(maxTicks, refTick + 2400u)
                       : std::min<std::uint32_t>(maxTicks, ck->tick + 4000u);
      std::optional<ArmTrace> bestBranch;
      std::int64_t bestBranchRank = INT64_MIN;

      std::size_t triedAtCkpt = 0u;
      for (std::size_t ai : guidedOrder) {
        if (!hasSearchBudget(effDeadline) || triedAtCkpt >= maxArmsPerCkpt)
          break;
        if (ai == parentTrace.armIndex)
          continue; // Don't re-run the identical policy from the same checkpoint
        ++triedAtCkpt;
        ++branchesExplored;
        auto br = runArmWithCheckpoints(
            BotRunner::fromCheckpoint(ctx, *ck, arms[ai], /*verbose=*/false),
            ai,
            horizon,
            /*saveCheckpoints=*/true,
            effDeadline,
            /*stallPruneTicks=*/1800u,
            /*chargeTickBudget=*/true,
            searchDeadlineMs);
        if (br.runner.isVictory())
          return std::move(br.runner);
        recordBest(br);

        const bool survivedPastFail =
            parentDefeat
                ? ((!br.runner.isDefeat() &&
                    br.runner.state().tick >= std::min(maxTicks, refTick + 300u)) ||
                   (br.runner.isDefeat() && br.runner.state().tick > refTick + 600u))
                : (br.runner.completedCriticalCount() > ck->criticalDone ||
                   br.peakScore > ck->score + 4000 ||
                   br.runner.lowestBossHpPct() + 10u <= ck->bossMinHpPct);

        const std::int64_t rankScore =
            br.peakScore + (survivedPastFail ? 250000 : 0) +
            static_cast<std::int64_t>(br.runner.completedCriticalCount()) * 30000 +
            static_cast<std::int64_t>(br.runner.state().tick) * 4;
        if (survivedPastFail && rankScore > bestBranchRank) {
          bestBranchRank = rankScore;
          bestBranch.emplace(std::move(br));
        }
      }

      if (!bestBranch || !hasSearchBudget(effDeadline))
        continue;

      // Extend the winning beam branch to maxTicks; if it fails later and maxDepth > 1,
      // recursively perform a second milestone policy switch!
      if (!bestBranch->runner.isDefeat() && bestBranch->runner.state().tick < maxTicks) {
        auto extended = runArmWithCheckpoints(
            std::move(bestBranch->runner),
            bestBranch->armIndex,
            maxTicks,
            /*saveCheckpoints=*/true,
            effDeadline,
            /*stallPruneTicks=*/2400u,
            /*chargeTickBudget=*/true,
            searchDeadlineMs);
        if (extended.runner.isVictory())
          return std::move(extended.runner);
        recordBest(extended);
        if (maxDepth > 1 && hasSearchBudget(effDeadline) &&
            !extended.checkpoints.empty()) {
          // Single-level deeper switch from extended trace's latest near/milestone point
          const auto subCks = pickBranchCheckpoints(extended);
          if (!subCks.empty()) {
            const BotCheckpoint *subCk = subCks.front();
            std::size_t triedSub = 0u;
            for (std::size_t ai : guidedOrder) {
              if (!hasSearchBudget(effDeadline) || triedSub >= maxArmsPerCkpt)
                break;
              if (ai == extended.armIndex)
                continue;
              ++triedSub;
              ++branchesExplored;
              auto br2 = runArmWithCheckpoints(
                  BotRunner::fromCheckpoint(ctx, *subCk, arms[ai], /*verbose=*/false),
                  ai,
                  maxTicks,
                  /*saveCheckpoints=*/false,
                  effDeadline,
                  /*stallPruneTicks=*/2200u,
                  /*chargeTickBudget=*/true);
              if (br2.runner.isVictory())
                return std::move(br2.runner);
              recordBest(br2);
            }
          }
        }
      }
    }
    return std::nullopt;
  };

  // Phase 1-Sprint (Top-2 Guided Specialist Arms from t=0):
  // Most non-baseline victories (Greek_R10/R12, Celtic_R8, Medieval_R4/R9/R12) clear in
  // 640-12800 ticks from t=0 on rank 0/1; trying them BEFORE Arm 0 backtracking avoids
  // burning 10-25 backtrack branches (~120-200s under 16-way contention) first!
  const double remainingSearchMs = std::max(0.0, searchDeadlineMs - searchStartMs);
  const double phase1bDeadlineMs = searchStartMs + remainingSearchMs * 0.82;
  std::vector<bool> triedFromZero(arms.size(), false);
  triedFromZero[0u] = true;
  if (skippedHintArmIdx < arms.size())
    triedFromZero[skippedHintArmIdx] = true;

  auto runSpecialistFromZero = [&](std::size_t ai,
                                   double sliceMs,
                                   double phaseCapMs,
                                   std::uint32_t stallTicks) -> std::optional<BotRunner> {
    triedFromZero[ai] = true;
    ++branchesExplored;
    const double armDeadlineMs = std::min(phaseCapMs, elapsedMs() + sliceMs);
    auto trace = runArmWithCheckpoints(
        BotRunner::create(ctx, arms[ai], recordTape, /*verbose=*/false),
        ai,
        maxTicks,
        /*saveCheckpoints=*/true,
        armDeadlineMs,
        /*stallPruneTicks=*/stallTicks,
        /*chargeTickBudget=*/true,
        searchDeadlineMs);
    if (trace.runner.isVictory())
      return std::move(trace.runner);
    recordBest(trace);
    if (trace.runner.state().tick >= 600u && !trace.checkpoints.empty())
      phase1Traces.push_back(std::move(trace));
    return std::nullopt;
  };

  {
    const double sprintDeadlineMs = searchStartMs + remainingSearchMs * 0.45;
    std::size_t sprintCount = 0u;
    for (std::size_t ai : guidedOrder) {
      if (sprintCount >= 2u || !hasSearchBudget(sprintDeadlineMs))
        break;
      if (triedFromZero[ai])
        continue;
      const double sliceMs =
          (arms[ai].strictBossHoardFloor && maxTicks >= 26000u)
              ? std::max(105000.0, remainingSearchMs * 0.40)
              : std::max(arms[ai].strictBossHoardFloor ? 75000.0 : 55000.0,
                         remainingSearchMs * 0.25);
      const std::uint32_t stallTicks = arms[ai].strictBossHoardFloor ? 4500u : 2800u;
      ++sprintCount;
      if (auto won = runSpecialistFromZero(ai, sliceMs, sprintDeadlineMs, stallTicks))
        return finalizeWinner(*won);
    }
  }

  // Phase 1a (Focused Arm 0 Milestone-Beam Backtrack — top-4 guided arms per checkpoint,
  // capped at 20% of remaining budget so Phase 1b / Phase 2 always run cleanly).
  if (baseTraceOpt && hasSearchBudget(phase1bDeadlineMs)) {
    const double phase1aCapMs =
        std::min(phase1bDeadlineMs, elapsedMs() + std::max(30000.0, remainingSearchMs * 0.20));
    if (auto won = tryMilestoneBeamBacktrack(*baseTraceOpt, /*maxDepth=*/1, phase1aCapMs,
                                             /*maxArmsPerCkpt=*/4u))
      return finalizeWinner(*won);
  }

  // Phase 1b (Remaining Failure-Category-Guided Diverse-Arm Sweep from t=0):
  const std::size_t remainingArms =
      static_cast<std::size_t>(std::count(triedFromZero.begin(), triedFromZero.end(), false));
  const double phase1bRemainingMs = std::max(0.0, phase1bDeadlineMs - elapsedMs());
  const double basePerArmSliceMs = std::max(
      35000.0,
      phase1bRemainingMs / static_cast<double>(std::max<std::size_t>(1u, std::min<std::size_t>(remainingArms, 4u))));
  for (std::size_t ai : guidedOrder) {
    if (triedFromZero[ai])
      continue;
    if (!hasSearchBudget(phase1bDeadlineMs))
      break;
    const std::uint32_t armStallPrune = arms[ai].strictBossHoardFloor ? 4500u : 2600u;
    if (auto won = runSpecialistFromZero(ai, basePerArmSliceMs, phase1bDeadlineMs, armStallPrune))
      return finalizeWinner(*won);
  }

  // Phase 2 (Milestone-Switched Beam Backtracking on top-ranked Phase 1b traces — remaining budget):
  std::vector<std::size_t> traceOrder(phase1Traces.size());
  for (std::size_t i = 0u; i < traceOrder.size(); ++i)
    traceOrder[i] = i;
  std::sort(traceOrder.begin(), traceOrder.end(), [&](std::size_t a, std::size_t b) {
    const std::size_t ca = phase1Traces[a].runner.completedCriticalCount();
    const std::size_t cb = phase1Traces[b].runner.completedCriticalCount();
    if (ca != cb)
      return ca > cb;
    return phase1Traces[a].peakScore > phase1Traces[b].peakScore;
  });

  std::size_t exploredParents = 0u;
  for (std::size_t idx : traceOrder) {
    if (!hasSearchBudget(searchDeadlineMs) || exploredParents >= 3u)
      break;
    ++exploredParents;
    if (auto won = tryMilestoneBeamBacktrack(phase1Traces[idx], /*maxDepth=*/1, searchDeadlineMs,
                                             /*maxArmsPerCkpt=*/5u))
      return finalizeWinner(*won);
  }

  if (recordTape && bestTape) {
    bestTape->writeToFile(oracleOpts.dumpOracleScriptPath);
    std::cout << "[TAPE] wrote " << bestTape->commandCount() << " oracle commands to "
              << oracleOpts.dumpOracleScriptPath.string()
              << " (baseTick=" << ctx.baseTick << ", bestArm=" << bestResult.winningArm << ")\n";
  }
  bestResult.branchesExplored = branchesExplored;
  bestResult.wallMs = elapsedMs();
  return bestResult;
}

} // namespace mnm::completion_bot
