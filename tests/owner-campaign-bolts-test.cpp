#include "../reconstruction/creature-ai/owner_campaign_bolts.hpp"

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <vector>

using namespace mnm::reconstruction::combat;

namespace {
unsigned checks = 0;
#define CHECK(...) do { if (!(__VA_ARGS__)) { std::cerr << __LINE__ << ": " << #__VA_ARGS__ << '\n'; std::exit(1); } ++checks; } while (0)

void termsEqual(std::initializer_list<CampaignStatusFeature> actual,
                std::initializer_list<CampaignStatusFeature> expected) {
  CHECK(actual.size() == expected.size());
  auto entry = expected.begin();
  for (const auto &term : actual) {
    CHECK(term.id == entry->id && term.weight == entry->weight);
    ++entry;
  }
}

void verify(CampaignBoltSpell selected, unsigned kind) {
  using Source = CampaignWizardFeatureSource;
  const bool fireball = selected == CampaignBoltSpell::fireball;
  const auto spell = static_cast<unsigned>(selected);
  const Extent dimensions{16,16,5};
  const Cell origin{15,3,2}, stand{14,3,2};
  CampaignTaskSource source{11,1,false,false,1};
  CampaignBoltEvaluator task(selected);
  CampaignBoltActor actors[6]{};
  actors[1] = {{{-1,3,2}},4};
  actors[1].wizard.owner = 2;
  actors[1].wizard.health = 100;
  actors[2] = {{{0,3,2},{2,98,32}},4};
  actors[2].wizard.owner = 3;
  actors[2].wizard.kind = 25;
  actors[2].wizard.health = 100;
  actors[2].wizard.centerOffset = 5;
  actors[2].wizard.height = 8;
  actors[3] = {{{4,3,2}},4};
  actors[3].wizard.owner = 3;
  actors[3].wizard.kind = 5;
  actors[3].wizard.health = 40;
  actors[3].wizard.defended = true;
  actors[4] = {{{1,3,2}},4};
  actors[4].wizard.owner = 2;
  actors[4].wizard.kind = 5;
  actors[4].wizard.health = 10;
  actors[5] = {{{9,3,2}},4};
  actors[5].wizard.owner = 3;
  actors[5].wizard.kind = 24;
  actors[5].wizard.health = 10;
  actors[5].wizard.specialDefense = true;

  CampaignBoltPreparationServices p;
  p.range = 9;
  p.common.dimensions = dimensions;
  int wait = 7, targetCount = 0;
  unsigned nearby = 0, contextCalls = 0;
  p.common.availability = [&](CampaignTaskId id, unsigned wanted) {
    CHECK(id == 11 && wanted == spell);
    return wait;
  };
  p.common.actor = [&](CampaignTaskId id) { CHECK(id == 1); return actors[id].wizard; };
  p.nearbyOpponents = [&](unsigned owner, Cell center, unsigned range) {
    CHECK(owner == 2 && center == origin && range == 9);
    ++nearby;
    return 20u;
  };
  p.common.count = [&](CampaignTaskId list) { CHECK(list == 20); return targetCount; };
  p.common.begin = [](CampaignTaskId list) { CHECK(list == 20); return 0u; };
  p.common.opponentContext = [&](unsigned owner) { CHECK(owner == 2); ++contextCalls; return 21u; };
  p.common.opponentList = [&](CampaignTaskId context) {
    CHECK(context == 21 && contextCalls == 1);
    return 22u;
  };
  p.common.deadline = [&](int tick, unsigned wanted, CampaignTaskId id) {
    CHECK(tick == 8 && wanted == kind && id == 11);
    return 10;
  };
  source.summonRestricted = true;
  prepareCampaignBoltTask(task, source, 8, p);
  CHECK(!task.scan.eligible && nearby == 0);
  source.summonRestricted = false;
  wait = std::numeric_limits<int>::max();
  prepareCampaignBoltTask(task, source, 8, p);
  CHECK(!task.scan.eligible && nearby == 0);
  wait = 7;
  prepareCampaignBoltTask(task, source, 8, p);
  CHECK(!task.scan.eligible && nearby == 1 && contextCalls == 0);
  targetCount = 1;
  prepareCampaignBoltTask(task, source, 8, p);
  CHECK(task.scan.eligible && task.scan.wait == 7 && task.scan.deadline == 10 &&
        nearby == 2 && task.opponentContext == 21 && task.opponentList == 22);

  CampaignWizardBudget budget{10,0,5};
  CampaignBoltCandidateServices s;
  s.dimensions = dimensions;
  s.damage = 90;
  s.damageDecay = 30;
  s.manaCost = 4;
  s.defensePercent = 50;
  s.specialDefenseThreshold = 20;
  unsigned mana = 0x3ff, probes = 0, reads = 0, featureCalls = 0, finals = 0;
  int remaining = 0;
  CampaignTaskId last = 0;
  s.actor = [&](CampaignTaskId id) { CHECK(id > 0 && id <= 5); return actors[id]; };
  s.next = [&](CampaignTaskId list, CampaignTaskId &cursor) -> std::optional<CampaignTaskId> {
    CHECK(list == 20);
    ++reads;
    constexpr CampaignTaskId targets[]{2,5,3};
    return cursor < 3 ? std::optional<CampaignTaskId>(targets[cursor++]) : std::nullopt;
  };
  s.findStand = [&](CampaignTaskId id, unsigned wanted, Cell from, CampaignTaskId target,
                    CampaignWizardBudget &current, int &grant, bool &reset) -> std::optional<CampaignSphereStand> {
    CHECK(id == 1 && wanted == spell && from == origin && &current == &budget);
    const int initial = fireball ? 100 : 50;
    CHECK(probes == 1 ? grant == initial - 2 && !reset : grant == initial && reset);
    last = target;
    ++probes;
    grant -= 2;
    reset = false;
    if (fireball && target == 5)
      return std::nullopt;
    return CampaignSphereStand{stand,8,true};
  };
  s.remaining = [&](const CampaignWizardBudget &current) { CHECK(&current == &budget); return remaining; };
  s.mana = [&](CampaignTaskId caster) { CHECK(caster == 1); return mana; };
  s.nextBounceActor = [&](CampaignTaskId &cursor) -> std::optional<CampaignTaskId> {
    CHECK(!fireball);
    constexpr CampaignTaskId visible[]{1,3,4};
    return cursor < 3 ? std::optional<CampaignTaskId>(visible[cursor++]) : std::nullopt;
  };
  s.canBounce = [](CampaignTaskId from, CampaignTaskId) { return from == 2 || from == 4; };
  s.allied = [](unsigned caster, unsigned target) { CHECK(caster == 2); return target == caster; };
  s.chainTargetFeatureFlag = [&](CampaignTaskId caster, CampaignTaskId target) {
    CHECK(!fireball && caster == 1 && target == last);
    return false;
  };
  s.count = [&](CampaignTaskId list) { CHECK(list == 22); return last == 2 ? 1 : 0; };
  s.addMetric = [&](int feature, int amount, float weight, CampaignWizardScore &score) {
    CHECK(feature == 129 && weight == (fireball ? 2 : 5));
    CHECK(amount == (last == 2 ? (fireball ? 90 : 65) : (fireball ? 80 : 45)));
    const bool wizardChain = !fireball && last == 2;
    CHECK(score.input == (wizardChain ? mana >= 0x400 ? 2.0f : 1.0f : 0.0f));
    CHECK(std::abs(score.value - (wizardChain ? mana >= 0x400 ? 1.0f : 0.2f : 0.0f)) < 1e-6f);
    score.value += 0.125f;
  };
  s.features = [&](CampaignWizardFeatureSubject lhs, CampaignWizardFeatureSubject rhs,
                   std::initializer_list<CampaignStatusFeature> terms, CampaignWizardScore &score) {
    ++featureCalls;
    if (rhs.source == Source::target) {
      CHECK(lhs.source == Source::caster && lhs.id == 1 && rhs.id == last && rhs.flag == fireball);
      if (fireball)
        termsEqual(terms, {{-6,1},{-7,1},{64,1},{65,2},{70,1}});
      else
        termsEqual(terms, {{-123,1},{-6,1},{-7,1},{64,1},{65,1},{70,1}});
    } else {
      CHECK(rhs.source == Source::opponentContext && rhs.id == 21);
      if (lhs.source == Source::opponentList) {
        CHECK(lhs.id == 22 && last == 2);
        termsEqual(terms, {{-1,1},{-2,1},{-6,1},{-7,1},{59,1},{60,1},{64,1},{65,1}});
      } else {
        CHECK(lhs.source == Source::caster && lhs.id == 1);
        if (last == 2)
          termsEqual(terms, {{59,1},{60,1},{62,1},{63,1}});
        else
          termsEqual(terms, {{fireball ? -59 : 59,1},{60,1},{64,1},{65,1}});
      }
    }
    score.value += 0.0625f;
  };
  s.finalScore = [&](CampaignTaskId caster, unsigned wanted, unsigned slots, CampaignWizardScore score) {
    CHECK(caster == 1 && wanted == spell && slots == 1);
    const float value = last == 3 ? 0.25f : fireball ? 0.5f : mana >= 0x400 ? 1.3125f : 0.5125f;
    CHECK(std::abs(score.value - value) < 1e-6f);
    ++finals;
    return score.value;
  };
  CHECK(!nextCampaignBoltCandidate(task, 11, budget, s) && reads == 1 && probes == 0);
  CHECK(!nextCampaignBoltCandidate(task, 10, budget, s) && reads == 1 && probes == 1 && budget.count == 5);
  remaining = 1;
  CHECK(nextCampaignBoltCandidate(task, 10, budget, s) && finals == 1 && budget.count == (fireball ? 5 : 4));
  saveCampaignBoltWinner(task);
  CHECK(task.winner->target == 2 && task.winner->travel == 8 && task.winner->stand == stand);
  CHECK(nextCampaignBoltCandidate(task, 10, budget, s) && task.candidate->target == 3);
  CHECK(budget.count == (fireball ? 5 : 2) && probes == 4 &&
        featureCalls == (fireball ? 4u : 5u) && task.winner->target == 2);
  CHECK(!nextCampaignBoltCandidate(task, 10, budget, s));
  task.scan.cursor = 0;
  task.advance = true;
  mana = 0x400;
  CHECK(nextCampaignBoltCandidate(task, 10, budget, s) == (fireball ? 1.0f : 1.3125f));
  CHECK(finals == (fireball ? 2u : 3u) && task.winner->target == 2);
  mana = 0x3ff;

  CampaignBoltLifetimeServices lifetime;
  lifetime.damage = 90;
  lifetime.damageDecay = 30;
  lifetime.common.dimensions = dimensions;
  lifetime.common.speed = 4;
  lifetime.common.actor = [&](CampaignTaskId id) { return actors[id].wizard; };
  lifetime.common.snapshotOrder = [](CampaignTaskId id) {
    CHECK(id == 1);
    return WizardPostMove{2,5,{-1,19,2}};
  };
  unsigned moves = 0;
  lifetime.common.moveToStand = [&](CampaignTaskId id, Cell dest) {
    CHECK(id == 1 && dest == stand && !task.issued);
    ++moves;
    actors[1].wizard.action = 2;
    actors[1].wizard.motionSpeed = 576;
  };
  lifetime.common.fineDistanceSquared = [&](Cell from, Cell aim) {
    CHECK(fireball && from == (Cell{464,112,32}) && aim == (Cell{7,103,40}));
    return 1600;
  };
  task.issued = true;
  CHECK(installCampaignBoltLifetime(task, lifetime) == (fireball ? 26 : 31) && moves == 1);
  task.scan.wait = 20;
  CHECK(installCampaignBoltLifetime(task, lifetime) == (fireball ? 30 : 35) && moves == 2);

  CampaignElevationExecutionServices e;
  e.dimensions = dimensions;
  e.manaCost = 4;
  e.actor = lifetime.common.actor;
  unsigned uses = 0, waits = 0, allowed = 0, casts = 0, restores = 0;
  e.wait = [&](CampaignTaskId caster, unsigned wanted, unsigned slots) {
    CHECK(caster == 1 && wanted == spell && slots == 1);
    return waits++ == 0 ? 2 : 0;
  };
  e.mana = s.mana;
  e.useMana = [&](CampaignTaskId caster) { CHECK(caster == 1); ++uses; };
  e.canCast = [&](CampaignTaskId caster, unsigned wanted, Cell from, CampaignTaskId target) {
    CHECK(caster == 1 && wanted == spell && from == stand && target == 2);
    return ++allowed == 2;
  };
  e.cast = [&](CampaignTaskId caster, unsigned wanted, CampaignTaskId target) {
    CHECK(caster == 1 && wanted == spell && target == 2 && !task.issued && restores == 1);
    ++casts;
  };
  e.restoreOrder = [&](CampaignTaskId caster, const WizardPostMove &order) {
    CHECK(caster == 1 && order.command == 2 && order.argument == 5 && order.destination == (Cell{15,3,2}));
    ++restores;
  };
  actors[2].wizard.health = 0;
  CHECK(!executeCampaignBoltTask(task, e) && restores == 1 && waits == 0);
  actors[2].wizard.health = 100;
  CHECK(executeCampaignBoltTask(task, e) && uses == 0);
  CHECK(executeCampaignBoltTask(task, e) && uses == 1);
  mana = 0x400;
  CHECK(executeCampaignBoltTask(task, e) && allowed == 0);
  actors[1].wizard.position = stand;
  CHECK(executeCampaignBoltTask(task, e) && allowed == 0);
  actors[1].wizard.action = 0;
  CHECK(executeCampaignBoltTask(task, e) && allowed == 1 && casts == 0);
  CHECK(executeCampaignBoltTask(task, e) && allowed == 2 && casts == 1 && task.issued);
  actors[2].wizard.health = 0;
  CHECK(executeCampaignBoltTask(task, e) != fireball && restores == (fireball ? 3u : 2u) && waits == 6);
}
} // namespace

int main() {
  verify(CampaignBoltSpell::fireball, 36);
  verify(CampaignBoltSpell::chainLightning, 49);
  std::cout << "portable campaign bolts: " << checks << " checks\n";
}
