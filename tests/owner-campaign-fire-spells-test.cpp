#include "../reconstruction/creature-ai/owner_campaign_fire_spells.hpp"

#include <array>
#include <cstdlib>
#include <iostream>
#include <limits>

using namespace mnm::reconstruction::combat;

namespace {
unsigned checks;
#define CHECK(value) do { \
  if (!(value)) { std::cerr << __LINE__ << ": " << #value << '\n'; std::abort(); } \
  ++checks; \
} while (false)

using Source = CampaignWizardFeatureSource;

void termsEqual(std::initializer_list<CampaignStatusFeature> actual,
                std::initializer_list<CampaignStatusFeature> expected) {
  CHECK(actual.size() == expected.size());
  auto want = expected.begin();
  for (const auto term : actual) {
    CHECK(term.id == want->id && term.weight == want->weight);
    ++want;
  }
}

void verify(CampaignFireSpell selected, unsigned kind) {
  CampaignFireEvaluator task(selected);
  const unsigned spell = static_cast<unsigned>(selected);
  const bool fire = spell == 58;
  constexpr Cell from{15,3,2}, aim{4,3,3}, stand{14,3,2};
  constexpr CampaignTaskId caster = 1, target = 2, victim = 3, ally = 4, enemyEffect = 5, ignoredEffect = 6;
  constexpr CampaignTaskId observed = 10, context = 11, filtered = 12, opponents = 13, allies = 14;
  std::array<CampaignFireActor, 5> actors{};
  actors[caster].wizard.owner = 2;
  actors[caster].wizard.position = {-1,3,2};
  actors[caster].wizard.health = 100;
  actors[target].wizard.position = {5,3,3};
  actors[victim].wizard = actors[target].wizard;
  actors[victim].wizard.health = 80;
  actors[victim].wizard.kind = 5;
  actors[victim].coarseHeight = 2;
  actors[victim].fireValue = 40;
  actors[victim].fireProfileFactor = 50;
  actors[ally].wizard.position = aim;
  actors[ally].wizard.health = 20;
  actors[ally].fireValue = 40;
  actors[ally].fireProfileFactor = 50;
  int prepCount = 0, effectCount = 0, areaCount = 1, filteredCount = 1, wait = 7, time = 0;
  unsigned advances = 0, resets = 0, searches = 0, passes = 0, metrics = 0, features = 0, finals = 0;
  unsigned rayStarts = 0, rays = 0, steps = 0, mana = 0;
  bool susceptible = true, threat = false, effectOnly = false, includeAlly = false, includeCaster = false;
  std::vector<CampaignTaskId> effects;
  Cell goal{};
  int benefit = fire ? 50 : 40;
  float initialInput = 0, initialScore = 0;
  CampaignTaskSource source{7, 1, false, false, caster};
  CampaignFirePreparationServices prep;
  prep.common.dimensions = {16,16,4};
  prep.common.availability = [&](CampaignTaskId id, unsigned selectedSpell) {
    CHECK(id == 7 && selectedSpell == spell);
    return std::optional<int>(wait);
  };
  prep.common.actor = [&](CampaignTaskId id) {
    CHECK(id == caster);
    return actors[id].wizard;
  };
  prep.common.count = [&](CampaignTaskId list) { CHECK(list == observed); return prepCount; };
  prep.common.begin = [&](CampaignTaskId list) { CHECK(list == observed); return 0u; };
  prep.common.opponentContext = [&](unsigned owner) { CHECK(owner == 2); return context; };
  prep.common.deadline = [&](int tick, unsigned id, CampaignTaskId taskId) {
    CHECK(tick == 8 && id == kind && taskId == 7 && task.scan.eligible);
    return 10;
  };
  prep.range = 8;
  prep.nearbyOpponents = [&](unsigned owner, Cell cell, std::uint32_t radius) {
    CHECK(owner == 2 && cell == from && radius == 8);
    return observed;
  };
  prep.filterActors = [&](CampaignTaskId list) { CHECK(list == context); return filtered; };
  prep.countOpposingEffects = [&](unsigned owner, Cell cell, std::uint32_t radius) {
    CHECK(!fire && owner == 2 && cell == from && radius == 8);
    return effectCount;
  };
  prep.observedEffects = [&] { CHECK(!fire); return effects; };

  CampaignFireCandidateServices s;
  s.dimensions = prep.common.dimensions;
  s.range = prep.range;
  s.manaCost = 2;
  s.fireDivisor = 100;
  s.superFireballPower = 60;
  s.superFireballFalloff = 20;
  s.actor = [&](CampaignTaskId id) { return actors.at(id); };
  s.mana = [&](CampaignTaskId id) { CHECK(fire && id == caster); return mana; };
  s.fireSusceptible = [&](CampaignTaskId id) { CHECK(fire && id >= target && id <= ally); return susceptible; };
  s.casterInEffect = [&](CampaignTaskId id, Cell cell, std::uint32_t radius) {
    CHECK(fire && id == caster && cell == aim && radius == 4);
    return threat;
  };
  s.tile = [&](Cell cell) { return CampaignAreaTile{0,0,cell == Cell{4,3,2},false}; };
  s.begin = [&](CampaignTaskId list) { CHECK(list == opponents || list == allies); return 0u; };
  s.next = [&](CampaignTaskId list, CampaignTaskId &cursor) -> std::optional<CampaignTaskId> {
    const auto index = cursor++;
    if (list == observed) {
      ++advances;
      if (!index && prepCount)
        return target;
    } else if (list == opponents) {
      if (!index && areaCount)
        return victim;
    } else {
      CHECK(list == allies);
      if (!index && includeAlly)
        return ally;
      if (!index && includeCaster)
        return caster;
    }
    return std::nullopt;
  };
  s.count = [&](CampaignTaskId list) {
    CHECK(list == opponents || list == filtered);
    return list == opponents ? areaCount : filteredCount;
  };
  s.findStand = [&](CampaignTaskId id, unsigned selectedSpell, Cell start, Cell cell,
                    CampaignWizardBudget &budget, int &grant, bool &reset) {
    CHECK(id == caster && selectedSpell == spell && start == from && cell == aim && budget.count == 5);
    CHECK(grant == (reset ? 50 : 48));
    ++searches;
    grant -= 2;
    reset = false;
    return std::optional<CampaignSphereStand>({stand,8,fire});
  };
  s.remaining = [&](const CampaignWizardBudget &budget) { CHECK(budget.count == 5); return time; };
  s.affectedOpponents = [&](unsigned owner, Cell cell, std::uint32_t radius) {
    CHECK(owner == 2 && cell == aim && radius == 3);
    return opponents;
  };
  s.affectedAllies = [&](unsigned owner, Cell cell, std::uint32_t radius) {
    CHECK(owner == 2 && cell == aim && radius == 3);
    return allies;
  };
  s.effect = [&](CampaignTaskId id, unsigned owner) {
    CHECK(!fire && owner == 2);
    if (id == enemyEffect)
      return CampaignBombardmentEffect{{5,3,6},69,true,false};
    CHECK(id == ignoredEffect);
    return CampaignBombardmentEffect{{5,3,6},75,true,false};
  };
  s.observedEffects = prep.observedEffects;
  s.resetPrediction = [&] { ++resets; };
  s.beginEffect = [&](Cell cell, std::uint32_t power, std::uint32_t falloff, bool fireMode) {
    CHECK(cell == aim && power == 60 && falloff == 20 && fireMode == fire);
    ++passes;
    rays = steps = 0;
  };
  s.ray.beginRay = [&](Cell start, Cell end) {
    CHECK((start == Cell{9,9,9}));
    if (!rays && areaCount)
      CHECK((end == Cell{10,9,10}));
    else if (includeAlly)
      CHECK(end == start);
    else if (includeCaster)
      CHECK((end == Cell{4,9,8}));
    else
      CHECK((effectOnly && end == Cell{10,9,9}));
    goal = end;
    ++rayStarts;
    ++rays;
  };
  s.ray.stepRay = [&](Cell cell) {
    ++steps;
    if (includeCaster && goal.x == 4)
      return goal;
    return cell.x == 9 ? Cell{10,9,9} : goal;
  };
  s.ray.attenuate = [&](Cell cell, Cell next, int power) {
    CHECK(cell.y == 9 && next.y == 9);
    CHECK(power == (cell.x == 9 ? 60 : 50));
    return power - 10;
  };
  s.casterContext = [&](CampaignTaskId id) { CHECK(id == caster); return 15u; };
  s.addMetric = [&](int feature, int measurement, float weight, CampaignWizardScore &score) {
    CHECK(feature == 129 && measurement == benefit && weight == (fire ? 4 : 5));
    CHECK(score.input == initialInput && score.value == initialScore);
    score = {0.5f, 4};
    ++metrics;
  };
  s.features = [&](CampaignWizardFeatureSubject first, CampaignWizardFeatureSubject second,
                   std::initializer_list<CampaignStatusFeature> terms, CampaignWizardScore &score) {
    CHECK(score.input == 4);
    if (second.source == Source::target) {
      CHECK(!effectOnly && second.id == target && second.flag == fire && first.id == 15 &&
            first.source == Source::opponentContext && score.value == 0.5f);
      if (fire)
        termsEqual(terms, {{-6,0.5f},{-7,0.5f},{-61,0.5f},{64,0.5f},{65,0.5f},{60,1},{70,3}});
      else
        termsEqual(terms, {{-6,0.5f},{-7,0.5f},{64,0.5f},{65,0.5f},{60,1},{-66,1},{70,3}});
    } else {
      CHECK(second.source == Source::opponentList && second.id == context);
      CHECK(score.value == (effectOnly ? 0.5f : 0.75f));
      if (filteredCount) {
        CHECK(first.source == Source::alliedList && first.id == filtered);
        if (fire)
          termsEqual(terms, {{-1,0.5f},{-2,0.5f},{-6,0.5f},{-7,0.5f},
                             {-61,0.5f},{59,0.5f},{60,0.5f},{64,0.5f},{65,0.5f}});
        else
          termsEqual(terms, {{-1,0.5f},{-2,0.5f},{-6,0.5f},{-7,0.5f},{59,0.5f},{60,0.5f},{64,0.5f},{65,0.5f}});
      } else {
        CHECK(first.source == Source::opponentContext && first.id == 15);
        if (fire)
          termsEqual(terms, {{-61,0.5f},{59,0.5f},{60,0.5f},{64,0.5f},{65,0.5f}});
        else
          termsEqual(terms, {{59,0.5f},{60,0.5f},{64,0.5f},{65,0.5f}});
      }
    }
    score.value += 0.25f;
    ++features;
  };
  s.finalScore = [&](CampaignTaskId id, unsigned selectedSpell, unsigned count, CampaignWizardScore score) {
    CHECK(id == caster && selectedSpell == spell && count == 1 && score.input == 4);
    ++finals;
    return score.value;
  };

  CampaignWizardBudget budget{10,0,5};
  const auto prepare = [&] { prepareCampaignFireTask(task, source, 8, prep); };
  const auto next = [&](int tick = 10) { return nextCampaignFireCandidate(task, tick, budget, s); };
  source.summonRestricted = true;
  prepare();
  CHECK(!task.scan.eligible && !next() && !resets);
  source.summonRestricted = false;
  wait = std::numeric_limits<int>::max();
  prepare();
  CHECK(!task.scan.eligible);
  wait = 7;
  prepare();
  CHECK(!task.scan.eligible);
  prepCount = 2;
  prepare();
  CHECK(task.scan.caster == caster && task.scan.eligible && task.scan.deadline == 10);
  CHECK(!next(11) && advances == 1 && !searches);
  CHECK(!next() && advances == 1 && searches == 1 && task.standGrant == 48);
  time = 1;
  CHECK(next() == 1.0f && advances == 1 && searches == 2 && features == 2 && metrics == 1);
  CHECK(rays == 1 && steps == 2 && budget.count == 5);
  saveCampaignFireWinner(task);
  CHECK(task.winner->aim == aim && task.winner->stand == stand && task.winner->travel == 8);
  CHECK(!next() && advances == 2);
  areaCount = 0;
  prepare();
  CHECK(!next() && passes == 1 && task.resetStandSearch);
  areaCount = 1;

  if (fire) {
    actors[target].wizard.position.x = 2;
    prepare();
    CHECK(!next() && passes == 1);
    actors[target].wizard.position.x = 5;
    threat = true;
    prepare();
    CHECK(!next() && passes == 1);
    threat = false;
    susceptible = false;
    prepare();
    CHECK(!next() && passes == 1);
    susceptible = true;
    includeAlly = true;
    prepare();
    CHECK(!next() && rays == 2 && metrics == 1);
    includeAlly = false;
    actors[victim].wizard.kind = 24;
    mana = 512;
    prepare();
    CHECK(next() == 1.0f && metrics == 1 && finals == 1);
    mana = 511;
    actors[victim].reducedFireBonus = true;
    filteredCount = 0;
    benefit = 45;
    initialInput = 1;
    initialScore = 0.2f;
    prepare();
    CHECK(next() == 1.0f && metrics == 2 && finals == 2);
  } else {
    includeCaster = true;
    prepare();
    CHECK(!next() && rays == 2 && metrics == 1);
    includeCaster = false;
    includeAlly = true;
    actors[victim].wizard.health = 30;
    benefit = 20;
    prepare();
    CHECK(next() == 1.0f && rays == 2 && metrics == 2);
    includeAlly = false;
    prepCount = areaCount = filteredCount = 0;
    effectCount = 1;
    effectOnly = true;
    effects = {enemyEffect, ignoredEffect};
    benefit = 75;
    prepare();
    CHECK(task.scan.eligible && task.pendingEffects == effects);
    const auto savedAdvances = advances;
    time = 0;
    CHECK(!next() && task.pendingEffects.size() == 1 && advances == savedAdvances);
    time = 1;
    CHECK(next() == 0.75f && rays == 1 && steps == 1 && task.pendingEffects.empty() &&
          advances == savedAdvances && metrics == 3 && finals == 3);
    CHECK(!next() && advances == savedAdvances + 1);
  }

  CampaignSphereLifetimeServices lifetime;
  unsigned moved = 0;
  lifetime.snapshotOrder = [&](CampaignTaskId id) {
    CHECK(id == caster);
    return WizardPostMove{2,5,{-1,19,1}};
  };
  lifetime.moveToStand = [&](CampaignTaskId id, Cell cell) {
    CHECK(id == caster && cell == stand && !task.issued);
    actors[id].wizard.action = 2;
    actors[id].wizard.motionSpeed = 576;
    ++moved;
  };
  lifetime.actor = prep.common.actor;
  task.issued = true;
  CHECK(installCampaignFireLifetime(task, lifetime) == 76 && !task.issued && moved == 1);
  task.scan.wait = 20;
  CHECK(installCampaignFireLifetime(task, lifetime) == 80 && moved == 2);

  unsigned waits = 0, inventories = 0, allowed = 0, casts = 0, restores = 0;
  bool permit = false;
  CampaignAreaExecutionServices execution;
  execution.dimensions = s.dimensions;
  execution.manaCost = 2;
  execution.wait = [&](CampaignTaskId id, unsigned selectedSpell, unsigned count) {
    CHECK(id == caster && selectedSpell == spell && count == 1);
    return waits++ == 0 ? 2 : 0;
  };
  execution.mana = [&](CampaignTaskId id) { CHECK(id == caster); return mana; };
  execution.actor = prep.common.actor;
  execution.useMana = [&](CampaignTaskId id) { CHECK(id == caster); ++inventories; };
  execution.canCast = [&](CampaignTaskId id, unsigned selectedSpell, Cell start, Cell cell) {
    CHECK(id == caster && selectedSpell == spell && start == stand && cell == aim);
    ++allowed;
    return permit;
  };
  execution.terrainOffset = [&](Cell cell) { CHECK(cell == aim); return Cell{3,-2,5}; };
  execution.castAt = [&](CampaignTaskId id, unsigned selectedSpell, Cell cell) {
    CHECK((id == caster && selectedSpell == spell && cell == Cell{131,94,53} && !restores));
    ++casts;
  };
  execution.restoreOrder = [&](CampaignTaskId id, const WizardPostMove &order) {
    CHECK((id == caster && order.command == 2 && order.argument == 5 && order.destination == Cell{15,3,1} && casts));
    ++restores;
  };
  const auto execute = [&] { return executeCampaignFireTask(task, execution); };
  mana = 511;
  CHECK(execute() && !inventories && !casts);
  CHECK(execute() && inventories == 1 && !casts);
  mana = 512;
  CHECK(execute() && !allowed && !casts);
  actors[caster].wizard.position = stand;
  CHECK(execute() && !allowed && !casts);
  actors[caster].wizard.action = 0;
  CHECK(execute() && allowed == 1 && !casts);
  permit = true;
  CHECK(execute() && task.issued && allowed == 2 && casts == 1 && restores == 1);
  CHECK(execute() && waits == 6 && casts == 1 && restores == 1 && rayStarts > 4);
}
} // namespace

int main() {
  verify(CampaignFireSpell::fire, 29);
  verify(CampaignFireSpell::superFireball, 31);
  std::cout << "portable campaign fire-spells: " << checks << " checks\n";
}
