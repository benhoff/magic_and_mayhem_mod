#include "../reconstruction/creature-ai/owner_campaign_movement_spells.hpp"

#include <cstdlib>
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace mnm::reconstruction::combat;

namespace {

unsigned checks;

#define CHECK(condition) do { \
  if (!(condition)) { std::cerr << __LINE__ << ": " << #condition << '\n'; std::abort(); } \
  ++checks; \
} while (false)

using Source = CampaignWizardFeatureSource;

struct World {
  CampaignWizardPreparationServices preparation;
  CampaignStatusCandidateServices scoring;
  int wait = 7, prepCalls = 0, contextCount = 1, opponentCount = 1;
  unsigned spell, kind;
  CampaignTaskId center;
  CampaignStatusActor caster, target, rejected;
  unsigned range = 17;
  CampaignTaskSource root{9, 1, false, false, 1};

  explicit World(unsigned spell, unsigned kind, CampaignTaskId center)
      : spell(spell), kind(kind), center(center) {
    caster.wizard.owner = 2;
    caster.wizard.position = {-1, 35, 2};
    caster.wizard.height = 24;
    caster.wizard.finePosition.z = 18;
    caster.wizard.alternateAllyList = true;
    target.wizard.position = {17, -1, 3};
    target.wizard.height = 24;
    target.wizard.finePosition.z = 18;
    target.wizard.kind = 25;
    preparation.availability = [this](CampaignTaskId source, unsigned spell) -> std::optional<int> {
      CHECK(source == 9 && spell == this->spell);
      ++prepCalls;
      return wait;
    };
    preparation.actor = [this](CampaignTaskId id) { CHECK(id == 1); return caster.wizard; };
    preparation.allies = [](unsigned owner, bool alternate) {
      CHECK(owner == 2 && alternate);
      return 10u;
    };
    preparation.count = [](CampaignTaskId list) { CHECK(list == 10); return 2; };
    preparation.begin = [](CampaignTaskId list) { CHECK(list == 10); return 0u; };
    preparation.deadline = [this](int tick, unsigned selected, CampaignTaskId source) {
      CHECK(tick == 8 && selected == this->kind && source == 9);
      return 10;
    };
    scoring.dimensions = {16, 32, 32};
    scoring.actor = [this](CampaignTaskId id) {
      CHECK(id >= 1 && id <= 3);
      return id == 1 ? caster : (id == 2 ? rejected : target);
    };
    scoring.next = [](CampaignTaskId list, CampaignTaskId &cursor) -> std::optional<CampaignTaskId> {
      CHECK(list == 10);
      switch (cursor++) {
        case 0: return 2;
        case 1: return 3;
        default: return std::nullopt;
      }
    };
    scoring.targetFeatureFlag = true;
    scoring.featureList = [](CampaignWizardFeatureSubject subject) {
      CHECK(subject.source == Source::target && subject.id == 3 && subject.flag);
      return 11u;
    };
    scoring.count = [this](CampaignTaskId list) {
      CHECK(list == 11 || list == 13);
      return list == 11 ? contextCount : opponentCount;
    };
    scoring.observationRange = [this](unsigned id) {
      CHECK(id >= 93 && id <= 95);
      return id == 94 ? range : 5u;
    };
    const auto observe = [this](unsigned owner, Cell cell, unsigned distance) {
      CHECK(owner == 2 && distance == range);
      CHECK(cell == (this->center == 1 ? Cell{15, 3, 2} : Cell{1, 31, 3}));
    };
    scoring.nearbyOpponents = [observe](unsigned owner, Cell cell, unsigned range) {
      observe(owner, cell, range);
      return 13u;
    };
    scoring.nearbyAllies = [observe](unsigned owner, Cell cell, unsigned range) {
      observe(owner, cell, range);
      return 14u;
    };
  }
};

void compare(std::initializer_list<CampaignStatusFeature> actual,
             std::initializer_list<CampaignStatusFeature> expected) {
  CHECK(actual.size() == expected.size());
  auto entry = expected.begin();
  for (const auto feature : actual) {
    CHECK(feature.id == entry->id && feature.weight == entry->weight);
    ++entry;
  }
}

void excalibur() {
  World world(83, 47, 3);
  auto task = makeCampaignExcaliburEvaluator();
  CHECK(task && !task->scan.eligible && !task->candidate && !task->winner);
  world.root.hasParent = true;
  prepareCampaignExcalibur(*task, world.root, 8, world.preparation);
  CHECK(!task->scan.eligible && world.prepCalls == 0);
  world.root.hasParent = false;
  world.wait = std::numeric_limits<int>::max();
  prepareCampaignExcalibur(*task, world.root, 8, world.preparation);
  CHECK(!task->scan.eligible && world.prepCalls == 1);
  world.wait = 7;
  prepareCampaignExcalibur(*task, world.root, 8, world.preparation);
  CHECK(task->scan.eligible && task->scan.caster == 1 && task->scan.deadline == 10 && task->scan.wait == 7);
  int motionCalls = 0, casts = 0, featureCalls = 0, finals = 0;
  bool positioned = false;
  world.scoring.hasMotionStatus = [&](CampaignTaskId id) { ++motionCalls; return id == 2; };
  world.scoring.canCast = [&](CampaignTaskId caster, unsigned spell, Cell from, CampaignTaskId target) {
    CHECK(caster == 1 && spell == 83 && target == 3 && (from == Cell{15, 3, 2}));
    ++casts;
    return positioned;
  };
  world.scoring.features = [&](CampaignWizardFeatureSubject first, CampaignWizardFeatureSubject second,
                               std::initializer_list<CampaignStatusFeature> terms, CampaignWizardScore &score) {
    CHECK(second.source == Source::opponentList);
    if (second.id == 11) {
      CHECK(featureCalls == 0 && first.source == Source::target && first.id == 3 && first.flag);
      CHECK(score.value == 1 && score.input == 2);
      compare(terms, {{12,2}, {2,2}, {7,1}, {-6,1}, {70,2}, {-59,1}, {60,2}, {64,2}});
    } else {
      CHECK(featureCalls == world.contextCount && first.id == 14 && second.id == 13);
      compare(terms, {{-1,1}, {2,1}, {-6,1}, {7,1}, {70,1}, {-59,1}, {60,1}, {64,1}});
    }
    ++featureCalls;
    score.value += 0.125f;
  };
  world.scoring.finalScore = [&](CampaignTaskId caster, unsigned spell, unsigned count, CampaignWizardScore score) {
    CHECK(caster == 1 && spell == 83 && count == 1);
    CHECK(score.input == (world.contextCount ? 2 : 0));
    ++finals;
    return score.value + 0.25f;
  };
  CHECK(!nextCampaignExcaliburCandidate(*task, 11, world.scoring) && task->candidate == 2 && motionCalls == 0);
  task->scan.cursor = 0;
  CHECK(!nextCampaignExcaliburCandidate(*task, 10, world.scoring) && casts == 1 && finals == 0);
  task->scan.cursor = 0;
  positioned = true;
  CHECK(nextCampaignExcaliburCandidate(*task, 10, world.scoring) == 1.5f);
  CHECK(casts == 2 && featureCalls == 2 && finals == 1 && task->candidate == 3);
  saveCampaignExcaliburWinner(*task);
  CHECK(!nextCampaignExcaliburCandidate(*task, 10, world.scoring) && !task->candidate && task->winner == 3);
  task->scan.cursor = 0;
  world.contextCount = world.opponentCount = featureCalls = 0;
  CHECK(nextCampaignExcaliburCandidate(*task, 10, world.scoring) == 0.25f && featureCalls == 0);
  const CampaignStatusLifetimeServices lifetime{4, 9, [&](CampaignTaskId id) {
    CHECK(id == 3);
    return world.target.wizard;
  }};
  task->execution.issued = true;
  CHECK(installCampaignExcaliburLifetime(*task, 3, lifetime) == 21 && !task->execution.issued);
  CHECK(task->execution.source == 1 && task->execution.target == 3 && task->execution.spell == 83);
  bool rejected = false;
  try {
    installCampaignExcaliburLifetime(*task, 0, lifetime);
  } catch (const std::invalid_argument &) {
    rejected = true;
  }
  CHECK(rejected);

  AutonomousWorld simulation;
  simulation.creatures.resize(4);
  simulation.creatures[3].ai.health = 18;
  std::vector<unsigned> mana(4, 2u << 8), cost(84, 2);
  WizardTargetTaskServices execution;
  execution.blocked = [](unsigned target) { CHECK(target == 3); return false; };
  execution.wait = [](unsigned caster, unsigned spell, unsigned count) {
    CHECK(caster == 1 && spell == 83 && count == 1);
    return 0;
  };
  execution.prepare = [](unsigned caster, unsigned spell, unsigned target) {
    CHECK(caster == 1 && spell == 83 && target == 3);
    return 0;
  };
  execution.cast = [](unsigned caster, unsigned spell, unsigned target) {
    CHECK(caster == 1 && spell == 83 && target == 3);
  };
  CHECK(executeWizardTargetTask(task->execution, simulation, mana, cost, execution) && task->execution.issued);
}

void haste() {
  World world(82, 53, 1);
  auto task = makeCampaignHasteEvaluator();
  CHECK(task && !task->eligible && !task->issued && task->order.command == 0);
  WizardPostMove queued{2, 16, {15, 11, 2}};
  bool active = false, urgent = true;
  std::optional<unsigned> activeKind = 12;
  int orderCalls = 0, featureCalls = 0, metric = -1;
  CampaignHastePreparationServices prepare{world.preparation,
    [](CampaignTaskId source) { CHECK(source == 9); return 1u; },
    [&](CampaignTaskId caster) { CHECK(caster == 1); return active; },
    [&](CampaignTaskId caster) { CHECK(caster == 1); ++orderCalls; return queued; }};
  world.root.actor.reset();
  active = true;
  prepareCampaignHaste(*task, world.root, 8, prepare);
  CHECK(!task->eligible && orderCalls == 0 && world.prepCalls == 0);
  active = false;
  world.root.hasParent = true;
  prepareCampaignHaste(*task, world.root, 8, prepare);
  CHECK(!task->eligible && orderCalls == 1 && world.prepCalls == 0);
  world.root.hasParent = false;
  world.wait = std::numeric_limits<int>::max();
  prepareCampaignHaste(*task, world.root, 8, prepare);
  CHECK(!task->eligible && world.prepCalls == 1);
  world.wait = 7;
  prepareCampaignHaste(*task, world.root, 8, prepare);
  CHECK(task->eligible && task->deadline == 10 && task->wait == 7 && task->caster == 1);
  CampaignHasteCandidateServices score{
    world.scoring, prepare.active,
    [&](CampaignTaskId caster) { CHECK(caster == 1); return urgent; },
    [&](CampaignTaskId caster) { CHECK(caster == 1); return activeKind; },
    [&](unsigned id, int distance, float weight, CampaignWizardScore &value) {
      CHECK(id == 128 && distance == 3 && weight == 1);
      metric = distance;
      value.value += 0.125f;
    }};
  score.common.features = [&](CampaignWizardFeatureSubject first, CampaignWizardFeatureSubject second,
                              std::initializer_list<CampaignStatusFeature> terms, CampaignWizardScore &value) {
    CHECK(first.source == Source::alliedList && first.id == 14 && second.id == 13);
    CHECK(value.input == 3 && value.value == 0.25f);
    compare(terms, {{-1,1}, {-123,1}, {-6,1}, {-7,2}, {59,1}, {60,1}, {64,1}, {65,2}});
    ++featureCalls;
    value.value += 0.125f;
  };
  score.common.finalScore = [&](CampaignTaskId caster, unsigned spell, unsigned count, CampaignWizardScore value) {
    CHECK(caster == 1 && spell == 82 && count == 1 && metric == 3);
    CHECK(value.input == (urgent ? 3 : 1));
    return value.value + 0.25f;
  };
  active = true;
  CHECK(!nextCampaignHasteCandidate(*task, score) && task->eligible);
  active = false;
  CHECK(nextCampaignHasteCandidate(*task, score) == 0.75f && featureCalls == 1 && !task->eligible);
  CHECK(!nextCampaignHasteCandidate(*task, score));
  prepareCampaignHaste(*task, world.root, 8, prepare);
  world.range = 32;
  CHECK(!nextCampaignHasteCandidate(*task, score) && !task->eligible && featureCalls == 1);
  world.range = 17;
  world.opponentCount = 0;
  activeKind = 4;
  urgent = false;
  prepareCampaignHaste(*task, world.root, 8, prepare);
  CHECK(nextCampaignHasteCandidate(*task, score) == 0.125f && featureCalls == 1);

  CampaignCureLifetimeServices lifetime;
  lifetime.mode = 3;
  lifetime.mapLevels = 4;
  lifetime.effectDelay = 9;
  lifetime.actor = world.preparation.actor;
  task->issued = true;
  CHECK(installCampaignHasteLifetime(*task, lifetime) == 21 && !task->issued);
  lifetime.mode = 0;
  lifetime.beginPropagation = [] { return true; };
  unsigned steps = 0;
  lifetime.stepPropagation = [&] { return ++steps == 3; };
  CHECK(installCampaignHasteLifetime(*task, lifetime) == 15 && steps == 3);
  lifetime.beginPropagation = [] { return false; };
  CHECK(installCampaignHasteLifetime(*task, lifetime) == 12 && steps == 3);

  unsigned mana = (2u << 8) - 1, uses = 0, casts = 0;
  int ready = 1;
  CampaignHasteExecutionServices execution{
    2, prepare.active,
    [&](CampaignTaskId caster, unsigned spell, unsigned count) {
      CHECK(caster == 1 && spell == 82 && count == 1);
      return ready;
    },
    [&](CampaignTaskId caster) { CHECK(caster == 1); return mana; },
    [&](CampaignTaskId caster) { CHECK(caster == 1); ++uses; },
    prepare.order,
    [&](CampaignTaskId caster) { CHECK(caster == 1); return world.caster.wizard.position; },
    [&](CampaignTaskId caster, unsigned spell, CampaignTaskId target) {
      CHECK(caster == 1 && spell == 82 && target == 1);
      ++casts;
    }};
  const int priorOrders = orderCalls;
  CHECK(executeCampaignHaste(*task, execution) && orderCalls == priorOrders && !uses && !casts);
  ready = 0;
  CHECK(executeCampaignHaste(*task, execution) && uses == 1 && orderCalls == priorOrders && !casts);
  ++mana;
  queued.destination = world.caster.wizard.position;
  CHECK(executeCampaignHaste(*task, execution) && !task->issued && !casts);
  queued.destination = {15, 11, 2};
  CHECK(executeCampaignHaste(*task, execution) && task->issued && casts == 1);
  CHECK(executeCampaignHaste(*task, execution) && casts == 1);
  active = true;
  CHECK(!executeCampaignHaste(*task, execution) && casts == 1);
}

} // namespace

int main() {
  excalibur();
  haste();
  std::cout << "portable campaign movement: " << checks << " checks\n";
}
