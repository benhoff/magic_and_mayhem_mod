#include "../reconstruction/creature-ai/owner_campaign_general_queue.hpp"
#include "../reconstruction/creature-ai/owner_campaign_interaction.hpp"

#include <iostream>
#include <limits>
#include <stdexcept>

using namespace mnm::reconstruction::combat;

namespace {
using Id = CampaignTaskId;
unsigned checks = 0;

void check(bool value, const char *message) {
  if (!value)
    throw std::runtime_error(message);
  ++checks;
}

int distance(Cell a, Cell b) {
  const int x = a.x - b.x, y = a.y - b.y, z = a.z - b.z;
  return x*x + y*y + z*z;
}

void interactionJourney() {
  CampaignInteractionBook book;
  book.records.resize(3);
  auto &record = book.records[1];
  record.enabled = true;
  record.trigger = 1;
  record.actorName = "actor";
  record.goal = CampaignInteractionGoal::actor;
  record.goalKey = 10;
  record.score = -0.25f;
  record.startDelay = 3;
  record.itemKind = 28;
  record.markActor = record.requiresIdle = record.useItem = true;
  record.deferredCompletion = record.notifyOnCompletion = true;
  book.records[0] = record;
  book.records[0].actorName = "competing";
  book.records[2].enabled = true;
  book.records[2].trigger = 2;
  book.records[2].pendingAction = true;
  book.bindings = {{true, "competing", 1}, {true, "competing", 0}, {true, "actor", 0}};
  auto task = makeCampaignInteractionEvaluator();
  check(task && !task->winner && !task->eligible && task->lastTick == -1, "fresh kind 5 construction");
  CampaignTaskSource source{17, 0, false, false, {}};
  std::array<CampaignInteractionActor, 3> actors{};
  actors[0].position = {2,8,0};
  actors[0].region = 3;
  actors[0].kind = 17;
  actors[0].canInteract = true;
  actors[0].travelSpeed = 256;
  actors[0].source = 75;
  actors[0].action = 2;
  actors[0].motionSpeed = 512;
  actors[1].kind = 17;
  actors[1].position = {3,8,0};
  actors[2].position = {63,8,1};
  const auto members = [](Id id) {
    check(id == 17, "source identity remains stable");
    return std::vector<Id>{0,1};
  };
  auto actor = [&](Id id) { return actors.at(id); };
  CampaignInteractionPreparationServices preparation{true, members, actor, [](Id) { return Id{9}; }};
  prepareCampaignInteractionTask(*task, source, preparation);
  check(!task->eligible, "disabled planner prevents interaction preparation");
  preparation.disabled = false;
  CampaignInteractionScan scan;
  int probes = 0;
  const Cell savedGoal{62,7,2};
  const auto target = [](Id key) -> std::optional<Id> {
    check(key == 10, "target resolver receives the named actor key");
    return 2;
  };
  CampaignInteractionCandidateServices candidates{
    {64,64,8},
    [&](Id id, Id cursor) {
      check(cursor == 9, "candidate uses prepared source cursor");
      return members(id);
    },
    actor,
    [](Id interaction, Id actor) {
      check(interaction == 1 && actor == 0, "a later binding cannot override the first matching name");
      return true;
    },
    target,
    [](CampaignInteractionGoal, Id) -> std::optional<Cell> { return {}; },
    [](Id, Cell p) {
      check(p == Cell{62,7,1}, "interaction requests the original adjacent point");
      return false;
    },
    [](Id, Cell p) { ++p.z; return p; },
    [&](Id id, Cell p) {
      check(id == 0 && p == savedGoal, "route resolves the adjusted stand");
      return 9;
    },
    [&](Id id, int from, int to, int expansions, bool reset, RegionalSearchState &state) {
      check(id == 0 && from == 3 && to == 9, "interaction probes from the actor toward the destination");
      if (probes++ == 0) {
        check(reset && expansions == 9, "first grant truncates exact binary32 scale");
        state.best = 33;
        return CampaignCandidatePath{};
      }
      check(!reset && state.best == 33 && expansions == 599, "yield preserves the route search and cap");
      return CampaignCandidatePath{true, expansions - 4, 80, 0, {9,3}};
    },
  };
  std::vector<std::string> events;
  CampaignInteractionExecutionServices execution;
  execution.dimensions = {64,64,8};
  execution.members = [&](Id id) {
    check(id == 75, "lifetime and execution use the saved actor source");
    return std::vector<Id>{0};
  };
  execution.actor = actor;
  execution.move = [&](Id id, Cell goal) {
    check(id == 0 && goal == savedGoal, "interaction issues the saved goal");
    events.push_back("move");
  };
  execution.stop = [&](Id) { events.push_back("stop"); };
  execution.mark = [&](Id) { events.push_back("mark"); };
  execution.shouldRememberDestination = [](Id) { return true; };
  execution.rememberDestination = [&](Id id, Cell goal) {
    check(id == 0 && goal == savedGoal, "interaction remembers the installed goal");
    events.push_back("remember");
  };
  execution.actorTarget = target;
  execution.adjustStand = [](Id, Cell p) { return p; };
  execution.movementDistance = [](Cell a, Cell b) { return std::abs(a.x-b.x); };
  execution.distanceSquared = distance;
  execution.item = [](unsigned slot) -> std::optional<CampaignInteractionItem> {
    if (slot == 3 || slot == 4)
      return CampaignInteractionItem{28, 6, {1,2,3}};
    return {};
  };
  execution.effectTile = [](Cell p) -> std::optional<Cell> { ++p.z; return p; };
  execution.use = [&](Id id, std::optional<Id> other, Cell tile, const auto &item) {
    check(id == 0 && !other && tile == Cell{62,7,3} && item.action == 6 &&
          item.arguments == std::array<std::int32_t,3>{1,2,3}, "effect and ordered item arguments");
    events.push_back("use");
  };
  execution.consumeItem = [&](unsigned slot) {
    check(slot == 3, "first matching item consumed");
    events.push_back("consume");
  };
  CampaignGeneralQueue queue;
  queue.evaluators = {{CampaignGeneralSlot{12,120}}, {CampaignGeneralSlot{5,50}},
                      {CampaignGeneralSlot{5,51}}};
  queue.storage.nextSerial = std::numeric_limits<std::uint32_t>::max();
  queue.pendingRoots.insert(source.id);
  queue.firstSpecialized = {7,17,10,17};
  queue.secondSpecialized = {17,3};
  const auto serial = queue.storage.nextSerial;
  CampaignGeneralServices general;
  general.traversalMode = 2;
  general.members = [&](Id id, unsigned mode) {
    check(mode == 3 || mode == 2, "general queue uses checked traversal modes");
    return members(id);
  };
  general.actor = [](Id) { return CampaignGeneralActor{1,17,false}; };
  general.commander = [](unsigned) -> std::optional<Id> { return 8; };
  general.prepare = [&](CampaignGeneralSlot slot, Id id, unsigned owner, int, bool overrideWizard) {
    check(slot.evaluator == 50 && owner == 1 && id == source.id && !overrideWizard,
          "general queue prepares the first kind 5 evaluator in slot order");
    prepareCampaignInteractionTask(*task, source, preparation);
    events.push_back("prepare");
  };
  general.next = [&](CampaignGeneralSlot slot, int, int &budget) {
    check(slot.evaluator == 50, "evaluator identity survives a yield");
    return nextCampaignInteractionCandidate(*task, scan, budget, book, candidates);
  };
  general.save = [&](CampaignGeneralSlot) {
    events.push_back("save");
    saveCampaignInteractionWinner(*task);
    task->candidate.reset();
  };
  general.swapSnapshot = [&] { events.push_back("swap"); };
  general.installation.lifetime = [&](Id id) {
    check(id == 50 && queue.storage.sourceTasks.at(source.id) == serial &&
          queue.storage.tasks.at(serial).slot.evaluator == id, "binding and registration precede lifetime");
    return installCampaignInteractionLifetime(*task, book, execution);
  };
  general.installation.sourceOwner = [&](Id id, unsigned mode) {
    check(id == source.id && mode == 3, "owner resolved after lifetime in mode three");
    return 1u;
  };
  general.installation.outcomes = [](unsigned) { return std::optional{std::pair<int,int>{2,3}}; };
  general.installation.factory = [&](CampaignGeneralSlot slot) -> std::optional<CampaignGeneralSlot> {
    check(slot.evaluator == 50 && queue.storage.nextSerial == 0 && !queue.evaluators[1],
          "replacement factory runs after serial advance and retains separate task ownership");
    check(makeCampaignInteractionEvaluator() != nullptr, "kind 5 replacement factory has fresh native storage");
    return CampaignGeneralSlot{5,52};
  };

  int budget = 2;
  check(advanceCampaignGeneralQueue(queue,source,10,budget,general) == CampaignGeneralResult::yielded &&
        budget == 0 && queue.phase == CampaignGeneralPhase::primaryNext,
        "general queue retains the current evaluator at count exhaustion");
  budget = 120;
  check(advanceCampaignGeneralQueue(queue,source,11,budget,general) == CampaignGeneralResult::installed &&
        budget > 0 && queue.restart && queue.evaluators[1]->evaluator == 52,
        "resumed kind 5 winner installs successfully");
  const auto &installed = queue.storage.tasks.at(serial);
  check(task->winner->actorSource == 75 && task->winner->duration == 165 &&
        installed.expires == 278 && installed.score == -0.25f && installed.baseline == 0.5f &&
        !installed.installed && !installed.weighted, "installed metadata retains exact score and lifetime");
  check(queue.firstSpecialized == std::vector<Id>{7,10} && queue.secondSpecialized == std::vector<Id>{3} &&
        queue.pendingRoots.empty(), "kind 5 removes the source from both specialized queues and pending roots");
  check(events == std::vector<std::string>{"prepare","save","swap","mark","remember","stop","swap"},
        "native phase and command order through installation");
  check(record.state == 1 && task->delay == -3 &&
        executeCampaignInteractionTask(*task,50,21,book,execution) && task->delay == -2,
        "negative start delay waits without moving");
  check(executeCampaignInteractionTask(*task,52,21,book,execution) && task->delay == 0 &&
        events.back() == "move", "elapsed start delay issues the saved move once");
  actors[0].position = savedGoal;
  actors[0].action = 0;
  check(executeCampaignInteractionTask(*task,53,21,book,execution) && task->delay == 1 &&
        events[events.size()-2] == "use" && events.back() == "consume", "arrival uses and consumes the first item");
  check(!executeCampaignInteractionTask(*task,54,21,book,execution) && record.state == 2 &&
        book.pendingNotification, "positive hold completes and signals pending interactions");
  expireCampaignInteractionTask(*task,book);
  check(record.state == 2, "expiry preserves completed interactions");
  record.state = 1;
  record.nextDelay = 8;
  record.nextSecondaryDelay = 12;
  record.activeCounter = 19;
  expireCampaignInteractionTask(*task,book);
  check(record.state == 0 && record.remainingStartDelay == 3 && record.remainingDelay == 8 &&
        record.remainingSecondaryDelay == 12 && record.activeCounter == 0, "expiry restores three countdown defaults");
  record.remainingDelay = 1;
  completeCampaignInteraction(book,1);
  check(record.state == 1, "incomplete action countdown keeps interaction active");
  record.remainingDelay = record.remainingSecondaryDelay = 0;
  record.repeats = 2;
  completeCampaignInteraction(book,1);
  check(record.state == 0 && record.repeats == 1 && record.remainingDelay == 8,
        "finite repetition decrements and resets the interaction");
}

void generalBranches() {
  CampaignGeneralQueue queue;
  queue.evaluators = {{CampaignGeneralSlot{5,5}}, {CampaignGeneralSlot{12,12}}, {CampaignGeneralSlot{14,14}}};
  queue.firstSpecialized = {4};
  queue.secondSpecialized = {4};
  queue.pendingRoots = {4};
  queue.keepSnapshot = true;
  CampaignTaskSource source{4, 0, false, false, {}};
  bool distress = false, refuse = false;
  std::vector<unsigned> selected, discarded;
  CampaignGeneralServices s;
  s.members = [](Id, unsigned) { return std::vector<Id>{7}; };
  s.actor = [](Id) { return CampaignGeneralActor{2,24,false}; };
  s.commander = [](unsigned) -> std::optional<Id> { return 7; };
  s.distressed = [&](Id) { return distress; };
  s.prepare = [&](CampaignGeneralSlot slot, Id, unsigned, int, bool overrideWizard) {
    check(overrideWizard == (slot.kind == 14), "only guard receives the wizard override");
    selected.push_back(slot.kind);
  };
  s.next = [&](CampaignGeneralSlot slot, int, int &budget) -> std::optional<float> {
    if (slot.kind == 5)
      return {};
    if (slot.kind == 12 && budget == 1) {
      budget = 0;
      return {};
    }
    return 0.f;
  };
  s.save = [](CampaignGeneralSlot) {};
  s.discard = [&](CampaignGeneralSlot slot) { discarded.push_back(slot.kind); };
  s.installation.lifetime = [](Id) { return 6; };
  s.installation.sourceOwner = [](Id, unsigned) { return 2u; };
  s.installation.outcomes = [](unsigned) -> std::optional<std::pair<int,int>> { return {}; };
  s.installation.factory = [&](CampaignGeneralSlot slot) -> std::optional<CampaignGeneralSlot> {
    return refuse ? std::nullopt : std::optional{slot};
  };

  int budget = 10;
  check(advanceCampaignGeneralQueue(queue,source,20,budget,s) == CampaignGeneralResult::installed &&
        selected == std::vector<unsigned>{5,14} && discarded == std::vector<unsigned>{5} &&
        queue.firstSpecialized == std::vector<Id>{4} && queue.secondSpecialized == std::vector<Id>{4} &&
        queue.pendingRoots.count(4) && queue.storage.tasks.at(0).installed,
        "guard fallback accepts zero score and preserves specialized and pending queues");
  source.id = 8;
  distress = true;
  budget = 1;
  check(advanceCampaignGeneralQueue(queue,source,21,budget,s) == CampaignGeneralResult::yielded &&
        selected.back() == 12 && !budget && queue.phase == CampaignGeneralPhase::primaryNext,
        "distressed wizard branch selects retreat and preserves the spent slice");
  refuse = true;
  budget = 5;
  check(advanceCampaignGeneralQueue(queue,source,22,budget,s) ==
        CampaignGeneralResult::installedWithoutEvaluator &&
        queue.storage.sourceTasks.at(8) == 1 && queue.storage.tasks.at(1).slot.kind == 12 &&
        !queue.evaluators[1], "factory refusal retains the active task and clears its evaluator slot");
  source.id = 9;
  check(advanceCampaignGeneralQueue(queue,source,23,budget,s) == CampaignGeneralResult::unavailable &&
        queue.selected == queue.evaluators.size() && !queue.restart,
        "missing evaluator leaves the cursor at end");
}
} // namespace

int main() {
  interactionJourney();
  generalBranches();
  std::cout << "portable campaign interaction: " << checks << " checks\n";
}
