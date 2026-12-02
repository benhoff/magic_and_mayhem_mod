#include "../reconstruction/creature-ai/owner_campaign_elevation.hpp"

#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>

using namespace mnm::reconstruction::combat;

namespace {
unsigned checks;
#define CHECK(value) do { \
  if (!(value)) { std::cerr << __LINE__ << ": " << #value << '\n'; std::abort(); } \
  ++checks; \
} while (false)

using Source = CampaignWizardFeatureSource;

void termsEqual(std::initializer_list<CampaignStatusFeature> actual,
                std::initializer_list<CampaignStatusFeature> expected) {
  CHECK(actual.size() == expected.size());
  auto want = expected.begin();
  for (auto term : actual) {
    CHECK(term.id == want->id && term.weight == want->weight);
    ++want;
  }
}

void verify(CampaignElevationSpell selected, unsigned kind) {
  const unsigned spell = static_cast<unsigned>(selected);
  const bool binding = spell == 44;
  CampaignElevationEvaluator task(selected);
  const Cell from{15,3,2}, stand{14,3,2}, center{2,3,binding ? 3 : 2};
  std::array<CampaignElevationActor,4> actors{};
  actors[1].wizard.owner = 2;
  actors[1].wizard.position = {-1,3,2};
  actors[2].wizard.kind = 25;
  actors[3].wizard.kind = binding ? 25 : 5;
  actors[3].wizard.health = 12;
  actors[3].wizard.position = center;
  actors[3].wizard.finePosition = {510, 94, 39};
  actors[3].wizard.centerOffset = 6;
  actors[3].wizard.height = 60;
  actors[3].airborne = true;
  actors[3].dropDamagePerLevel = 3;

  CampaignElevationPreparationServices preparation;
  preparation.common.dimensions = {16,16,4};
  int wait = 7, observed = 2, readyCalls = 0, preparationContexts = 0;
  preparation.common.availability = [&](CampaignTaskId id, unsigned idSpell) -> std::optional<int> {
    CHECK(id == 55 && idSpell == spell);
    ++readyCalls;
    return wait;
  };
  preparation.common.actor = [&](CampaignTaskId id) { CHECK(id == 1); return actors[id].wizard; };
  preparation.common.count = [&](CampaignTaskId list) { CHECK(list == 10); return observed; };
  preparation.common.begin = [](CampaignTaskId list) { CHECK(list == 10); return 9u; };
  preparation.common.deadline = [&](int tick, unsigned idKind, CampaignTaskId id) {
    CHECK(tick == 8 && idKind == kind && id == 55);
    return 10;
  };
  preparation.range = 8;
  preparation.nearbyOpponents = [&](unsigned owner, Cell pos, unsigned range) {
    CHECK(owner == 2 && pos == from && range == 8);
    return 10u;
  };
  preparation.prepareOpponentContext = [&](unsigned owner) {
    CHECK(binding && owner == 2);
    ++preparationContexts;
    return 11u;
  };
  CampaignTaskSource source{55, 1, true, false, 1};
  prepareCampaignElevationTask(task, source, 8, preparation);
  CHECK(!task.scan.eligible && !readyCalls);
  source.hasParent = false;
  wait = std::numeric_limits<int>::max();
  prepareCampaignElevationTask(task, source, 8, preparation);
  CHECK(!task.scan.eligible && readyCalls == 1);
  wait = 7;
  observed = 0;
  prepareCampaignElevationTask(task, source, 8, preparation);
  CHECK(!task.scan.eligible && preparationContexts == 0);
  observed = 2;
  prepareCampaignElevationTask(task, source, 8, preparation);
  CHECK(task.scan.eligible && task.advance && task.scan.deadline == 10);
  CHECK(preparationContexts == (binding ? 1 : 0));

  CampaignElevationCandidateServices candidate;
  candidate.dimensions = preparation.common.dimensions;
  candidate.actor = [&](CampaignTaskId id) { CHECK(id >= 1 && id <= 3); return actors[id]; };
  candidate.tile = [&](Cell pos) {
    CHECK(pos.x == center.x && pos.y == center.y && pos.z >= 1 && pos.z <= 3);
    if (pos.z == 2)
      return CampaignElevationTile{};
    if (pos.z == 3 && !binding)
      return CampaignElevationTile{0, 3};
    return CampaignElevationTile{1, {}};
  };
  candidate.terrainCategory = [](unsigned terrain) { CHECK(terrain == 1); return 2u; };
  unsigned nextCalls = 0, probes = 0, featurePasses = 0, scoreCalls = 0, metricCalls = 0;
  int remaining = 0, allies = 1, opponents = 1;
  bool standAvailable = true;
  candidate.next = [&](CampaignTaskId list, CampaignTaskId &cursor) -> std::optional<CampaignTaskId> {
    CHECK(list == 10 && cursor == 9);
    switch (nextCalls++) {
    case 0: return 2;
    case 1: return 3;
    default: return std::nullopt;
    }
  };
  CampaignWizardBudget budget{10,0,5};
  candidate.findStand = [&](CampaignTaskId caster, unsigned idSpell, Cell a, CampaignTaskId target,
                            CampaignWizardBudget &b, int &grant, bool &reset) -> std::optional<CampaignSphereStand> {
    CHECK(caster == 1 && idSpell == spell && a == from && target == 3 && &b == &budget);
    CHECK((reset && grant == 100) || (!reset && grant == 98));
    reset = false;
    grant -= 2;
    ++probes;
    if (!standAvailable)
      return std::nullopt;
    return CampaignSphereStand{stand, 8, false};
  };
  candidate.remaining = [&](const CampaignWizardBudget &b) { CHECK(&b == &budget); return remaining; };
  candidate.casterContext = [](CampaignTaskId caster) { CHECK(caster == 1); return 12u; };
  candidate.nearbyOpponents = [&](unsigned owner, Cell pos, unsigned range) {
    CHECK(!binding && owner == 2 && pos == center && range == 5);
    return 13u;
  };
  candidate.nearbyAllies = [&](unsigned owner, Cell pos, unsigned range) {
    CHECK(!binding && owner == 2 && pos == center && range == 5);
    return 14u;
  };
  candidate.count = [&](CampaignTaskId list) {
    CHECK(list == 13 || list == 14);
    return list == 13 ? opponents : allies;
  };
  candidate.pressured = [&](CampaignTaskId caster) { CHECK(!binding && caster == 1); return true; };
  candidate.addMetric = [&](int id, int measurement, float weight, CampaignWizardScore &score) {
    CHECK(id == 129 && measurement == (binding ? 6 : 24) && weight == 1);
    CHECK(score.input == 0 && score.value == 0);
    score.value = 0.5f;
    ++metricCalls;
  };
  candidate.features = [&](CampaignWizardFeatureSubject first, CampaignWizardFeatureSubject second,
                           std::initializer_list<CampaignStatusFeature> terms, CampaignWizardScore &score) {
    CHECK(score.input == 0);
    if (second.source == Source::target) {
      CHECK(first.source == Source::opponentContext && first.id == 12 && second.id == 3);
      CHECK(second.flag == binding);
      if (binding)
        termsEqual(terms, {{-66,1},{60,1},{64,1},{65,2}});
      else
        termsEqual(terms, {{64,4},{-65,6},{60,1},{-66,5},{70,2}});
    } else if (binding) {
      CHECK(first.source == Source::opponentContext && first.id == 12);
      CHECK(second.source == Source::opponentList && second.id == 11);
      if (featurePasses % 3 == 1)
        termsEqual(terms, {{-59,1},{60,1},{64,1},{65,1}});
      else
        termsEqual(terms, {{59,1},{60,1},{62,1},{63,1}});
    } else {
      CHECK(first.source == (allies ? Source::alliedList : Source::opponentContext));
      CHECK(first.id == (allies ? 14u : 12u) && second.source == Source::opponentList && second.id == 13);
      termsEqual(terms, {{-1,3},{-2,2},{-6,2},{59,2},{60,1},{64,1}});
    }
    ++featurePasses;
    score.value += 0.25f;
  };
  candidate.finalScore = [&](CampaignTaskId caster, unsigned idSpell, unsigned count, CampaignWizardScore score) {
    CHECK(caster == 1 && idSpell == spell && count == 1);
    const float expected = binding ? 1.25f : (opponents ? 1.1f : 0.85f);
    CHECK(score.value == expected);
    ++scoreCalls;
    return score.value;
  };

  CHECK(!nextCampaignElevationCandidate(task, 11, budget, candidate) && nextCalls == 1 && probes == 0);
  CHECK(!nextCampaignElevationCandidate(task, 10, budget, candidate) && nextCalls == 2 && probes == 1);
  CHECK(!task.resetStandSearch && task.standGrant == 98 && !metricCalls && budget.count == 5);
  remaining = 1;
  CHECK(nextCampaignElevationCandidate(task, 10, budget, candidate) && nextCalls == 2 && probes == 2);
  CHECK(metricCalls == 1 && featurePasses == (binding ? 3u : 2u) && scoreCalls == 1);
  saveCampaignElevationWinner(task);
  CHECK(task.winner && task.winner->stand == stand && task.winner->target == 3 && task.winner->travel == 8);
  CHECK(!nextCampaignElevationCandidate(task, 10, budget, candidate) && nextCalls == 3);
  CHECK(!task.candidate && task.winner->target == 3 && budget.count == 5);
  nextCalls = 0;
  standAvailable = false;
  prepareCampaignElevationTask(task, source, 8, preparation);
  CHECK(!nextCampaignElevationCandidate(task, 10, budget, candidate) && nextCalls == 3 && probes == 3);
  CHECK(task.standGrant == 100 && task.resetStandSearch && scoreCalls == 1);
  if (!binding) {
    standAvailable = true;
    allies = 0;
    nextCalls = 0;
    prepareCampaignElevationTask(task, source, 8, preparation);
    CHECK(nextCampaignElevationCandidate(task, 10, budget, candidate) && featurePasses == 4);
    nextCalls = 0;
    opponents = 0;
    prepareCampaignElevationTask(task, source, 8, preparation);
    CHECK(nextCampaignElevationCandidate(task, 10, budget, candidate) && featurePasses == 5 && scoreCalls == 3);
  }

  standAvailable = true;
  remaining = 0;
  nextCalls = 0;
  prepareCampaignElevationTask(task, source, 8, preparation);
  CHECK(!nextCampaignElevationCandidate(task, 10, budget, candidate) && nextCalls == 2);
  if (binding)
    actors[3].airborne = false;
  else
    actors[3].levitateExcluded = true;
  remaining = 1;
  CHECK(!nextCampaignElevationCandidate(task, 10, budget, candidate) && nextCalls == 3);
  CHECK(task.standGrant == 98 && !task.resetStandSearch && task.winner->target == 3);

  CampaignElevationLifetimeServices lifetime;
  lifetime.common.dimensions = preparation.common.dimensions;
  lifetime.common.speed = 4;
  lifetime.effectDelay = 7;
  unsigned moved = 0, distances = 0;
  lifetime.common.snapshotOrder = [](CampaignTaskId caster) {
    CHECK(caster == 1);
    return WizardPostMove{2,5,{-1,19,1}};
  };
  lifetime.common.moveToStand = [&](CampaignTaskId caster, Cell goal) {
    CHECK(caster == 1 && goal == stand && !task.issued);
    actors[caster].wizard.action = 2;
    actors[caster].wizard.motionSpeed = 576;
    ++moved;
  };
  lifetime.common.actor = [&](CampaignTaskId id) { CHECK(id == 1 || id == 3); return actors[id].wizard; };
  lifetime.common.fineDistanceSquared = [&](Cell a, Cell b) {
    CHECK(binding && (a == Cell{464,112,32}) && (b == Cell{4,100,99}));
    CHECK(moved == distances + 1);
    ++distances;
    return 7337;
  };
  task.issued = true;
  CHECK(installCampaignElevationLifetime(task, lifetime) == (binding ? 42 : 36) && moved == 1);
  task.scan.wait = 20;
  CHECK(installCampaignElevationLifetime(task, lifetime) == (binding ? 46 : 40) && moved == 2);

  CampaignElevationExecutionServices execution;
  execution.dimensions = preparation.common.dimensions;
  execution.manaCost = 2;
  execution.actor = lifetime.common.actor;
  unsigned waits = 0, manaRequests = 0, casts = 0, castChecks = 0, restores = 0;
  std::uint32_t mana = 511;
  bool canCast = false;
  execution.wait = [&](CampaignTaskId caster, unsigned idSpell, unsigned count) {
    CHECK(caster == 1 && idSpell == spell && count == 1);
    return waits++ == 0 ? 2 : 0;
  };
  execution.mana = [&](CampaignTaskId caster) { CHECK(caster == 1); return mana; };
  execution.useMana = [&](CampaignTaskId caster) { CHECK(caster == 1); ++manaRequests; };
  execution.canCast = [&](CampaignTaskId caster, unsigned idSpell, Cell pos, CampaignTaskId id) {
    CHECK(caster == 1 && idSpell == spell && pos == stand && id == 3 && !task.issued);
    ++castChecks;
    return canCast;
  };
  execution.cast = [&](CampaignTaskId caster, unsigned idSpell, CampaignTaskId id) {
    CHECK(caster == 1 && idSpell == spell && id == 3 && !task.issued && restores == 0);
    ++casts;
  };
  execution.restoreOrder = [&](CampaignTaskId caster, const WizardPostMove &order) {
    CHECK(caster == 1 && order.command == 2 && order.argument == 5 && (order.destination == Cell{15,3,1}));
    CHECK(casts == 1);
    ++restores;
  };
  CHECK(executeCampaignElevationTask(task, execution) && manaRequests == 0);
  CHECK(executeCampaignElevationTask(task, execution) && manaRequests == 1);
  mana = 512;
  CHECK(executeCampaignElevationTask(task, execution) && castChecks == 0);
  actors[1].wizard.position = stand;
  CHECK(executeCampaignElevationTask(task, execution) && castChecks == 0);
  actors[1].wizard.action = 0;
  if (!binding) {
    actors[3].wizard.health = 0;
    CHECK(executeCampaignElevationTask(task, execution) && castChecks == 0 && restores == 0);
    actors[3].wizard.health = 12;
  }
  CHECK(executeCampaignElevationTask(task, execution) && castChecks == 1 && casts == 0);
  canCast = true;
  CHECK(executeCampaignElevationTask(task, execution) && castChecks == 2 && casts == 1 && restores == 1 && task.issued);
  CHECK(executeCampaignElevationTask(task, execution) && waits == (binding ? 6u : 7u) && casts == 1);
  actors[3].wizard.health = 0;
  CHECK(executeCampaignElevationTask(task, execution) == !binding);
  CHECK(restores == (binding ? 2u : 1u));
}
} // namespace

int main() {
  verify(CampaignElevationSpell::earthbind, 23);
  verify(CampaignElevationSpell::levitate, 45);
  std::cout << "portable campaign elevation: " << checks << " checks\n";
}
