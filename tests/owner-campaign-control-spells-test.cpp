#include "../reconstruction/creature-ai/owner_campaign_control_spells.hpp"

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

void verify(CampaignControlSpell selected, unsigned kind) {
  const unsigned spell = static_cast<unsigned>(selected);
  const bool stare = spell == 46;
  CampaignControlEvaluator task(selected);
  const Cell from{15,3,2}, stand{14,3,2};
  std::array<CampaignControlActor,4> actors{};
  actors[1].wizard.owner = 2;
  actors[1].wizard.position = {-1,3,2};
  actors[2].wizard.kind = 25;
  actors[2].petrified = true;
  actors[3].wizard.kind = 5;
  actors[3].wizard.health = 60;
  actors[3].wizard.position = {2,3,3};
  actors[3].wizard.finePosition = {510,94,39};
  actors[3].wizard.centerOffset = 6;
  actors[3].wizard.height = 60;
  actors[3].airborne = true;
  actors[3].resistance = 10;
  actors[3].bonusActive = {true,false,false,true};

  CampaignControlPreparationServices preparation;
  auto &common = preparation.common.common;
  common.dimensions = {16,16,4};
  int wait = 7, observed = 2, readyCalls = 0, preparationContexts = 0, converted = 1;
  unsigned populationPasses = 0;
  common.availability = [&](CampaignTaskId id, unsigned idSpell) -> std::optional<int> {
    CHECK(id == 55 && idSpell == spell);
    ++readyCalls;
    return wait;
  };
  common.actor = [&](CampaignTaskId id) { CHECK(id == 1); return actors[id].wizard; };
  common.count = [&](CampaignTaskId list) { CHECK(list == 10); return observed; };
  common.begin = [](CampaignTaskId list) { CHECK(list == 10); return 9u; };
  common.deadline = [&](int tick, unsigned idKind, CampaignTaskId id) {
    CHECK(tick == 8 && idKind == kind && id == 55);
    return 10;
  };
  preparation.common.range = 8;
  preparation.common.nearbyOpponents = [&](unsigned owner, Cell pos, unsigned range) {
    CHECK(owner == 2 && pos == from && range == 8);
    return 10u;
  };
  preparation.common.prepareOpponentContext = [&](unsigned owner) {
    CHECK(owner == 2);
    ++preparationContexts;
    return 11u;
  };
  preparation.conversionCapacity = [&](CampaignTaskId caster) {
    CHECK(!stare && caster == 1);
    return CampaignConversionCapacity{converted,2};
  };
  preparation.filterActors = [&](CampaignTaskId list) {
    CHECK(!stare && (list == 11 || list == 13));
    return list + 1;
  };
  preparation.ownerAllies = [&](unsigned owner) { CHECK(!stare && owner == 2); return 15u; };
  preparation.casterContext = [](CampaignTaskId caster) { CHECK(caster == 1); return 13u; };
  preparation.features = [&](CampaignWizardFeatureSubject first, CampaignWizardFeatureSubject second,
                             std::initializer_list<CampaignStatusFeature> terms, CampaignWizardScore &score) {
    CHECK(!stare && first.source == Source::alliedList && first.id == 15);
    CHECK(second.source == Source::opponentList && second.id == 11);
    termsEqual(terms, {{-1,4},{-4,2},{-5,2},{59,4},{62,2},{63,2}});
    CHECK(score.input == 0 && score.value == float(populationPasses));
    score.value += 1;
    ++populationPasses;
  };

  CampaignTaskSource source{55, 1, true, false, 1};
  prepareCampaignControlTask(task, source, 8, preparation);
  CHECK(!task.scan.eligible && readyCalls == 0);
  source.hasParent = false;
  wait = std::numeric_limits<int>::max();
  prepareCampaignControlTask(task, source, 8, preparation);
  CHECK(!task.scan.eligible && readyCalls == 1);
  wait = 7;
  if (!stare) {
    converted = 2;
    prepareCampaignControlTask(task, source, 8, preparation);
    CHECK(!task.scan.eligible && !preparationContexts && !populationPasses);
    converted = 1;
  }
  observed = 0;
  prepareCampaignControlTask(task, source, 8, preparation);
  CHECK(!task.scan.eligible && !preparationContexts);
  observed = 2;
  prepareCampaignControlTask(task, source, 8, preparation);
  CHECK(task.scan.eligible && task.scan.deadline == 10 && preparationContexts == 1);

  CampaignControlCandidateServices candidate;
  candidate.dimensions = common.dimensions;
  candidate.actor = [&](CampaignTaskId id) { CHECK(id >= 1 && id <= 3); return actors[id]; };
  unsigned nextCalls = 0, probes = 0, passes = 0, scored = 0, metrics = 0, assistCalls = 0;
  int remaining = 0, filtered = 1, assistDamage = 5, expectDamage = 60;
  unsigned planningMana = 3 * 256u;
  bool standAvailable = true;
  candidate.next = [&](CampaignTaskId list, CampaignTaskId &cursor) -> std::optional<CampaignTaskId> {
    if (list == 12) {
      CHECK(stare);
      if (cursor == 19) {
        ++cursor;
        return 4;
      }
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
  candidate.findStand = [&](CampaignTaskId caster, unsigned idSpell, Cell p, CampaignTaskId target,
                            CampaignWizardBudget &current, int &grant, bool &reset) -> std::optional<CampaignSphereStand> {
    CHECK(caster == 1 && idSpell == spell && p == from && target == 3 && &current == &budget);
    CHECK((reset && grant == 100) || (!reset && grant == 98));
    reset = false;
    grant -= 2;
    ++probes;
    if (!standAvailable)
      return std::nullopt;
    return CampaignSphereStand{stand, 8, false};
  };
  candidate.remaining = [&](const CampaignWizardBudget &b) { CHECK(&b == &budget); return remaining; };
  candidate.casterContext = preparation.casterContext;
  candidate.count = [&](CampaignTaskId list) { CHECK(list == 12); return filtered; };
  candidate.gorgon.baseDamage = 10;
  candidate.gorgon.fallbackSpellDamage = 15;
  candidate.gorgon.filterActors = [&](CampaignTaskId list) { CHECK(stare && list == 11); return 12u; };
  candidate.gorgon.begin = [](CampaignTaskId list) { CHECK(list == 12); return 19u; };
  candidate.gorgon.prospectiveDamage = [&](CampaignTaskId ally, CampaignTaskId target) {
    CHECK(stare && ally == 4 && target == 3);
    ++assistCalls;
    return assistDamage;
  };
  candidate.gorgon.knowsSpell = [](CampaignTaskId caster, unsigned s) { CHECK(caster == 1 && s == 72); return true; };
  candidate.gorgon.wait = [](CampaignTaskId caster, unsigned s, unsigned count) {
    CHECK(caster == 1 && s == 72 && count == 1);
    return 0;
  };
  candidate.subversion.strength = 40;
  candidate.subversion.statusBonus = {5,0,0,7};
  candidate.subversion.modeBonus = {0,9,0};
  candidate.subversion.protectionMode = [&](CampaignTaskId target) { CHECK(!stare && target == 3); return 2u; };
  candidate.subversion.baseline = [&](CampaignTaskId caster, CampaignTaskId target, CampaignTaskId allies,
                                  CampaignTaskId opponents, CampaignTaskId filteredAllies, float population) {
    CHECK(!stare && caster == 1 && target == 3 && allies == 15 && opponents == 11 && filteredAllies == 14);
    CHECK(population == float(populationPasses));
    CHECK(budget.count == 4 - int(scored));
    return 0.5f;
  };
  candidate.subversion.mana = [&](CampaignTaskId caster) { CHECK(caster == 1); return planningMana; };
  candidate.subversion.manaCapacity = [](CampaignTaskId caster) { CHECK(caster == 1); return 8u; };
  candidate.addMetric = [&](int id, int measurement, float weight, CampaignWizardScore &score) {
    CHECK(score.input == (stare ? 0 : 20));
    switch (id) {
    case 129: CHECK(measurement == (stare ? expectDamage : 114) && weight == (stare ? 1 : 5)); break;
    case -128:
    case 128: CHECK(id == (stare ? -128 : 128) && measurement == 13 && weight == 1); break;
    case 130: CHECK(!stare && measurement == 80 && weight == 3); break;
    case 125: CHECK(!stare && measurement == 3 && weight == 2.5f); break;
    default: CHECK(false);
    }
    ++metrics;
    score.value += 0.25f;
  };
  candidate.features = [&](CampaignWizardFeatureSubject first, CampaignWizardFeatureSubject second,
                           std::initializer_list<CampaignStatusFeature> terms, CampaignWizardScore &score) {
    CHECK(score.input == (stare ? 0 : 20));
    if (second.source == Source::target) {
      CHECK(first.source == Source::opponentContext && first.id == 13 && second.id == 3 && second.flag == !stare);
      if (stare)
        termsEqual(terms, {{-66,1},{60,2},{64,3},{65,3}});
      else
        termsEqual(terms, {{-6,1},{-7,1},{64,1},{65,1},{-66,11},{70,2}});
    } else {
      CHECK(second.source == Source::opponentList && second.id == 11);
      if (!stare && filtered) {
        CHECK(first.source == Source::alliedList && first.id == 12);
        termsEqual(terms, {{-1,0.5f},{-2,0.5f},{-6,0.5f},{-7,0.5f},{59,0.5f},{60,0.5f},{64,0.5f},{65,0.5f}});
      } else {
        CHECK(first.source == Source::opponentContext && first.id == 13);
        const float weight = stare ? 1 : 0.5f;
        termsEqual(terms, {{-59,weight},{60,weight},{64,weight},{65,weight}});
      }
    }
    ++passes;
    score.value += 0.25f;
  };
  candidate.finalScore = [&](CampaignTaskId caster, unsigned idSpell, unsigned count, CampaignWizardScore score) {
    CHECK(caster == 1 && idSpell == spell && count == 1);
    CHECK(score.value == (stare ? 1.0f : (planningMana < 1024 ? 2.0f : 1.75f)));
    ++scored;
    return score.value;
  };

  CHECK(!nextCampaignControlCandidate(task, 11, budget, candidate) && nextCalls == 1 && probes == 0);
  CHECK(!nextCampaignControlCandidate(task, 10, budget, candidate) && nextCalls == 2 && probes == 1);
  CHECK(task.standGrant == 98 && !task.resetStandSearch && !metrics && budget.count == 5);
  remaining = 1;
  CHECK(nextCampaignControlCandidate(task, 10, budget, candidate) && nextCalls == 2 && probes == 2);
  CHECK(metrics == (stare ? 2u : 4u) && passes == 2 && scored == 1 && budget.count == (stare ? 5 : 4));
  saveCampaignControlWinner(task);
  CHECK(task.winner && task.winner->target == 3 && task.winner->stand == stand && task.winner->travel == 8);
  CHECK(!nextCampaignControlCandidate(task, 10, budget, candidate) && nextCalls == 3);
  CHECK(!task.candidate && task.winner->target == 3);

  nextCalls = 0;
  standAvailable = false;
  prepareCampaignControlTask(task, source, 8, preparation);
  CHECK(!nextCampaignControlCandidate(task, 10, budget, candidate) && nextCalls == 3 && scored == 1);
  CHECK(task.standGrant == 100 && task.resetStandSearch);
  nextCalls = 0;
  standAvailable = true;
  if (stare) {
    actors[3].airborne = false;
    expectDamage = 45;
  } else {
    filtered = 0;
    planningMana = 4 * 256;
  }
  prepareCampaignControlTask(task, source, 8, preparation);
  CHECK(nextCampaignControlCandidate(task, 10, budget, candidate) && scored == 2);
  if (stare) {
    CHECK(assistCalls == 1);
    nextCalls = 0;
    assistDamage = 7;
    expectDamage = 60;
    prepareCampaignControlTask(task, source, 8, preparation);
    CHECK(nextCampaignControlCandidate(task, 10, budget, candidate) && scored == 3 && assistCalls == 2);
  } else {
    CHECK(budget.count == 3 && populationPasses == 3);
  }

  CampaignControlLifetimeServices lifetime;
  auto &clock = lifetime.common;
  clock.dimensions = common.dimensions;
  clock.speed = 4;
  unsigned moves = 0, resets = 0, stages = 0, steps = 0, remainingSteps = 0;
  clock.snapshotOrder = [](CampaignTaskId caster) {
    CHECK(caster == 1);
    return WizardPostMove{2,5,{-1,19,1}};
  };
  clock.moveToStand = [&](CampaignTaskId caster, Cell goal) {
    CHECK(caster == 1 && goal == stand && !task.issued);
    actors[caster].wizard.action = 2;
    actors[caster].wizard.motionSpeed = 576;
    ++moves;
  };
  clock.actor = [&](CampaignTaskId id) { CHECK(id == 1 || id == 3); return actors[id].wizard; };
  clock.fineDistanceSquared = [&](Cell a, Cell b) {
    CHECK(moves > 0 && (a == Cell{464,112,32}) && (b == Cell{4,100,99}));
    return 7337;
  };
  lifetime.resetPropagation = [&] { CHECK(stare && moves == resets + 1); ++resets; };
  lifetime.beginPropagation = [&](unsigned stage) {
    CHECK(stare && stage == stages % 2 && remainingSteps == 0);
    ++stages;
    remainingSteps = stage + 2;
    return true;
  };
  lifetime.stepPropagation = [&] {
    CHECK(stare && remainingSteps > 0);
    ++steps;
    return --remainingSteps == 0;
  };
  task.issued = true;
  CHECK(installCampaignControlLifetime(task, lifetime) == (stare ? 50 : 52) && moves == 1);
  task.scan.wait = 20;
  CHECK(installCampaignControlLifetime(task, lifetime) == (stare ? 54 : 56) && moves == 2);
  CHECK(steps == (stare ? 10u : 0u));

  CampaignControlExecutionServices execution;
  auto &world = execution.common;
  world.dimensions = common.dimensions;
  world.manaCost = 2;
  world.actor = clock.actor;
  execution.petrified = [&](CampaignTaskId target) { CHECK(stare && target == 3); return actors[target].petrified; };
  unsigned waits = 0, manaRequests = 0, casts = 0, castChecks = 0, restores = 0;
  std::uint32_t mana = 511;
  bool canCast = false;
  world.wait = [&](CampaignTaskId caster, unsigned idSpell, unsigned count) {
    CHECK(caster == 1 && idSpell == spell && count == 1);
    return waits++ == 0 ? 2 : 0;
  };
  world.mana = [&](CampaignTaskId caster) { CHECK(caster == 1); return mana; };
  world.useMana = [&](CampaignTaskId caster) { CHECK(caster == 1); ++manaRequests; };
  world.canCast = [&](CampaignTaskId caster, unsigned idSpell, Cell p, CampaignTaskId target) {
    CHECK(caster == 1 && idSpell == spell && p == stand && target == 3 && !task.issued);
    ++castChecks;
    return canCast;
  };
  world.cast = [&](CampaignTaskId caster, unsigned idSpell, CampaignTaskId target) {
    CHECK(caster == 1 && idSpell == spell && target == 3 && !task.issued && restores == 0);
    ++casts;
  };
  world.restoreOrder = [&](CampaignTaskId caster, const WizardPostMove &order) {
    CHECK(caster == 1 && order.command == 2 && order.argument == 5 && (order.destination == Cell{15,3,1}));
    CHECK(casts == 1);
    ++restores;
  };
  CHECK(executeCampaignControlTask(task, execution) && manaRequests == 0);
  CHECK(executeCampaignControlTask(task, execution) && manaRequests == 1);
  mana = 512;
  CHECK(executeCampaignControlTask(task, execution) && castChecks == 0);
  actors[1].wizard.position = stand;
  CHECK(executeCampaignControlTask(task, execution) && castChecks == 0);
  actors[1].wizard.action = 0;
  CHECK(executeCampaignControlTask(task, execution) && castChecks == 1 && casts == 0);
  canCast = true;
  CHECK(executeCampaignControlTask(task, execution) && castChecks == 2 && casts == 1 && restores == 1 && task.issued);
  CHECK(executeCampaignControlTask(task, execution) && waits == 6 && casts == 1);
  if (stare) {
    actors[3].petrified = true;
    CHECK(!executeCampaignControlTask(task, execution) && restores == 2 && waits == 6);
  }
  actors[3].wizard.health = 0;
  CHECK(!executeCampaignControlTask(task, execution) && restores == (stare ? 3u : 2u) && waits == 6);
}
} // namespace

int main() {
  verify(CampaignControlSpell::gorgonStare, 24);
  verify(CampaignControlSpell::subversion, 27);
  std::cout << "portable campaign control-spells: " << checks << " checks\n";
}
