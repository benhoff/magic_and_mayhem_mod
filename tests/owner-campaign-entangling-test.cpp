#include "../reconstruction/creature-ai/owner_campaign_entangling.hpp"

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

void verify(CampaignEntanglingSpell selected, unsigned kind, int margin) {
  const auto spell = static_cast<unsigned>(selected);
  const bool blob = spell == 33;
  CampaignEntanglingEvaluator task(selected);
  constexpr CampaignTaskId caster = 1, farther = 2, nearer = 3, occupant = 4, sourceContext = 5;
  constexpr CampaignTaskId list = 20, group = 21, opponents = 22;
  constexpr Cell from{1,3,2}, aim{4,3,2}, center{6,3,2}, stand{2,3,2};
  CampaignWizardActor wizard;
  wizard.position = from;
  wizard.owner = 2;
  bool pressured = false, excluded = false, unsafe = false, blockedByEffect = false;
  CampaignTaskSource source{7,1,false,false,caster};
  int wait = 7, groups = 0;
  unsigned nextGroups = 0, features = 0, finals = 0, stands = 0, actorStands = 0;
  bool standYield = false, closeAim = true;
  std::vector<int> expanded;
  CampaignEntanglingPreparationServices prep;
  prep.blobExtent = 12;
  prep.blobScale = 4;
  prep.vineExtent = 2;
  prep.common.dimensions = {16,16,4};
  prep.common.availability = [&](CampaignTaskId id, unsigned selectedSpell) {
    CHECK(id == source.id && selectedSpell == spell);
    return std::optional<int>(wait);
  };
  prep.common.actor = [&](CampaignTaskId id) { CHECK(id == caster); return wizard; };
  prep.pressured = [&](CampaignTaskId id) { CHECK(!blob && id == caster); return pressured; };
  prep.groups = [&](unsigned owner, int tick) { CHECK(owner == 2 && tick == 8); return list; };
  prep.common.count = [&](CampaignTaskId id) { CHECK(id == list); return groups; };
  prep.common.begin = [&](CampaignTaskId id) { CHECK(id == list); return 0u; };
  prep.common.opponentContext = [&](unsigned owner) { CHECK(owner == 2); return opponents; };
  prep.common.deadline = [&](int tick, unsigned id, CampaignTaskId sourceId) {
    CHECK(tick == 8 && id == kind && sourceId == source.id);
    return 10;
  };

  CampaignEntanglingCandidateServices s;
  s.dimensions = prep.common.dimensions;
  s.actor = [&](CampaignTaskId id) {
    if (id == caster)
      return wizard;
    CHECK(id == farther || id == nearer);
    CampaignWizardActor target;
    target.position = id == farther ? Cell{8,3,2} : center;
    return target;
  };
  s.blobExcluded = [&](CampaignTaskId id) { CHECK(blob && (id == farther || id == nearer)); return excluded; };
  s.begin = [&](CampaignTaskId id) { CHECK(id == group); return 0u; };
  s.nextGroup = [&](CampaignTaskId id, CampaignTaskId &cursor) -> std::optional<CampaignTaskId> {
    CHECK(id == list);
    ++nextGroups;
    if (!cursor++)
      return group;
    return std::nullopt;
  };
  s.nextActor = [&](CampaignTaskId id, CampaignTaskId &cursor) -> std::optional<CampaignTaskId> {
    CHECK(id == group);
    switch (cursor++) {
    case 0: return farther;
    case 1: return nearer;
    default: return std::nullopt;
    }
  };
  s.groupCenter = [&](CampaignTaskId id) { CHECK(blob && id == group); return center; };
  s.casterContext = [&](CampaignTaskId id) { CHECK(id == caster); return sourceContext; };
  s.remaining = [](const CampaignWizardBudget &budget) { return budget.count; };
  s.nodeAt = [&](Cell cell) { CHECK(cell == center || cell == from); return NodeId(cell.x + 1); };
  s.cellAt = [](NodeId node) { CHECK(node >= 2 && node <= 7); return Cell{int(node) - 1,3,2}; };
  s.expand = [&](CampaignTaskId target, NodeId node, const MovementPayload &movement) {
    CHECK(target == nearer && node >= 5 && node <= 7);
    CHECK(movement.category == (node == 7 ? 5 : 4));
    expanded.push_back(int(node) - 1);
    MovementPayload next;
    next.category = 4;
    return node == 5 ? std::vector<Candidate>{} : std::vector<Candidate>{{1,node - 1,next}};
  };
  s.aimOnApproach = [&](CampaignTaskId id, Cell casterCell, const std::vector<Cell> &path, int radius) {
    CHECK((id == nearer && casterCell == from && radius == 1 &&
           path == std::vector<Cell>{aim,{5,3,2},center}));
    return std::make_optional(std::make_pair(aim, closeAim ? 3 : 4));
  };
  s.nearbyAllies = [&](unsigned owner, Cell point, int radius) {
    CHECK(blob && owner == 2 && (point == aim || point == center) && radius == 3);
    return unsafe && point == aim ? 1 : 0;
  };
  s.casterInEffect = [&](CampaignTaskId id, Cell point, int radius) {
    CHECK(blob && id == caster && (point == aim || point == center) && radius == 3);
    return false;
  };
  s.activeEffects = [&](unsigned subtype) {
    CHECK(blob ? subtype == 25 || subtype == 26 : subtype == 56);
    if (blockedByEffect && (subtype == 25 || subtype == 56))
      return std::vector<Cell>{aim};
    return std::vector<Cell>{};
  };
  s.blobOccupant = [&](Cell point) {
    CHECK(blob && (point == aim || point == center));
    return point == center ? std::optional<CampaignTaskId>(occupant) : std::nullopt;
  };
  s.findStand = [&](CampaignTaskId id, unsigned selectedSpell, Cell start, Cell point,
                    CampaignWizardBudget &, int &grant, bool &reset) {
    CHECK(id == caster && selectedSpell == spell && start == from && point == aim && grant == 100 && reset);
    ++stands;
    return std::optional<CampaignSphereStand>({stand,8,false});
  };
  s.findActorStand = [&](CampaignTaskId id, Cell start, CampaignTaskId victim,
                         CampaignWizardBudget &budget, int &grant, bool &reset) {
    CHECK(blob && id == caster && start == from && victim == occupant);
    CHECK((reset && grant == 100) || (!reset && grant == 97));
    ++actorStands;
    if (standYield) {
      reset = false;
      grant -= 3;
      budget.count = 0;
    }
    return std::optional<CampaignSphereStand>({stand,8,false});
  };
  s.features = [&](CampaignWizardFeatureSubject first, CampaignWizardFeatureSubject second,
                   std::initializer_list<CampaignStatusFeature> terms, CampaignWizardScore &score) {
    CHECK(first.source == CampaignWizardFeatureSource::opponentContext && first.id == sourceContext);
    CHECK(second.source == CampaignWizardFeatureSource::opponentList);
    const std::vector<int> expected = features % 2 ? std::vector<int>{-2,-6,-7,59,60,64,65}
                                                    : std::vector<int>{-2,-6,-7,60,64,65};
    CHECK(second.id == (features % 2 ? opponents : group) && terms.size() == expected.size());
    auto id = expected.begin();
    for (const auto term : terms)
      CHECK(term.id == *id++ && term.weight == 1);
    score.value += 0.25f;
    score.input += 1;
    ++features;
  };
  s.finalScore = [&](CampaignTaskId id, unsigned selectedSpell, unsigned count, CampaignWizardScore score) {
    CHECK(id == caster && selectedSpell == spell && count == 1 && score.input == 2);
    ++finals;
    return score.value;
  };
  CampaignWizardBudget budget{10,0,1};
  const auto prepare = [&] { prepareCampaignEntanglingTask(task, source, 8, prep); };
  const auto next = [&](int tick = 10) { return nextCampaignEntanglingCandidate(task, tick, budget, s); };

  source.summonRestricted = true;
  prepare();
  CHECK(!task.scan.eligible && task.radius == 3 && !next());
  source.summonRestricted = false;
  wait = std::numeric_limits<int>::max();
  prepare();
  CHECK(!task.scan.eligible);
  wait = 7;
  prepare();
  CHECK(!task.scan.eligible);
  groups = 1;
  if (!blob) {
    pressured = true;
    prepare();
    CHECK(!task.scan.eligible);
    pressured = false;
  }
  prepare();
  CHECK(task.scan.eligible && task.scan.deadline == 10);
  CHECK(!next(11) && nextGroups == 1 && expanded.empty());
  if (blob) {
    excluded = true;
    CHECK(!next() && nextGroups == 1 && expanded.empty());
    excluded = false;
  }
  CHECK(!next() && budget.count == 0 && task.grant == 99 && !task.resetSearch);
  CHECK(expanded == std::vector<int>{6});
  budget.count = 4;
  CHECK(next() == 0.5f && budget.count == 1 && finals == 1 && stands == 1);
  CHECK((expanded == std::vector<int>{6,6,5,4}));
  saveCampaignEntanglingWinner(task);
  CHECK(task.winner->aim == aim && task.winner->stand == stand && task.winner->travel == 8);
  if (blob) {
    standYield = true;
    CHECK(!next() && actorStands == 1 && task.grant == 97 && nextGroups == 1);
    standYield = false;
    budget.count = 3;
    CHECK(next() == 0.5f && actorStands == 2 && nextGroups == 1 && task.candidate->aim == center);
    CHECK(task.winner->aim == aim);
    CHECK(!next() && nextGroups == 2);
    unsafe = true;
    prepare();
    budget.count = 4;
    CHECK(next() == 0.5f && task.candidate->aim == center && stands == 1);
  } else {
    CHECK(!next() && nextGroups == 2);
    blockedByEffect = true;
    prepare();
    budget.count = 4;
    CHECK(!next() && finals == 1 && budget.count == 1);
    closeAim = false;
    prepare();
    budget.count = 4;
    CHECK(next() == 0.5f && finals == 2 && stands == 2);
  }

  CampaignSphereLifetimeServices lifetime;
  unsigned moved = 0;
  lifetime.snapshotOrder = [&](CampaignTaskId id) { CHECK(id == caster); return WizardPostMove{2,5,{-1,19,1}}; };
  lifetime.moveToStand = [&](CampaignTaskId id, Cell cell) {
    CHECK(id == caster && cell == stand && !task.issued);
    wizard.action = 2;
    wizard.motionSpeed = 576;
    ++moved;
  };
  lifetime.actor = prep.common.actor;
  task.issued = true;
  CHECK(installCampaignEntanglingLifetime(task, lifetime) == 16 + margin && !task.issued && moved == 1);
  task.scan.wait = 20;
  CHECK(installCampaignEntanglingLifetime(task, lifetime) == 20 + margin && moved == 2);

  unsigned mana = 511, waits = 0, inventories = 0, allowed = 0, casts = 0, restores = 0;
  bool permit = false, occupied = false;
  CampaignEntanglingExecutionServices execution;
  auto &world = execution.common;
  world.dimensions = s.dimensions;
  world.manaCost = 2;
  execution.pressured = prep.pressured;
  world.wait = [&](CampaignTaskId id, unsigned selectedSpell, unsigned count) {
    CHECK(id == caster && selectedSpell == spell && count == 1);
    return waits++ == 0 ? 2 : 0;
  };
  world.mana = [&](CampaignTaskId id) { CHECK(id == caster); return mana; };
  world.actor = prep.common.actor;
  world.useMana = [&](CampaignTaskId id) { CHECK(id == caster); ++inventories; };
  world.canCast = [&](CampaignTaskId id, unsigned selectedSpell, Cell start, Cell cell) {
    CHECK(id == caster && selectedSpell == spell && start == stand && cell == aim && !occupied);
    ++allowed;
    return permit;
  };
  world.terrainOffset = [&](Cell cell) { CHECK(cell == aim); return Cell{3,-2,5}; };
  world.castAt = [&](CampaignTaskId id, unsigned selectedSpell, Cell cell) {
    CHECK((id == caster && selectedSpell == spell && cell == Cell{131,94,37} && task.issued == blob));
    ++casts;
  };
  execution.blobOccupant = [&](Cell cell) {
    CHECK(blob && cell == aim);
    return occupied ? std::optional<CampaignTaskId>(occupant) : std::nullopt;
  };
  execution.canCastAtActor = [&](CampaignTaskId id, Cell cell, CampaignTaskId victim) {
    CHECK(blob && id == caster && cell == stand && victim == occupant);
    ++allowed;
    return permit;
  };
  execution.castAtActor = [&](CampaignTaskId id, CampaignTaskId victim) {
    CHECK(blob && id == caster && victim == occupant && task.issued);
    ++casts;
  };
  world.restoreOrder = [&](CampaignTaskId id, const WizardPostMove &order) {
    CHECK((id == caster && order.command == 2 && order.argument == 5 && order.destination == Cell{15,3,1}));
    ++restores;
  };
  const auto execute = [&] { return executeCampaignEntanglingTask(task, execution); };
  if (blob)
    CHECK(execute() && waits == 0);
  else {
    pressured = true;
    CHECK(!execute() && !waits);
    pressured = false;
  }
  wizard.position = stand;
  wizard.action = 0;
  CHECK(execute() && !inventories && !casts);
  CHECK(execute() && inventories == 1 && allowed == (blob ? 1u : 0u) && !casts);
  mana = 512;
  CHECK(execute() && allowed == (blob ? 2u : 1u) && !casts);
  permit = true;
  CHECK(execute() && task.issued && casts == 1 && restores == 1);
  CHECK(execute() && waits == 4 && casts == 1);
  if (blob) {
    task.issued = false;
    occupied = true;
    mana = 511;
    CHECK(execute() && task.issued && casts == 2 && restores == 2 && inventories == 2);
  }
}
} // namespace

int main() {
  verify(CampaignEntanglingSpell::gooeyBlob, 17, 50);
  verify(CampaignEntanglingSpell::tangleVine, 19, 12);
  std::cout << "portable campaign entangling: " << checks << " checks\n";
}
