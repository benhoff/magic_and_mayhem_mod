#include "../reconstruction/creature-ai/owner_campaign_status.hpp"

#include <cstdlib>
#include <iostream>
#include <limits>
#include <string>
#include <utility>

using namespace mnm::reconstruction::combat;

namespace {
unsigned checks = 0;
using Source = CampaignWizardFeatureSource;

void check(bool condition, const char *message) {
  if (!condition) {
    std::cerr << message << '\n';
    std::exit(1);
  }
  ++checks;
}

using FeatureList = std::vector<std::pair<int, float>>;

struct Fixture {
  CampaignTaskSource source{16, 1, false, false, 0};
  CampaignWizardPreparationServices preparation;
  CampaignStatusCandidateServices candidate;
  std::array<CampaignStatusActor, 9> actors{};
  std::vector<CampaignTaskId> targets;
  std::vector<CampaignTaskId> statuses, castChecks;
  std::vector<Cell> clearanceChecks;
  std::vector<unsigned> rangeChecks;
  std::vector<FeatureList> features;
  std::vector<CampaignTaskId> listChecks;
  std::optional<int> wait = 7;
  int allyCount = 3, targetContextCount = 1, areaCount = 1, tick = 8;
  unsigned spell, kind, expectedRange, nextCalls = 0;
  CampaignWizardScore beforeFinal;

  explicit Fixture(unsigned spellId)
      : spell(spellId), kind(spell == 78 ? 43 : 48), expectedRange(spell == 78 ? 23 : 17) {
    for (auto &actor : actors) {
      actor.wizard.position = {15, 3, 2};
      actor.wizard.owner = 2;
      actor.wizard.health = 40;
      actor.wizard.kind = 12;
      actor.stance = 2;
    }
    actors[0].wizard.position = {-1, 19, 2};
    actors[0].wizard.alternateAllyList = true;
    actors[0].wizard.kind = 25;
    actors[0].wizard.finePosition.z = 18;
    actors[0].wizard.height = 24;
    actors[0].stance = 0;
    preparation.dimensions = {16, 16, 4};
    preparation.availability = [this](CampaignTaskId sourceId, unsigned input) {
      check(sourceId == source.id && input == spell, "status availability family");
      return wait;
    };
    preparation.actor = [this](CampaignTaskId id) { return actors.at(id).wizard; };
    preparation.allies = [](unsigned owner, bool alternate) {
      check(owner == 2 && alternate, "status alternate ally list");
      return 31u;
    };
    preparation.count = [this](CampaignTaskId list) {
      check(list == 31, "status prepared list");
      return allyCount;
    };
    preparation.begin = [](CampaignTaskId list) {
      check(list == 31, "status begin list");
      return 0u;
    };
    preparation.deadline = [this](int requested, unsigned family, CampaignTaskId sourceId) {
      check(requested == tick && family == kind && sourceId == source.id, "status deadline");
      return 10;
    };
    candidate.dimensions = preparation.dimensions;
    candidate.actor = [this](CampaignTaskId id) { return actors.at(id); };
    candidate.next = [this](CampaignTaskId list, CampaignTaskId &cursor) -> std::optional<CampaignTaskId> {
      check(list == 31, "status retained iterator list");
      ++nextCalls;
      if (cursor == targets.size())
        return std::nullopt;
      return targets.at(cursor++);
    };
    candidate.hasMotionStatus = [this](CampaignTaskId target) {
      statuses.push_back(target);
      return target == 1;
    };
    candidate.canCast = [this](CampaignTaskId caster, unsigned input, Cell from, CampaignTaskId target) {
      check(caster == 0 && input == spell && from == Cell{15, 3, 2}, "status cast positioning");
      castChecks.push_back(target);
      return target != 4;
    };
    candidate.tile = [this](Cell cell) {
      clearanceChecks.push_back(cell);
      if (cell.x == 6)
        return CampaignStatusTile{true, std::nullopt};
      if (cell.x == 7)
        return CampaignStatusTile{false, 1};
      return CampaignStatusTile{false, 0};
    };
    candidate.targetFeatureFlag = true;
    candidate.featureList = [](CampaignWizardFeatureSubject subject) {
      check(subject.source == Source::target && subject.flag, "status descriptor");
      return 32u;
    };
    candidate.observationRange = [this](unsigned id) {
      rangeChecks.push_back(id);
      switch (id) {
      case 93: return 11u;
      case 94: return 17u;
      case 95: return 13u;
      case 78: return 23u;
      }
      check(false, "unexpected observation range");
      return 0u;
    };
    candidate.nearbyOpponents = [this](unsigned owner, Cell point, std::uint32_t range) {
      check(owner == 2 && point == Cell{15, 3, 2} && range == expectedRange, "status opponents context");
      return 33u;
    };
    candidate.nearbyAllies = [this](unsigned owner, Cell point, std::uint32_t range) {
      check(owner == 2 && point == Cell{15, 3, 2} && range == expectedRange, "status allies context");
      return 34u;
    };
    candidate.count = [this](CampaignTaskId id) {
      listChecks.push_back(id);
      return id == 32 ? targetContextCount : areaCount;
    };
    candidate.features = [this](CampaignWizardFeatureSubject first, CampaignWizardFeatureSubject second,
                                std::initializer_list<CampaignStatusFeature> inputs, CampaignWizardScore &score) {
      check(second.source == Source::opponentList &&
            ((first.source == Source::target && second.id == 32) ||
             (first.source == Source::alliedList && first.id == 34 && second.id == 33)), "status scoring endpoints");
      auto &list = features.emplace_back();
      for (auto input : inputs)
        list.emplace_back(input.id, input.weight);
      score.value += 0.125f;
    };
    candidate.finalScore = [this](CampaignTaskId caster, unsigned input, unsigned count, CampaignWizardScore score) {
      check(caster == 0 && input == spell && count == 1, "status finalize context");
      beforeFinal = score;
      return score.value + 0.25f;
    };
  }
};

void verifyInstalled(CampaignStatusEvaluator &task, unsigned spell, const Fixture &f) {
  CampaignStatusLifetimeServices s{4, 9, f.preparation.actor};
  task.execution.issued = true;
  check(installCampaignStatusLifetime(task, s) == 21, "status height lifetime");
  check(task.execution.spell == spell && task.execution.target == 0 &&
        task.execution.source == 0 && !task.execution.issued, "install saved status task");
  AutonomousWorld world;
  world.creatures.resize(1);
  world.creatures[0].ai.health = 40;
  unsigned casts = 0;
  WizardTargetTaskServices execution{
      [](unsigned, unsigned, unsigned) { return 0; },
      [](unsigned) { check(false, "unexpected mana item"); },
      [](unsigned, unsigned, unsigned) { return 0; },
      [&](unsigned caster, unsigned type, unsigned target) {
        check(caster == 0 && target == 0 && type == spell, "existing status execution");
        ++casts;
      },
      [](unsigned) { return false; }};
  const std::vector<unsigned> mana{256}, costs(85, 1);
  check(executeWizardTargetTask(task.execution, world, mana, costs, execution), "issued status task");
  check(executeWizardTargetTask(task.execution, world, mana, costs, execution) &&
        task.execution.issued && casts == 1, "status issued latch");
}

void verifySpell78() {
  Fixture f(78);
  auto task = makeCampaignStatusEvaluator(CampaignStatusSpell::spell78);
  check(task && !task->scan.eligible && !task->winner && task->execution.spell == 78, "fresh kind 43");
  f.source.hasParent = true;
  prepareCampaignStatusTask(*task, f.source, f.tick, f.preparation);
  check(!task->scan.eligible, "reject child source");
  f.source.hasParent = false;
  f.wait = std::numeric_limits<int>::max();
  prepareCampaignStatusTask(*task, f.source, f.tick, f.preparation);
  check(!task->scan.eligible && task->scan.wait == *f.wait, "reject infinite readiness");
  f.wait = 7;
  f.allyCount = 0;
  prepareCampaignStatusTask(*task, f.source, f.tick, f.preparation);
  check(!task->scan.eligible && task->scan.list == 31, "reject empty ally scan");
  f.allyCount = 3;
  prepareCampaignStatusTask(*task, f.source, f.tick, f.preparation);
  f.targets = {1, 2, 3, 4, 0, 5, 6};
  f.actors[2].wizard.treatmentBlocked = true;
  f.actors[3].wizard.treatmentExcluded = true;
  f.actors[5].wizard.owner = 3;
  check(nextCampaignStatusCandidate(*task, 10, f.candidate) == 1.5f && task->candidate == 0 &&
        f.statuses == std::vector<CampaignTaskId>{1, 2, 3, 4, 0} &&
        f.castChecks == std::vector<CampaignTaskId>{4, 0}, "spell 78 scan and cast gates");
  check(f.beforeFinal.input == 2 && f.features == std::vector<FeatureList>{
        {{12, 1}, {2, 1}, {6, 1}, {-7, 1}, {70, 1}, {-59, 1}, {60, 1}, {-64, 1}},
        {{-1, 1}, {2, 2}, {6, 1}, {-7, 1}, {70, 2}, {-59, 1}, {60, 2}}},
        "spell 78 wizard seed and weighted features");
  check(f.rangeChecks == std::vector<unsigned>{93, 94, 95, 78} &&
        f.listChecks == std::vector<CampaignTaskId>{32, 33}, "spell 78 range and hostile count");
  saveCampaignStatusWinner(*task);
  f.targetContextCount = 0;
  f.areaCount = 0;
  check(nextCampaignStatusCandidate(*task, 10, f.candidate) == 0.25f && task->candidate == 5 &&
        task->winner == 0 && f.features.size() == 2, "empty contexts and independent winner");
  check(!nextCampaignStatusCandidate(*task, 11, f.candidate) && task->candidate == 6,
        "deadline keeps prefetched target without evaluating it");
  verifyInstalled(*task, 78, f);
}

void verifySpell84() {
  Fixture f(84);
  auto task = makeCampaignStatusEvaluator(CampaignStatusSpell::spell84);
  check(task && !task->scan.eligible && !task->winner && task->execution.spell == 84, "fresh kind 48");
  prepareCampaignStatusTask(*task, f.source, f.tick, f.preparation);
  f.targets = {1, 2, 3, 4, 5, 6, 7, 8, 0};
  f.actors[2].status84Excluded = true;
  f.actors[3].profileIndex = 22;
  f.actors[4].stance = 1;
  f.actors[5].wizard.position.z = 3;
  f.actors[6].wizard.position.x = 6;
  f.actors[7].wizard.position.x = 7;
  f.actors[8].wizard.treatmentExcluded = true;
  f.actors[0].wizard.position = {15, 3, 2};
  check(nextCampaignStatusCandidate(*task, 10, f.candidate) == 1.0f && task->candidate == 0 &&
        f.castChecks == std::vector<CampaignTaskId>{5, 6, 7, 0} &&
        f.clearanceChecks == std::vector<Cell>{{6, 3, 3}, {7, 3, 3}, {15, 3, 3}},
        "spell 84 checks profile, stance, height, obstruction and actor occupancy");
  check(f.beforeFinal.input == 2 && f.features == std::vector<FeatureList>{
        {{-12, 1}, {2, 8}, {-6, 1}, {7, 2}, {60, 1}, {-65, 1}, {64, 1}},
        {{12, 1}, {-1, 1}, {2, 2}, {7, 1}, {70, 1}, {59, 2}, {60, 2}, {64, 1}, {-65, 2}}},
        "spell 84 self seed and weighted features");
  check(f.rangeChecks == std::vector<unsigned>{93, 94, 95} &&
        f.listChecks == std::vector<CampaignTaskId>{32, 33}, "spell 84 range and hostile count");
  saveCampaignStatusWinner(*task);
  check(!nextCampaignStatusCandidate(*task, 10, f.candidate) && task->winner == 0,
        "spell 84 winner survives exhaustion");
  verifyInstalled(*task, 84, f);
}
} // namespace

int main() {
  verifySpell78();
  verifySpell84();
  std::cout << "portable campaign status: " << checks << " checks\n";
}
