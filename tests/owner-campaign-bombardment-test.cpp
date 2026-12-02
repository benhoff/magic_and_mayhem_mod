#include "../reconstruction/creature-ai/owner_campaign_bombardment.hpp"

#include <cstdlib>
#include <iostream>
#include <limits>

using namespace mnm::reconstruction::combat;

namespace {
unsigned checks = 0;
#define CHECK(...) do { if (!(__VA_ARGS__)) { std::cerr << __LINE__ << ": " << #__VA_ARGS__ << '\n'; std::exit(1); } ++checks; } while (0)

void termsEqual(std::initializer_list<CampaignStatusFeature> actual,
                std::initializer_list<CampaignStatusFeature> expected) {
  CHECK(actual.size() == expected.size());
  auto reference = expected.begin();
  for (const auto &term : actual) {
    CHECK(term.id == reference->id && term.weight == reference->weight);
    ++reference;
  }
}

void verify(CampaignBombardmentSpell family, unsigned kind) {
  using Subject = CampaignWizardFeatureSource;
  const auto spell = static_cast<unsigned>(family);
  const bool meteor = family == CampaignBombardmentSpell::meteorShower;
  const Cell from{15,3,2}, structure{2,3,2}, blockedStructure{3,3,2}, firstRegional{6,3,3}, secondRegional{7,3,3};
  const Cell forbidden{4,3,2}, overlap{1,8,2}, self{4,7,2}, emptyRegion{2,8,2};
  CampaignTaskSource source{11,1,false,false,1};
  CampaignWizardActor actor;
  actor.position = {-1,3,2};
  actor.owner = 2;
  actor.action = 2;
  CampaignBombardmentEvaluator task(family);
  int wait = 7, regionalCount = 0, observedCount = 0;
  unsigned regionBuilds = 0, observedBuilds = 0, deadlines = 0, fallbackQueries = 0;

  CampaignBombardmentPreparationServices prepare;
  prepare.castRange = 8;
  prepare.common.dimensions = {16,16,5};
  prepare.common.availability = [&](CampaignTaskId id, unsigned wanted) {
    CHECK(id == 11 && wanted == spell);
    return wait;
  };
  prepare.common.actor = [&](CampaignTaskId id) { CHECK(id == 1); return actor; };
  prepare.regionalObservations = [&](unsigned owner, int tick) {
    CHECK(owner == 2 && tick == 8);
    ++regionBuilds;
    return 20u;
  };
  prepare.common.count = [&](CampaignTaskId list) { CHECK(list == 20); return regionalCount; };
  prepare.countEffects = [&](unsigned owner, Cell center, unsigned range, bool opposing) {
    CHECK(owner == 2 && center == from && range == 8 && opposing);
    ++fallbackQueries;
    return observedCount;
  };
  prepare.common.begin = [](CampaignTaskId list) { CHECK(list == 20); return 0u; };
  prepare.observedEffects = [&] { ++observedBuilds; return std::vector<CampaignTaskId>{10,11,12,13,14}; };
  prepare.common.deadline = [&](int tick, unsigned wanted, CampaignTaskId id) {
    CHECK(tick == 8 && wanted == kind && id == 11);
    ++deadlines;
    return 10;
  };
  source.hasParent = true;
  prepareCampaignBombardmentTask(task, source, 8, prepare);
  CHECK(!task.scan.eligible && !regionBuilds);
  source.hasParent = false;
  wait = std::numeric_limits<int>::max();
  prepareCampaignBombardmentTask(task, source, 8, prepare);
  CHECK(!task.scan.eligible && !regionBuilds);
  wait = 7;
  prepareCampaignBombardmentTask(task, source, 8, prepare);
  CHECK(!task.scan.eligible && regionBuilds == 1 && !observedBuilds);
  observedCount = 1;
  prepareCampaignBombardmentTask(task, source, 8, prepare);
  CHECK(task.scan.eligible && task.scan.wait == 7 && task.scan.deadline == 10 && task.pendingEffects.size() == 5);
  CHECK(fallbackQueries == 2 && observedBuilds == 1 && deadlines == 1);
  regionalCount = 1;
  prepareCampaignBombardmentTask(task, source, 8, prepare);
  CHECK(task.scan.eligible && fallbackQueries == 2 && observedBuilds == 2 && deadlines == 2);

  CampaignBombardmentCandidateServices candidate;
  candidate.dimensions = prepare.common.dimensions;
  candidate.radius = candidate.damage = 5;
  candidate.actor = prepare.common.actor;
  unsigned tileCalls = 0, opponentCounts = 0, selfQueries = 0, effectReads = 0, metricCalls = 0, finalCalls = 0;
  Cell current{};
  bool region = false;
  CampaignWizardBudget budget{10,0,5};
  candidate.effect = [&](CampaignTaskId id, unsigned owner) {
    CHECK(id == 14 - effectReads++ && owner == 2);
    switch (id) {
      case 14: return CampaignBombardmentEffect{structure, 88, true, false};
      case 13: return CampaignBombardmentEffect{structure, 69, false, false};
      case 12: return CampaignBombardmentEffect{structure, 70, true, true};
      case 11: return CampaignBombardmentEffect{blockedStructure, 70, true, false};
      default: return CampaignBombardmentEffect{structure, 69, true, false};
    }
  };
  candidate.tile = [&](Cell point) {
    CHECK((point.x == blockedStructure.x || point.x == structure.x) && point.y == 3 && point.z >= 3 && point.z <= 4);
    ++tileCalls;
    return CampaignAreaTile{0,0,true,point.x == blockedStructure.x};
  };
  candidate.activeCenters = [&](unsigned wanted) {
    CHECK(wanted == spell);
    return std::vector<Cell>{{15,8,4}};
  };
  candidate.canCast = [&](CampaignTaskId id, unsigned wanted, Cell start, Cell aim) {
    CHECK(id == 1 && wanted == spell && start == from);
    current = aim;
    return !(aim == forbidden);
  };
  candidate.casterInEffect = [&](CampaignTaskId id, Cell aim, unsigned radius) {
    CHECK(id == 1 && aim == current && radius == 5 && !(aim == overlap));
    ++selfQueries;
    return aim == self;
  };
  const std::vector<Cell> regions{{8,3,2},forbidden,overlap,self,emptyRegion,firstRegional,secondRegional};
  candidate.nextRegion = [&](CampaignTaskId list, CampaignTaskId &cursor) -> std::optional<Cell> {
    CHECK(list == 20);
    if (cursor == regions.size())
      return std::nullopt;
    return regions[cursor++];
  };
  candidate.affectedOpponents = [&](unsigned owner, Cell aim, unsigned radius) {
    CHECK(owner == 2 && aim == current && radius == 5);
    return 30u;
  };
  candidate.affectedAllies = [&](unsigned owner, Cell aim, unsigned radius) {
    CHECK(owner == 2 && aim == current && radius == 5);
    return 31u;
  };
  candidate.count = [&](CampaignTaskId list) {
    CHECK(list == 30 || list == 31);
    if (list == 30) {
      CHECK(region);
      if (current == emptyRegion)
        CHECK(budget.count == 3);
      ++opponentCounts;
      return current == emptyRegion ? 0 : 2;
    }
    return current == firstRegional ? 1 : 0;
  };
  candidate.countEffects = [&](unsigned owner, Cell aim, unsigned radius, bool opposing) {
    CHECK(owner == 2 && aim == current && radius == 5);
    return opposing ? 3 : 1;
  };
  candidate.addMetric = [&](int feature, int amount, float weight, CampaignWizardScore &score) {
    CHECK(feature == 129 && amount == (region ? 35 : 15) && weight == (region && meteor ? 3 : 5));
    CHECK(score.value == 0 && score.input == 0);
    CHECK(budget.count == (region ? (current == firstRegional ? 2 : 1) : 5));
    ++metricCalls;
    score.input = 4;
    score.value = 0.5f;
  };
  candidate.casterContext = [](CampaignTaskId id) { CHECK(id == 1); return 32u; };
  candidate.features = [&](CampaignWizardFeatureSubject lhs, CampaignWizardFeatureSubject rhs,
                           std::initializer_list<CampaignStatusFeature> terms, CampaignWizardScore &score) {
    CHECK(rhs.source == Subject::opponentList && rhs.id == 30 && score.value == 0.5f && score.input == 4);
    if (current == firstRegional) {
      CHECK(lhs.source == Subject::alliedList && lhs.id == 31);
      if (meteor)
        termsEqual(terms, {{-20,3},{-1,3},{-2,1},{-6,1},{-7,1},{-12,3},{3,1},{78,3},{59,3},{60,1},{64,1},{65,1},{70,3},{-61,1}});
      else
        termsEqual(terms, {{-20,3},{-1,3},{-2,1},{-6,1},{-7,1},{-12,3},{78,3},{59,3},{60,1},{64,1},{65,1},{70,3}});
    } else {
      CHECK(lhs.source == Subject::opponentContext && lhs.id == 32);
      if (region && meteor)
        termsEqual(terms, {{78,3},{59,3},{60,1},{62,1},{63,1},{70,3},{-61,2}});
      else
        termsEqual(terms, {{78,3},{59,3},{60,1},{62,1},{63,1},{70,3}});
    }
    score.value = region ? 1.05f : 0.75f;
  };
  candidate.begin = [](CampaignTaskId list) { CHECK(list == 30 || list == 31); return 0u; };
  candidate.next = [&](CampaignTaskId list, CampaignTaskId &cursor) -> std::optional<CampaignTaskId> {
    CHECK(region);
    if (list == 30 && cursor < 2)
      return 40 + cursor++;
    if (list == 31 && current == firstRegional && cursor++ == 0)
      return 42;
    return std::nullopt;
  };
  candidate.stance = [](CampaignTaskId id) { CHECK(id >= 40 && id <= 42); return id == 41 ? 1 : 6; };
  candidate.finalScore = [&](CampaignTaskId id, unsigned wanted, unsigned count, CampaignWizardScore score) {
    CHECK(id == 1 && wanted == spell && count == 1 && score.input == 4);
    CHECK(budget.count == (region ? (current == firstRegional ? 2 : 1) : 4));
    CHECK(region || task.pendingEffects.size() == 1);
    ++finalCalls;
    if (!region)
      CHECK(score.value == 0.75f);
    else if (meteor)
      CHECK(score.value == 1.0f);
    else
      CHECK(score.value > 1.0f && score.value < 1.12f);
    return score.value;
  };

  CHECK(!nextCampaignBombardmentCandidate(task, 11, budget, candidate));
  CHECK(task.scan.cursor == 1 && effectReads == 0 && budget.count == 5);
  CHECK(nextCampaignBombardmentCandidate(task, 10, budget, candidate) == 0.75f);
  CHECK(task.candidate == structure && effectReads == 5 && tileCalls == 3 && selfQueries == 1 && task.pendingEffects.empty());
  saveCampaignBombardmentWinner(task);
  region = true;
  CHECK(nextCampaignBombardmentCandidate(task, 10, budget, candidate));
  CHECK(task.candidate == firstRegional && budget.count == 2 && opponentCounts == 2 && selfQueries == 4);
  CHECK(nextCampaignBombardmentCandidate(task, 10, budget, candidate));
  CHECK(!nextCampaignBombardmentCandidate(task, 10, budget, candidate));
  CHECK(task.candidate == secondRegional && task.winner == structure && budget.count == 1 && metricCalls == 3 && finalCalls == 3);

  task.issued = true;
  CHECK(installCampaignBombardmentLifetime(task) == 17 && !task.issued);
  CampaignBombardmentExecutionServices execute;
  execute.dimensions = prepare.common.dimensions;
  execute.actor = prepare.common.actor;
  execute.manaCost = 2;
  unsigned waits = 0, requests = 0, admissions = 0, casts = 0, mana = 511;
  execute.wait = [&](CampaignTaskId id, unsigned wanted, unsigned count) {
    CHECK(id == 1 && wanted == spell && count == 1);
    return waits++ == 0 ? 1 : 0;
  };
  execute.mana = [&](CampaignTaskId id) { CHECK(id == 1); return mana; };
  execute.useMana = [&](CampaignTaskId id) { CHECK(id == 1); ++requests; };
  execute.canCast = [&](CampaignTaskId id, unsigned wanted, Cell start, Cell aim) {
    CHECK(id == 1 && wanted == spell && start == from && aim == structure);
    return ++admissions > 1;
  };
  execute.castAt = [&](CampaignTaskId id, unsigned wanted, Cell center) {
    CHECK(id == 1 && wanted == spell && (center == Cell{80,112,40}) && !task.issued);
    ++casts;
  };
  CHECK(executeCampaignBombardmentTask(task, execute) && requests == 0);
  CHECK(executeCampaignBombardmentTask(task, execute) && requests == 1);
  mana = 512;
  CHECK(executeCampaignBombardmentTask(task, execute) && !task.issued && admissions == 1);
  CHECK(executeCampaignBombardmentTask(task, execute) && task.issued && admissions == 2 && casts == 1);
  CHECK(executeCampaignBombardmentTask(task, execute) && waits == 4 && casts == 1);
}
} // namespace

int main() {
  verify(CampaignBombardmentSpell::stormLightning, 50);
  verify(CampaignBombardmentSpell::meteorShower, 18);
  std::cout << "portable campaign bombardment: " << checks << " checks\n";
}
