#include "../reconstruction/creature-ai/owner_campaign_ground_effects.hpp"

#include <array>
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
  for (const auto term : actual) {
    CHECK(term.id == want->id && term.weight == want->weight);
    ++want;
  }
}

void verify(CampaignGroundEffectSpell selected, unsigned kind, int margin) {
  CampaignGroundEffectEvaluator task(selected);
  const unsigned spell = static_cast<unsigned>(selected);
  const bool sloth = spell == 68;
  constexpr Cell from{31,3,2}, aim{7,3,3}, stand{30,3,2}, upperCenter{7,3,6}, enemy{8,3,3};
  constexpr CampaignTaskId caster = 1, target = 2, victim = 3, friendly = 4;
  constexpr CampaignTaskId observed = 10, context = 11, filtered = 12, nearAllies = 13, opponents = 14, allies = 15;
  std::array<CampaignGroundEffectActor, 5> actors{};
  actors[caster].wizard.owner = 2;
  actors[caster].wizard.position = {-1,3,2};
  actors[target].wizard.position = enemy;
  actors[victim].creatureType = 15;
  actors[victim].wizard.health = 80;
  actors[friendly].wizard.health = 30;

  int preparedCount = 0, areaCount = 1, allyCount = 1, wait = 7, time = 0, benefit = 108;
  unsigned nextCalls = 0, searches = 0, metrics = 0, features = 0, finals = 0, riskCalls = 0, supportCalls = 0;
  bool standFound = true, hazard = false, supported = true, pressured = false, pressureFlag = false;
  int expectedBudgetCount = 5;
  CampaignTaskSource source{7, 1, false, false, caster};
  CampaignWizardBudget budget{10,0,5};
  CampaignGroundEffectPreparationServices prep;
  prep.common.dimensions = {32,16,8};
  prep.common.availability = [&](CampaignTaskId id, unsigned selectedSpell) {
    CHECK(id == 7 && selectedSpell == spell);
    return std::optional<int>(wait);
  };
  prep.common.actor = [&](CampaignTaskId id) {
    CHECK(id == caster);
    return actors[id].wizard;
  };
  prep.common.count = [&](CampaignTaskId list) { CHECK(list == observed); return preparedCount; };
  prep.common.begin = [&](CampaignTaskId list) { CHECK(list == observed); return 0u; };
  prep.common.deadline = [&](int tick, unsigned id, CampaignTaskId taskId) {
    CHECK(tick == 8 && id == kind && taskId == 7 && task.scan.eligible);
    return 10;
  };
  prep.castRange = 12;
  prep.nearbyOpponents = [&](unsigned owner, Cell cell, std::uint32_t radius) {
    CHECK(owner == 2 && cell == from && radius == 12);
    return observed;
  };
  prep.nearbyAllies = [&](unsigned owner, Cell cell, std::uint32_t radius) {
    CHECK(owner == 2 && cell == from && radius == 6 && task.filteredContext == filtered);
    return nearAllies;
  };
  prep.casterContext = [&](CampaignTaskId id) { CHECK(id == caster); return context; };
  prep.filterActors = [&](CampaignTaskId list) { CHECK(list == context); return filtered; };

  CampaignGroundEffectCandidateServices s;
  s.dimensions = prep.common.dimensions;
  s.castRange = prep.castRange;
  s.slothFineRadius = 127;
  s.actor = [&](CampaignTaskId id) { return actors.at(id); };
  s.tile = [&](Cell cell) {
    const bool upperTerrain = cell.x == 7 && cell.y == 3 && (cell.z == 4 || cell.z == 5 || cell.z == 7);
    return CampaignAreaTile{upperTerrain ? 2u : 0u,0,cell.z == 2,cell.z == 4};
  };
  s.hasSupport = [&](CampaignTaskId id, Cell cell) {
    CHECK(id == target && cell.z == 3);
    ++supportCalls;
    return supported;
  };
  s.canOccupy = [&](CampaignTaskId id, Cell cell) { CHECK(id == target && cell.z == 3); return true; };
  s.onBoundary = [&](CampaignTaskId id, Cell cell) { CHECK(id == target && cell.z == 3); return false; };
  s.casterInEffect = [&](CampaignTaskId id, Cell cell, std::uint32_t radius) {
    CHECK(!sloth && id == caster && cell == actors[target].wizard.position && radius == 5);
    ++riskCalls;
    return hazard;
  };
  s.begin = [&](CampaignTaskId list) { CHECK(!sloth && (list == allies || list == opponents)); return 0u; };
  s.next = [&](CampaignTaskId list, CampaignTaskId &cursor) -> std::optional<CampaignTaskId> {
    const auto index = cursor++;
    if (list == observed) {
      ++nextCalls;
      if (!index)
        return target;
    } else {
      CHECK(!sloth && (list == allies || list == opponents));
      if (!index)
        return list == allies ? friendly : victim;
    }
    return std::nullopt;
  };
  s.count = [&](CampaignTaskId list) {
    CHECK(list == opponents || list == nearAllies);
    return list == opponents ? areaCount : allyCount;
  };
  s.findStand = [&](CampaignTaskId id, unsigned selectedSpell, Cell start, Cell cell,
                    CampaignWizardBudget &visit, int &grant, bool &reset) -> std::optional<CampaignSphereStand> {
    CHECK(id == caster && selectedSpell == spell && start == from && cell == aim && &visit == &budget);
    CHECK(visit.count == expectedBudgetCount && grant == (reset ? 50 : 48));
    ++searches;
    grant -= 2;
    reset = false;
    if (standFound)
      return CampaignSphereStand{stand,8,false};
    return std::nullopt;
  };
  s.remaining = [&](const CampaignWizardBudget &visit) { CHECK(visit.count == expectedBudgetCount); return time; };
  s.slothOpponents = [&](CampaignTaskId id, Cell cell, std::uint32_t radius) {
    CHECK(sloth && id == caster && cell == aim && radius == 3 && budget.count == expectedBudgetCount - 1);
    return opponents;
  };
  s.slothAllies = [&](CampaignTaskId id, Cell cell, std::uint32_t radius) {
    CHECK(sloth && id == caster && cell == aim && radius == 3 && budget.count == expectedBudgetCount - 1);
    return allies;
  };
  s.tornadoOpponents = [&](unsigned owner, Cell cell, std::uint32_t radius) {
    CHECK(!sloth && owner == 2 && cell == upperCenter && radius == 5 && budget.count == expectedBudgetCount - 1);
    return opponents;
  };
  s.tornadoOwned = [&](unsigned owner, Cell cell, std::uint32_t radius) {
    CHECK(!sloth && owner == 2 && cell == upperCenter && radius == 5 && budget.count == expectedBudgetCount - 1);
    return allies;
  };
  s.casterContext = prep.casterContext;
  s.pressured = [&](CampaignTaskId id) { CHECK(sloth && id == caster); return pressured; };
  s.pressureFlag = [&](CampaignTaskId id) { CHECK(sloth && id == caster && !pressured); return pressureFlag; };
  s.addMetric = [&](int feature, int measurement, float weight, CampaignWizardScore &score) {
    if (feature == 129) {
      CHECK(!sloth && measurement == benefit && weight == 3 && score.value == 0 && score.input == 0);
      score = {0.125f, 3};
    } else {
      CHECK(feature == (sloth ? -128 : 128) && measurement == 33 && weight == (sloth ? 1 : 2));
      CHECK(score.value == (sloth ? 0.25f : 0.375f) && score.input == (sloth ? 2 : 5));
      score.value += 0.25f;
      score.input += weight;
    }
    ++metrics;
  };
  s.features = [&](CampaignWizardFeatureSubject first, CampaignWizardFeatureSubject second,
                   std::initializer_list<CampaignStatusFeature> terms, CampaignWizardScore &score) {
    CHECK(second.source == Source::opponentList);
    if (second.id == opponents) {
      CHECK(first.source == Source::alliedList && first.id == allies && score.value == (sloth ? 0.0f : 0.125f));
      if (sloth)
        termsEqual(terms, {{-1,5},{-2,1},{-4,4},{-5,4},{-12,4},{59,5},{60,1},{62,3},{63,3},{70,3}});
      else
        termsEqual(terms, {{-1,3},{-2,1},{-4,2},{-5,2},{-70,5},{59,2},{60,1},{62,2},{63,2},{70,4}});
    } else {
      CHECK(second.id == filtered && score.value == (sloth ? 0.125f : 0.25f));
      if (allyCount) {
        CHECK(first.source == Source::alliedList && first.id == nearAllies);
        termsEqual(terms, {{-1,0.5f},{-2,0.5f},{-6,0.5f},{-7,0.5f},{59,0.5f},{60,0.5f},{64,0.5f},{65,0.5f}});
      } else {
        CHECK(first.source == Source::opponentContext && first.id == context);
        termsEqual(terms, {{59,0.5f},{60,0.5f},{64,0.5f},{65,0.5f}});
      }
    }
    score.value += 0.125f;
    score.input += 1;
    ++features;
  };
  s.finalScore = [&](CampaignTaskId id, unsigned selectedSpell, unsigned count, CampaignWizardScore score) {
    CHECK(id == caster && selectedSpell == spell && count == 1 && score.input == (sloth ? 3 : 7));
    ++finals;
    return score.value;
  };

  const auto prepare = [&] { prepareCampaignGroundEffectTask(task, source, 8, prep); };
  const auto next = [&](int tick = 10) { return nextCampaignGroundEffectCandidate(task, tick, budget, s); };
  const auto resetBudget = [&] { budget.count = expectedBudgetCount; };
  source.hasParent = true;
  prepare();
  CHECK(!task.scan.eligible && !next() && !nextCalls);
  source.hasParent = false;
  wait = std::numeric_limits<int>::max();
  prepare();
  CHECK(!task.scan.eligible);
  wait = 7;
  prepare();
  CHECK(!task.scan.eligible);
  preparedCount = 2;
  prepare();
  CHECK(task.scan.eligible && task.scan.deadline == 10 && task.scan.caster == caster);
  CHECK(!next(11) && nextCalls == 1 && !searches);
  CHECK(!next() && nextCalls == 1 && searches == 1 && task.standGrant == 48 && budget.count == 5);
  time = 1;
  CHECK(next() == (sloth ? 0.5f : 0.625f) && nextCalls == 1 && searches == 2 && budget.count == 4);
  CHECK(metrics == (sloth ? 1u : 2u) && features == 2 && finals == 1);
  saveCampaignGroundEffectWinner(task);
  CHECK(task.winner->aim == aim && task.winner->stand == stand && task.winner->travel == 8);
  CHECK(!next() && nextCalls == 2 && budget.count == 4);

  resetBudget();
  actors[target].slothExcluded = actors[target].tornadoExcluded = true;
  const auto oldRiskCalls = riskCalls;
  prepare();
  CHECK(!next() && searches == 2 && riskCalls == oldRiskCalls && budget.count == 5);
  actors[target].slothExcluded = actors[target].tornadoExcluded = false;
  supported = false;
  prepare();
  CHECK(!next() && searches == 2 && supportCalls == 3 && budget.count == 5);
  supported = true;
  standFound = false;
  prepare();
  CHECK(!next() && searches == 3 && budget.count == 5 && task.standGrant == 50);
  standFound = true;
  areaCount = 0;
  prepare();
  CHECK(!next() && searches == 4 && budget.count == 4 && task.standGrant == 50 && finals == 1);
  resetBudget();
  areaCount = 1;
  allyCount = 0;
  if (sloth) {
    pressureFlag = true;
    prepare();
    CHECK(next() == 0.6f && finals == 2 && budget.count == 4);
    resetBudget();
    pressured = true;
    prepare();
    CHECK(next() == 0.6f && finals == 3 && budget.count == 4);
  } else {
    hazard = true;
    prepare();
    CHECK(!next() && searches == 4 && budget.count == 5);
    hazard = false;
    actors[target].wizard.position.x = 7;
    prepare();
    CHECK(!next() && searches == 4 && budget.count == 5);
    actors[target].wizard.position = enemy;
    actors[victim].creatureType = 5;
    actors[friendly].creatureType = 15;
    prepare();
    CHECK(!next() && searches == 5 && finals == 1 && budget.count == 4);
    resetBudget();
    actors[friendly].wizard.health = 9;
    benefit = 16;
    prepare();
    CHECK(next() == 0.625f && finals == 2 && searches == 6 && budget.count == 4);
  }

  CampaignSphereLifetimeServices lifetime;
  unsigned moved = 0;
  lifetime.snapshotOrder = [&](CampaignTaskId id) {
    CHECK(id == caster);
    return WizardPostMove{2,5,{-1,19,1}};
  };
  lifetime.moveToStand = [&](CampaignTaskId id, Cell cell) {
    CHECK(id == caster && cell == stand && !task.issued);
    actors[id].wizard.action = 2;
    actors[id].wizard.motionSpeed = 576;
    ++moved;
  };
  lifetime.actor = prep.common.actor;
  task.issued = true;
  CHECK(installCampaignGroundEffectLifetime(task, lifetime) == 16 + margin && !task.issued && moved == 1);
  task.scan.wait = 20;
  CHECK(installCampaignGroundEffectLifetime(task, lifetime) == 20 + margin && moved == 2);

  unsigned mana = 511, waits = 0, inventories = 0, allowed = 0, casts = 0, restores = 0;
  bool permit = false;
  CampaignAreaExecutionServices execution;
  execution.dimensions = s.dimensions;
  execution.manaCost = 2;
  execution.wait = [&](CampaignTaskId id, unsigned selectedSpell, unsigned count) {
    CHECK(id == caster && selectedSpell == spell && count == 1);
    return waits++ == 0 ? 2 : 0;
  };
  execution.mana = [&](CampaignTaskId id) { CHECK(id == caster); return mana; };
  execution.actor = prep.common.actor;
  execution.useMana = [&](CampaignTaskId id) { CHECK(id == caster); ++inventories; };
  execution.canCast = [&](CampaignTaskId id, unsigned selectedSpell, Cell start, Cell cell) {
    CHECK(id == caster && selectedSpell == spell && start == stand && cell == aim);
    ++allowed;
    return permit;
  };
  execution.terrainOffset = [&](Cell cell) { CHECK(cell == aim); return Cell{3,-2,5}; };
  execution.castAt = [&](CampaignTaskId id, unsigned selectedSpell, Cell cell) {
    CHECK((id == caster && selectedSpell == spell && cell == Cell{227,94,53} && !restores));
    ++casts;
  };
  execution.restoreOrder = [&](CampaignTaskId id, const WizardPostMove &order) {
    CHECK((id == caster && order.command == 2 && order.argument == 5 && order.destination == Cell{31,3,1} && casts));
    ++restores;
  };
  const auto execute = [&] { return executeCampaignGroundEffectTask(task, execution); };
  CHECK(execute() && !inventories && !casts);
  CHECK(execute() && inventories == 1 && !casts);
  mana = 512;
  CHECK(execute() && !allowed && !casts);
  actors[caster].wizard.position = stand;
  CHECK(execute() && !allowed && !casts);
  actors[caster].wizard.action = 0;
  CHECK(execute() && allowed == 1 && !casts);
  permit = true;
  CHECK(execute() && task.issued && allowed == 2 && casts == 1 && restores == 1);
  CHECK(execute() && waits == 6 && casts == 1 && restores == 1);
}
} // namespace

int main() {
  verify(CampaignGroundEffectSpell::sloth, 33, 50);
  verify(CampaignGroundEffectSpell::tornado, 40, 60);
  std::cout << "portable campaign ground-effects: " << checks << " checks\n";
}
