#include "../reconstruction/creature-ai/owner_campaign_defence.hpp"

#include <iostream>
#include <stdexcept>

using namespace mnm::reconstruction::combat;

namespace {
using Id = CampaignTaskId;
unsigned checks = 0;

void check(bool pass, const char *description) {
  if (!pass)
    throw std::runtime_error(description);
  ++checks;
}

int distance(Cell a, Cell b) {
  const int x = a.x - b.x, y = a.y - b.y, z = a.z - b.z;
  return x * x + y * y + z * z;
}

struct Fixture {
  CampaignTaskSource source{10, 0, false, false, {}};
  bool distressed = false, wizard = false, specialCell = false;
  int danger = 4, successes = 0, attempts = 1;
  bool otherEligibleOwner = true;
  bool competitor = false, ownClaim = false;
  std::array<CampaignCandidateActor, 4> candidates{};
  std::array<CampaignTaskActor, 4> actors{};
  std::vector<Id> members{0, 1};
  unsigned probes = 0;
  bool yieldFirstProbe = true;
  bool rejectRisk = false;
  std::optional<unsigned> competingExecution;
  std::vector<std::string> orders;

  Fixture() {
    candidates[0].position = {1, 0, 1};
    candidates[1].position = {12, 0, 1};
    candidates[0].region = 0;
    candidates[1].region = 1;
    candidates[2].region = 2;
    candidates[2].position = {4, 0, 1};
    for (Id id : members) {
      actors[id].owner = 1;
      actors[id].kind = 17;
      actors[id].power = id == 0 ? 10 : 20;
    }
  }

  CampaignTaskPreparationServices prepare() {
    CampaignTaskPreparationServices s;
    s.weight = [](unsigned kind, unsigned owner) { return kind && owner == 1 ? 1 : 0; };
    s.allAssigned = [](Id) { return true; };
    s.offSpecialCells = [&](Id) { return !specialCell; };
    s.singletonWizardReady = [](Id) { return false; };
    s.hasWizard = [&](Id) { return wizard; };
    s.commander = [](unsigned) -> std::optional<Id> { return 2; };
    s.distressed = [&](Id) { return distressed; };
    s.beginActors = [](Id) { return Id{14}; };
    s.prefixContext = [](Id) { return Id{11}; };
    s.deadline = [](int tick, unsigned kind, Id) { return tick + int(kind); };
    return s;
  }

  CampaignCandidateServices candidate(unsigned kind) {
    CampaignCandidateServices s;
    s.dimensions = {64, 64, 16};
    s.members = [&](Id id) {
      check(id == source.id, "candidate source");
      return members;
    };
    s.actor = [&](Id id) { return candidates.at(id); };
    s.distanceSquared = distance;
    s.search = [&, kind](Id actor, int start, int goal, bool mode, int expansions,
                          bool reset, RegionalSearchState &search) {
      const unsigned call = probes++;
      check(mode == (kind == 12), "retreat and guard pass their fixed route-query flag");
      check(goal == 2 && start == int(actor), "kind 12 and 14 probe destination");
      if (call == 0 && yieldFirstProbe) {
        check(reset && actor == 0 && expansions > 0, "initial probe receives its grant");
        search.best = 42;
        return CampaignCandidatePath{};
      }
      if (call == 1 && yieldFirstProbe)
        check(!reset && search.best == 42 && expansions <= (kind == 12 ? 249 : 99),
              "probe continuation retains state and applies the remaining cap");
      else
        check(reset, "next member starts a fresh probe");
      return CampaignCandidatePath{true, expansions - 3, actor ? 25 : 15,
                                   actor ? 8 : 4, {goal, start}};
    };
    s.travel = [](Id, int value) { return value; };
    s.risk = [](Id actor, int region) { return int(actor) * 10 + region; };
    s.influence = [](Id, int) { return 0.25f; };
    s.destinationBlocked = [](int region) { return region == 2; };
    s.features = [kind](Id source, Id context, int life, const auto &ids) {
      check(source == 10 && life > 0 && ids.front() == 28 && ids.back() == 112,
            "original common feature inputs");
      check(context == (kind == 12 ? 11u : 32u), "task-specific feature context");
      std::array<int, 67> common{};
      common[0] = 100;
      return common;
    };
    s.score = [kind](unsigned key, unsigned owner, const auto &features, float influence) {
      check(key == kind && owner == 1 && features[0] == 100 && influence == 0.5f,
            "scoring receives the feature prefix and aggregate influence");
      return 0.75f;
    };
    return s;
  }

  CampaignTaskExecutionServices execute() {
    CampaignTaskExecutionServices s;
    s.dimensions = {64, 64, 16};
    s.actors = [&](Id) { return members; };
    s.actor = [&](Id id) { return actors.at(id); };
    s.otherTaskKind = [&](Id id) { return id == 1 ? competingExecution : std::optional<unsigned>{}; };
    s.busy = [](Id) { return false; };
    s.stationary = [](Id) { return false; };
    s.retreat = [](Id id) { return id == 1; };
    s.riskRejected = [&](Id id, int risk) {
      check(risk == 12, "risk comes from the saved retreat winner");
      orders.push_back("risk" + std::to_string(id));
      return rejectRisk && id == 0;
    };
    s.commander = [](unsigned) -> std::optional<Id> { return 2; };
    s.distressed = [&](Id) { return distressed; };
    s.distanceSquared = distance;
    s.stop = [&](Id id, bool force) {
      orders.push_back("stop" + std::to_string(id));
      check(force == (id == 1), "stop force follows actor state");
    };
    s.move = [&](Id id, Cell goal, bool adjustment) {
      orders.push_back("retreat" + std::to_string(id));
      check(goal == Cell{4, 0, 1} && adjustment, "retreat issues the saved point and fixed flags");
    };
    return s;
  }
};

void retreatJourney() {
  Fixture f;
  CampaignRetreatTask task;
  task.owner = 1;
  task.source = f.source.id;
  CampaignRetreatPreparationServices prep{
    [&](unsigned) { return f.otherEligibleOwner; },
    [&](Id) { return std::pair<int, int>{f.successes, f.attempts}; },
    [&](Id) { return f.members; },
    [&](Id) { return f.danger; },
  };
  auto shared = f.prepare();
  f.wizard = true;
  f.successes = 1;
  f.danger = 0;
  prepareCampaignRetreatTask(task, f.source, 9, shared, prep);
  check(!task.prepared.eligible, "retreat ratio at 0.5 falls through to zero danger");
  f.otherEligibleOwner = false;
  prepareCampaignRetreatTask(task, f.source, 9, shared, prep);
  check(task.prepared.eligible, "positive wizard ratio passes the zero threshold");
  f.wizard = false;
  f.danger = 1;
  prepareCampaignRetreatTask(task, f.source, 9, shared, prep);
  check(task.prepared.eligible && task.prepared.fresh && task.prepared.deadline == 21 &&
        task.prepared.cursor == 14, "ordinary danger one prepares ordered retreat search");

  std::array<NavigationRegion, 4> graph{};
  for (std::size_t index = 0; index < graph.size(); ++index) {
    if (index < 3)
      graph[index].position = f.candidates[index].position;
    if (index + 1 < graph.size()) {
      auto &edge = graph[index].connections[0];
      edge.cost = 1;
      edge.clearance[0] = 3;
      edge.destination = int(index + 1);
    }
  }
  CampaignRetreatCandidateServices retreat{
    [](Id) { return mnm::reconstruction::CreatureMovementParameters{}; },
    [&](int region) -> const NavigationRegion & { return graph.at(region); },
    [](unsigned owner, int region) { return owner == 1 && region == 3; },
    [](Id, int region) { return region ? 1 : 5; },
  };
  auto candidate = f.candidate(12);
  auto random = seedRandom(6);
  const auto beforeDraw = random;
  CampaignRetreatScan scan;
  int budget = 2;
  check(!nextCampaignRetreatCandidate(task, scan, 22, budget, random, candidate, retreat) &&
        budget == 2 && f.probes == 0, "retreat honours the deadline before visiting graph links");
  check(!nextCampaignRetreatCandidate(task, scan, 21, budget, random, candidate, retreat) &&
        budget == 0 && scan.regions.count(3) && scan.slots[2] > 0 && f.probes == 0,
        "retreat consumes a count slice inside the third connection loop");
  budget = 15;
  check(!nextCampaignRetreatCandidate(task, scan, 21, budget, random, candidate, retreat) &&
        budget == 0 && scan.destination == 2 && f.probes == 1 && random == beforeDraw,
        "ranked equal risk and blocked destinations survive a member probe yield");
  budget = 100;
  check(nextCampaignRetreatCandidate(task, scan, 21, budget, random, candidate, retreat) == 0.75f &&
        f.probes == 3 && !(random == beforeDraw), "retreat completes both probes and draws one lifetime");
  check(task.candidate.duration >= 25 && task.candidate.risk == 12 &&
        task.candidate.features.size() == 71 && task.candidate.features[67] == 25 &&
        task.candidate.features[68] == 6 && task.candidate.features[69] == 7 &&
        task.candidate.features[70] == 1, "retreat aggregates the exact four feature suffix fields");
  saveCampaignRetreatWinner(task);
  task.candidate = {};
  const auto duration = installCampaignRetreatLifetime(task, [](unsigned kind, const auto &features) {
    check(kind == 12 && features.size() == 71, "register retreat winner under kind 12");
    return Id{101};
  });
  check(duration >= 25 && task.featureRegistration == 101, "retreat lifetime reads the saved duration");
  auto execution = f.execute();
  budget = 20;
  f.rejectRisk = true;
  check(!executeCampaignRetreatTask(task, budget, execution, shared.hasWizard) && budget == 12 &&
        f.orders == std::vector<std::string>{"risk0", "stop0", "stop1"},
        "first retreat risk refusal drains members and stops the group");
  f.orders.clear();
  f.rejectRisk = false;
  f.competingExecution = 8;
  check(executeCampaignRetreatTask(task, budget, execution, shared.hasWizard) && budget == 4 &&
        f.orders == std::vector<std::string>{"risk0", "risk1", "retreat0"},
        "retreat moves only the unlocked member without a competing task");
}

void guardJourney() {
  Fixture f;
  CampaignGuardTask task;
  task.owner = 1;
  task.source = f.source.id;
  auto shared = f.prepare();
  CampaignGuardPreparationServices prepare{
    [](Id) { return false; },
    [&](Id id) { return f.candidates.at(id).region; },
    [&](Id) { return f.members; },
    [] { return std::vector<Id>{0, 1, 3}; },
    [](Id) { return 1u; },
    [&](Id id) -> std::optional<unsigned> {
      if ((id == 3 && f.competitor) || (id == 1 && f.ownClaim))
        return 14;
      return {};
    },
    [](unsigned, int, bool force) {
      check(force, "guard preparation forces observation acquisition");
      return Id{40};
    },
    [] { return Id{30}; },
  };
  f.wizard = true;
  f.competitor = true;
  task.allowWizardGroup = true;
  prepareCampaignGuardTask(task, f.source, 7, shared, prepare);
  check(!task.prepared.eligible && !task.allowWizardGroup, "other source claim rejects guard and consumes wizard override");
  f.ownClaim = true;
  prepareCampaignGuardTask(task, f.source, 7, shared, prepare);
  check(!task.prepared.eligible, "wizard override is per preparation");
  task.allowWizardGroup = true;
  prepareCampaignGuardTask(task, f.source, 7, shared, prepare);
  check(task.prepared.eligible && task.commander == 2 && task.prepared.deadline == 21 &&
        task.observations == 40, "a source's own guard claim allows preparation");
  const CampaignGuardObservations observation{
    [](Id root) {
      check(root == 40 || root == 41, "guard uses acquired observation root");
      return std::vector<Id>{32, 33};
    },
    [](Id id) { return Cell{id == 32 ? 2 : 6, 0, 1}; },
    [](Id id) {
      check(id == 32, "guard candidate keeps the first equally close observation");
      return 9;
    },
  };
  auto candidate = f.candidate(14);
  auto random = seedRandom(9);
  CampaignDefenceScan scan;
  int budget = 2;
  check(!nextCampaignGuardCandidate(task, scan, budget, random, candidate, observation) &&
        budget == 0 && scan.member == 0, "guard holds the member when count expires");
  budget = 55;
  check(nextCampaignGuardCandidate(task, scan, budget, random, candidate, observation) == 0.75f &&
        task.candidate.duration >= 625 && task.candidate.features.size() == 73 &&
        task.candidate.features[67] == 2 && task.candidate.features[68] == 3 &&
        task.candidate.features[69] == 25 && task.candidate.features[70] == 6 &&
        task.candidate.features[71] == 7 && task.candidate.features[72] == 1,
        "guard scores the ordered observation and path features");
  check(!nextCampaignGuardCandidate(task, scan, budget, random, candidate, observation),
        "guard emits at most one candidate per preparation");
  saveCampaignGuardWinner(task);
  task.candidate.features.clear();
  check(installCampaignGuardLifetime(task, [](unsigned kind, const auto &features) {
          check(kind == 14 && features.size() == 73, "register guard winner under kind 14");
          return Id{102};
        }) >= 625 && task.featureRegistration == 102, "guard lifetime uses the saved feature vector");

  f.actors[0].position = {2, 0, 1};
  f.actors[1].position = {18, 0, 1};
  f.actors[2].position = {4, 0, 1};
  int releases = 0;
  bool hasTargets = false;
  CampaignGuardExecutionServices guard{
    shared.hasWizard,
    [](Id id) { return id == 2; },
    [](Id) { return 2; },
    [](unsigned, int tick, bool force) {
      check(tick == 30 && !force, "guard execution refresh uses the current tick");
      return Id{41};
    },
    observation,
    [&](Id id, unsigned owner, int tick) {
      check(id == 32 && owner == 1 && tick == 30, "first tied observation is refreshed");
      f.orders.push_back("refresh");
    },
    [&](Id) { return hasTargets; },
    [&](Id root) {
      check(root == 41, "guard releases the acquired observation group");
      ++releases;
    },
    [&](Id) { return f.members; },
    [](Id) { return 0; },
    [](Id) -> std::optional<Id> { return {}; },
    [&](Id actor, Id other) { f.orders.push_back("follow" + std::to_string(actor) + std::to_string(other)); },
    [](Id id) -> std::optional<Cell> {
      return id == 1 ? std::optional<Cell>{Cell{9, 0, 1}} : std::nullopt;
    },
    [&](Id, Cell) { f.orders.push_back("move"); },
  };
  auto execution = f.execute();
  budget = 30;
  check(!executeCampaignGuardTask(task, 30, budget, execution, guard) && budget == 22 && releases == 0,
        "guard containing a wizard requires the installed flag");
  task.installed = true;
  check(executeCampaignGuardTask(task, 30, budget, execution, guard) && budget == 14 &&
        releases == 1 && f.orders == std::vector<std::string>{"refresh", "stop0"},
        "guard fallback stops the close actor and preserves an inclusive queued radius five");
  hasTargets = true;
  f.orders.clear();
  check(executeCampaignGuardTask(task, 30, budget, execution, guard) && budget == 6 &&
        releases == 2 && f.orders == std::vector<std::string>{"refresh", "stop0", "follow11"},
        "guard observation branch issues weighted formation orders in member order");
}
} // namespace

int main() {
  retreatJourney();
  guardJourney();
  std::cout << "portable campaign defence: " << checks << " checks\n";
}
