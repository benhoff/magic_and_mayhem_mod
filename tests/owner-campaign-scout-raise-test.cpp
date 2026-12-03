#include "../reconstruction/creature-ai/owner_campaign_scout_raise.hpp"

#include <cmath>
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
constexpr Cell from{15,3,2}, start{-1,3,2}, stand{8,7,2}, restored{15,1,3};
constexpr Cell low{5,3,2}, high{14,3,3}, offset{1,-2,3};
constexpr CampaignTaskId caster = 1, owned = 20, opponents = 21, context = 22;
constexpr CampaignTaskSource source{8,1,false,false,caster};

struct World {
  CampaignWizardActor wizard;
  CampaignCreatureCapacity capacity{5,9};
  int wait = 7, busy = 0;
  std::uint32_t mana = 255;
  unsigned waits = 0, manaCalls = 0, casts = 0, restores = 0, moves = 0;
  bool canCast = false;

  World() {
    wizard.position = start;
    wizard.owner = 2;
  }

  CampaignScoutRaisePreparationServices prep(unsigned spell, unsigned kind) {
    CampaignScoutRaisePreparationServices s;
    s.wizard.dimensions = dimensions;
    s.wizard.availability = [&,spell](CampaignTaskId id, unsigned number) {
      CHECK(id == source.id && number == spell);
      return std::optional<int>{wait};
    };
    s.wizard.actor = [&](CampaignTaskId id) { CHECK(id == caster); return wizard; };
    s.wizard.opponentContext = [&](unsigned owner) { CHECK(owner == 2); return opponents; };
    s.wizard.deadline = [kind](int tick, unsigned number, CampaignTaskId id) {
      CHECK(tick == 9 && number == kind && id == source.id);
      return 10;
    };
    s.capacity = [&](CampaignTaskId id) { CHECK(id == caster); return capacity; };
    s.owned = [&](unsigned owner) { CHECK(owner == 2); return owned; };
    return s;
  }

  CampaignSphereLifetimeServices lifetime(Cell expected) {
    CampaignSphereLifetimeServices s;
    s.snapshotOrder = [](CampaignTaskId id) { CHECK(id == caster); return WizardPostMove{2,7,{-1,17,3}}; };
    s.moveToStand = [&,expected](CampaignTaskId id, Cell cell) {
      CHECK(id == caster && cell == expected);
      wizard.position = cell;
      wizard.action = 2;
      wizard.motionSpeed = 512;
      ++moves;
    };
    s.actor = [&](CampaignTaskId id) { CHECK(id == caster); return wizard; };
    return s;
  }

  CampaignAreaExecutionServices execution(unsigned spell, Cell at, Cell aim, Cell fine) {
    CampaignAreaExecutionServices s;
    s.dimensions = dimensions;
    s.manaCost = 1;
    s.actor = [&](CampaignTaskId id) { CHECK(id == caster); return wizard; };
    s.wait = [&,spell](CampaignTaskId id, unsigned number, unsigned count) {
      CHECK(id == caster && number == spell && count == 1);
      ++waits;
      return busy;
    };
    s.mana = [&](CampaignTaskId id) { CHECK(id == caster); return mana; };
    s.useMana = [&](CampaignTaskId id) { CHECK(id == caster); ++manaCalls; };
    s.canCast = [&,spell,at,aim](CampaignTaskId id, unsigned number, Cell cell, Cell target) {
      CHECK(id == caster && number == spell && cell == at && target == aim);
      return canCast;
    };
    s.terrainOffset = [aim](Cell cell) { CHECK(cell == aim); return offset; };
    s.castAt = [&,spell,fine](CampaignTaskId id, unsigned number, Cell cell) {
      CHECK(id == caster && number == spell && cell == fine);
      ++casts;
    };
    s.restoreOrder = [&](CampaignTaskId id, const WizardPostMove &order) {
      CHECK(id == caster && order.command == 2 && order.argument == 7 && order.destination == restored);
      ++restores;
    };
    return s;
  }
};

void spyingEye() {
  World world;
  CampaignSpyingEyeEvaluator task;
  CampaignSpyingEyePreparationServices prep;
  prep.common = world.prep(task.spell, task.kind);
  prep.range = 6;
  bool visible = false, scoring = false, exhausted = true;
  unsigned columnReads = 0, castProbes = 0, sampleReads = 0, featureCalls = 0;
  prep.visibility.actor = [&](CampaignTaskId id) {
    switch (id) {
      case caster: return CampaignSpyingEyeActor{start,1,3,2};
      case 5: return CampaignSpyingEyeActor{{12,3,2},22,2,1};
      case 6: return CampaignSpyingEyeActor{{10,3,2},2,2,1};
      default: CHECK(id >= 2 && id <= 4); return CampaignSpyingEyeActor{from,1,1,1};
    }
  };
  prep.visibility.begin = [](CampaignTaskId id) { CHECK(id == owned || id == opponents); return 0; };
  prep.visibility.next = [](CampaignTaskId id, CampaignTaskId &cursor) -> std::optional<CampaignTaskId> {
    if (id == owned && cursor < 4)
      return 2 + cursor++;
    if (id == opponents && cursor++ == 0)
      return 6;
    return std::nullopt;
  };
  prep.visibility.visible = [&](Cell a, Cell b, std::uint32_t width) {
    if (!scoring) {
      const Cell casterTop{15,3,4}, enemyTop{10,3,3};
      CHECK(a == casterTop && b == enemyTop && width == 64);
      return visible;
    }
    if (width == 32 && a.x == 12) {
      CHECK(a.z == 3 && ((b.x == 14 && b.z == 4) || (b.x == 5 && b.z == 3)));
      return true;
    }
    const Cell sample{9,3,1};
    CHECK(width == 32 && a == sample && ((b.x == 14 && b.z == 4) || (b.x == 5 && b.z == 3)));
    return false;
  };
  prep.columnAt = [](int x) { CHECK(x == 9 || x == 6); return x == 9 ? 2 : 1; };
  prepareCampaignSpyingEyeTask(task, source, 9, prep);
  CHECK(!task.scan.eligible && !task.startScan);
  world.capacity.limit = 10;
  prepareCampaignSpyingEyeTask(task, source, 9, prep);
  CHECK(!task.scan.eligible && task.startScan);
  visible = true;
  prepareCampaignSpyingEyeTask(task, source, 9, prep);
  CHECK(task.scan.eligible && task.startColumn == 2 && task.endColumn == 1);

  CampaignWizardBudget budget{20,1,6};
  CampaignSpyingEyeCandidateServices candidate;
  candidate.dimensions = dimensions;
  candidate.visibility = prep.visibility;
  candidate.range = prep.range;
  candidate.eyeHeight = 2;
  candidate.eyeWidth = 1;
  candidate.columnCount = 3;
  candidate.sampleCount = 1;
  candidate.column = [&](int n) {
    CHECK(n == 2 || n == 0);
    ++columnReads;
    CampaignSpyingEyeColumn result{n == 2 ? Cell{14,3,1} : low, n == 2};
    result.restricted[12] = true;
    return result;
  };
  candidate.solid = [](Cell cell) { CHECK(cell.x == 14 && cell.y == 3); return cell.z == 2; };
  candidate.placementAdmitted = [](Cell cell) { CHECK(cell == low || cell == high || cell.z == 1); return true; };
  candidate.sightSample = [&](int index) { CHECK(index == 0); ++sampleReads; return Cell{9,3,0}; };
  candidate.canCast = [&](CampaignTaskId id, Cell cell, Cell aim) {
    CHECK(id == caster && cell == from && (aim == high || aim == low));
    ++castProbes;
    return true;
  };
  candidate.remaining = [&](const CampaignWizardBudget &b) { CHECK(&b == &budget); return exhausted ? 0 : b.count; };
  candidate.features = [&](CampaignWizardFeatureSubject left, CampaignWizardFeatureSubject right,
                            std::initializer_list<CampaignStatusFeature> terms, CampaignWizardScore &score) {
    CHECK(left.id == owned && right.id == opponents && score.input == 4 && terms.size() == 2);
    CHECK(terms.begin()[0].id == 1 && terms.begin()[0].weight == 1.5f &&
          terms.begin()[1].id == -59 && terms.begin()[1].weight == 1);
    ++featureCalls;
  };
  candidate.finalScore = [&](CampaignTaskId id, unsigned number, unsigned count, CampaignWizardScore score) {
    CHECK(id == caster && number == task.spell && count == 1 && budget.count == (castProbes == 1 ? 6 : 4));
    return score.value;
  };
  scoring = true;
  CHECK(!nextCampaignSpyingEyeCandidate(task, 11, budget, candidate) && columnReads == 0 && task.column == 2);
  CHECK(!nextCampaignSpyingEyeCandidate(task, 10, budget, candidate) && task.column == 2 && task.probes == 0);
  exhausted = false;
  const auto first = nextCampaignSpyingEyeCandidate(task, 10, budget, candidate);
  CHECK(first && std::abs(*first - 0.01f) < 0.000001f && budget.count == 4 && task.candidate->aim == high);
  saveCampaignSpyingEyeWinner(task);
  const auto second = nextCampaignSpyingEyeCandidate(task, 10, budget, candidate);
  CHECK(second && std::abs(*second + 0.54f) < 0.000001f && budget.count == 2 && task.phase == 1);
  CHECK(!nextCampaignSpyingEyeCandidate(task, 10, budget, candidate) && task.phase == 2);
  CHECK(task.winner->aim == high && task.candidate->aim == low && featureCalls == 2 && sampleReads == 2);

  CHECK(installCampaignSpyingEyeLifetime(task, world.lifetime(from)) == 39 && !task.issued && world.moves == 1);
  auto execution = world.execution(task.spell, from, high, {449,94,51});
  world.busy = 1;
  CHECK(executeCampaignSpyingEyeTask(task, execution) && world.waits == 1 && world.manaCalls == 0);
  world.busy = 0;
  CHECK(executeCampaignSpyingEyeTask(task, execution) && world.manaCalls == 1);
  world.mana = 256;
  CHECK(executeCampaignSpyingEyeTask(task, execution) && world.casts == 0);
  world.wizard.action = 0;
  world.canCast = true;
  CHECK(executeCampaignSpyingEyeTask(task, execution) && task.issued && world.casts == 1 && world.restores == 1);
  CHECK(executeCampaignSpyingEyeTask(task, execution) && world.casts == 1);
}

void raiseDead() {
  World world;
  CampaignRaiseDeadEvaluator task;
  CampaignRaiseDeadPreparationServices prep;
  prep.common = world.prep(task.spell, task.kind);
  prep.range = 12;
  bool corpses = false, exhausted = true, corpseActive = true, corpseReady = false;
  unsigned features = 0, standCalls = 0, terrainCalls = 0, randomCalls = 0, corpseCasts = 0;
  prep.corpsesPresent = [&] { return corpses; };
  prep.terrainAvailable = [](Cell cell, std::uint32_t range) { CHECK(cell == from && range == 6); return false; };
  prep.observeCorpses = [] { return std::vector<CampaignTaskId>{2,3}; };
  prep.casterContext = [](CampaignTaskId id) { CHECK(id == caster); return context; };
  prep.features = [&](CampaignWizardFeatureSubject left, CampaignWizardFeatureSubject right,
                       std::initializer_list<CampaignStatusFeature> terms, CampaignWizardScore &score) {
    CHECK(left.id == owned && right.id == opponents && score.input == 0 && terms.size() == 6);
    const std::array<int,6> ids{-1,-4,-5,59,62,63};
    const std::array<float,6> weights{4,2,2,4,2,2};
    for (unsigned i = 0; i < ids.size(); ++i)
      CHECK(terms.begin()[i].id == ids[i] && terms.begin()[i].weight == weights[i]);
    score.value = 0.25f;
    ++features;
  };
  prepareCampaignRaiseDeadTask(task, source, 9, prep);
  CHECK(!task.scan.eligible && !task.startScan);
  corpses = true;
  prepareCampaignRaiseDeadTask(task, source, 9, prep);
  CHECK(task.scan.eligible && task.corpses.size() == 2 && features == 1);

  CampaignWizardBudget budget{20,1,4};
  CampaignRaiseDeadCandidateServices candidate;
  candidate.dimensions = dimensions;
  candidate.range = prep.range;
  candidate.actor = prep.common.wizard.actor;
  candidate.corpse = [&](CampaignTaskId id) {
    CHECK(id == 2 || id == 3);
    CampaignRaiseDeadCorpse result{low,corpseActive,0,id == 2 ? 7u : 11u};
    result.hostileTo[2] = true;
    return result;
  };
  candidate.corpsePlacementAdmitted = [](CampaignTaskId id) { CHECK(id == 2); return true; };
  candidate.findCorpseStand = [&](CampaignTaskId id, Cell cell, CampaignTaskId corpse, CampaignWizardBudget &b,
                                   int &grant, bool &reset) -> std::optional<CampaignSphereStand> {
    CHECK(id == caster && cell == from && corpse == 2 && &b == &budget);
    CHECK(grant == (standCalls == 0 ? 50 : 12) && reset == (standCalls == 0));
    ++standCalls;
    grant = 12;
    reset = false;
    return exhausted ? std::nullopt : std::optional<CampaignSphereStand>{{stand,11}};
  };
  candidate.findTerrainStand = [&](CampaignTaskId id, Cell cell, Cell aim, CampaignWizardBudget &b,
                                    int &grant, bool &reset) -> std::optional<CampaignSphereStand> {
    CHECK(id == caster && cell == from && aim == low && &b == &budget && grant == 50 && reset);
    ++terrainCalls;
    return CampaignSphereStand{stand,11};
  };
  candidate.site = [](unsigned n) -> std::optional<Cell> { CHECK(n == 0); return low; };
  candidate.terrainAdmitted = [](Cell cell) { CHECK(cell == low); return true; };
  candidate.remaining = [&](const CampaignWizardBudget &b) { CHECK(&b == &budget); return exhausted ? 0 : b.count; };
  candidate.randomWord = [&] { ++randomCalls; return 0x80000001u; };
  candidate.baseline = [&](CampaignTaskId id, unsigned profile, CampaignTaskId a, CampaignTaskId b,
                           CampaignTaskId c, float population) {
    CHECK(id == caster && profile == (terrainCalls ? 14u : 7u) && a == owned && b == opponents && c == context);
    CHECK(population == 0.25f && budget.count == (terrainCalls ? 2 : 3));
    return terrainCalls ? 0.5f : 0.75f;
  };
  candidate.finalScore = [&](CampaignTaskId id, unsigned spell, unsigned n, CampaignWizardScore score) {
    CHECK(id == caster && spell == 52 && n == 1 && score.input == 55);
    return score.value;
  };
  CHECK(!nextCampaignRaiseDeadCandidate(task, 11, budget, candidate) && task.corpses.size() == 2);
  CHECK(!nextCampaignRaiseDeadCandidate(task, 10, budget, candidate) && task.corpses.size() == 1 &&
        task.standGrant == 12 && !task.resetStandSearch);
  exhausted = false;
  CHECK(nextCampaignRaiseDeadCandidate(task, 10, budget, candidate) == 0.75f && task.corpses.empty());
  saveCampaignRaiseDeadWinner(task);
  CHECK(nextCampaignRaiseDeadCandidate(task, 10, budget, candidate) == 0.5f && task.site == 100 && randomCalls == 1);
  CHECK(!nextCampaignRaiseDeadCandidate(task, 10, budget, candidate) && task.winner->corpse == 2);
  CHECK(installCampaignRaiseDeadLifetime(task, world.lifetime(stand)) == 50 && world.moves == 1);

  CampaignRaiseDeadExecutionServices execution;
  execution.common = world.execution(task.spell, stand, low, {161,94,35});
  execution.corpse = candidate.corpse;
  execution.corpsePlacementAdmitted = candidate.corpsePlacementAdmitted;
  execution.canCastAtCorpse = [&](CampaignTaskId id, Cell cell, CampaignTaskId corpse) {
    CHECK(id == caster && cell == stand && corpse == 2);
    return corpseReady;
  };
  execution.castAtCorpse = [&](CampaignTaskId id, CampaignTaskId corpse) {
    CHECK(id == caster && corpse == 2);
    ++corpseCasts;
  };
  CHECK(executeCampaignRaiseDeadTask(task, execution) && world.waits == 0);
  world.wizard.action = 0;
  CHECK(executeCampaignRaiseDeadTask(task, execution) && world.waits == 1 && world.manaCalls == 1);
  corpseActive = false;
  world.mana = 256;
  CHECK(executeCampaignRaiseDeadTask(task, execution) && corpseCasts == 0 && world.restores == 0);
  corpseActive = true;
  CHECK(executeCampaignRaiseDeadTask(task, execution) && corpseCasts == 0 && world.restores == 0);
  corpseReady = true;
  CHECK(executeCampaignRaiseDeadTask(task, execution) && corpseCasts == 1 && world.restores == 1 && task.issued);
  CHECK(executeCampaignRaiseDeadTask(task, execution) && corpseCasts == 1 && world.restores == 1);
  saveCampaignRaiseDeadWinner(task);
  CHECK(installCampaignRaiseDeadLifetime(task, world.lifetime(stand)) == 50 && !task.issued);
  world.wizard.action = 0;
  world.canCast = true;
  CHECK(executeCampaignRaiseDeadTask(task, execution) && world.casts == 1 && corpseCasts == 1 && world.restores == 2);
}
} // namespace

int main() {
  spyingEye();
  raiseDead();
  std::cout << "portable campaign scout-raise: " << checks << " checks\n";
}
