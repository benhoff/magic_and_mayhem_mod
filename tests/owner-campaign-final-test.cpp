#include "../reconstruction/creature-ai/owner_campaign_group_haste.hpp"
#include "../reconstruction/creature-ai/owner_campaign_kind11.hpp"
#include "../reconstruction/creature-ai/owner_campaign_lightning.hpp"
#include "../reconstruction/creature-ai/owner_campaign_script_cast.hpp"
#include "../reconstruction/creature-ai/owner_campaign_teleport.hpp"
#include "../reconstruction/pathfinding/route_neighbors.hpp"

#include <cstdlib>
#include <iostream>
#include <limits>

using namespace mnm::reconstruction;
using namespace mnm::reconstruction::combat;

namespace {
unsigned checks;
#define CHECK(value) do { \
  if (!(value)) { std::cerr << __LINE__ << ": " << #value << '\n'; std::abort(); } \
  ++checks; \
} while (false)

constexpr Extent dimensions{16,16,5};
constexpr CampaignTaskId caster = 1, first = 2, second = 3, opp = 20, context = 21;
constexpr Cell from{15,3,2}, raw{-1,3,2}, aim{5,3,2}, retarget{6,2,3};
constexpr CampaignTaskSource wizardSource{8,1,false,false,caster};

CampaignWizardPreparationServices wizardPrep(unsigned kind, unsigned spell) {
  CampaignWizardPreparationServices s;
  s.dimensions = dimensions;
  s.availability = [spell](CampaignTaskId id, unsigned number) {
    CHECK(id == wizardSource.id && number == spell);
    return std::optional<int>{7};
  };
  s.actor = [](CampaignTaskId id) {
    CHECK(id == caster);
    CampaignWizardActor actor;
    actor.position = raw;
    actor.health = 50;
    actor.owner = 2;
    return actor;
  };
  s.opponentContext = [](unsigned owner) { CHECK(owner == 2); return opp; };
  s.deadline = [kind](int tick, unsigned selected, CampaignTaskId source) {
    CHECK(tick == 9 && kind == selected && source == wizardSource.id);
    return 10;
  };
  return s;
}

void teleport() {
  CampaignTeleportTask task;
  CampaignTeleportPreparationServices prep;
  prep.common = wizardPrep(task.kind, task.spell);
  bool placement = false;
  int mode = 0;
  unsigned casts = 0, reads = 0, featureCalls = 0, manaCalls = 0;
  WizardPostMove order{2,7,aim};
  prep.firstActor = [](CampaignTaskId id) { CHECK(id == wizardSource.id); return caster; };
  prep.order = [&](CampaignTaskId id) { CHECK(id == caster); return order; };
  prep.placement = [&](CampaignTaskId id, Cell cell) -> std::optional<Cell> {
    CHECK(id == caster && cell == aim);
    return placement ? std::optional<Cell>{Cell{4,3,2}} : std::nullopt;
  };
  prepareCampaignTeleportTask(task, wizardSource, 9, prep);
  CHECK(!task.scan.eligible);
  placement = true;
  prepareCampaignTeleportTask(task, wizardSource, 9, prep);
  const Cell placed{4,3,2};
  CHECK(task.scan.eligible && task.order.destination == placed);
  CampaignTeleportCandidateServices visit;
  visit.common.dimensions = dimensions;
  visit.observationRanges = {6,4,5};
  visit.motionMode = [&](CampaignTaskId id) { CHECK(id == caster); ++reads; return mode; };
  visit.common.actor = [&](CampaignTaskId id) {
    CampaignStatusActor a;
    a.wizard = prep.common.actor(id);
    return a;
  };
  visit.casterContext = [](CampaignTaskId id) { CHECK(id == caster); return context; };
  visit.common.count = [](CampaignTaskId id) { CHECK(id == context || id == second); return 1; };
  visit.maximumHealth = [](CampaignTaskId id) { CHECK(id == caster); return 100; };
  visit.otherTaskKind = [](CampaignTaskId id) { CHECK(id == caster); return 1; };
  visit.distressed = [](CampaignTaskId id) { CHECK(id == caster); return true; };
  visit.groupMode = [](CampaignTaskId id) { CHECK(id == caster); return 6; };
  visit.common.nearbyOpponents = [](unsigned owner, Cell cell, unsigned range) {
    CHECK(owner == 2 && cell == from && range == 6);
    return first;
  };
  visit.common.nearbyAllies = [](unsigned owner, Cell cell, unsigned range) {
    CHECK(owner == 2 && cell == from && range == 6);
    return second;
  };
  visit.common.features = [&](CampaignWizardFeatureSubject left, CampaignWizardFeatureSubject right,
                               std::initializer_list<CampaignStatusFeature> terms, CampaignWizardScore &score) {
    if (featureCalls++ == 0) {
      CHECK(left.id == caster && right.id == context && terms.size() == 4 && score.value == 0.5f);
      CHECK(terms.begin()[3].id == 64 && terms.begin()[3].weight == 2);
    } else {
      CHECK(left.id == second && right.id == first && terms.size() == 8 && score.value == 1.0f);
      CHECK(terms.begin()[1].id == -123 && terms.begin()[7].weight == 2);
    }
  };
  visit.departureDanger = [](CampaignTaskId id) { CHECK(id == caster); return 3; };
  visit.destinationDanger = [&](CampaignTaskId id, Cell cell) { CHECK(id == caster && cell == placed); return 2; };
  std::vector<int> metrics;
  visit.metric = [&](int term, int value, float weight, CampaignWizardScore &score) {
    CHECK(score.input == 4);
    metrics.push_back(term);
    CHECK(value == (term == 55 ? 3 : term == -55 ? 2 : 5));
    CHECK(weight == (term == 128 ? 1 : 2));
  };
  visit.common.finalScore = [](CampaignTaskId id, unsigned spell, unsigned count, CampaignWizardScore score) {
    CHECK(id == caster && spell == 55 && count == 1);
    return score.value;
  };
  mode = 9;
  CHECK(!nextCampaignTeleportCandidate(task, visit) && task.scan.eligible && reads == 1);
  mode = 0;
  CHECK(nextCampaignTeleportCandidate(task, visit) == 1 && !task.scan.eligible && reads == 3);
  CHECK(metrics == (std::vector<int>{55,-55,128}));
  CHECK(installCampaignTeleportLifetime(task) == 32 && !task.issued);
  CampaignTeleportExecutionServices execution;
  execution.order = prep.order;
  execution.motionMode = visit.motionMode;
  execution.common.dimensions = dimensions;
  execution.common.actor = prep.common.actor;
  execution.common.manaCost = 2;
  execution.common.wait = [](CampaignTaskId id, unsigned spell, unsigned count) {
    CHECK(id == caster && spell == 55 && count == 1);
    return 0;
  };
  execution.common.useMana = [&](CampaignTaskId id) { CHECK(id == caster); ++manaCalls; };
  std::uint32_t mana = 511;
  execution.common.mana = [&](CampaignTaskId id) { CHECK(id == caster); return mana; };
  execution.common.castAt = [&](CampaignTaskId id, unsigned spell, Cell cell) {
    const Cell fine{192,64,48};
    CHECK(id == caster && spell == 55 && cell == fine);
    ++casts;
  };
  order.destination = retarget;
  CHECK(executeCampaignTeleportTask(task, execution) && manaCalls == 1 && casts == 0);
  mana = 512;
  CHECK(executeCampaignTeleportTask(task, execution) && casts == 1 && task.issued);
  CHECK(executeCampaignTeleportTask(task, execution) && casts == 1);
}

void lightning() {
  CampaignLightningTask task;
  CampaignLightningPreparationServices prep;
  prep.common = wizardPrep(task.kind, task.spell);
  prep.range = 9;
  prep.nearbyTargets = [](unsigned owner, Cell point, unsigned range) {
    CHECK(owner == 2 && point == from && range == 9);
    return CampaignTaskId{30};
  };
  prep.common.count = [](CampaignTaskId id) { CHECK(id == 30); return 0; };
  prep.enemyEffectPresent = [](unsigned owner, Cell point, unsigned range) {
    CHECK(owner == 2 && point == from && range == 9);
    return true;
  };
  prep.common.begin = [](CampaignTaskId id) { CHECK(id == 30); return 0; };
  prep.filterOpposition = [](CampaignTaskId id) { CHECK(id == opp); return context; };
  prep.effects = [] { return std::vector<CampaignTaskId>{first,second}; };
  prepareCampaignLightningTask(task, wizardSource, 9, prep);
  CHECK(task.scan.eligible && task.effects.size() == 2);
  CampaignLightningCandidateServices visit;
  visit.common.dimensions = dimensions;
  visit.baseDamage = 40;
  bool effectActive = true;
  visit.effect = [&](CampaignTaskId id) {
    CHECK(id == first || id == second);
    return CampaignLightningEffect{aim,id == first ? 69u : 62u,effectActive,{}};
  };
  visit.actor = [&](CampaignTaskId id) {
    CampaignLightningActor value;
    if (id == caster) {
      value.wizard = prep.common.actor(id);
    } else {
      CHECK(id == first);
      value.wizard.kind = 24;
      value.wizard.health = 40;
    }
    return value;
  };
  visit.common.next = [](CampaignTaskId id, CampaignTaskId &cursor) -> std::optional<CampaignTaskId> {
    CHECK(id == 30);
    return cursor++ == 0 ? std::optional<CampaignTaskId>{first} : std::nullopt;
  };
  visit.canCastAtEffect = [](CampaignTaskId id, Cell origin, Cell target) {
    CHECK(id == caster && origin == from && target == aim);
    return true;
  };
  visit.common.canCast = [](CampaignTaskId id, unsigned spell, Cell origin, CampaignTaskId target) {
    CHECK(id == caster && spell == 72 && origin == from && target == first);
    return true;
  };
  visit.metric = [](int n, int value, float weight, CampaignWizardScore &score) {
    CHECK(n == 129 && value == 60 && weight == 7);
    score.input = weight;
  };
  visit.common.nearbyOpponents = [](unsigned owner, Cell cell, unsigned range) {
    CHECK(owner == 2 && cell == aim && range == 7);
    return opp;
  };
  visit.common.nearbyAllies = [](unsigned owner, Cell cell, unsigned range) {
    CHECK(owner == 2 && cell == aim && range == 7);
    return context;
  };
  visit.common.features = [](CampaignWizardFeatureSubject left, CampaignWizardFeatureSubject right,
                              std::initializer_list<CampaignStatusFeature> terms, CampaignWizardScore &score) {
    CHECK(left.id == context && right.id == opp && terms.size() == 10 && score.input == 7);
    CHECK(terms.begin()[0].id == -1 && terms.begin()[9].id == 70);
    score.value = 0.75f;
  };
  visit.common.finalScore = [](CampaignTaskId id, unsigned spell, unsigned count, CampaignWizardScore score) {
    CHECK(id == caster && spell == 72 && count == 1);
    return score.value;
  };
  CHECK(nextCampaignLightningCandidate(task, 10, visit) == 0.75f && task.candidate.effect == first);
  saveCampaignLightningWinner(task);
  CHECK(nextCampaignLightningCandidate(task, 10, visit) == 1 && task.candidate.actor == first);
  CHECK(task.winner.effect == first && !task.winner.actor);
  CHECK(installCampaignLightningLifetime(task, 2, 3) == 23 && !task.issued);
  CampaignLightningExecutionServices execution;
  execution.effect = visit.effect;
  execution.common.dimensions = dimensions;
  execution.common.actor = [&](CampaignTaskId id) { return visit.actor(id).wizard; };
  execution.common.wait = [](CampaignTaskId id, unsigned spell, unsigned count) {
    CHECK(id == caster && spell == 72 && count == 1);
    return 0;
  };
  execution.common.mana = [](CampaignTaskId id) { CHECK(id == caster); return 1024; };
  execution.common.manaCost = 4;
  execution.canCastAtEffect = visit.canCastAtEffect;
  execution.terrainOffset = [](Cell cell) { CHECK(cell == aim); return Cell{1,2,3}; };
  unsigned casts = 0;
  execution.castAtEffect = [&](CampaignTaskId id, Cell cell) {
    const Cell fine{161,98,35};
    CHECK(id == caster && cell == fine);
    ++casts;
  };
  CHECK(executeCampaignLightningTask(task, execution) && task.issued && casts == 1);
  CHECK(executeCampaignLightningTask(task, execution) && casts == 1);
  effectActive = false;
  CHECK(!executeCampaignLightningTask(task, execution));
}

void groupHaste() {
  CampaignGroupHasteTask task;
  CampaignGroupHastePreparationServices prep;
  prep.common = wizardPrep(task.kind, task.spell);
  prep.sources = [] { return std::vector<CampaignTaskId>{40,41}; };
  prepareCampaignGroupHasteTask(task, wizardSource, 9, prep);
  CampaignGroupHasteCandidateServices visit;
  visit.common.dimensions = dimensions;
  visit.ranges = {2,4,3};
  visit.availableSource = [](CampaignTaskId source, unsigned mode) { CHECK(mode == 3); return source == 40; };
  visit.isRoot = [](CampaignTaskId id) { CHECK(id == 40); return true; };
  visit.population.actors = [](CampaignTaskId id) { CHECK(id == 40); return std::vector<CampaignTaskId>{caster,first,second}; };
  visit.population.actor = [&](CampaignTaskId id) {
    CampaignGroupHasteActor actor;
    actor.wizard = prep.common.actor(caster);
    actor.wizard.height = 48;
    actor.wizard.finePosition.z = 16;
    actor.active = true;
    actor.hurried = id == second;
    return actor;
  };
  visit.order = [](CampaignTaskId id) { CHECK(id == caster || id == first); return WizardPostMove{2,0,aim}; };
  visit.common.canCast = [](CampaignTaskId id, unsigned spell, Cell origin, CampaignTaskId target) {
    CHECK(id == caster && spell == 82 && origin == from && (target == caster || target == first));
    return true;
  };
  visit.metric = [](int term, int value, float weight, CampaignWizardScore &score) {
    CHECK(term == 128 && value == 5 && weight == 4 && score.input == 2);
    score.value = 0.5f;
  };
  visit.common.features = [](CampaignWizardFeatureSubject left, CampaignWizardFeatureSubject right,
                              std::initializer_list<CampaignStatusFeature> terms, CampaignWizardScore &) {
    CHECK(left.id == 40 && right.id == opp && terms.size() == 6);
    CHECK(terms.begin()[0].id == 2 && terms.begin()[0].weight == 2.5f);
  };
  visit.common.finalScore = [](CampaignTaskId id, unsigned spell, unsigned count, CampaignWizardScore score) {
    CHECK(id == caster && spell == 82 && count == 2);
    return score.value;
  };
  CHECK(!nextCampaignGroupHasteCandidate(task, 11, visit) && task.sources.size() == 2);
  CHECK(nextCampaignGroupHasteCandidate(task, 10, visit) == 0.5f && task.sources.empty());
  saveCampaignGroupHasteWinner(task, visit.population);
  CHECK(task.targets == (std::deque<CampaignTaskId>{caster,first}));
  CampaignCureLifetimeServices life;
  life.mode = 3;
  life.mapLevels = 5;
  life.effectDelay = 5;
  life.actor = [&](CampaignTaskId id) { return visit.population.actor(id).wizard; };
  CHECK(installCampaignGroupHasteLifetime(task, life) == 43);
  CampaignGroupHasteExecutionServices execution;
  execution.common.dimensions = dimensions;
  execution.common.actor = life.actor;
  execution.common.manaCost = 2;
  execution.common.mana = [](CampaignTaskId id) { CHECK(id == caster); return 512; };
  execution.common.wait = [](CampaignTaskId id, unsigned spell, unsigned n) {
    CHECK(id == caster && spell == 82 && n == 1);
    return 0;
  };
  execution.common.canCast = [&](CampaignTaskId id, unsigned spell, Cell origin, CampaignTaskId target) {
    CHECK(id == caster && spell == 82 && origin == from);
    return target == first;
  };
  execution.hurried = [](CampaignTaskId id) { CHECK(id == first); return false; };
  unsigned casts = 0;
  execution.common.cast = [&](CampaignTaskId id, unsigned spell, CampaignTaskId target) {
    CHECK(id == caster && spell == 82 && target == first);
    ++casts;
  };
  CHECK(executeCampaignGroupHasteTask(task, execution) && task.targets.front() == first && casts == 0);
  CHECK(executeCampaignGroupHasteTask(task, execution) && task.cooldown == 10 && task.issued && casts == 1);
  for (unsigned remaining = 10; remaining > 0; --remaining) {
    CHECK(executeCampaignGroupHasteTask(task, execution) && task.cooldown == remaining - 1);
  }
  CHECK(task.targets == (std::deque<CampaignTaskId>{caster}));
}

void scriptCast() {
  CampaignScriptCastTask task;
  CampaignWizardActor actor;
  actor.position = from;
  CampaignScriptCastPreparationServices prep;
  prep.actor = [&](CampaignTaskId id) { CHECK(id == caster); return actor; };
  prep.enabled = [](CampaignTaskId id) { CHECK(id == caster); return true; };
  bool installed = true;
  prep.installedKind = [&](CampaignTaskId id) {
    CHECK(id == wizardSource.id);
    return installed ? std::optional<unsigned>{58} : std::nullopt;
  };
  prepareCampaignScriptCastTask(task, wizardSource, prep);
  CHECK(!task.scan.eligible);
  installed = false;
  prepareCampaignScriptCastTask(task, wizardSource, prep);
  CHECK(task.scan.eligible && task.beginScan);
  const CampaignScriptCastRequest ground{40,1,0,3,2,caster,72,0.75f,false};
  const CampaignScriptCastRequest self{41,1,0,0,3,caster,82,-0.25f,true};
  CampaignScriptCastCandidateServices visit;
  visit.dimensions = dimensions;
  visit.actor = prep.actor;
  visit.requestCount = [] { return 2; };
  visit.request = [&](unsigned n) { CHECK(n < 2); return n == 0 ? ground : self; };
  visit.admission = [](CampaignTaskId req, CampaignTaskId id) { CHECK((req == 40 || req == 41) && id == caster); return true; };
  visit.gateCell = [](CampaignTaskId id, unsigned gate) { CHECK(id == 40 && gate == 3); return aim; };
  visit.adjustPlacement = [](CampaignTaskId id, Cell cell, bool profile) { CHECK(id == caster && cell == aim && !profile); return aim; };
  visit.gateDistance = [](Cell a, Cell b) { CHECK(a == from && b == aim); return 5; };
  visit.groupMode = [](CampaignTaskId id) { CHECK(id == caster); return 1; };
  visit.knownSpells = [](CampaignTaskId id) { CHECK(id == caster); return std::vector<unsigned>{72,72,82}; };
  unsigned waits = 0, funds = 0, casts = 0, restores = 0, completed = 0;
  visit.wait = [&](CampaignTaskId id, unsigned spell, unsigned n) {
    CHECK(id == caster && spell == 72 && n == 1);
    return ++waits == 1 ? std::numeric_limits<int>::max() : 7;
  };
  visit.castCell = [](CampaignTaskId id) { CHECK(id == 40); return retarget; };
  CHECK(nextCampaignScriptCastCandidate(task, visit) == 0.75f && task.winner.aim == retarget);
  CHECK(task.winner.stand == from && task.candidate.request == 40 && task.scan.wait == 7 && waits == 2);
  const auto directGround = task.winner;
  saveCampaignScriptCastWinner(task);
  CHECK(task.winner.request == 40 && task.winner.stand == Cell{} && task.winner.aim == Cell{});
  CHECK(nextCampaignScriptCastCandidate(task, visit) == 0 && task.candidate.actor == caster && task.scan.wait == 0);
  CHECK(!nextCampaignScriptCastCandidate(task, visit) && task.cursor == 2);
  saveCampaignScriptCastWinner(task);
  CampaignSphereLifetimeServices life;
  life.actor = prep.actor;
  life.snapshotOrder = [](CampaignTaskId id) { CHECK(id == caster); return WizardPostMove{2,7,raw}; };
  CHECK(installCampaignScriptCastLifetime(task, life) == 20 && task.winner.stand == from);
  CampaignScriptCastExecutionServices execution;
  execution.actorCast.dimensions = dimensions;
  execution.actorCast.actor = prep.actor;
  execution.actorCast.mana = [](CampaignTaskId id) { CHECK(id == caster); return 255; };
  execution.manaCost = [](unsigned spell) { CHECK(spell == 82); return 1; };
  execution.fundCast = [&](CampaignTaskId id, unsigned mana) { CHECK(id == caster && mana == 256); ++funds; };
  execution.request = [&](CampaignTaskId id) { CHECK(id == 40 || id == 41); return id == 40 ? ground : self; };
  execution.actorCast.wait = [](CampaignTaskId id, unsigned spell, unsigned n) {
    CHECK(id == caster && (spell == 72 || spell == 82) && n == 1);
    return 0;
  };
  execution.actorCast.canCast = [](CampaignTaskId id, unsigned spell, Cell point, CampaignTaskId target) {
    CHECK(id == caster && spell == 82 && point == from && target == caster);
    return true;
  };
  execution.actorCast.cast = [&](CampaignTaskId id, unsigned spell, CampaignTaskId target) {
    CHECK(id == caster && spell == 82 && target == caster);
    ++casts;
  };
  execution.complete = [&](CampaignTaskId req) { CHECK(req == 40 || req == 41); ++completed; };
  execution.actorCast.restoreOrder = [&](CampaignTaskId id, const WizardPostMove &order) {
    CHECK(id == caster && order.command == 2 && order.destination == from && order.argument == 7);
    ++restores;
  };
  CHECK(executeCampaignScriptCastTask(task, execution) && task.issued && funds == 1 && casts == 1);
  CHECK(executeCampaignScriptCastTask(task, execution) && restores == 1 && completed == 1);
  task.winner = directGround;
  task.winner.request = 40;
  execution.canCastAtCell = [](CampaignTaskId id, unsigned spell, Cell origin, Cell target) {
    CHECK(id == caster && spell == 72 && origin == from && target == retarget);
    return true;
  };
  execution.terrainOffset = [](Cell cell) { CHECK(cell == retarget); return Cell{1,2,3}; };
  execution.castAtCell = [&](CampaignTaskId id, unsigned spell, Cell cell) {
    const Cell fine{193,66,51};
    CHECK(id == caster && spell == 72 && cell == fine);
    ++casts;
  };
  CHECK(installCampaignScriptCastLifetime(task, life) == 20);
  CHECK(executeCampaignScriptCastTask(task, execution) && casts == 2 && restores == 2 && completed == 2);
}

void kind11() {
  CampaignKind11Task task;
  task.owner = 2;
  CampaignKind11PreparationServices prep;
  const CampaignTaskSource group{8,0,false,false,{}};
  prep.common.weight = [](unsigned kind, unsigned owner) { CHECK(kind == 11 && owner == 2); return 1; };
  prep.common.allAssigned = [](CampaignTaskId id) { CHECK(id == 8); return true; };
  prep.common.offSpecialCells = prep.common.allAssigned;
  prep.common.hasWizard = [](CampaignTaskId id) { CHECK(id == 8); return false; };
  prep.common.commander = [](unsigned owner) { CHECK(owner == 2); return caster; };
  prep.common.distressed = [](CampaignTaskId id) { CHECK(id == caster); return false; };
  prep.common.prefixContext = [](CampaignTaskId id) { CHECK(id == 8); return context; };
  prep.common.deadline = [](int tick, unsigned kind, CampaignTaskId id) {
    CHECK(tick == 9 && kind == 11 && id == 8);
    return 10;
  };
  prepareCampaignKind11Task(task, group, 9, prep);
  CHECK(task.prepared.eligible && task.attempts == 5);
  CampaignKind11CandidateServices visit;
  visit.common.dimensions = dimensions;
  visit.regionCount = [] { return 1; };
  visit.regionPosition = [](int region) { CHECK(region == 0 || region == 1); return region == 0 ? aim : from; };
  visit.common.actorPool = [] { return std::vector<CampaignTaskId>{first}; };
  visit.common.actor = [](CampaignTaskId id) {
    CHECK(id == first);
    CampaignCandidateActor actor;
    actor.position = raw;
    actor.owner = 2;
    actor.region = 1;
    return actor;
  };
  visit.common.claim = [](CampaignTaskId id) { CHECK(id == first); return std::optional<CampaignCandidateClaim>{}; };
  visit.sight = [](CampaignTaskId id) { CHECK(id == first); return CampaignKind11Sight{2,1}; };
  visit.visible = [](Cell a, Cell b, unsigned width) {
    const Cell start{15,3,3}, target{5,3,3};
    CHECK(a == start && b == target && width == 32);
    return true;
  };
  visit.common.members = [](CampaignTaskId id) { CHECK(id == 8); return std::vector<CampaignTaskId>{first}; };
  unsigned expanded = 0;
  visit.expand = [&](CampaignTaskId id, int node, const MovementPayload &) {
    CHECK(id == first && (node == 1 || node == 0));
    ++expanded;
    if (node == 0)
      return std::vector<Candidate>{};
    NeighborMovement movement;
    movement.accumulated_cost = 14;
    movement.unknown_18 = 7;
    return std::vector<Candidate>{{14,0,movement_payload(movement)}};
  };
  bool yield = true;
  unsigned budgetReads = 0;
  visit.remaining = [&](const CampaignWizardBudget &b) {
    ++budgetReads;
    return yield && budgetReads % 2 == 0 ? 0 : b.count;
  };
  visit.common.influence = [](CampaignTaskId id, int region) { CHECK(id == first && region == 0); return 0.25f; };
  visit.common.travel = [](CampaignTaskId id, int cost) { CHECK(id == first && cost == 14); return 17; };
  visit.common.risk = [](CampaignTaskId id, int region) { CHECK(id == first); return region == 0 ? 4 : 9; };
  visit.common.features = [](CampaignTaskId id, CampaignTaskId ctx, int duration, const std::array<unsigned,67> &ids) {
    CHECK(id == 8 && ctx == context && duration > 67 && ids == hostileTaskFeatureIds);
    return std::array<int,67>{};
  };
  visit.memberCount = [](CampaignTaskId id) { CHECK(id == 8); return 1; };
  visit.common.destinationBlocked = [](int region) { CHECK(region == 0); return true; };
  visit.common.score = [](unsigned kind, unsigned owner, const std::vector<int> &features, float influence) {
    CHECK(kind == 11 && owner == 2 && features.size() == 71 && influence == 0);
    CHECK(features[67] == 17 && features[68] == 7 && features[69] == 4 && features[70] == 1);
    return 0.75f;
  };
  CampaignWizardBudget budget{20,0,8};
  auto random = seedRandom(91);
  CHECK(!nextCampaignKind11Candidate(task, 11, budget, random, visit) && task.attempts == 5);
  CHECK(!nextCampaignKind11Candidate(task, 10, budget, random, visit) && task.suspended && task.attempts == 5);
  yield = false;
  CHECK(nextCampaignKind11Candidate(task, 10, budget, random, visit) == 0.75f);
  CHECK(expanded >= 2 && task.candidate.risk == 9 && task.attempts == 4);
  saveCampaignKind11Winner(task);
  task.candidate.features.clear();
  CHECK(installCampaignKind11Lifetime(task, [](unsigned kind, const std::vector<int> &values) {
    CHECK(kind == 11 && values.size() == 71);
    return 92;
  }) == task.winner.duration);
  CHECK(task.featureRegistration == 92);
  CampaignKind11ExecutionServices execution;
  execution.common.dimensions = dimensions;
  execution.common.actors = visit.common.members;
  execution.common.commander = prep.common.commander;
  execution.common.distressed = prep.common.distressed;
  bool risk = true;
  execution.common.riskRejected = [&](CampaignTaskId id, int threshold) {
    CHECK(id == first && threshold == 9);
    return risk;
  };
  execution.currentTask = [](CampaignTaskId id, unsigned mode) {
    CHECK(id == first && mode == 1);
    return std::optional<CampaignTaskId>{};
  };
  execution.common.actor = [](CampaignTaskId id) { CHECK(id == first); return CampaignTaskActor{}; };
  execution.motionParameter = [](CampaignTaskId id) { CHECK(id == first); return 3; };
  execution.order = [](CampaignTaskId id) { CHECK(id == first); return WizardPostMove{}; };
  execution.movementSuppressed = [](CampaignTaskId id) { CHECK(id == first); return false; };
  execution.groupMovementParameter = [](CampaignTaskId id) { CHECK(id == 8); return true; };
  unsigned moves = 0, stops = 0;
  execution.stop = [&](CampaignTaskId id, int mode) { CHECK(id == first && mode == 3); ++stops; };
  execution.move = [&](CampaignTaskId id, Cell target, int mode, bool group, bool change) {
    CHECK(id == first && target == aim && mode == 3 && group && change);
    ++moves;
  };
  int steps = 20;
  CHECK(!executeCampaignKind11Task(task, steps, execution) && steps == 12 && stops == 1 && moves == 0);
  risk = false;
  CHECK(executeCampaignKind11Task(task, steps, execution) && steps == 4 && moves == 1);
}

} // namespace

int main() {
  teleport();
  lightning();
  groupHaste();
  scriptCast();
  kind11();
  std::cout << "portable campaign final: " << checks << " checks\n";
}
