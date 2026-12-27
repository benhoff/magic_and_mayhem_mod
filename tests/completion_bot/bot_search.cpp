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

  // Run one arm while capturing periodic in-memory checkpoints (for defeat backtracking).
  struct ArmTrace {
    BotRunner runner;
    std::vector<BotCheckpoint> checkpoints;
    std::int64_t peakScore = INT64_MIN;
  };

  const std::uint32_t ckptStep = 500u;
  const bool captureCkpts =
      oracleOpts.enableSearch && oracleOpts.searchBudgetTicks > 0u && oracleOpts.searchBudgetMs > 0u;
  std::uint64_t searchTicksUsed = 0u;
  auto hasSearchBudget = [&](double wallDeadlineMs) -> bool {
    return searchTicksUsed < oracleOpts.searchBudgetTicks &&
           (wallDeadlineMs <= 0.0 || elapsedMs() < wallDeadlineMs);
  };

  auto runArmWithCheckpoints = [&](BotRunner runner,
                                   std::uint32_t stopTick,
                                   bool saveCheckpoints,
                                   double budgetDeadlineMs,
                                   std::uint32_t stallPruneTicks,
                                   bool chargeTickBudget) -> ArmTrace {
    std::vector<BotCheckpoint> ckpts;
    std::int64_t peak = runner.evaluateScore();
    std::uint32_t lastProgressTick = runner.state().tick;
    std::size_t lastCrit = runner.completedCriticalCount();
    if (saveCheckpoints)
      ckpts.push_back(runner.captureCheckpoint());

    std::uint32_t nextCkpt =
        ((runner.state().tick / ckptStep) + 1u) * ckptStep;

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
      if (sc > peak + 1500) {
        peak = sc;
        lastProgressTick = runner.state().tick;
      } else if (sc > peak) {
        peak = sc;
      }
      const std::size_t curCrit = runner.completedCriticalCount();
      if (curCrit > lastCrit) {
        lastCrit = curCrit;
        lastProgressTick = runner.state().tick;
      }
      if (saveCheckpoints &&
          (runner.state().tick >= nextCkpt || curCrit > (ckpts.empty() ? 0u : ckpts.back().criticalDone))) {
        ckpts.push_back(runner.captureCheckpoint());
        if (ckpts.size() > 16u)
          ckpts.erase(ckpts.begin() + 2);
        nextCkpt = runner.state().tick + ckptStep;
      }
      if (stallPruneTicks > 0u && runner.session().portals().empty() &&
          runner.state().tick >= lastProgressTick + stallPruneTicks &&
          runner.state().tick >= 5000u) {
        break;
      }
      if (chargeTickBudget && !hasSearchBudget(budgetDeadlineMs))
        break;
    }
    return ArmTrace{std::move(runner), std::move(ckpts), peak};
  };

  // Phase 0: Proven Baseline (Arm 0) — zero overhead on already-passing maps!
  auto baseTrace = runArmWithCheckpoints(
      BotRunner::create(ctx, arms[0], recordTape, verbose),
      maxTicks,
      captureCkpts,
      /*budgetDeadlineMs=*/0.0,
      /*stallPruneTicks=*/0u,
      /*chargeTickBudget=*/false);

  if (baseTrace.runner.isVictory() || !captureCkpts || arms.size() <= 1u)
    return finalizeWinner(baseTrace.runner);

  RegionRunResult bestResult = baseTrace.runner.buildResult(maxTicks, elapsedMs(), branchesExplored);
  std::int64_t bestOverallScore = baseTrace.peakScore;
  std::optional<mnm::test_oracle::OracleTapeRecorder> bestTape;
  if (recordTape)
    bestTape = baseTrace.runner.tape();

  const double searchStartMs = elapsedMs();
  const double searchDeadlineMs = searchStartMs + static_cast<double>(oracleOpts.searchBudgetMs);

  // Deterministic Checkpoint-and-Branch helper: backtrack from a failed trace's checkpoint
  // prior to T_fail, branch across orthogonal arms, and extend the best surviving rollout.
  auto tryDefeatBacktrack = [&](const ArmTrace &failedTrace,
                                int maxDepth) -> std::optional<BotRunner> {
    std::vector<BotCheckpoint> curCkpts = failedTrace.checkpoints;
    std::uint32_t failTick = failedTrace.runner.state().tick;

    for (int depth = 0; depth < maxDepth && hasSearchBudget(searchDeadlineMs); ++depth) {
      if (curCkpts.empty())
        break;

      const BotCheckpoint *nearCkpt = nullptr;
      for (auto it = curCkpts.rbegin(); it != curCkpts.rend(); ++it) {
        if (it->tick + 250u <= failTick) {
          nearCkpt = &(*it);
          break;
        }
      }
      if (!nearCkpt)
        nearCkpt = &curCkpts.front();

      const std::uint32_t horizon = std::min<std::uint32_t>(maxTicks, failTick + 2000u);
      std::optional<ArmTrace> bestBranch;
      std::int64_t bestBranchScore = INT64_MIN;

      for (std::size_t ai = 1u; ai < arms.size() && hasSearchBudget(searchDeadlineMs); ++ai) {
        ++branchesExplored;
        auto br = runArmWithCheckpoints(
            BotRunner::fromCheckpoint(ctx, *nearCkpt, arms[ai], /*verbose=*/false),
            horizon,
            /*saveCheckpoints=*/true,
            searchDeadlineMs,
            /*stallPruneTicks=*/3200u,
            /*chargeTickBudget=*/true);
        if (br.runner.isVictory())
          return std::move(br.runner);

        const bool survivedPastFail =
            (!br.runner.isDefeat() && br.runner.state().tick >= std::min(maxTicks, failTick + 300u)) ||
            (br.runner.isDefeat() && br.runner.state().tick > failTick + 600u);
        const std::int64_t rankScore =
            br.runner.evaluateScore() + (survivedPastFail ? 250000 : 0) +
            static_cast<std::int64_t>(br.runner.state().tick) * 4;
        if (br.peakScore > bestOverallScore) {
          bestOverallScore = br.peakScore;
          bestResult = br.runner.buildResult(maxTicks, elapsedMs(), branchesExplored);
          if (recordTape)
            bestTape = br.runner.tape();
        }
        if (survivedPastFail && rankScore > bestBranchScore) {
          bestBranchScore = rankScore;
          bestBranch.emplace(std::move(br));
        }
      }

      if (!bestBranch)
        break;

      if (!bestBranch->runner.isDefeat() && bestBranch->runner.state().tick < maxTicks &&
          hasSearchBudget(searchDeadlineMs)) {
        auto extended = runArmWithCheckpoints(
            std::move(bestBranch->runner),
            maxTicks,
            /*saveCheckpoints=*/true,
            searchDeadlineMs,
            /*stallPruneTicks=*/4000u,
            /*chargeTickBudget=*/true);
        if (extended.runner.isVictory())
          return std::move(extended.runner);
        if (extended.peakScore > bestOverallScore) {
          bestOverallScore = extended.peakScore;
          bestResult = extended.runner.buildResult(maxTicks, elapsedMs(), branchesExplored);
          if (recordTape)
            bestTape = extended.runner.tape();
        }
        if (!extended.runner.isDefeat())
          break;
        failTick = extended.runner.state().tick;
        curCkpts = std::move(extended.checkpoints);
      } else if (bestBranch->runner.isDefeat()) {
        failTick = bestBranch->runner.state().tick;
        curCkpts = std::move(bestBranch->checkpoints);
      } else {
        break;
      }
    }
    return std::nullopt;
  };

  // Phase 1 (Deterministic clean diverse-arm sweep from t=0):
  // Guarantees every era-tuned tactical arm gets a full deterministic rollout
  // (up to `maxTicks`, pruned early after 4000 stagnant ticks) regardless of CPU load!
  std::vector<ArmTrace> phase1Traces;
  for (std::size_t ai = 1u; ai < arms.size() && hasSearchBudget(searchDeadlineMs); ++ai) {
    ++branchesExplored;
    auto trace = runArmWithCheckpoints(
        BotRunner::create(ctx, arms[ai], recordTape, /*verbose=*/false),
        maxTicks,
        /*saveCheckpoints=*/true,
        searchDeadlineMs,
        /*stallPruneTicks=*/4000u,
        /*chargeTickBudget=*/true);
    if (trace.runner.isVictory())
      return finalizeWinner(trace.runner);
    if (trace.peakScore > bestOverallScore) {
      bestOverallScore = trace.peakScore;
      bestResult = trace.runner.buildResult(maxTicks, elapsedMs(), branchesExplored);
      if (recordTape)
        bestTape = trace.runner.tape();
    }
    if (trace.runner.isDefeat() && trace.runner.state().tick >= 800u)
      phase1Traces.push_back(std::move(trace));
  }

  // Phase 2 (Checkpoint-and-Branch Defeat/Stall Backtracking):
  // Backtrack from Arm 0's defeat/stall checkpoint AND from the best-scoring Phase 1 defeats!
  if (baseTrace.runner.isDefeat() && hasSearchBudget(searchDeadlineMs)) {
    if (auto won = tryDefeatBacktrack(baseTrace, /*maxDepth=*/2))
      return finalizeWinner(*won);
  } else if (!baseTrace.runner.isVictory() && !baseTrace.checkpoints.empty() &&
             hasSearchBudget(searchDeadlineMs)) {
    const BotCheckpoint *peakCkpt = &baseTrace.checkpoints.front();
    for (const auto &ck : baseTrace.checkpoints) {
      if (ck.score > peakCkpt->score + 1000)
        peakCkpt = &ck;
    }
    for (std::size_t ai = 1u; ai < arms.size() && hasSearchBudget(searchDeadlineMs); ++ai) {
      ++branchesExplored;
      auto br = runArmWithCheckpoints(
          BotRunner::fromCheckpoint(ctx, *peakCkpt, arms[ai], /*verbose=*/false),
          maxTicks,
          /*saveCheckpoints=*/true,
          searchDeadlineMs,
          /*stallPruneTicks=*/3500u,
          /*chargeTickBudget=*/true);
      if (br.runner.isVictory())
        return finalizeWinner(br.runner);
      if (br.peakScore > bestOverallScore) {
        bestOverallScore = br.peakScore;
        bestResult = br.runner.buildResult(maxTicks, elapsedMs(), branchesExplored);
        if (recordTape)
          bestTape = br.runner.tape();
      }
    }
  }

  std::vector<std::size_t> defeatOrder(phase1Traces.size());
  for (std::size_t i = 0u; i < defeatOrder.size(); ++i)
    defeatOrder[i] = i;
  std::sort(defeatOrder.begin(), defeatOrder.end(),
            [&](std::size_t a, std::size_t b) {
              return phase1Traces[a].peakScore > phase1Traces[b].peakScore;
            });
  for (std::size_t idx : defeatOrder) {
    if (!hasSearchBudget(searchDeadlineMs))
      break;
    if (auto won = tryDefeatBacktrack(phase1Traces[idx], /*maxDepth=*/1))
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
