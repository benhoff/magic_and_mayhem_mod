#include "completion_bot/bot_casting_controller.hpp"
#include "completion_bot/bot_driver.hpp"
#include "completion_bot/bot_escort_controller.hpp"
#include "completion_bot/bot_movement_controller.hpp"
#include "completion_bot/bot_planner.hpp"
#include "completion_bot/bot_playguide_controller.hpp"
#include "completion_bot/bot_policies.hpp"
#include "completion_bot/bot_squad_controller.hpp"

#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
using namespace mnm::completion_bot;

void require(bool cond, const std::string &msg) {
  if (!cond)
    throw std::runtime_error("BOT ARCH TEST FAILED: " + msg);
}
} // namespace

int main(int argc, char **argv) {
  if (argc < 2) {
    std::cerr << "Usage: " << argv[0] << " <game-install-root>\n";
    return 2;
  }
  const fs::path installRoot(argv[1]);

  // 1. Verify Arm 0 baseline purity across all 4 eras
  for (BotEra era : {BotEra::Fresh, BotEra::SavCeltic, BotEra::SavGreek, BotEra::SavMedieval}) {
    BotPolicy base;
    base.era = era;
    base.breakPoPBlockerDeadlock = false;
    const auto arms = makeSearchArms(base);
    require(arms.size() >= 6u, "expected >= 6 search arms for era " + std::string(botEraName(era)));
    const auto &arm0 = arms[0];
    require(arm0.armName == "baseline", "arm0 name must be baseline");
    require(!arm0.enableSquadRallyBurst && !arm0.enableEscortTether &&
                !arm0.enableFriendlyFireGuard && !arm0.enableGoalDagPlanner &&
                !arm0.enableStuckCellBlacklist && !arm0.enableBossHoardBurst &&
                !arm0.enablePlayguideControlSpells && !arm0.enablePreAggroStaging &&
                !arm0.enableTacticalArtifacts,
            "arm0 must keep all new controller and playguide flags disabled");
    bool hasDagArm = false;
    bool hasSquadArm = false;
    bool hasPlayguideArm = false;
    for (std::size_t i = 1u; i < arms.size(); ++i) {
      if (arms[i].enableGoalDagPlanner)
        hasDagArm = true;
      if (arms[i].enableSquadRallyBurst)
        hasSquadArm = true;
      if (arms[i].enableTacticalArtifacts || arms[i].enableBossHoardBurst ||
          arms[i].enablePlayguideControlSpells || arms[i].enablePreAggroStaging)
        hasPlayguideArm = true;
    }
    require(hasDagArm && hasSquadArm && hasPlayguideArm,
            "expected opt-in DAG, Squad, and Playguide arms for era " +
                std::string(botEraName(era)));
  }
  std::cout << "[PASS] Policy arm purity & era coverage\n";

  // 2. Verify MissionGoalGraph DAG build & topological ordering on Medieval R4 (Altaripa)
  {
    BotOracleOptions opts;
    RegionSpec spec{"Medieval", 4, 25};
    const auto ctx = BotMissionContext::load(installRoot, spec, std::nullopt, opts);
    auto session = ctx.createInitialSession();
    for (int i = 0; i < 4; ++i)
      (void)session.step();
    const auto crit = computePortalCriticalEvents(ctx.loaded.script, ctx.opts.difficulty,
                                                  ctx.loaded.missionConfig.playerName,
                                                  &session.runner());
    const auto dag = MissionGoalGraph::build(ctx.loaded.script, ctx.opts.difficulty,
                                             ctx.loaded.missionConfig.playerName,
                                             session.runner(), crit.critical, crit.exitGate);
    require(!dag.nodes.empty(), "Medieval R4 DAG should not be empty");
    require(dag.topoOrder.size() == dag.nodes.size(), "topoOrder size mismatch");
    for (std::size_t i = 1u; i < dag.topoOrder.size(); ++i) {
      const int prevDepth = dag.nodes.at(dag.topoOrder[i - 1u]).stageDepth;
      const int curDepth = dag.nodes.at(dag.topoOrder[i]).stageDepth;
      require(prevDepth >= curDepth, "topoOrder must be non-increasing by stageDepth");
    }
    BotRuntimeState st;
    st.criticalEvents = crit.critical;
    st.exitGateEvents = crit.exitGate;
    const auto wizPos = session.continuation().world.creatures[0].ai.position;
    const auto subgoal = selectNextActionableSubgoal(session, ctx, st, dag, wizPos);
    require(subgoal.has_value(), "Medieval R4 DAG should produce an actionable subgoal");
    std::cout << "[PASS] MissionGoalGraph DAG build & actionable subgoal selection ("
              << dag.nodes.size() << " nodes)\n";

    // 3. Verify stuck-cell blacklist lifecycle
    st.tick = 100u;
    recordStuckCellBlacklist(st, wizPos, 200u);
    require(isCellBlacklisted(st, wizPos), "cell should be blacklisted");
    st.tick = 301u;
    require(!isCellBlacklisted(st, wizPos), "cell blacklist should expire");
    pruneExpiredCellBlacklists(st);
    require(st.telemetry.blacklistedMoveCells.empty(), "expired blacklist should prune cleanly");
    std::cout << "[PASS] Movement controller stuck-cell blacklist lifecycle\n";

    // 4. Verify friendly-fire AoE guard protects Cornelius & escorts
    require(spellAoESplashRadius(34u) > 0, "Meteor must have positive AoE radius");
    require(!isAoESafeFromFriendlyFire(session, wizPos, 34u, {}),
            "Meteor aimed directly at Cornelius must fail friendly-fire guard");
    require(isAoESafeFromFriendlyFire(session, wizPos, 73u, {}),
            "Single-target Bolt should not trigger AoE friendly-fire block");
    std::cout << "[PASS] Casting controller AoE friendly-fire guard\n";

    // 5. Verify escort & squad assessors execute cleanly on live session
    BotPolicy tacticalPol = ctx.basePolicy;
    tacticalPol.enableEscortTether = true;
    tacticalPol.enableSquadRallyBurst = true;
    const auto escort = assessEscortStatus(session, st, tacticalPol, wizPos, true, 30u);
    const auto squad =
        assessSquadAndBoss(session, st, tacticalPol, wizPos, 200u, 700u, escort.protectedKeySlots);
    (void)squad;
    std::cout << "[PASS] Escort & Squad tactical controller assessments\n";

    // 6. Verify all 4 Playguide Tactics controllers (Hoard-Burst, Control Spells, Pre-Aggro Staging, Artifacts)
    BotPolicy pgPol = ctx.basePolicy;
    pgPol.enableBossHoardBurst = true;
    pgPol.enablePlayguideControlSpells = true;
    pgPol.enablePreAggroStaging = true;
    pgPol.enableTacticalArtifacts = true;
    const auto hoardPlan = assessBossHoardBurst(session, st, pgPol, squad, wizPos, 100u, 700u, 20);
    (void)hoardPlan;
    const auto ctrlCast = evaluatePlayguideControlCast(
        session, st, pgPol, wizPos, 400u, 700u, 2u, 32u, {}, {}, escort.protectedKeySlots, false,
        ctx.loaded.profile.mps ? ctx.loaded.profile.mps->powerPoints : std::vector<cs::model::Cell>{});
    (void)ctrlCast;
    const auto artChoice = chooseTacticalArtifactActivation(
        session, st, pgPol, wizPos, 400u, 700u, 2u, 32u, {}, {}, false);
    require(!artChoice.has_value(), "no tactical artifact should activate when hostiles are empty");

    // Verify Pre-Aggro Staging detects Colchis (Greek R8) dormant wizards & guarded diplomacy artifact
    RegionSpec colchisSpec{"Greek", 8, 17};
    const auto colchisCtx = BotMissionContext::load(installRoot, colchisSpec, std::nullopt, opts);
    auto colchisSess = colchisCtx.createInitialSession();
    for (int i = 0; i < 4; ++i)
      (void)colchisSess.step();
    BotRuntimeState colchisSt;
    colchisSt.tick = 10u;
    const auto stagePlan = assessPreAggroStaging(
        colchisSess, colchisCtx.loaded.script, colchisCtx.opts.difficulty, colchisSt, pgPol, 150u,
        550u, 0u, false);
    require(stagePlan.shouldDeferTrigger && !stagePlan.guardedArtifactIds.empty(),
            "Pre-Aggro Staging should defer hostility-flipping artifacts on Colchis when under-staged");
    const auto stageReady = assessPreAggroStaging(
        colchisSess, colchisCtx.loaded.script, colchisCtx.opts.difficulty, colchisSt, pgPol, 500u,
        550u, 3u, false);
    require(!stageReady.shouldDeferTrigger,
            "Pre-Aggro Staging should release trigger once mana >= 65% and >= 2 summons ready");
    std::cout << "[PASS] Playguide tactics (Hoard-Burst, Control Spells, Pre-Aggro Staging, Artifacts)\n";
  }

  std::cout << "ALL COMPLETION BOT ARCHITECTURE TESTS PASSED\n";
  return 0;
}
