#include "../reconstruction/creature-ai/owner_campaign_wizard.hpp"

#include <cstdlib>
#include <iostream>
#include <limits>
#include <string>
#include <utility>

using namespace mnm::reconstruction::combat;

namespace {
unsigned checks = 0;
void check(bool passed, const char *message) {
  if (!passed) {
    std::cerr << message << '\n';
    std::exit(1);
  }
  ++checks;
}

struct Fixture {
  CampaignTaskSource source{16, 1, false, false, 0};
  std::array<CampaignWizardActor, 7> actors{};
  CampaignWizardPreparationServices preparation;
  CampaignWizardCandidateServices candidate;
  int wait = 7, deadline = 10, targetCount = 5, featuresCount = 1;
  int ownerReads = 0, nextCalls = 0, maxima = 0, input = 0;
  float weight = 0;
  std::optional<int> offeredWait = 7;
  std::vector<CampaignTaskId> targets{1, 2, 3, 4, 5};
  std::vector<std::vector<int>> features;
  std::vector<std::string> trace;

  Fixture() {
    auto &caster = actors[0];
    caster.position = {-1, 19, 2};
    caster.centerOffset = 8;
    caster.height = 19;
    caster.launchOffset = {-5, 4, 6};
    caster.owner = 2;
    caster.alternateAllyList = true;
    preparation.dimensions = {16, 16};
    preparation.actor = [this](CampaignTaskId id) { return actors.at(id); };
    preparation.availability = [this](CampaignTaskId id, unsigned spell) {
      check(id == source.id && (spell == 41 || spell == 73), "availability context");
      trace.push_back("availability");
      return offeredWait;
    };
    preparation.allies = [this](unsigned owner, bool alternate) {
      check(owner == 2 && alternate, "alternate Cure list");
      trace.push_back("allies");
      return 31u;
    };
    preparation.observerOwner = 4;
    preparation.opponentsNear = [this](unsigned owner, Cell from, unsigned observer) {
      check(owner == 2 && observer == 4 && from == Cell{15, 3, 2}, "Sphere target list origin");
      trace.push_back("opponents");
      return 32u;
    };
    preparation.count = [this](CampaignTaskId list) {
      check(list == 31 || list == 32, "preparation list");
      trace.push_back("count");
      return targetCount;
    };
    preparation.begin = [this](CampaignTaskId list) {
      check(list == 31 || list == 32, "begin list");
      trace.push_back("begin");
      return 0u;
    };
    preparation.opponentContext = [this](unsigned owner) {
      check(owner == 2, "opposition owner");
      ++ownerReads;
      trace.push_back("context");
      return 33u;
    };
    preparation.opponentList = [this](CampaignTaskId context) {
      check(context == 33, "opposition context");
      trace.push_back("expand");
      return 34u;
    };
    preparation.deadline = [this](int tick, unsigned kind, CampaignTaskId id) {
      check((kind == 21 || kind == 38) && id == 16 && tick == 8, "scheduler deadline input");
      trace.push_back("deadline");
      return deadline;
    };
    candidate.dimensions = preparation.dimensions;
    candidate.actor = preparation.actor;
    candidate.next = [this](CampaignTaskId list, CampaignTaskId &cursor) -> std::optional<CampaignTaskId> {
      check(list == 31 || list == 32, "retained source collection");
      ++nextCalls;
      if (cursor == targets.size())
        return std::nullopt;
      return targets.at(cursor++);
    };
    candidate.maximumHealth = [this](CampaignTaskId) { ++maxima; return 100; };
    candidate.featureList = [](CampaignWizardFeatureSubject subject) {
      check(subject.source == CampaignWizardFeatureSource::target, "Cure feature subject");
      return 34u;
    };
    candidate.count = [this](CampaignTaskId list) {
      check(list == 34, "scoring list");
      return featuresCount;
    };
    candidate.features = [this](CampaignWizardFeatureSubject first, CampaignWizardFeatureSubject second,
                                 std::initializer_list<int> ids, CampaignWizardScore &score) {
      check(first.id != second.id, "scoring feature pair");
      features.emplace_back(ids);
      score.value += 0.125f;
      trace.push_back("features");
    };
    candidate.addScore = [this](int value, float importance, CampaignWizardScore &score) {
      input = value;
      weight = importance;
      score.value += 0.25f;
      trace.push_back("add");
    };
    candidate.finalScore = [this](CampaignTaskId casterId, unsigned spell, unsigned count,
                                   CampaignWizardScore score) {
      check(casterId == 0 && (spell == 41 || spell == 73) && count == 1, "final score context");
      trace.push_back("final");
      return score.value;
    };
  }
};

void verifyPreparation() {
  Fixture f;
  auto cure = makeCampaignCureEvaluator();
  auto sphere = makeCampaignSphereEvaluator();
  check(cure && sphere && !cure->scan.eligible && !sphere->scan.eligible &&
        !cure->winner && !sphere->winner, "fresh independent evaluators");
  f.source.hasParent = true;
  prepareCampaignCureTask(*cure, f.source, 8, f.preparation);
  prepareCampaignSphereTask(*sphere, f.source, 8, f.preparation);
  check(f.trace.empty() && !cure->scan.eligible && !sphere->scan.eligible, "reject nested source");
  f.source.hasParent = false;
  f.source.summonRestricted = true;
  prepareCampaignCureTask(*cure, f.source, 8, f.preparation);
  check(f.trace.empty(), "reject flagged source");
  f.source.summonRestricted = false;
  f.offeredWait = std::numeric_limits<int>::max();
  prepareCampaignSphereTask(*sphere, f.source, 8, f.preparation);
  check(!sphere->scan.eligible && sphere->scan.wait == *f.offeredWait && f.trace.size() == 1,
        "observed infinite wait");
  f.offeredWait = std::nullopt;
  prepareCampaignCureTask(*cure, f.source, 8, f.preparation);
  check(!cure->scan.eligible && f.trace.size() == 2, "unobserved spell");
  f.offeredWait = f.wait;
  f.targetCount = 0;
  f.trace.clear();
  prepareCampaignSphereTask(*sphere, f.source, 8, f.preparation);
  check(!sphere->scan.eligible && f.trace == std::vector<std::string>{"availability", "opponents", "count"},
        "empty opposition skips cursor, context and deadline");
  f.targetCount = 2;
  f.trace.clear();
  prepareCampaignSphereTask(*sphere, f.source, 8, f.preparation);
  check(sphere->scan.eligible && sphere->advance && sphere->scan.deadline == 10 &&
        f.trace == std::vector<std::string>{"availability", "opponents", "count", "begin",
                                           "context", "expand", "deadline"}, "prepared Sphere state");
}

WizardTargetTaskServices executionServices(unsigned spell, CampaignTaskId target,
                                          std::vector<std::string> &trace) {
  return {
      [&, spell](unsigned source, unsigned actual, unsigned count) {
        check(source == 0 && actual == spell && count == 1, "installed task wait");
        trace.push_back("ready");
        return 0;
      },
      [](unsigned) { check(false, "unexpected mana item"); },
      [&, spell, target](unsigned source, unsigned actual, unsigned id) {
        check(source == 0 && actual == spell && id == target, "installed task positioning");
        trace.push_back("prepare");
        return 0;
      },
      [&, spell, target](unsigned source, unsigned actual, unsigned id) {
        check(source == 0 && actual == spell && id == target, "installed task cast");
        trace.push_back("cast");
      },
      [](unsigned) { return false; }};
}

void verifyCure() {
  Fixture f;
  f.actors[1].treatmentBlocked = true;
  f.actors[2].health = 85;
  f.actors[3].health = 46;
  f.actors[3].kind = 25;
  f.actors[3].curePriority = true;
  f.actors[3].height = 24;
  f.actors[3].finePosition.z = 18;
  f.actors[4].health = 60;
  f.actors[4].kind = 4;
  f.actors[4].curePriority = true;
  f.actors[4].curePrioritySuppressed = true;
  f.actors[4].recentDamage = 4;
  f.actors[5].health = 70;
  f.actors[5].kind = 4;
  auto task = makeCampaignCureEvaluator();
  prepareCampaignCureTask(*task, f.source, 8, f.preparation);
  check(task->scan.eligible && task->scan.list == 31 && task->scan.wait == 7, "Cure preparation");
  CampaignCureCandidateServices services{f.candidate, 25,
      [](CampaignTaskId caster, Cell from, CampaignTaskId target) {
        check(caster == 0 && from == Cell{15, 3, 2} && target >= 3, "Cure line admission");
        return target != 5;
      }};
  check(nextCampaignCureCandidate(*task, 10, services) == 1.25f && task->candidate == 3 &&
        f.maxima == 4 && f.features.empty() && f.input == 75 && f.weight == 1.0f,
        "Cure skips exclusions and small injuries, prioritizes urgent wizard");
  saveCampaignCureWinner(*task);
  check(nextCampaignCureCandidate(*task, 10, services) == 0.375f && task->candidate == 4 &&
        task->winner == 3 && f.features == std::vector<std::vector<int>>{{12, 6, 7, -64, -65}} &&
        f.input == 29, "Cure retained winner and ordered feature pass");
  check(!nextCampaignCureCandidate(*task, 11, services) && task->candidate == 5 && f.nextCalls == 5,
        "Cure consumes cursor before expired deadline check");

  CampaignCureLifetimeServices lifetime;
  lifetime.actor = f.preparation.actor;
  lifetime.mode = 3;
  lifetime.mapLevels = 4;
  lifetime.effectDelay = 9;
  task->execution.issued = true;
  check(installCampaignCureLifetime(*task, lifetime) == 21 && !task->execution.issued &&
        task->execution.target == 3, "Cure installs saved target and height lifetime");
  lifetime.mode = 0;
  unsigned advances = 0;
  lifetime.beginPropagation = [] { return true; };
  lifetime.stepPropagation = [&] { return ++advances == 3; };
  check(installCampaignCureLifetime(*task, lifetime) == 15 && advances == 3, "Cure propagation lifetime");
  lifetime.beginPropagation = [] { return false; };
  check(installCampaignCureLifetime(*task, lifetime) == 12 && advances == 3, "Cure missing propagation entry");

  AutonomousWorld world;
  world.creatures.resize(4);
  world.creatures[3].ai.health = 46;
  world.creatures[3].ai.maximumHealth = 100;
  f.trace.clear();
  const auto active = executionServices(41, 3, f.trace);
  check(executeWizardTargetTask(task->execution, world, std::vector<unsigned>(4, 2560),
        std::vector<unsigned>(74, 1), active) && task->execution.issued &&
        f.trace == std::vector<std::string>{"ready", "prepare", "cast"}, "Cure proposal reaches stock cast");
}

void verifySphere() {
  Fixture f;
  f.targets = {1, 2, 3, 4};
  f.actors[2].finePosition = {-20, 55, 30};
  f.actors[2].centerOffset = 10;
  f.actors[2].height = 24;
  f.actors[3].health = 9;
  f.actors[3].owner = 2;
  f.actors[3].kind = 4;
  f.actors[3].specialDefense = true;
  f.actors[4].health = 10;
  f.actors[4].kind = 24;
  f.actors[4].defended = true;
  f.actors[5].health = 30;
  f.actors[5].kind = 4;
  f.actors[5].specialDefense = true;
  auto task = makeCampaignSphereEvaluator();
  prepareCampaignSphereTask(*task, f.source, 8, f.preparation);
  CampaignWizardBudget budget{50, 0, 12};
  CampaignSphereCandidateServices services;
  services.common = f.candidate;
  services.speed = 8;
  services.motionSteps = 8;
  services.damage = 40;
  services.defensePercent = 25;
  services.specialDefenseThreshold = 15;
  unsigned probes = 0, step = 0, bounces = 0;
  CampaignTaskId shot = 0;
  bool yield = true;
  std::vector<std::optional<CampaignTaskId>> exclusions;
  services.findStand = [&](CampaignTaskId caster, Cell from, CampaignTaskId target,
                           CampaignWizardBudget &, int &grant, bool &reset) -> std::optional<CampaignSphereStand> {
    check(caster == 0 && from == Cell{15, 3, 2}, "Sphere stand origin");
    ++probes;
    if (probes == 2) {
      check(!reset && grant == 22 && target == 1, "Sphere resumes yielded search");
    } else {
      check(reset && grant == 25, "Sphere resets search per target");
    }
    grant -= 3;
    reset = false;
    if (yield)
      return std::nullopt;
    return CampaignSphereStand{{target == 2 ? 15 : 4, 3, 2}, int(target) + 5, true};
  };
  services.remaining = [&](const CampaignWizardBudget &) { return yield ? 0 : 5; };
  services.beginTrajectory = [&](CampaignTaskId caster, CampaignTaskId target, Cell launch, Cell aim, unsigned speed) {
    check(caster == 0 && speed == 8, "Sphere trajectory subject");
    if (target == 2)
      check(launch == Cell{483, 108, 57} && aim == Cell{502, 65, 54}, "Sphere wraps fine coordinates and applies offsets");
    shot = target;
    step = 0;
  };
  services.step = [&]() -> CampaignSphereMotionStep {
    using Result = CampaignSphereMotionResult;
    ++step;
    if (shot == 1)
      return step == 1 ? CampaignSphereMotionStep{Result::progress, 0} :
                         CampaignSphereMotionStep{Result::stop, {}};
    if (shot == 2) {
      switch (step) {
      case 1: return {Result::bounce, {}};
      case 2: return {Result::progress, 3};
      case 3: return {Result::progress, 4};
      case 4: return {Result::progress, 5};
      default: break;
      }
    }
    return {Result::stop, {}};
  };
  services.ignoreActor = [&](std::optional<CampaignTaskId> id) { exclusions.push_back(id); };
  services.bounce = [&] { ++bounces; };
  check(!nextCampaignSphereCandidate(*task, 8, budget, services) && task->candidate->target == 1 &&
        f.nextCalls == 1 && budget.count == 12, "Sphere retains yielded candidate");
  yield = false;
  check(nextCampaignSphereCandidate(*task, 8, budget, services) == 0.625f &&
        task->candidate->target == 2 && f.input == 41 && f.weight == 5 && budget.count == 7 &&
        bounces == 1 && exclusions == std::vector<std::optional<CampaignTaskId>>{{}, 2, 2, 2},
        "Sphere rejects self-hit and accounts for bounce, defense, friendly fire and wizard bonus");
  check(f.features == std::vector<std::vector<int>>{{-6, -7, 64, 65, 70}, {-1, -2, -6, -7, 59, 60, 64, 65}},
        "Sphere ordered opposition features");
  saveCampaignSphereWinner(*task);
  f.featuresCount = 0;
  check(nextCampaignSphereCandidate(*task, 8, budget, services) == 0.5f &&
        task->candidate->target == 3 && task->winner->target == 2 &&
        f.features.back() == std::vector<int>{-59, 60, 64, 65}, "Sphere fallback feature list and saved target");
  check(!nextCampaignSphereCandidate(*task, 11, budget, services) && task->candidate->target == 4,
        "Sphere advances before expired deadline check");

  CampaignSphereLifetimeServices lifetime;
  lifetime.dimensions = f.preparation.dimensions;
  lifetime.speed = 8;
  lifetime.snapshotOrder = [&](CampaignTaskId id) {
    check(id == 0, "Sphere save source order");
    f.trace.push_back("snapshot");
    return WizardPostMove{2, 17, {-1, 18, 1}};
  };
  lifetime.moveToStand = [&](CampaignTaskId id, Cell cell) {
    check(id == 0 && cell == Cell{15, 3, 2}, "Sphere move to winning stand");
    f.trace.push_back("move");
    f.actors[0].action = 2;
    f.actors[0].motionSpeed = 512;
  };
  lifetime.actor = f.preparation.actor;
  lifetime.fineDistanceSquared = [&](Cell stand, Cell target) {
    check(stand == Cell{496, 112, 32} && target == Cell{502, 65, 54},
          "Sphere measured stand and target centers");
    return 2304;
  };
  f.trace.clear();
  check(installCampaignSphereLifetime(*task, lifetime) == 22 &&
        f.trace == std::vector<std::string>{"snapshot", "move"} && !task->execution.cast.issued,
        "Sphere installs movement, turn and flight delay");
  task->scan.wait = 30;
  check(installCampaignSphereLifetime(*task, lifetime) == 36, "Sphere mana wait outruns movement");

  AutonomousWorld world;
  world.dimensions = f.preparation.dimensions;
  world.creatures.resize(3);
  world.creatures[2].ai.health = 40;
  world.creatures[0].ai.position = task->execution.stand;
  f.trace.clear();
  const auto active = executionServices(73, 2, f.trace);
  const auto post = [&](CampaignTaskId id, const WizardPostMove &order) {
    check(id == 0 && order.command == 2 && order.argument == 17 &&
          order.destination == Cell{15, 2, 1}, "Sphere restores wrapped snapshot");
    f.trace.push_back("restore");
  };
  check(executeWizardProjectileTask(task->execution, world, std::vector<unsigned>(3, 2560),
        std::vector<unsigned>(74, 1), active, post) && task->execution.cast.issued &&
        f.trace == std::vector<std::string>{"ready", "prepare", "cast", "restore"},
        "Sphere proposal reaches stock cast and restoration");
}
} // namespace

int main() {
  verifyPreparation();
  verifyCure();
  verifySphere();
  std::cout << "portable campaign wizard: " << checks << " checks\n";
}
