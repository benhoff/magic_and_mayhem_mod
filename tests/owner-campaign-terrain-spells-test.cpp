#include "../reconstruction/creature-ai/owner_campaign_terrain_spells.hpp"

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

void verify(CampaignTerrainSpell selected, unsigned kind) {
  const unsigned spell = static_cast<unsigned>(selected);
  const bool burial = spell == 38;
  CampaignTerrainEvaluator task(selected);
  const Cell from{15,3,2}, aim{1,3,3}, stand{14,3,2};
  std::array<CampaignTerrainActor,8> actors{};
  actors[1].wizard.owner = 2;
  actors[1].wizard.position = from;
  actors[2].wizard.position = {9,9,3};
  actors[3].wizard.position = {2,3,3};
  actors[6].wizard = actors[3].wizard;
  actors[6].wizard.health = 80;
  actors[6].wizard.kind = 5;
  actors[6].coarseHeight = 2;
  actors[6].resistance = 20;
  actors[6].positiveStatus[0] = true;
  actors[6].negativeStatus[0] = true;
  actors[7].wizard.position = aim;
  actors[7].wizard.health = 20;
  actors[7].wizard.kind = 5;
  actors[7].resistance = 20;
  actors[7].removedByDisenchant = true;

  CampaignTerrainPreparationServices preparation;
  preparation.common.dimensions = {16,16,4};
  int wait = 7, observed = 2, readinessCalls = 0, contexts = 0;
  preparation.common.availability = [&](CampaignTaskId id, unsigned wanted) -> std::optional<int> {
    CHECK(id == 55 && wanted == spell);
    ++readinessCalls;
    return wait;
  };
  preparation.common.actor = [&](CampaignTaskId id) { CHECK(id == 1); return actors[id].wizard; };
  preparation.common.count = [&](CampaignTaskId list) { CHECK(list == 10); return observed; };
  preparation.common.begin = [](CampaignTaskId list) { CHECK(list == 10); return 9u; };
  preparation.common.deadline = [&](int tick, unsigned wanted, CampaignTaskId id) {
    CHECK(tick == 8 && wanted == kind && id == 55);
    return 10;
  };
  preparation.range = 8;
  preparation.nearbyOpponents = [&](unsigned owner, unsigned wanted, Cell p, unsigned range) {
    CHECK(owner == 2 && wanted == spell && p == from && range == 8);
    return 10u;
  };
  preparation.opponentContext = [&](unsigned owner) { CHECK(owner == 2); ++contexts; return 11u; };
  preparation.filterActors = [](CampaignTaskId list) { CHECK(list == 11); return 12u; };
  CampaignTaskSource source{55, 1, true, false, 1};
  prepareCampaignTerrainTask(task, source, 8, preparation);
  CHECK(!task.scan.eligible && !readinessCalls);
  source.hasParent = false;
  wait = std::numeric_limits<int>::max();
  prepareCampaignTerrainTask(task, source, 8, preparation);
  CHECK(!task.scan.eligible && readinessCalls == 1);
  wait = 7;
  observed = 0;
  prepareCampaignTerrainTask(task, source, 8, preparation);
  CHECK(!task.scan.eligible && contexts == 0);
  observed = 2;
  prepareCampaignTerrainTask(task, source, 8, preparation);
  CHECK(task.scan.eligible && task.scan.deadline == 10 && contexts == 1);

  CampaignTerrainCandidateServices candidate;
  candidate.dimensions = preparation.common.dimensions;
  candidate.range = 8;
  candidate.power = 60;
  candidate.falloff = 5;
  candidate.actor = [&](CampaignTaskId id) { CHECK(id >= 1 && id <= 7 && id != 4 && id != 5); return actors[id]; };
  candidate.tile = [&](Cell p) { return CampaignAreaTile{0, 0, !(p == aim), false}; };
  unsigned nextCalls = 0, probes = 0, resets = 0, effects = 0, rays = 0, steps = 0;
  unsigned metricCalls = 0, featureCalls = 0, scoreCalls = 0;
  int remaining = 0, affected = 1, filtered = 1, expected = burial ? 37 : 171;
  bool standAvailable = true;
  candidate.begin = [](CampaignTaskId list) { CHECK(list == 14 || list == 15); return 0u; };
  candidate.next = [&](CampaignTaskId list, CampaignTaskId &cursor) -> std::optional<CampaignTaskId> {
    if (list == 14 || list == 15) {
      if (cursor++ == 0)
        return list == 14 ? 6u : 7u;
      return std::nullopt;
    }
    CHECK(list == 10 && cursor == 9);
    switch (nextCalls++) {
    case 0: return 2;
    case 1: return 3;
    default: return std::nullopt;
    }
  };
  CampaignWizardBudget budget{10,0,5};
  candidate.findStand = [&](CampaignTaskId caster, unsigned wanted, Cell pos, Cell target,
                            CampaignWizardBudget &b, int &grant, bool &reset) -> std::optional<CampaignSphereStand> {
    CHECK(caster == 1 && wanted == spell && pos == from && target == aim && &b == &budget);
    CHECK((reset && grant == 50) || (!reset && grant == 48));
    reset = false;
    grant -= 2;
    ++probes;
    if (!standAvailable)
      return std::nullopt;
    return CampaignSphereStand{stand, 8};
  };
  candidate.remaining = [&](const CampaignWizardBudget &b) { CHECK(&b == &budget); return remaining; };
  candidate.affectedOpponents = [&](unsigned owner, unsigned wanted, Cell p, unsigned radius) {
    CHECK(owner == 2 && wanted == spell && p == aim && radius == 9);
    return 14u;
  };
  candidate.affectedAllies = [&](unsigned owner, unsigned wanted, Cell p, unsigned radius) {
    CHECK(owner == 2 && wanted == spell && p == aim && radius == 9);
    return 15u;
  };
  candidate.count = [&](CampaignTaskId list) { CHECK(list == 12 || list == 14); return list == 12 ? filtered : affected; };
  candidate.casterContext = [](CampaignTaskId id) { CHECK(id == 1); return 13u; };
  candidate.prediction.reset = [&] { ++resets; };
  candidate.prediction.beginEffect = [&](Cell p, unsigned power, unsigned falloff) {
    CHECK(p == aim && power == 60 && falloff == 5);
    ++effects;
  };
  const Cell center{9,9,9}, between{10,9,9}, finish{10,9,10};
  candidate.prediction.beginRay = [&](Cell p, Cell goal) {
    CHECK(p == center && goal == (rays % 2 == 0 ? finish : center));
    ++rays;
  };
  candidate.prediction.stepRay = [&](Cell p) {
    CHECK(p == center || p == between);
    ++steps;
    return p == center ? between : finish;
  };
  candidate.prediction.attenuate = [&](Cell p, Cell q, int power) {
    CHECK((p == center && q == between && power == 60) || (p == between && q == finish && power == 50));
    return power - 10;
  };
  candidate.disenchant.counter = [&] { CHECK(!burial); return 3u; };
  candidate.disenchant.protectionMode = [&](CampaignTaskId id) { CHECK(!burial && id == 6); return 2u; };
  candidate.disenchant.positiveValue[0] = 100;
  candidate.disenchant.negativeValue[0] = 20;
  candidate.disenchant.protectionValue[1] = 50;
  candidate.addMetric = [&](int feature, int measurement, float weight, CampaignWizardScore &score) {
    CHECK(feature == 129 && weight == 5 && measurement == expected && score.input == 0 && score.value == 0);
    ++metricCalls;
    score.value = 0.5f;
  };
  candidate.features = [&](CampaignWizardFeatureSubject first, CampaignWizardFeatureSubject second,
                           std::initializer_list<CampaignStatusFeature> terms, CampaignWizardScore &score) {
    CHECK(score.input == 0);
    if (second.source == Source::target) {
      CHECK(second.id == 3 && second.flag && first.source == Source::opponentContext && first.id == 13);
      termsEqual(terms, {{-6,0.5f},{-7,0.5f},{64,0.5f},{65,0.5f},{60,1},{-66,1},{70,3}});
    } else if (filtered) {
      CHECK(second.source == Source::opponentList && second.id == 11 && first.source == Source::alliedList && first.id == 12);
      termsEqual(terms, {{-1,0.5f},{-2,0.5f},{-6,0.5f},{-7,0.5f},{59,0.5f},{60,0.5f},{64,0.5f},{65,0.5f}});
    } else {
      CHECK(second.source == Source::opponentList && second.id == 11 && first.source == Source::opponentContext && first.id == 13);
      termsEqual(terms, {{59,0.5f},{60,0.5f},{64,0.5f},{65,0.5f}});
    }
    ++featureCalls;
    score.value += 0.25f;
  };
  candidate.finalScore = [&](CampaignTaskId caster, unsigned wanted, unsigned count, CampaignWizardScore score) {
    CHECK(caster == 1 && wanted == spell && count == 1 && score.input == 0 && score.value == 1);
    ++scoreCalls;
    return score.value;
  };

  CHECK(!nextCampaignTerrainCandidate(task, 11, budget, candidate) && nextCalls == 1 && probes == 0);
  CHECK(!nextCampaignTerrainCandidate(task, 10, budget, candidate) && nextCalls == 2 && probes == 1);
  CHECK(task.standGrant == 48 && !task.resetStandSearch && resets == 2 && effects == 0);
  remaining = 1;
  CHECK(nextCampaignTerrainCandidate(task, 10, budget, candidate) && nextCalls == 2 && probes == 2);
  CHECK(effects == 1 && rays == 2 && steps == 2 && metricCalls == 1 && featureCalls == 2 && budget.count == 5);
  saveCampaignTerrainWinner(task);
  CHECK(task.winner && task.winner->aim == aim && task.winner->stand == stand && task.winner->travel == 8);
  CHECK(!nextCampaignTerrainCandidate(task, 10, budget, candidate) && nextCalls == 3 && effects == 1);
  nextCalls = 0;
  affected = 0;
  prepareCampaignTerrainTask(task, source, 8, preparation);
  CHECK(!nextCampaignTerrainCandidate(task, 10, budget, candidate) && scoreCalls == 1 && effects == 1);
  CHECK(task.resetStandSearch && task.standGrant == 50);
  nextCalls = 0;
  affected = 1;
  standAvailable = false;
  prepareCampaignTerrainTask(task, source, 8, preparation);
  CHECK(!nextCampaignTerrainCandidate(task, 10, budget, candidate) && scoreCalls == 1 && effects == 1);
  nextCalls = 0;
  standAvailable = true;
  filtered = 0;
  actors[7].wizard.health = 500;
  if (burial)
    expected = -323;
  prepareCampaignTerrainTask(task, source, 8, preparation);
  CHECK(bool(nextCampaignTerrainCandidate(task, 10, budget, candidate)) == burial);
  CHECK(scoreCalls == (burial ? 2u : 1u) && effects == 2 && rays == 4);
  if (!burial) {
    nextCalls = 0;
    actors[7].wizard.health = 20;
    prepareCampaignTerrainTask(task, source, 8, preparation);
    CHECK(nextCampaignTerrainCandidate(task, 10, budget, candidate) && scoreCalls == 2 && effects == 3);
  }
  CHECK(task.winner->aim == aim && task.winner->stand == stand && budget.count == 5);

  CampaignSphereLifetimeServices lifetime;
  lifetime.dimensions = candidate.dimensions;
  unsigned moved = 0;
  lifetime.snapshotOrder = [](CampaignTaskId caster) { CHECK(caster == 1); return WizardPostMove{2,5,{-1,19,1}}; };
  lifetime.moveToStand = [&](CampaignTaskId caster, Cell pos) {
    CHECK(caster == 1 && pos == stand && !task.issued);
    actors[1].wizard.action = 2;
    actors[1].wizard.motionSpeed = 576;
    ++moved;
  };
  lifetime.actor = [&](CampaignTaskId id) { CHECK(id == 1); return actors[id].wizard; };
  task.issued = true;
  CHECK(installCampaignTerrainLifetime(task, lifetime) == (burial ? 66 : 76) && moved == 1);
  task.scan.wait = 20;
  CHECK(installCampaignTerrainLifetime(task, lifetime) == (burial ? 70 : 80) && moved == 2);

  CampaignTerrainExecutionServices execution;
  auto &world = execution.common;
  world.dimensions = candidate.dimensions;
  world.manaCost = 2;
  world.actor = lifetime.actor;
  unsigned waits = 0, manaRequests = 0, casts = 0, castChecks = 0, restores = 0, clears = 0;
  std::uint32_t mana = 511;
  bool canCast = false;
  world.wait = [&](CampaignTaskId caster, unsigned wanted, unsigned count) {
    CHECK(caster == 1 && wanted == spell && count == 1);
    return waits++ == 0 ? 2 : 0;
  };
  world.mana = [&](CampaignTaskId caster) { CHECK(caster == 1); return mana; };
  world.useMana = [&](CampaignTaskId caster) { CHECK(caster == 1); ++manaRequests; };
  world.canCast = [&](CampaignTaskId caster, unsigned wanted, Cell p, Cell target) {
    CHECK(caster == 1 && wanted == spell && p == stand && target == aim && !task.issued);
    ++castChecks;
    return canCast;
  };
  world.terrainOffset = [&](Cell target) { CHECK(target == aim); return Cell{3,-2,5}; };
  world.castAt = [&](CampaignTaskId caster, unsigned wanted, Cell target) {
    CHECK(caster == 1 && wanted == spell && (target == Cell{35,94,53}) && !task.issued && !clears && !restores);
    ++casts;
  };
  execution.resetDisenchantCounter = [&] { CHECK(!burial && casts == 1 && !restores); ++clears; };
  world.restoreOrder = [&](CampaignTaskId caster, const WizardPostMove &order) {
    CHECK(caster == 1 && order.command == 2 && order.argument == 5 && (order.destination == Cell{15,3,1}));
    CHECK(casts == 1 && clears == (burial ? 0u : 1u));
    ++restores;
  };
  CHECK(executeCampaignTerrainTask(task, execution) && manaRequests == 0);
  CHECK(executeCampaignTerrainTask(task, execution) && manaRequests == 1);
  mana = 512;
  CHECK(executeCampaignTerrainTask(task, execution) && castChecks == 0);
  actors[1].wizard.position = stand;
  CHECK(executeCampaignTerrainTask(task, execution) && castChecks == 0);
  actors[1].wizard.action = 0;
  CHECK(executeCampaignTerrainTask(task, execution) && castChecks == 1 && casts == 0);
  canCast = true;
  CHECK(executeCampaignTerrainTask(task, execution) && castChecks == 2 && casts == 1 && restores == 1 && task.issued);
  CHECK(executeCampaignTerrainTask(task, execution) && waits == 6 && casts == 1);
}
} // namespace

int main() {
  verify(CampaignTerrainSpell::bury, 20);
  verify(CampaignTerrainSpell::disenchant, 22);
  std::cout << "portable campaign terrain-spells: " << checks << " checks\n";
}
