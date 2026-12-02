#include "../reconstruction/creature-ai/owner_campaign_area.hpp"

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

void verify(CampaignAreaSpell selected, unsigned kind) {
  CampaignAreaEvaluator task(selected);
  CHECK(!task.scan.eligible && !task.winner && !task.issued);
  const auto spell = static_cast<unsigned>(selected);
  const bool mist = spell == 77;
  const Cell from{15,3,2}, aim{1,3,3}, stand{14,3,2};
  std::array<CampaignStatusActor,4> actors{};
  actors[1].wizard.position = from;
  actors[1].wizard.owner = 2;
  actors[2].wizard.position = {9,9,3};
  actors[2].wizard.kind = 25;
  actors[3].wizard.position = {2,3,3};
  actors[3].wizard.kind = 5;
  int wait = 7, observed = 2, readinessCalls = 0, preparationAllies = 0;
  CampaignAreaPreparationServices preparation;
  preparation.common.dimensions = {16,16,4};
  preparation.common.availability = [&](CampaignTaskId id, unsigned selected) -> std::optional<int> {
    CHECK(id == 55 && selected == spell);
    ++readinessCalls;
    return wait;
  };
  preparation.common.actor = [&](CampaignTaskId id) { CHECK(id == 1); return actors[id].wizard; };
  preparation.common.count = [&](CampaignTaskId list) { CHECK(list == 10); return observed; };
  preparation.common.begin = [](CampaignTaskId list) { CHECK(list == 10); return 9u; };
  preparation.common.deadline = [&](int tick, unsigned selected, CampaignTaskId id) {
    CHECK(tick == 8 && selected == kind && id == 55);
    return 10;
  };
  preparation.range = 8;
  preparation.nearbyOpponents = [&](unsigned owner, Cell center, unsigned range) {
    CHECK(owner == 2 && center == from && range == 8);
    return 10u;
  };
  preparation.nearbyAllies = [&](unsigned owner, Cell center, unsigned range) {
    CHECK(!mist && owner == 2 && center == from && range == 6);
    ++preparationAllies;
    return 11u;
  };
  CampaignTaskSource source{55, 1, true, false, 1};
  prepareCampaignAreaTask(task, source, 8, preparation);
  CHECK(!task.scan.eligible && !readinessCalls);
  source.hasParent = false;
  wait = std::numeric_limits<int>::max();
  prepareCampaignAreaTask(task, source, 8, preparation);
  CHECK(!task.scan.eligible && readinessCalls == 1);
  wait = 7;
  observed = 0;
  prepareCampaignAreaTask(task, source, 8, preparation);
  CHECK(!task.scan.eligible && preparationAllies == 0);
  observed = 2;
  prepareCampaignAreaTask(task, source, 8, preparation);
  CHECK(task.scan.eligible && task.scan.wait == 7 && task.scan.deadline == 10 && task.advance);
  CHECK(preparationAllies == (mist ? 0 : 1));

  int standCalls = 0, featureCalls = 0, finals = 0, tiles = 0;
  bool yield = true, emptyAllies = false, emptyArea = false, failStand = false;
  CampaignAreaCandidateServices candidate;
  candidate.common.dimensions = preparation.common.dimensions;
  candidate.range = 8;
  candidate.mistDuration = 39;
  candidate.terrorAreaRange = 9;
  candidate.common.actor = [&](CampaignTaskId id) { return actors.at(id); };
  candidate.common.next = [](CampaignTaskId list, CampaignTaskId &cursor) -> std::optional<CampaignTaskId> {
    CHECK(list == 10);
    switch (cursor++) {
      case 9: return 2;
      case 10: return 3;
      default: return std::nullopt;
    }
  };
  candidate.blockedColumn = [](Cell cell) {
    CHECK(cell.z == 4 && (cell.x == 9 || cell.x == 2));
    return cell.x == 9;
  };
  candidate.terrorExcluded = [](CampaignTaskId id) { CHECK(id == 3); return false; };
  candidate.tile = [&](Cell cell) {
    CHECK(cell.x == aim.x && cell.y == aim.y && (cell.z == 2 || cell.z == aim.z));
    ++tiles;
    return CampaignAreaTile{0, 0, cell.z == 2, false};
  };
  candidate.findStand = [&](CampaignTaskId id, unsigned selected, Cell origin, Cell target,
                            CampaignWizardBudget &, int &grant, bool &reset) -> std::optional<CampaignSphereStand> {
    CHECK(id == 1 && selected == spell && origin == from && target == aim);
    CHECK((reset && grant == 50) || (!reset && grant == 48));
    ++standCalls;
    grant -= 2;
    reset = false;
    if (failStand)
      return std::nullopt;
    return CampaignSphereStand{stand, 8, false};
  };
  candidate.remaining = [&](const CampaignWizardBudget &) { return yield ? 0 : 1; };
  candidate.affectedOpponents = [&](unsigned owner, unsigned selected, Cell target, unsigned range) {
    CHECK(owner == 2 && selected == spell && target == aim && range == (mist ? 7u : 9u));
    return 12u;
  };
  candidate.affectedAllies = [&](unsigned owner, Cell target, unsigned range) {
    CHECK(mist && owner == 2 && target == aim && range == 7);
    return 13u;
  };
  candidate.casterContext = [](CampaignTaskId id) { CHECK(id == 1); return 14u; };
  candidate.common.count = [&](CampaignTaskId list) {
    CHECK(list == 12 || (mist && list == 13));
    return list == 12 ? int(!emptyArea) : int(!emptyAllies);
  };
  candidate.common.features = [&](CampaignWizardFeatureSubject first, CampaignWizardFeatureSubject second,
                                  std::initializer_list<CampaignStatusFeature> terms, CampaignWizardScore &score) {
    CHECK(second.source == Source::opponentList && second.id == 12 && score.value == 0 && score.input == 0);
    if (!mist) {
      CHECK(first.source == Source::alliedList && first.id == 11);
      termsEqual(terms, {{59,7},{60,2},{64,2},{65,1},{70,5},{-85,5},{-1,5},{-6,2},{-7,1}});
    } else if (emptyAllies) {
      CHECK(first.source == Source::opponentContext && first.id == 14);
      termsEqual(terms, {{59,7},{60,2},{62,2},{63,1},{70,5},{-71,5}});
    } else {
      CHECK(first.source == Source::alliedList && first.id == 13);
      termsEqual(terms, {{-1,8},{-2,2},{-4,2},{-5,1},{-12,6},{13,5},
                         {59,7},{60,2},{62,2},{63,1},{70,5},{-71,4}});
    }
    ++featureCalls;
    score.value = 0.25f;
    score.input = 4;
  };
  candidate.addMetric = [&](int feature, int distance, float weight, CampaignWizardScore &score) {
    CHECK(!mist && feature == -128 && distance == 9 && weight == 2 && score.value == 0.25f);
    score.value += 0.25f;
  };
  candidate.pressured = [&](CampaignTaskId id) { CHECK(!mist && id == 1); return false; };
  candidate.pressureFlag = [&](CampaignTaskId id) { CHECK(!mist && id == 1); return true; };
  candidate.common.finalScore = [&](CampaignTaskId id, unsigned selected, unsigned count, CampaignWizardScore score) {
    CHECK(id == 1 && selected == spell && count == 1 && score.input == 4);
    ++finals;
    return score.value;
  };
  CampaignWizardBudget budget{10,0,5};
  CHECK(!nextCampaignAreaCandidate(task, 11, budget, candidate) && task.observation == 2 && tiles == 0);
  CHECK(!nextCampaignAreaCandidate(task, 10, budget, candidate) && task.observation == 3);
  CHECK(task.standGrant == 48 && !task.resetStandSearch && budget.count == 5 && tiles == 2);
  yield = false;
  CHECK(nextCampaignAreaCandidate(task, 10, budget, candidate) == (mist ? 0.25f : 0.6f));
  CHECK(standCalls == 2 && featureCalls == 1 && finals == 1 && budget.count == 4);
  CHECK(task.candidate && task.candidate->stand == stand && task.candidate->aim == aim && task.candidate->travel == 8);
  saveCampaignAreaWinner(task);
  CHECK(!nextCampaignAreaCandidate(task, 10, budget, candidate) && task.winner && task.winner->travel == 8);
  prepareCampaignAreaTask(task, source, 8, preparation);
  emptyArea = true;
  CHECK(!nextCampaignAreaCandidate(task, 10, budget, candidate) && task.winner->aim == aim);
  CHECK(budget.count == 3 && finals == 1 && task.standGrant == 50 && task.resetStandSearch);
  prepareCampaignAreaTask(task, source, 8, preparation);
  emptyArea = false;
  failStand = true;
  CHECK(!nextCampaignAreaCandidate(task, 10, budget, candidate) && budget.count == 3 && task.resetStandSearch);
  prepareCampaignAreaTask(task, source, 8, preparation);
  candidate.range = 1;
  const int priorProbes = standCalls;
  CHECK(!nextCampaignAreaCandidate(task, 10, budget, candidate) && standCalls == priorProbes && budget.count == 3);
  if (mist) {
    failStand = false;
    candidate.range = 8;
    emptyAllies = true;
    prepareCampaignAreaTask(task, source, 8, preparation);
    CHECK(nextCampaignAreaCandidate(task, 10, budget, candidate) == 0.25f && finals == 2);
  }

  CampaignSphereLifetimeServices lifetime;
  lifetime.snapshotOrder = [](CampaignTaskId id) {
    CHECK(id == 1);
    return WizardPostMove{2, 5, {-1,19,1}};
  };
  lifetime.moveToStand = [&](CampaignTaskId id, Cell position) {
    CHECK(id == 1 && position == stand && !task.issued);
    actors[1].wizard.action = 2;
    actors[1].wizard.motionSpeed = 576;
  };
  lifetime.actor = preparation.common.actor;
  task.issued = true;
  CHECK(installCampaignAreaLifetime(task, lifetime) == 46 && !task.issued);
  task.scan.wait = 20;
  CHECK(installCampaignAreaLifetime(task, lifetime) == 50);

  int waits = 0, manaCalls = 0, casts = 0, restores = 0, admitted = 0, usedMana = 0;
  unsigned mana = 511;
  bool allow = false;
  CampaignAreaExecutionServices execution;
  execution.dimensions = preparation.common.dimensions;
  execution.manaCost = 2;
  execution.wait = [&](CampaignTaskId id, unsigned selected, unsigned count) {
    CHECK(id == 1 && selected == spell && count == 1);
    return waits++ == 0 ? 2 : 0;
  };
  execution.mana = [&](CampaignTaskId id) { CHECK(id == 1); ++manaCalls; return mana; };
  execution.useMana = [&](CampaignTaskId id) { CHECK(id == 1); ++usedMana; };
  execution.actor = preparation.common.actor;
  execution.canCast = [&](CampaignTaskId id, unsigned selected, Cell origin, Cell target) {
    CHECK(id == 1 && selected == spell && origin == stand && target == aim);
    ++admitted;
    return allow;
  };
  execution.terrainOffset = [&](Cell target) {
    CHECK(target == aim);
    return Cell{3,-2,5};
  };
  execution.castAt = [&](CampaignTaskId id, unsigned selected, Cell point) {
    CHECK(id == 1 && selected == spell && (point == Cell{35,94,53}) && !restores);
    ++casts;
  };
  execution.restoreOrder = [&](CampaignTaskId id, const WizardPostMove &order) {
    CHECK(id == 1 && order.command == 2 && order.argument == 5 && (order.destination == Cell{15,3,1}) && casts == 1);
    ++restores;
  };
  CHECK(executeCampaignAreaTask(task, execution) && !manaCalls && !casts);
  CHECK(executeCampaignAreaTask(task, execution) && usedMana == 1 && !casts);
  mana = 512;
  CHECK(executeCampaignAreaTask(task, execution) && !admitted && !casts);
  actors[1].wizard.position = stand;
  CHECK(executeCampaignAreaTask(task, execution) && !admitted && !casts);
  actors[1].wizard.action = 0;
  CHECK(executeCampaignAreaTask(task, execution) && admitted == 1 && !casts);
  allow = true;
  CHECK(executeCampaignAreaTask(task, execution) && admitted == 2 && casts == 1 && restores == 1 && task.issued);
  CHECK(executeCampaignAreaTask(task, execution) && waits == 6 && casts == 1 && restores == 1);
}

} // namespace

int main() {
  verify(CampaignAreaSpell::magicMist, 42);
  verify(CampaignAreaSpell::terror, 41);
  std::cout << "portable campaign area: " << checks << " checks\n";
}
