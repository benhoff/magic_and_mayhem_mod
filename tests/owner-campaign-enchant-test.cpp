#include "../reconstruction/creature-ai/owner_campaign_enchant.hpp"

#include <cstdlib>
#include <iostream>
#include <limits>

using namespace mnm::reconstruction::combat;

namespace {

unsigned checks;

#define CHECK(condition) do { \
  if (!(condition)) { std::cerr << __LINE__ << ": " << #condition << '\n'; std::abort(); } \
  ++checks; \
} while (false)

using Source = CampaignWizardFeatureSource;

void verify(CampaignEnchantSpell spell, unsigned kind) {
  const unsigned id = static_cast<unsigned>(spell);
  const bool explosive = spell == CampaignEnchantSpell::spell79;
  auto task = makeCampaignEnchantEvaluator(spell);
  CHECK(task && task->spell == spell && task->execution.spell == id);
  CHECK(!task->candidate && !task->winner && !task->scan.eligible);

  std::array<CampaignEnchantActor, 10> actors{};
  actors[1].wizard.position = {-1, 19, 2};
  actors[1].wizard.owner = 2;
  actors[1].wizard.alternateAllyList = true;
  actors[2].wizard.treatmentBlocked = true;
  actors[3].wizard.position = {17, -1, 3};
  actors[3].wizard.finePosition.z = 18;
  actors[3].wizard.height = 24;
  actors[3].wizard.health = 10;
  actors[3].wizard.kind = 1;
  actors[3].defenseTicks = -5;
  actors[3].secondaryStatusTicks = 30;
  actors[3].active = true;
  for (unsigned other = 4; other < actors.size(); ++other) {
    actors[other].wizard.health = 100;
    actors[other].wizard.kind = 1;
    actors[other].active = true;
    actors[other].wizard.position = {2, 15, 3};
  }

  int wait = 7, size = 2, availabilityCalls = 0;
  CampaignWizardPreparationServices preparation;
  preparation.availability = [&](CampaignTaskId source, unsigned selected) -> std::optional<int> {
    CHECK(source == 123 && selected == id);
    ++availabilityCalls;
    return wait;
  };
  preparation.actor = [&](CampaignTaskId actor) { return actors.at(actor).wizard; };
  preparation.allies = [&](unsigned owner, bool alternate) {
    CHECK(owner == 2 && alternate == !explosive);
    return 4u;
  };
  preparation.count = [&](CampaignTaskId list) { CHECK(list == 4); return size; };
  preparation.begin = [](CampaignTaskId list) { CHECK(list == 4); return 9u; };
  preparation.deadline = [&](int tick, unsigned selected, CampaignTaskId source) {
    CHECK(tick == 8 && selected == kind && source == 123);
    return 10;
  };
  CampaignTaskSource source{123, 1, true, false, 1};
  prepareCampaignEnchantTask(*task, source, 8, preparation);
  CHECK(!task->scan.eligible && !availabilityCalls);
  source.hasParent = false;
  wait = std::numeric_limits<int>::max();
  prepareCampaignEnchantTask(*task, source, 8, preparation);
  CHECK(!task->scan.eligible && availabilityCalls == 1);
  wait = 7;
  size = 0;
  prepareCampaignEnchantTask(*task, source, 8, preparation);
  CHECK(!task->scan.eligible);
  size = 2;
  prepareCampaignEnchantTask(*task, source, 8, preparation);
  CHECK(task->scan.eligible && task->scan.wait == 7 && task->scan.deadline == 10);

  std::vector<CampaignTaskId> area{3, 4, 5, 6, 7, 8, 9};
  actors[4].wizard.kind = 25;
  actors[4].wizard.health = 30;
  actors[5].defenseTicks = 1;
  actors[5].protection = 1;
  actors[5].wizard.health = 9;
  actors[6].active = false;
  actors[7].wizard.health = 0;
  actors[8].wizard.health = 20;
  actors[9].wizard.position = {1, 15, 63};
  const int expectedDamage = 29;
  int context = 1, motionCalls = 0, castCalls = 0, stage = 0, finalCalls = 0;
  bool castable = true;
  std::optional<unsigned> activeKind = 6;
  CampaignEnchantCandidateServices scoring;
  scoring.dimensions = {16, 16, 8};
  scoring.actor = [&](CampaignTaskId actor) { return actors.at(actor); };
  scoring.next = [](CampaignTaskId list, CampaignTaskId &cursor) -> std::optional<CampaignTaskId> {
    CHECK(list == 4);
    switch (cursor++) {
      case 9: return 2;
      case 10: return 3;
      default: return std::nullopt;
    }
  };
  scoring.canCast = [&](CampaignTaskId caster, unsigned selected, Cell from, CampaignTaskId target) {
    CHECK(caster == 1 && selected == id && from.x == 15 && from.y == 3 && from.z == 2 && target == 3);
    ++castCalls;
    return castable;
  };
  scoring.targetFeatureFlag = true;
  scoring.featureList = [](CampaignWizardFeatureSubject subject) {
    CHECK(subject.source == Source::target && subject.id == 3 && subject.flag);
    return 100u;
  };
  scoring.count = [&](CampaignTaskId list) { CHECK(list == 100); return context; };
  scoring.spell79 = {200, 0, 5, 50, 60,
    [&](CampaignTaskId target) { CHECK(target == 3); ++motionCalls; return false; },
    [&] { return area; },
    [](CampaignTaskId center, CampaignTaskId other) {
      CHECK(center == 3 && (other == 4 || other == 5 || other == 8));
      return true;
    },
    [](CampaignTaskId other, CampaignTaskId caster) {
      CHECK(caster == 1 && (other == 4 || other == 5 || other == 8));
      return other != 8;
    }};
  scoring.spell42.defenseDuration = 20;
  scoring.spell42.secondaryStatusDuration = 40;
  scoring.spell42.observationRanges = {11, 17, 13};
  scoring.spell42.activeTaskKind = [&](CampaignTaskId caster) { CHECK(caster == 1); return activeKind; };
  scoring.spell42.regionalMetric = [](CampaignTaskId target, unsigned category) {
    CHECK(target == 3 && category == 1);
    return -7;
  };
  const auto observation = [&](CampaignTaskId caster, Cell where, std::uint32_t range) {
    CHECK(caster == 1 && where.x == 1 && where.y == 15 && where.z == 3 && range == 17);
  };
  scoring.spell42.nearbyOpponents = [&](CampaignTaskId caster, Cell where, std::uint32_t range) {
    observation(caster, where, range);
    CHECK(stage == 3);
    return 100u;
  };
  scoring.spell42.nearbyAllies = [&](CampaignTaskId caster, Cell where, std::uint32_t range) {
    observation(caster, where, range);
    CHECK(stage++ == 3);
    return 101u;
  };
  const auto seed = [&] { return context ? 0.0f : (activeKind == 6u ? 0.6f : -0.6f); };
  scoring.features = [&](CampaignWizardFeatureSubject first, std::optional<CampaignWizardFeatureSubject> second,
                         std::initializer_list<CampaignStatusFeature> terms, CampaignWizardScore &score) {
    const auto compare = [&](std::initializer_list<int> ids, std::initializer_list<float> weights) {
      CHECK(terms.size() == ids.size() && terms.size() == weights.size());
      auto idEntry = ids.begin();
      auto weight = weights.begin();
      for (auto term : terms)
        CHECK(term.id == *idEntry++ && term.weight == *weight++);
    };
    if (explosive) {
      CHECK(stage++ == 0 && first.source == Source::target && second && second->id == 100);
      CHECK(score.value == 0 && score.input == 0);
      compare({-1,59,2,60,-6,-7,64,65,70,-12}, {1,1,1,1,1,1,1,1,1,1});
    } else if (first.source == Source::alliedList) {
      CHECK(stage++ == 4 && first.id == 101 && second && second->id == 100);
      compare({-1,-2,-6,-7,70,59,60,64,65}, {1,1,1,1,1,1,1,1,1});
    } else if (second) {
      CHECK(stage++ == 0 && first.id == 3 && second->id == 100 && score.value == seed() && score.input == 4);
      compare({12,6,70,-59,60,64}, {2,1,2,1,2,2});
    } else {
      CHECK(stage == (context ? 1 : 0) && first.id == 3 && score.value == seed() + (context ? 0.125f : 0.0f));
      stage = 2;
      compare({2,4,-5,113}, {2,2,1,1});
    }
    score.value += 0.125f;
  };
  scoring.addMetric = [&](unsigned feature, int measurement, float weight, CampaignWizardScore &score) {
    if (explosive) {
      CHECK(stage == context && feature == 129 && measurement == expectedDamage && weight == 1);
      stage = 2;
    } else {
      CHECK(stage++ == 2 && feature == 55 && measurement == -7 && weight == 2);
    }
    score.value += 0.125f;
  };
  scoring.finalScore = [&](CampaignTaskId caster, unsigned selected, unsigned count, CampaignWizardScore score) {
    CHECK(caster == 1 && selected == id && count == 1 && stage == (explosive ? 2 : 5));
    CHECK(score.input == (explosive ? 0.0f : 4.0f));
    ++finalCalls;
    return score.value + 0.25f;
  };

  CHECK(!nextCampaignEnchantCandidate(*task, 11, scoring) && task->candidate == 2 && !castCalls && !motionCalls);
  task->scan.cursor = 9;
  castable = false;
  CHECK(!nextCampaignEnchantCandidate(*task, 10, scoring) && !task->candidate && castCalls == 1);
  castable = true;
  task->scan.cursor = 9;
  CHECK(nextCampaignEnchantCandidate(*task, 10, scoring) == (explosive ? 0.5f : 0.75f));
  CHECK(finalCalls == 1 && task->candidate == 3);
  saveCampaignEnchantWinner(*task);
  CHECK(!nextCampaignEnchantCandidate(*task, 10, scoring) && !task->candidate && task->winner == 3);

  task->scan.cursor = 9;
  context = stage = 0;
  CHECK(nextCampaignEnchantCandidate(*task, 10, scoring) == (explosive ? 0.375f : 0.6f + 0.625f));
  task->scan.cursor = 9;
  stage = 0;
  if (explosive) {
    area = {8};
    CHECK(!nextCampaignEnchantCandidate(*task, 10, scoring) && !task->candidate && finalCalls == 2);
  } else {
    activeKind.reset();
    CHECK(nextCampaignEnchantCandidate(*task, 10, scoring) == -0.6f + 0.625f);
  }

  CampaignCureLifetimeServices lifetime;
  lifetime.actor = preparation.actor;
  lifetime.mode = 3;
  lifetime.mapLevels = 4;
  lifetime.effectDelay = 9;
  task->execution.issued = true;
  CHECK(installCampaignEnchantLifetime(*task, lifetime) == 21 && !task->execution.issued);
  CHECK(task->execution.spell == id && task->execution.source == 1 && task->execution.target == 3);
  lifetime.mode = 0;
  int steps = 0;
  lifetime.beginPropagation = [] { return true; };
  lifetime.stepPropagation = [&] { return ++steps == 3; };
  CHECK(installCampaignEnchantLifetime(*task, lifetime) == 15 && steps == 3);
  lifetime.beginPropagation = [] { return false; };
  CHECK(installCampaignEnchantLifetime(*task, lifetime) == 12 && steps == 3);

  AutonomousWorld world;
  world.creatures.resize(4);
  world.creatures[3].ai.health = 10;
  std::vector<unsigned> mana(4, 1u << 8), cost(80, 1);
  WizardTargetTaskServices cast;
  cast.blocked = [](unsigned target) { CHECK(target == 3); return false; };
  cast.wait = [&](unsigned caster, unsigned selected, unsigned count) {
    CHECK(caster == 1 && selected == id && count == 1);
    return 0;
  };
  cast.prepare = [&](unsigned caster, unsigned selected, unsigned target) {
    CHECK(caster == 1 && selected == id && target == 3);
    return 0;
  };
  cast.cast = [&](unsigned caster, unsigned selected, unsigned target) {
    CHECK(caster == 1 && selected == id && target == 3);
  };
  CHECK(executeWizardTargetTask(task->execution, world, mana, cost, cast) && task->execution.issued);
}

} // namespace

int main() {
  verify(CampaignEnchantSpell::spell79, 44);
  verify(CampaignEnchantSpell::spell42, 52);
  std::cout << "portable campaign enchant: " << checks << " checks\n";
}
