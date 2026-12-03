#include "../reconstruction/creature-ai/owner_campaign_actor_utility.hpp"

#include <cstdlib>
#include <iostream>
#include <limits>

using namespace mnm::reconstruction;
using namespace mnm::reconstruction::combat;

namespace {
unsigned checks;
#define CHECK(value) do { \
  if (!(value)) { std::cerr << __LINE__ << ": " << #value << '\n'; std::abort(); } \
  ++checks; \
} while (false)

void verify(CampaignActorUtilitySpell selected) {
  const auto spell = static_cast<unsigned>(selected);
  const bool lure = spell == 50;
  constexpr CampaignTaskId caster = 1, skipped = 2, destination = 3, sentry = 4, sourceId = 8;
  constexpr CampaignTaskId near = 12, allies = 13, combined = 14, population = 15, memory = 16, context = 17;
  constexpr Cell from{15,3,2}, stand{8,7,2}, targetCell{5,3,2}, restored{15,1,3};
  const CampaignTaskSource source{sourceId,1,false,false,caster};
  std::array<CampaignActorUtilityActor, 5> actors{};
  actors[caster].wizard.position = {-1,3,2};
  actors[caster].wizard.owner = 2;
  actors[caster].illusionCapacity = 5;
  for (auto id : {skipped, destination, sentry}) {
    actors[id].wizard.health = 30;
    actors[id].wizard.position = targetCell;
    actors[id].active = true;
    actors[id].lureLineHeight = 2;
    actors[id].hostileTo[2] = true;
  }
  actors[destination].wizard.kind = 1;
  actors[skipped].wizard.kind = 24;
  actors[skipped].wizardPopulationMember = true;
  actors[sentry].wizard.kind = 25;
  actors[sentry].wizardPopulationMember = true;
  actors[sentry].lureSentry = true;
  actors[sentry].lureLineWidth = 2;
  actors[skipped].lureSentry = true;
  bool visible = false, exhausted = true, allowCast = false, bonus = true, supported = false;
  int wait = std::numeric_limits<int>::max(), busy = 0, listCount = 0;
  unsigned nextCalls = 0, capacityCalls = 0, standCalls = 0, featureCalls = 0, finalCalls = 0;
  unsigned moves = 0, restores = 0, casts = 0, manaCalls = 0, castChecks = 0;
  std::uint32_t mana = 255;

  CampaignActorUtilityEvaluator task(selected);
  CampaignWizardBudget budget{20,1,4};
  const auto actor = [&](CampaignTaskId id) { return actors.at(id).wizard; };
  const auto next = [&](CampaignTaskId id, CampaignTaskId &cursor) -> std::optional<CampaignTaskId> {
    if (id == population) {
      CHECK(!lure && cursor <= 1);
      return cursor++ == 0 ? skipped : sentry;
    }
    CHECK(id == (lure ? near : combined));
    ++nextCalls;
    if (cursor == 0) {
      ++cursor;
      return skipped;
    }
    if (cursor == 1) {
      ++cursor;
      return destination;
    }
    return std::nullopt;
  };
  CampaignActorUtilityPreparationServices prep;
  prep.range = 6;
  prep.common.dimensions = {16,16,4};
  prep.common.availability = [&](CampaignTaskId id, unsigned number) {
    CHECK(id == sourceId && number == spell);
    return std::optional<int>{wait};
  };
  prep.firstSourceActor = [&](CampaignTaskId id) { CHECK(!lure && id == sourceId); ++capacityCalls; return caster; };
  prep.common.actor = actor;
  prep.actor = [&](CampaignTaskId id) { return actors.at(id); };
  prep.nearbyOpponents = [&](unsigned owner, Cell cell, std::uint32_t range) {
    CHECK(owner == 2 && cell == from && range == 6);
    return near;
  };
  prep.nearbyAllies = [&](unsigned owner, Cell cell, std::uint32_t range) {
    CHECK(!lure && owner == 2 && cell == from && range == 6);
    return allies;
  };
  prep.combineTargets = [&](CampaignTaskId first, CampaignTaskId second) {
    CHECK(!lure && first == near && second == allies);
    return combined;
  };
  prep.common.count = [&](CampaignTaskId id) { CHECK(id == (lure ? near : combined)); return listCount; };
  prep.common.begin = [&](CampaignTaskId id) {
    CHECK(id == (lure ? near : combined) || (!lure && id == population));
    return 0;
  };
  prep.common.deadline = [&](int tick, unsigned kind, CampaignTaskId id) {
    CHECK(tick == 9 && kind == (lure ? 25u : 57u) && id == sourceId);
    return 10;
  };
  prep.ownerPopulation = [&](unsigned owner) { CHECK(!lure && owner == 2); return population; };
  prep.memory = [&](int tick) { CHECK(!lure && tick == 9); return memory; };
  prep.casterContext = [&](CampaignTaskId id) { CHECK(!lure && id == caster); return context; };
  prep.next = next;
  prep.features = [&](CampaignWizardFeatureSubject first, CampaignWizardFeatureSubject second,
                      std::initializer_list<CampaignStatusFeature> list, CampaignWizardScore &score) {
    CHECK(!lure && first.id == population && second.id == memory);
    const std::array<int,6> ids{-1,-4,-5,59,62,63};
    const std::array<float,6> weights{4,2,2,4,2,2};
    CHECK(list.size() == ids.size());
    unsigned i = 0;
    for (auto entry : list) {
      CHECK(entry.id == ids[i] && entry.weight == weights[i]);
      ++i;
    }
    score.value = 0.25f;
  };
  prepareCampaignActorUtilityTask(task, source, 9, prep);
  CHECK(!task.scan.eligible && capacityCalls == 0);
  wait = 7;
  if (!lure) {
    actors[caster].illusionCount = 3;
    prepareCampaignActorUtilityTask(task, source, 9, prep);
    CHECK(!task.scan.eligible && capacityCalls == 1);
    actors[caster].illusionCount = 2;
  }
  prepareCampaignActorUtilityTask(task, source, 9, prep);
  CHECK(!task.scan.eligible && !task.advance);
  listCount = 2;
  prepareCampaignActorUtilityTask(task, source, 9, prep);
  CHECK(task.scan.eligible && task.advance && task.scan.caster == caster && task.scan.wait == 7);
  CHECK(task.includeWizards == lure);

  CampaignActorUtilityCandidateServices candidates;
  candidates.dimensions = prep.common.dimensions;
  candidates.next = next;
  candidates.actor = prep.actor;
  candidates.lureSentries = [&] { CHECK(lure); return std::vector<CampaignTaskId>{sentry}; };
  candidates.lureVisible = [&](Cell target, Cell observer, std::uint32_t width) {
    const Cell top{5,3,3};
    CHECK(lure && target == top && observer == top && width == 64);
    return visible;
  };
  candidates.lureOpponentsNearTarget = [&](CampaignTaskId id, unsigned owner, unsigned radius) {
    CHECK(lure && id == destination && owner == 2 && radius == 20);
    return near;
  };
  candidates.lureAlliesNearTarget = [&](CampaignTaskId id, unsigned owner, unsigned radius) {
    CHECK(lure && id == destination && owner == 2 && radius == 20);
    return allies;
  };
  candidates.count = [&](CampaignTaskId id) { CHECK(lure && (id == near || id == allies)); return id == near || supported; };
  candidates.casterContext = [&](CampaignTaskId id) { CHECK(lure && id == caster); return context; };
  candidates.lureBonus = [&](CampaignTaskId id) { CHECK(lure && id == caster); return bonus; };
  candidates.illusionRange = 6;
  candidates.illusionBaseline = [&](CampaignTaskId id, CampaignTaskId pop, CampaignTaskId mem,
                                     CampaignTaskId ctx, float score) {
    CHECK(!lure && id == destination && pop == population && mem == memory && ctx == context && score == 0.25f);
    CHECK(budget.count == 3);
    return -0.8f;
  };
  candidates.illusionPenaltyPlayers = [&](unsigned owner) {
    CHECK(!lure && owner == 2);
    return std::array<bool,8>{true,false,true};
  };
  candidates.findStand = [&](CampaignTaskId id, unsigned number, Cell cell, CampaignTaskId target,
                              CampaignWizardBudget &observed, int &grant, bool &reset)
                                  -> std::optional<CampaignSphereStand> {
    CHECK(id == caster && number == spell && cell == from && target == destination && &observed == &budget);
    CHECK(grant == (standCalls == 0 ? (lure ? 100 : 50) : 9));
    CHECK(reset == (standCalls == 0));
    ++standCalls;
    grant = 9;
    reset = false;
    return exhausted ? std::nullopt : std::optional<CampaignSphereStand>{{stand,11,true}};
  };
  candidates.remaining = [&](const CampaignWizardBudget &observed) {
    CHECK(&observed == &budget);
    return exhausted ? 0 : 4;
  };
  candidates.features = [&](CampaignWizardFeatureSubject first, CampaignWizardFeatureSubject second,
                             std::initializer_list<CampaignStatusFeature> list, CampaignWizardScore &score) {
    ++featureCalls;
    if (!lure) {
      CHECK(first.id == population && second.id == memory && score.input == 25);
      CHECK(list.size() == 2 && list.begin()[0].id == -57 && list.begin()[0].weight == 5);
      CHECK(list.begin()[1].id == -71 && list.begin()[1].weight == 10);
    } else if (featureCalls % 2 == 1) {
      CHECK(first.id == context && second.id == destination && second.flag && list.size() == 5);
      const std::array<int,5> expected{64,60,-71,70,78};
      for (unsigned i = 0; i < expected.size(); ++i)
        CHECK(list.begin()[i].id == expected[i] && list.begin()[i].weight == (i < 2 ? 3 : 2));
    } else if (supported) {
      CHECK(first.id == allies && second.id == near && list.size() == 8);
      const std::array<int,8> ids{-1,-2,-4,13,59,60,-71,62};
      const std::array<float,8> weights{6,2,2,1,5,2,1,2};
      for (unsigned i = 0; i < ids.size(); ++i)
        CHECK(list.begin()[i].id == ids[i] && list.begin()[i].weight == weights[i]);
    } else {
      CHECK(first.id == context && second.id == near && list.size() == 4);
      CHECK(list.begin()[0].id == 59 && list.begin()[1].id == 60);
      CHECK(list.begin()[2].id == 62 && list.begin()[3].id == -71);
    }
  };
  candidates.finalScore = [&](CampaignTaskId id, unsigned number, unsigned count, CampaignWizardScore score) {
    CHECK(id == caster && number == spell && count == 1);
    CHECK(budget.count == (lure ? 4 : 3));
    ++finalCalls;
    return score.value;
  };
  CHECK(!nextCampaignActorUtilityCandidate(task, 11, budget, candidates) && nextCalls == 1);
  visible = true;
  CHECK(!nextCampaignActorUtilityCandidate(task, 10, budget, candidates));
  CHECK(standCalls == 1 && task.target == destination && !task.advance && task.standGrant == 9);
  exhausted = false;
  const auto score = nextCampaignActorUtilityCandidate(task, 10, budget, candidates);
  CHECK(score == (lure ? 0.1f : -1.0f));
  CHECK(finalCalls == 1 && standCalls == 2 && nextCalls == 2 && budget.count == 3 && task.advance);
  CHECK(task.candidate && task.candidate->stand == stand && task.candidate->travel == 11);
  saveCampaignActorUtilityWinner(task);
  task.candidate.reset();
  CHECK(task.winner && task.winner->target == destination);
  CHECK(!nextCampaignActorUtilityCandidate(task, 10, budget, candidates) && standCalls == 2);
  CHECK(nextCalls == (lure ? 3u : 4u));

  if (lure) {
    supported = true;
    bonus = false;
    budget.count = 4;
    standCalls = 0;
    prepareCampaignActorUtilityTask(task, source, 9, prep);
    CHECK(nextCampaignActorUtilityCandidate(task, 10, budget, candidates) == 0.0f);
    CHECK(featureCalls == 4 && finalCalls == 2 && budget.count == 3);
    visible = false;
    prepareCampaignActorUtilityTask(task, source, 9, prep);
    CHECK(!nextCampaignActorUtilityCandidate(task, 10, budget, candidates));
    CHECK(finalCalls == 2 && budget.count == 3);
  }

  CampaignActorUtilityLifetimeServices life;
  life.common.actor = actor;
  life.mapLevels = 4;
  life.effectDelay = 5;
  life.lureTargetHeight = [&](CampaignTaskId id) { CHECK(lure && id == destination); return 24; };
  life.lureTargetBase = [&](CampaignTaskId id) { CHECK(lure && id == destination); return 4; };
  life.common.snapshotOrder = [&](CampaignTaskId id) { CHECK(id == caster); return WizardPostMove{2,7,{-1,17,3}}; };
  life.common.moveToStand = [&](CampaignTaskId id, Cell cell) {
    CHECK(id == caster && cell == stand);
    ++moves;
    actors[id].wizard.position = cell;
    actors[id].wizard.action = 2;
    actors[id].wizard.motionSpeed = 512;
  };
  task.issued = true;
  CHECK(installCampaignActorUtilityLifetime(task, life) == (lure ? 44 : 50));
  CHECK(!task.issued && moves == 1);

  CampaignActorUtilityExecutionServices execution;
  auto &world = execution.common;
  world.actor = actor;
  world.dimensions = prep.common.dimensions;
  world.manaCost = 1;
  world.wait = [&](CampaignTaskId id, unsigned number, unsigned count) {
    CHECK(id == caster && number == spell && count == 1);
    return busy;
  };
  world.mana = [&](CampaignTaskId id) { CHECK(id == caster); return mana; };
  world.useMana = [&](CampaignTaskId id) { CHECK(id == caster); ++manaCalls; };
  execution.active = [&](CampaignTaskId id) { CHECK(!lure && id == destination); return actors[id].active; };
  world.canCast = [&](CampaignTaskId id, unsigned number, Cell cell, CampaignTaskId target) {
    CHECK(id == caster && number == spell && cell == stand && target == destination);
    ++castChecks;
    return allowCast;
  };
  world.cast = [&](CampaignTaskId id, unsigned number, CampaignTaskId target) {
    CHECK(id == caster && number == spell && target == destination);
    ++casts;
  };
  world.restoreOrder = [&](CampaignTaskId id, const WizardPostMove &order) {
    CHECK(id == caster && order.command == 2 && order.argument == 7 && order.destination == restored);
    ++restores;
  };
  busy = 1;
  CHECK(executeCampaignActorUtilityTask(task, execution) && manaCalls == 0);
  busy = 0;
  CHECK(executeCampaignActorUtilityTask(task, execution) && manaCalls == 1 && !task.issued);
  mana = 256;
  CHECK(executeCampaignActorUtilityTask(task, execution) && castChecks == 0);
  actors[caster].wizard.action = 0;
  if (!lure) {
    actors[destination].active = false;
    CHECK(executeCampaignActorUtilityTask(task, execution) && castChecks == 0);
    actors[destination].active = true;
  }
  CHECK(executeCampaignActorUtilityTask(task, execution) && castChecks == 1 && casts == 0 && restores == 0);
  allowCast = true;
  CHECK(executeCampaignActorUtilityTask(task, execution) && task.issued && casts == 1 && restores == 1);
  CHECK(executeCampaignActorUtilityTask(task, execution) && casts == 1 && restores == 1);
  actors[destination].wizard.health = 0;
  CHECK(executeCampaignActorUtilityTask(task, execution) != lure);
  CHECK(restores == (lure ? 2u : 1u) && casts == 1);
}

} // namespace

int main() {
  verify(CampaignActorUtilitySpell::lure);
  verify(CampaignActorUtilitySpell::illusion);
  std::cout << "portable campaign actor-utility: " << checks << " checks\n";
}
