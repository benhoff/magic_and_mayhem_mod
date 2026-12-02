#include "../reconstruction/creature-ai/owner_campaign_summon_effects.hpp"

#include <cmath>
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
  auto entry = expected.begin();
  for (const auto &term : actual) {
    CHECK(term.id == entry->id && term.weight == entry->weight);
    ++entry;
  }
}

void verify(CampaignSummonEffectSpell selected, unsigned kind) {
  using Source = CampaignWizardFeatureSource;
  const bool fear = selected == CampaignSummonEffectSpell::totemOfFear;
  const auto spell = static_cast<unsigned>(selected);
  const Cell from{15,3,2}, far{7,10,3}, overlap{0,12,3}, start{3,3,3}, main{4,3,3}, refused{5,4,3},
      empty{5,5,3}, second{5,3,3}, stand{14,3,2}, fine{131,94,53};
  CampaignTaskSource source{11,1,false,false,1};
  CampaignWizardActor caster;
  caster.position = {-1,3,2};
  caster.owner = 2;
  CampaignSummonEffectEvaluator task(selected);
  int wait = 7, count = 0;
  unsigned regionQueries = 0, ownedQueries = 0, beginCalls = 0, deadlines = 0;
  CampaignSummonEffectPreparationServices prepare;
  prepare.common.dimensions = {16,16,5};
  prepare.common.availability = [&](CampaignTaskId id, unsigned wanted) {
    CHECK(id == 11 && wanted == spell);
    return wait;
  };
  prepare.common.actor = [&](CampaignTaskId id) { CHECK(id == 1); return caster; };
  prepare.regionalObservations = [&](unsigned owner, int tick) {
    CHECK(owner == 2 && tick == 8);
    ++regionQueries;
    return 20u;
  };
  prepare.ownedObservations = [&](unsigned owner) { CHECK(fear && owner == 2); ++ownedQueries; return 21u; };
  prepare.common.count = [&](CampaignTaskId list) {
    CHECK(list == 20 || (fear && list == 21));
    return count;
  };
  prepare.common.begin = [&](CampaignTaskId list) {
    CHECK(list == 20 || (fear && list == 21));
    ++beginCalls;
    return 0u;
  };
  unsigned contextOrder = 0;
  prepare.common.opponentContext = [&](unsigned owner) {
    CHECK(owner == 2 && contextOrder++ == unsigned(fear));
    return 22u;
  };
  prepare.alliedContext = [&](unsigned owner) {
    CHECK(owner == 2 && contextOrder++ == unsigned(!fear));
    return 23u;
  };
  prepare.knownSpells = [&](CampaignTaskId casterId) {
    CHECK(!fear && casterId == 1 && deadlines == 1);
    return std::vector<unsigned>{1,57,58,92};
  };
  prepare.common.deadline = [&](int tick, unsigned wanted, CampaignTaskId id) {
    CHECK(tick == 8 && wanted == kind && id == 11);
    ++deadlines;
    return 10;
  };
  source.summonRestricted = true;
  prepareCampaignSummonEffectTask(task, source, 8, prepare);
  CHECK(!task.scan.eligible && ownedQueries == 0);
  source.summonRestricted = false;
  wait = std::numeric_limits<int>::max();
  prepareCampaignSummonEffectTask(task, source, 8, prepare);
  CHECK(!task.scan.eligible && ownedQueries == 0);
  wait = 7;
  prepareCampaignSummonEffectTask(task, source, 8, prepare);
  CHECK(!task.scan.eligible && ownedQueries == unsigned(fear) && beginCalls == 0 && deadlines == 0);
  count = 1;
  prepareCampaignSummonEffectTask(task, source, 8, prepare);
  CHECK(task.scan.eligible && task.scan.wait == 7 && task.scan.deadline == 10 && task.opponentContext == 22);
  CHECK(ownedQueries == (fear ? 2u : 0u) && regionQueries == 2 &&
        beginCalls == (fear ? 2u : 1u) && deadlines == 1 && contextOrder == 2 &&
        task.alliedContext == 23 && task.hasFollowupSpell == !fear);

  CampaignSummonEffectCandidateServices s;
  s.dimensions = prepare.common.dimensions;
  s.castRange = 8;
  s.radius = 1;
  s.lowManaThreshold = 8;
  s.actor = prepare.common.actor;
  const Cell enemyGuardian{4,8,3};
  const std::vector<Cell> regional = fear ? std::vector<Cell>{far,overlap,main,refused} :
      std::vector<Cell>{far,overlap,enemyGuardian,start,refused,empty,second};
  const std::vector<Cell> owned{empty,second};
  s.loreleiOverlapRadius = 1;
  s.startSites = [&](unsigned owner) {
    CHECK(!fear && owner == 2);
    return std::vector<CampaignLoreleiStartSite>{{{1,3,3},59,2}};
  };
  unsigned reads = 0, placements = 0, searches = 0, finals = 0, metricCalls = 0, areaCalls = 0;
  int remaining = 0;
  Cell candidate{};
  s.nextObservation = [&](CampaignTaskId list, CampaignTaskId &cursor) -> std::optional<Cell> {
    CHECK(list == 20 || (fear && list == 21));
    ++reads;
    const auto &cells = list == 20 ? regional : owned;
    if (cursor == cells.size())
      return std::nullopt;
    return cells[cursor++];
  };
  s.observedEffects = [&](unsigned owner) {
    CHECK(owner == 2);
    return std::vector<CampaignSummonEffectRecord>{{spell,{0,14,3},false}, {70,main,true},
                                                    {70,enemyGuardian,false}, {65,main,false}};
  };
  s.placement = [&](CampaignTaskId id, unsigned wanted, Cell aim)
      -> std::optional<CampaignSummonEffectPlacement> {
    CHECK(id == 1 && wanted == spell && (aim == main || aim == refused || aim == empty || aim == second));
    ++placements;
    if (aim == refused)
      return std::nullopt;
    candidate = aim;
    return CampaignSummonEffectPlacement{aim,4};
  };
  CampaignWizardBudget budget{10,0,5};
  s.findStand = [&](CampaignTaskId id, unsigned wanted, Cell start, Cell aim, CampaignWizardBudget &visit,
                    int &grant, bool &reset) -> std::optional<CampaignSphereStand> {
    CHECK(id == 1 && wanted == spell && start == from && aim == candidate && &visit == &budget);
    CHECK(searches == 1 ? grant == 48 && !reset : grant == 50 && reset);
    ++searches;
    reset = false;
    grant -= 2;
    return CampaignSphereStand{stand,8};
  };
  s.remaining = [&](const CampaignWizardBudget &visit) { CHECK(&visit == &budget); return remaining; };
  s.affectedOpponents = [&](unsigned owner, Cell center, unsigned radius) {
    CHECK(owner == 2 && center == candidate && radius == 1);
    ++areaCalls;
    return 30u;
  };
  s.affectedAllies = [&](unsigned owner, Cell center, unsigned radius) {
    CHECK(owner == 2 && center == candidate && radius == 1);
    return 31u;
  };
  s.count = [&](CampaignTaskId list) {
    CHECK(list == 30 || list == 31);
    return candidate == empty || (fear && list == 30) ? 0 : 3;
  };
  s.pressured = [](CampaignTaskId id) { CHECK(id == 1); return true; };
  s.mana = [](CampaignTaskId id) { CHECK(id == 1); return 0x5ffu; };
  s.features = [&](CampaignWizardFeatureSubject lhs, CampaignWizardFeatureSubject rhs,
                   std::initializer_list<CampaignStatusFeature> terms, CampaignWizardScore &score) {
    CHECK(lhs.source == Source::alliedList && lhs.id == 31 && rhs.source == Source::opponentList && rhs.id == 30);
    CHECK(score.input == 0 && score.value == 0);
    if (!fear)
      termsEqual(terms, {{-1,3},{-6,1},{7,2},{12,5},{59,4},{64,1},{65,1},{71,3},{70,8}});
    else if (candidate == main)
      termsEqual(terms, {{1,1},{-6,1},{7,2},{12,10},{59,2},{64,1},{65,1},{85,3},{70,9}});
    else
      termsEqual(terms, {{1,1},{-6,1},{7,1},{12,10},{59,1},{64,1},{-65,2},{85,3},{70,9}});
    score.input = 4;
    score.value = 0.25f;
  };
  s.addMetric = [&](int feature, int amount, float weight, CampaignWizardScore &score) {
    CHECK(score.input == 4);
    CHECK(feature == 125 && amount == 5 && weight == 0.4f);
    CHECK(std::abs(score.value - (fear ? 0.25f : 0.60f)) < 1e-6f);
    ++metricCalls;
    score.value += 0.125f;
  };
  s.finalScore = [&](CampaignTaskId id, unsigned wanted, unsigned slots, CampaignWizardScore score) {
    CHECK(id == 1 && wanted == spell && slots == 1 && score.input == 4 && budget.count == 5);
    CHECK(std::abs(score.value - (fear ? 0.475f : 0.725f)) < 1e-6f);
    ++finals;
    return score.value;
  };

  CHECK(!nextCampaignSummonEffectCandidate(task, 11, budget, s) && reads == 1 && placements == 0);
  CHECK(!nextCampaignSummonEffectCandidate(task, 10, budget, s) && task.observation == (fear ? main : start) && searches == 1);
  CHECK(task.standGrant == 48 && !task.resetStandSearch && areaCalls == 0);
  remaining = 1;
  CHECK(nextCampaignSummonEffectCandidate(task, 10, budget, s) && finals == 1 && searches == 2);
  CHECK(fear ? task.observation == refused && !task.advance : task.observation == start && task.advance);
  saveCampaignSummonEffectWinner(task);
  CHECK(nextCampaignSummonEffectCandidate(task, 10, budget, s) && finals == 2 && searches == 4 && placements == 5);
  CHECK(task.winner->aim == main && task.candidate->aim == second && budget.count == 5);
  CHECK(!nextCampaignSummonEffectCandidate(task, 10, budget, s));
  CHECK(areaCalls == 3 && metricCalls == 2);

  CampaignSphereLifetimeServices lifetime;
  lifetime.snapshotOrder = [](CampaignTaskId id) {
    CHECK(id == 1);
    return WizardPostMove{2,5,{-1,19,1}};
  };
  unsigned moves = 0;
  lifetime.moveToStand = [&](CampaignTaskId id, Cell dest) {
    CHECK(id == 1 && dest == stand && !task.issued);
    ++moves;
    caster.action = 2;
    caster.motionSpeed = 576;
  };
  lifetime.actor = prepare.common.actor;
  task.issued = true;
  CHECK(installCampaignSummonEffectLifetime(task, lifetime) == 66 && moves == 1);
  task.scan.wait = 20;
  CHECK(installCampaignSummonEffectLifetime(task, lifetime) == 70 && moves == 2);

  CampaignAreaExecutionServices execute;
  execute.dimensions = s.dimensions;
  execute.actor = prepare.common.actor;
  execute.manaCost = 2;
  unsigned asks = 0, checksAllowed = 0, casts = 0, restores = 0, waits = 0, mana = 511;
  execute.wait = [&](CampaignTaskId id, unsigned wanted, unsigned slots) {
    CHECK(id == 1 && wanted == spell && slots == 1);
    return waits++ == 0 ? 2 : 0;
  };
  execute.mana = [&](CampaignTaskId id) { CHECK(id == 1); return mana; };
  execute.useMana = [&](CampaignTaskId id) { CHECK(id == 1); ++asks; };
  execute.canCast = [&](CampaignTaskId id, unsigned wanted, Cell place, Cell target) {
    CHECK(id == 1 && wanted == spell && place == stand && target == main);
    return ++checksAllowed > 1;
  };
  execute.terrainOffset = [&](Cell aim) { CHECK(aim == main); return Cell{3,-2,5}; };
  execute.castAt = [&](CampaignTaskId id, unsigned wanted, Cell dest) {
    CHECK(id == 1 && wanted == spell && dest == fine && !task.issued && !restores);
    ++casts;
  };
  execute.restoreOrder = [&](CampaignTaskId id, const WizardPostMove &order) {
    CHECK(id == 1 && order.command == 2 && (order.destination == Cell{15,3,1}) && order.argument == 5);
    CHECK(casts == 1 && !task.issued);
    ++restores;
  };
  CHECK(executeCampaignSummonEffectTask(task, execute) && !asks);
  CHECK(executeCampaignSummonEffectTask(task, execute) && asks == 1);
  mana = 512;
  CHECK(executeCampaignSummonEffectTask(task, execute) && !checksAllowed);
  caster.position = stand;
  CHECK(executeCampaignSummonEffectTask(task, execute) && !checksAllowed);
  caster.action = 0;
  CHECK(executeCampaignSummonEffectTask(task, execute) && checksAllowed == 1 && !casts);
  CHECK(executeCampaignSummonEffectTask(task, execute) && checksAllowed == 2 && casts == 1 && restores == 1 && task.issued);
  CHECK(executeCampaignSummonEffectTask(task, execute) && waits == 6 && casts == 1);
}
} // namespace

int main() {
  verify(CampaignSummonEffectSpell::totemOfFear, 55);
  verify(CampaignSummonEffectSpell::lorelei, 56);
  std::cout << "portable campaign totem-lorelei: " << checks << " checks\n";
}
