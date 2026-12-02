#include "../reconstruction/creature-ai/owner_campaign_ally_effect.hpp"

#include <cstdlib>
#include <iostream>
#include <limits>
#include <utility>

using namespace mnm::reconstruction::combat;

namespace {

unsigned checks;
using FeatureList = std::vector<std::pair<int, float>>;

void check(bool condition, const char *message) {
  if (!condition) {
    std::cerr << message << '\n';
    std::exit(1);
  }
  ++checks;
}

struct Fixture {
  CampaignTaskSource source{16, 1, false, false, 0};
  std::array<CampaignStatusActor, 7> actors{};
  std::vector<CampaignTaskId> targets, castChecks, statusChecks, finalized;
  std::vector<FeatureList> featureCalls;
  std::vector<float> scoreSeeds, scoreInputs;
  std::vector<unsigned> ranges;
  CampaignWizardPreparationServices preparation;
  CampaignAllyEffectCandidateServices candidate;
  int wait = 7, listSize = 6, targetContextCount = 1;
  unsigned spell;

  explicit Fixture(unsigned selected) : spell(selected) {
    for (unsigned id = 0; id < actors.size(); ++id) {
      actors[id].wizard.position = {int(id), 3, 2};
      actors[id].wizard.owner = id == 0 ? 2 : 5;
      actors[id].wizard.kind = 25;
      actors[id].wizard.height = 24;
      actors[id].wizard.finePosition.z = 18;
      actors[id].stance = 2;
    }
    actors[0].wizard.position = {-1, 19, 2};
    actors[0].wizard.alternateAllyList = true;
    preparation.dimensions = {16, 16, 4};
    preparation.availability = [this](CampaignTaskId id, unsigned requested) -> std::optional<int> {
      check(id == source.id && requested == spell, "selected spell availability");
      return wait;
    };
    preparation.actor = [this](CampaignTaskId id) { return actors.at(id).wizard; };
    preparation.allies = [](unsigned owner, bool alternate) {
      check(owner == 2 && alternate, "selected ally root");
      return 31u;
    };
    preparation.count = [this](CampaignTaskId id) {
      check(id == 31, "initial ally count");
      return listSize;
    };
    preparation.begin = [](CampaignTaskId id) {
      check(id == 31, "initial cursor list");
      return 0u;
    };
    preparation.deadline = [this](int tick, unsigned kind, CampaignTaskId id) {
      check(tick == 8 && kind == (spell == 74 ? 39u : 51u) && id == source.id, "evaluating task deadline");
      return 10;
    };

    auto &s = candidate.common;
    s.dimensions = preparation.dimensions;
    s.actor = [this](CampaignTaskId id) { return actors.at(id); };
    s.next = [this](CampaignTaskId id, CampaignTaskId &cursor) -> std::optional<CampaignTaskId> {
      check(id == 31, "continued ally list");
      if (cursor == targets.size())
        return std::nullopt;
      return targets.at(cursor++);
    };
    s.canCast = [this](CampaignTaskId caster, unsigned selectedSpell, Cell from, CampaignTaskId target) {
      check(caster == 0 && selectedSpell == spell && from == Cell{15, 3, 2}, "wrapped positioning");
      castChecks.push_back(target);
      return target != 3;
    };
    candidate.hasSpell85 = [this](CampaignTaskId target) {
      check(!castChecks.empty() && castChecks.back() == target, "spell status follows positioning");
      statusChecks.push_back(target);
      return target == 4;
    };
    candidate.regionalMetric = [](CampaignTaskId, unsigned category) {
      check(category == 0, "spell 85 regional category");
      return -7;
    };
    candidate.addMetric = [](unsigned feature, int value, float weight, CampaignWizardScore &score) {
      check(feature == 55 && value == -7 && weight == 2, "spell 85 metric feature and weight");
      score.value += 0.125f;
    };
    using Source = CampaignWizardFeatureSource;
    s.targetFeatureFlag = true;
    s.featureList = [](CampaignWizardFeatureSubject target) {
      check(target.source == Source::target && target.flag, "target feature subject");
      return 32u;
    };
    s.observationRange = [this](unsigned input) {
      ranges.push_back(input);
      return input == 94 ? 17u : 11u;
    };
    s.nearbyOpponents = [](unsigned owner, Cell at, unsigned range) {
      check(owner == 2 && at.y == 3 && at.z == 2 && range == 17, "opponent lookup uses caster owner and target position");
      return at.x == 4 ? 33u : 34u;
    };
    s.nearbyAllies = [](unsigned owner, Cell at, unsigned range) {
      check(owner == 2 && at.y == 3 && at.z == 2 && range == 17, "ally lookup uses caster owner and target position");
      return 35u;
    };
    s.count = [this](CampaignTaskId list) {
      return list == 32 ? targetContextCount : (list == 33 ? 0 : 3);
    };
    s.features = [this](CampaignWizardFeatureSubject first, CampaignWizardFeatureSubject second,
                        std::initializer_list<CampaignStatusFeature> terms, CampaignWizardScore &score) {
      check(second.source == Source::opponentList &&
            ((first.source == Source::target && second.id == 32) ||
             (first.source == Source::alliedList && first.id == 35 && second.id == 34)), "scoring records");
      auto &features = featureCalls.emplace_back();
      for (auto term : terms)
        features.emplace_back(term.id, term.weight);
      scoreSeeds.push_back(score.value);
      scoreInputs.push_back(score.input);
      score.value += 0.125f;
    };
    s.finalScore = [this](CampaignTaskId caster, unsigned requested, unsigned count, CampaignWizardScore score) {
      check(caster == 0 && requested == spell && count == 1, "final score submission");
      finalized.push_back(castChecks.back());
      return score.value + 0.25f;
    };
  }
};

void executeInstalled(CampaignAllyEffectEvaluator &task, CampaignTaskId target) {
  const unsigned spell = static_cast<unsigned>(task.spell);
  AutonomousWorld world;
  world.creatures.resize(target + 1);
  world.creatures[target].ai.health = 4;
  unsigned casts = 0, items = 0;
  WizardTargetTaskServices execution{
      [](unsigned, unsigned, unsigned) { return 0; },
      [&](unsigned id) {
        check(id == 0, "caster mana item");
        ++items;
      },
      [&](unsigned caster, unsigned type, unsigned aim) {
        check(caster == 0 && aim == target && type == spell, "installed positioning");
        return 0;
      },
      [&](unsigned caster, unsigned type, unsigned aim) {
        check(caster == 0 && aim == target && type == spell, "existing cast handoff");
        ++casts;
      },
      [](unsigned) { return false; }};
  std::vector<unsigned> mana(target + 1), costs(86, 1);
  if (spell == 74) {
    check(executeWizardTargetTask(task.execution, world, mana, costs, execution) && items == 1 &&
          casts == 1 && task.execution.issued, "spell 74 continues after inventory use");
  } else {
    mana[0] = 256;
    check(executeWizardTargetTask(task.execution, world, mana, costs, execution) && items == 0 &&
          casts == 1 && task.execution.issued, "spell 85 cast submission");
  }
  check(executeWizardTargetTask(task.execution, world, mana, costs, execution) && casts == 1,
        "issued latch prevents repeated casts");
}

void spell74() {
  Fixture f(74);
  auto task = makeCampaignAllyEffectEvaluator(CampaignAllyEffectSpell::spell74);
  check(task && !task->scan.eligible && !task->winner && task->execution.spell == 74, "kind 39 factory");
  f.source.hasParent = true;
  prepareCampaignAllyEffectTask(*task, f.source, 8, f.preparation);
  check(!task->scan.eligible, "nested source");
  f.source.hasParent = false;
  f.wait = std::numeric_limits<int>::max();
  prepareCampaignAllyEffectTask(*task, f.source, 8, f.preparation);
  check(!task->scan.eligible && task->scan.wait == f.wait, "infinite readiness");
  f.wait = 7;
  f.listSize = 0;
  prepareCampaignAllyEffectTask(*task, f.source, 8, f.preparation);
  check(!task->scan.eligible, "empty ally list");
  f.listSize = 6;
  prepareCampaignAllyEffectTask(*task, f.source, 8, f.preparation);
  f.actors[1].wizard.defended = true;
  f.actors[2].wizard.treatmentBlocked = true;
  f.targets = {1, 2, 3, 4, 5, 6};
  check(nextCampaignAllyEffectCandidate(*task, 10, f.candidate) == 1.5f && task->candidate == 5 &&
        f.castChecks == std::vector<CampaignTaskId>{3, 4, 5} &&
        f.finalized == std::vector<CampaignTaskId>{5}, "spell 74 requires positive opponent count");
  const FeatureList local{{12,2},{2,2},{6,2},{7,2},{-59,2},{-60,2},{64,2},{65,2}};
  const FeatureList area{{-1,1},{-2,1},{-6,1},{-7,1},{59,1},{60,1},{64,1},{65,1}};
  check(f.featureCalls == std::vector<FeatureList>{local, local, area} &&
        f.scoreSeeds == std::vector<float>{1, 1, 1.125f} &&
        f.scoreInputs == std::vector<float>{2, 2, 2}, "spell 74 feature and seed order");
  saveCampaignAllyEffectWinner(*task);
  f.targetContextCount = 0;
  check(nextCampaignAllyEffectCandidate(*task, 10, f.candidate) == 0.5f && task->candidate == 6 &&
        f.featureCalls.at(3) == local && f.scoreSeeds.at(3) == 0 && task->winner == 5,
        "spell 74 runs the target score for an empty context and keeps its winner");
  check(!nextCampaignAllyEffectCandidate(*task, 10, f.candidate), "spell 74 list exhaustion");

  CampaignCureLifetimeServices delay;
  delay.mode = 3;
  delay.mapLevels = 4;
  delay.effectDelay = 9;
  delay.actor = f.preparation.actor;
  task->execution.issued = true;
  check(installCampaignAllyEffectLifetime(*task, delay) == 24 &&
        task->execution.target == 5 && !task->execution.issued, "spell 74 clearance lifetime");
  delay.mode = 0;
  unsigned steps = 0;
  delay.beginPropagation = [] { return true; };
  delay.stepPropagation = [&] { return ++steps == 3; };
  check(installCampaignAllyEffectLifetime(*task, delay) == 18 && steps == 3, "spell 74 propagation lifetime");
  delay.beginPropagation = [] { return false; };
  check(installCampaignAllyEffectLifetime(*task, delay) == 15 && steps == 3, "spell 74 absent propagation entry");
  executeInstalled(*task, 5);
}

void spell85() {
  Fixture f(85);
  auto task = makeCampaignAllyEffectEvaluator(CampaignAllyEffectSpell::spell85);
  check(task && !task->scan.eligible && !task->winner && task->execution.spell == 85, "kind 51 factory");
  prepareCampaignAllyEffectTask(*task, f.source, 8, f.preparation);
  f.actors[1].wizard.treatmentExcluded = true;
  f.actors[2].stance = 1;
  f.targets = {1, 2, 3, 4, 0, 5, 6};
  f.targetContextCount = 0;
  check(nextCampaignAllyEffectCandidate(*task, 10, f.candidate) == 1.125f && task->candidate == 0 &&
        f.castChecks == std::vector<CampaignTaskId>{3, 4, 0} &&
        f.statusChecks == std::vector<CampaignTaskId>{4, 0}, "spell 85 rejects active effects after positioning");
  check(f.featureCalls == std::vector<FeatureList>{
        {{2,5},{6,2},{7,2}},
        {{-12,1},{-1,1},{2,2},{7,1},{70,1},{59,2},{60,2},{64,1},{65,2}}} &&
        f.scoreSeeds == std::vector<float>{0.625f, 0.75f} &&
        f.scoreInputs == std::vector<float>{2, 2}, "spell 85 metric, self seed and area fallback");
  saveCampaignAllyEffectWinner(*task);
  f.targetContextCount = 1;
  check(nextCampaignAllyEffectCandidate(*task, 10, f.candidate) == 0.5f && task->candidate == 5 &&
        f.featureCalls.size() == 3 && f.ranges == std::vector<unsigned>{93, 94, 95} && task->winner == 0, "spell 85 populated context skips area fallback");
  check(!nextCampaignAllyEffectCandidate(*task, 11, f.candidate) && task->candidate == 6 &&
        f.castChecks.back() == 5, "spell 85 prefetches and stops at the deadline");
  CampaignCureLifetimeServices delay;
  delay.mode = 0;
  delay.mapLevels = 4;
  delay.effectDelay = 9;
  delay.actor = f.preparation.actor;
  task->execution.issued = true;
  check(installCampaignAllyEffectLifetime(*task, delay) == 21 &&
        task->execution.target == 0 && !task->execution.issued, "spell 85 uses winner height estimate");
  executeInstalled(*task, 0);
}

} // namespace

int main() {
  spell74();
  spell85();
  std::cout << "portable campaign effects: " << checks << " checks\n";
}
