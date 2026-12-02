#include "../reconstruction/creature-ai/owner_campaign_mana.hpp"

#include <cmath>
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

bool near(float value, float expected) {
  return std::abs(value - expected) < 0.000001f;
}

struct World {
  std::array<CampaignManaActor, 6> actors{};
  CampaignTaskSource source{9, 1, false, false, 1};
  CampaignManaPreparationServices prepare;
  int wait = 7, availability = 0, allyCalls = 0, contextCalls = 0, casterContextCalls = 0;

  World() {
    actors[1].wizard.owner = 2;
    actors[1].wizard.kind = 25;
    actors[1].wizard.position = {-1, 35, 2};
    actors[1].wizard.alternateAllyList = true;
    actors[1].maximumMana = 100;
    actors[1].mana = 10u << 8;
    actors[2].producing = true;
    actors[3].wizard.position = {3, 3, 2};
    actors[4].wizard.position = {4, 3, 2};
    actors[4].wizard.height = 24;
    actors[4].wizard.finePosition.z = 18;
    actors[4].wizard.health = 21;
    actors[5].wizard.position = {15, 3, 2};
    actors[5].orderCode = 6;
    prepare.common.dimensions = {16, 32, 32};
    prepare.common.availability = [this](CampaignTaskId id, unsigned spell) {
      CHECK(id == 9 && spell == 60);
      ++availability;
      return std::optional<int>(wait);
    };
    prepare.common.allies = [this](unsigned owner, bool alternate) {
      CHECK(owner == 2 && !alternate);
      ++allyCalls;
      return 10u;
    };
    prepare.common.count = [](CampaignTaskId list) { CHECK(list == 10); return 5; };
    prepare.common.begin = [](CampaignTaskId list) { CHECK(list == 10); return 1u; };
    prepare.common.opponentContext = [this](unsigned owner) {
      CHECK(owner == 2);
      ++contextCalls;
      return 12u;
    };
    prepare.common.deadline = [](int tick, unsigned kind, CampaignTaskId id) {
      CHECK(tick == 8 && kind == 30 && id == 9);
      return 10;
    };
    prepare.actor = [this](CampaignTaskId id) { return actors.at(id); };
    prepare.casterContext = [this](CampaignTaskId id) {
      CHECK(id == 1);
      ++casterContextCalls;
      return 13u;
    };
    prepare.observationRange = [](unsigned spell) {
      CHECK(spell >= 93 && spell <= 95);
      return spell == 94 ? 17u : 5u;
    };
    const auto area = [](unsigned owner, Cell center, unsigned range) {
      CHECK(owner == 2 && (center == Cell{15, 3, 2}) && range == 17);
    };
    prepare.nearbyOpponents = [area](unsigned owner, Cell center, unsigned range) {
      area(owner, center, range);
      return 11u;
    };
    prepare.nearbyAllies = [area](unsigned owner, Cell center, unsigned range) {
      area(owner, center, range);
      return 14u;
    };
  }
};

void unsummon() {
  World world;
  auto task = makeCampaignUnsummonEvaluator();
  CHECK(task && !task->scan.eligible && !task->issued && !task->winner);
  world.source.hasParent = true;
  prepareCampaignUnsummon(*task, world.source, 8, world.prepare);
  CHECK(!task->scan.eligible && !world.availability);
  world.source.hasParent = false;
  world.wait = std::numeric_limits<int>::max();
  prepareCampaignUnsummon(*task, world.source, 8, world.prepare);
  CHECK(!task->scan.eligible && !world.allyCalls && world.availability == 1);
  world.wait = 7;
  world.actors[1].mana = 50u << 8;
  prepareCampaignUnsummon(*task, world.source, 8, world.prepare);
  CHECK(!task->scan.eligible && !world.allyCalls && task->base.value == -1);
  world.actors[1].mana = 10u << 8;
  prepareCampaignUnsummon(*task, world.source, 8, world.prepare);
  CHECK(task->scan.eligible && task->scan.wait == 7 && task->scan.deadline == 10);
  CHECK(task->opponents == 11 && world.contextCalls == 1 && world.allyCalls == 1 && near(task->base.value, 0.6f));

  int bases = 0, finals = 0, distance = -1, motion = 0;
  unsigned currentKind = 7;
  CampaignUnsummonCandidateServices score;
  score.dimensions = world.prepare.common.dimensions;
  score.actor = world.prepare.actor;
  score.next = [](CampaignTaskId list, CampaignTaskId &cursor) -> std::optional<CampaignTaskId> {
    CHECK(list == 10);
    if (cursor >= 6)
      return std::nullopt;
    return cursor++;
  };
  score.hasMotionStatus = [&](CampaignTaskId id) { CHECK(id >= 3 && id <= 5); ++motion; return false; };
  score.activeTaskKind = [&](CampaignTaskId id) { CHECK(id == 1); return std::optional<unsigned>(currentKind); };
  score.minimumDistance = [](unsigned profile) { CHECK(profile == 0); return 4u; };
  score.regionalMetric = [](CampaignTaskId caster, unsigned category) {
    CHECK(caster == 1 && category == 1);
    return 9;
  };
  score.features = [&](CampaignWizardFeatureSubject allies, CampaignWizardFeatureSubject others,
                        std::initializer_list<CampaignStatusFeature> terms, CampaignWizardScore &seed) {
    CHECK(allies.id == 10 && allies.source == Source::alliedList && others.id == 11 &&
          others.source == Source::opponentList && terms.size() == 2);
    const auto i = terms.begin();
    CHECK(i[0].id == -120 && i[0].weight == 1 && i[1].id == 113 && i[1].weight == 2);
    CHECK(near(seed.value, 0.6f) && seed.input == 8);
    ++bases;
    seed.value += 0.125f;
    seed.input += 1;
  };
  score.addMetric = [&](unsigned id, int amount, float weight, CampaignWizardScore &value) {
    if (id == 55) {
      CHECK(amount == 9 && weight == 2 && value.input == 9 && near(value.value, 0.725f));
      value.value += 0.125f;
      value.input += 1;
    } else {
      CHECK(id == 128 && weight == 1 && value.input == 20);
      CHECK(amount == (finals ? 0 : 5) && near(value.value, finals ? 0.95f : 0.85f));
      distance = amount;
    }
  };
  score.finalScore = [&](CampaignTaskId caster, unsigned spell, unsigned count, CampaignWizardScore value) {
    CHECK(caster == 1 && spell == 60 && count == 1 && value.input == 20);
    ++finals;
    return value.value;
  };
  CHECK(!nextCampaignUnsummonCandidate(*task, 11, score) && task->candidate == 1 && bases == 1 && !motion);
  currentKind = 8;
  CHECK(!nextCampaignUnsummonCandidate(*task, 10, score) && !task->candidate && !finals && bases == 1);
  currentKind = 7;
  task->scan.cursor = 2;
  motion = 0;
  const auto first = nextCampaignUnsummonCandidate(*task, 10, score);
  CHECK(first && near(*first, 0.85f) && task->candidate == 4 && distance == 5 && motion == 2 && bases == 1);
  saveCampaignUnsummonWinner(*task);
  const auto second = nextCampaignUnsummonCandidate(*task, 10, score);
  CHECK(second && near(*second, 0.95f) && task->candidate == 5 && task->winner == 4 && distance == 0 && bases == 1);
  CHECK(!nextCampaignUnsummonCandidate(*task, 10, score) && task->winner == 4);
  const CampaignStatusLifetimeServices lifetime{4, 9, [&](CampaignTaskId id) {
    CHECK(id == 4);
    return world.actors[id].wizard;
  }};
  task->issued = true;
  CHECK(installCampaignUnsummonLifetime(*task, lifetime) == 21 && !task->issued);
  WizardTargetTaskServices execution;
  int wait = 2, casts = 0;
  execution.wait = [&](unsigned caster, unsigned spell, unsigned count) {
    CHECK(caster == 1 && spell == 60 && count == 1);
    return wait;
  };
  execution.cast = [&](unsigned caster, unsigned spell, unsigned target) {
    CHECK(caster == 1 && spell == 60 && target == 4);
    ++casts;
  };
  CHECK(executeCampaignUnsummon(*task, execution, lifetime.actor) && !task->issued && !casts);
  wait = 0;
  CHECK(executeCampaignUnsummon(*task, execution, lifetime.actor) && task->issued && casts == 1);
  CHECK(executeCampaignUnsummon(*task, execution, lifetime.actor) && casts == 1);
  world.actors[4].wizard.health = 0;
  CHECK(!executeCampaignUnsummon(*task, execution, lifetime.actor) && casts == 1);
}

void reserve() {
  World world;
  auto task = makeCampaignManaReserveEvaluator();
  CHECK(task && !task->caster && installCampaignManaReserveLifetime() == 40);
  world.actors[1].wizard.kind = 1;
  prepareCampaignManaReserve(*task, world.source, world.prepare);
  CHECK(!task->caster && !world.allyCalls);
  world.actors[1].wizard.kind = 25;
  world.actors[1].maximumMana = 0;
  prepareCampaignManaReserve(*task, world.source, world.prepare);
  CHECK(!task->caster && !world.allyCalls);
  world.actors[1].maximumMana = 100;
  world.source.hasParent = true;
  prepareCampaignManaReserve(*task, world.source, world.prepare);
  CHECK(task->caster == 1 && world.allyCalls == 1 && world.contextCalls == 1 &&
        world.casterContextCalls == 1 && !world.availability);
  auto &caster = world.actors[1];
  caster.summonLimit = 4;
  caster.summonCount = 2;
  caster.penaltyNumerator = 5;
  unsigned inventoryReads = 0;
  bool pressured = false;
  CampaignManaReserveServices score{world.prepare.actor,
    [] { return std::vector<WizardManaProducer>{{2, true, true, true},
                                               {2, true, false, true},
                                               {2, false, true, true},
                                               {3, true, true, true}}; },
    [&](CampaignTaskId id, unsigned slot) {
      CHECK(id == 1 && slot == inventoryReads++ % 42);
      if (slot == 1)
        return InventoryEntry{0x13, 12, 0, 1};
      if (slot == 3)
        return InventoryEntry{0x13, 20, 0, 0};
      return InventoryEntry{0x12, 100, 0, 1};
    },
    [&](CampaignTaskId id) { CHECK(id == 1); return pressured; }, 2};
  CampaignWizardBudget budget{10, 0, 3};
  const auto first = nextCampaignManaReserveCandidate(*task, budget, score);
  CHECK(first && near(*first, -0.06f) && !task->caster && budget.count == 2 && inventoryReads == 42);
  CHECK(!nextCampaignManaReserveCandidate(*task, budget, score) && budget.count == 2 && inventoryReads == 42);
  pressured = true;
  prepareCampaignManaReserve(*task, world.source, world.prepare);
  const auto second = nextCampaignManaReserveCandidate(*task, budget, score);
  CHECK(second && near(*second, -0.76f) && budget.count == 1 && inventoryReads == 84);
  pressured = false;
  caster.mana = 99u << 8;
  caster.penaltyNumerator = 0;
  prepareCampaignManaReserve(*task, world.source, world.prepare);
  const auto third = nextCampaignManaReserveCandidate(*task, budget, score);
  CHECK(third && near(*third, -0.15f) && budget.count == 0 && inventoryReads == 126);
  score.producerRate = 100;
  prepareCampaignManaReserve(*task, world.source, world.prepare);
  CHECK(nextCampaignManaReserveCandidate(*task, budget, score) == 1.0f && budget.count == -1);
}

} // namespace

int main() {
  unsummon();
  reserve();
  std::cout << "portable campaign mana: " << checks << " checks\n";
}
