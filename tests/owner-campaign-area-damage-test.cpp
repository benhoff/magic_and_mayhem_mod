#include "../reconstruction/creature-ai/owner_campaign_area_damage.hpp"

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>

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

void verify(CampaignAreaDamageSpell selected, unsigned kind) {
  using Source = CampaignWizardFeatureSource;
  const bool ground = selected == CampaignAreaDamageSpell::pestilence;
  const auto spell = static_cast<unsigned>(selected);
  const Extent dimensions{16,16,5};
  const Cell from{15,3,2}, stand{14,3,2}, far{7,10,3}, near{0,3,2}, overlap{0,12,3},
             main{4,3,3}, refused{5,4,3}, empty{5,5,3}, second{5,3,3};
  CampaignAreaDamageEvaluator task(selected);
  CampaignTaskSource source{11,1,false,false,1};
  CampaignWizardActor caster;
  caster.position = {-1,3,2};
  caster.owner = 2;

  int wait = 7, observations = 0;
  unsigned listCalls = 0, sites = 0, contexts = 0;
  bool home = false;
  CampaignAreaDamagePreparationServices p;
  p.castRange = 8;
  p.common.dimensions = dimensions;
  p.common.availability = [&](CampaignTaskId id, unsigned wanted) {
    CHECK(id == 11 && wanted == spell);
    return wait;
  };
  p.common.actor = [&](CampaignTaskId id) { CHECK(id == 1); return caster; };
  p.regionalObservations = [&](unsigned owner, int tick) {
    CHECK(ground && owner == 2 && tick == 8);
    ++listCalls;
    return 20u;
  };
  p.startSiteOwners = [&](unsigned owner) {
    CHECK(ground && owner == 2 && observations == 1 && contexts == 0);
    ++sites;
    return std::vector<unsigned>{1,3,home ? 2u : 4u};
  };
  p.nearbyOpponents = [&](unsigned owner, Cell position, unsigned range) {
    CHECK(!ground && owner == 2 && position == from && range == 8);
    ++listCalls;
    return 20u;
  };
  p.common.count = [&](CampaignTaskId list) { CHECK(list == 20); return observations; };
  p.common.begin = [](CampaignTaskId list) { CHECK(list == 20); return 0u; };
  p.common.opponentContext = [&](unsigned owner) { CHECK(owner == 2); ++contexts; return 21u; };
  p.common.opponentList = [&](CampaignTaskId context) {
    CHECK(!ground && context == 21 && contexts == 1);
    return 22u;
  };
  p.common.deadline = [&](int tick, unsigned wanted, CampaignTaskId id) {
    CHECK(tick == 8 && wanted == kind && id == 11);
    return 10;
  };
  source.summonRestricted = true;
  prepareCampaignAreaDamageTask(task, source, 8, p);
  CHECK(!task.scan.eligible && !listCalls);
  source.summonRestricted = false;
  wait = std::numeric_limits<int>::max();
  prepareCampaignAreaDamageTask(task, source, 8, p);
  CHECK(!task.scan.eligible && !listCalls);
  wait = 7;
  prepareCampaignAreaDamageTask(task, source, 8, p);
  CHECK(!task.scan.eligible && listCalls == 1 && !sites);
  observations = 1;
  if (ground) {
    prepareCampaignAreaDamageTask(task, source, 8, p);
    CHECK(!task.scan.eligible && listCalls == 2 && sites == 1 && !contexts);
  }
  home = true;
  prepareCampaignAreaDamageTask(task, source, 8, p);
  CHECK(task.scan.eligible && task.scan.wait == 7 && task.scan.deadline == 10 && contexts == 1);
  CHECK(listCalls == (ground ? 3u : 2u) && sites == (ground ? 2u : 0u) &&
        task.opponentContext == 21 && task.opponentList == (ground ? 0u : 22u));

  CampaignAreaDamageCandidateServices s;
  s.dimensions = dimensions;
  s.castRange = 8;
  s.radius = 1;
  s.power = 31;
  s.lowManaThreshold = 8;
  CampaignWizardBudget budget{10,0,5};
  s.actor = [&](CampaignTaskId id) {
    if (id == 1)
      return CampaignAreaDamageActor{caster};
    CHECK(!ground && id >= 10 && id <= 17);
    CampaignAreaDamageActor actor;
    if (id <= 14) {
      const Cell cells[] = {near,far,main,empty,second};
      actor.wizard.position = cells[id - 10];
    }
    actor.wizard.kind = id == 10 || id == 15 ? 25 : 6;
    if (id == 16) {
      actor.wizard.health = 101;
      actor.resistance = 16;
    } else if (id == 17) {
      actor.wizard.health = 20;
      actor.resistance = 31;
    }
    return actor;
  };
  unsigned reads = 0, placements = 0, searches = 0, areaCalls = 0, ownedCalls = 0, finals = 0, metrics = 0;
  int remaining = 0;
  Cell current{};
  s.nextRegion = [&](CampaignTaskId list, CampaignTaskId &cursor) -> std::optional<Cell> {
    CHECK(ground && list == 20);
    ++reads;
    const Cell cells[] = {far,near,overlap,main,refused,empty,second};
    return cursor < 7 ? std::optional<Cell>(cells[cursor++]) : std::nullopt;
  };
  s.nextActor = [&](CampaignTaskId list, CampaignTaskId &cursor) -> std::optional<CampaignTaskId> {
    CHECK(!ground && (list == 20 || list == 30));
    if (list == 20) {
      ++reads;
      return cursor < 5 ? std::optional<CampaignTaskId>(10u + cursor++) : std::nullopt;
    }
    const unsigned limit = current == empty ? 1 : 3;
    return cursor < limit ? std::optional<CampaignTaskId>(15u + cursor++) : std::nullopt;
  };
  s.activePestilence = [&] { CHECK(ground); return std::vector<Cell>{{0,14,3}}; };
  s.placePestilence = [&](CampaignTaskId id, Cell aim) -> std::optional<Cell> {
    CHECK(ground && id == 1 && (aim == main || aim == refused || aim == empty || aim == second));
    ++placements;
    return aim == refused ? std::nullopt : std::optional<Cell>(aim);
  };
  s.findStand = [&](CampaignTaskId id, unsigned wanted, Cell start, CampaignAreaDamageTarget target,
                    CampaignWizardBudget &visit, int &grant, bool &reset) -> std::optional<CampaignSphereStand> {
    CHECK(id == 1 && wanted == spell && start == from && &visit == &budget);
    if (ground)
      current = std::get<Cell>(target);
    else {
      const auto actor = std::get<CampaignTaskId>(target);
      CHECK(actor >= 12 && actor <= 14);
      current = s.actor(actor).wizard.position;
    }
    const int initial = ground ? 100 : 50;
    CHECK(searches == 1 ? grant == initial - 2 && !reset : grant == initial && reset);
    ++searches;
    grant -= 2;
    reset = false;
    return CampaignSphereStand{stand,8};
  };
  s.remaining = [&](const CampaignWizardBudget &visit) { CHECK(&visit == &budget); return remaining; };
  s.affectedOpponents = [&](unsigned owner, unsigned wanted, Cell center, unsigned radius) {
    CHECK(owner == 2 && wanted == spell && center == current && radius == 1);
    ++areaCalls;
    return 30u;
  };
  s.affectedOwnedActors = [&](unsigned owner, Cell center, unsigned radius) {
    CHECK(ground && owner == 2 && center == current && !(center == empty) && radius == 1);
    ++ownedCalls;
    return 31u;
  };
  s.count = [&](CampaignTaskId list) {
    CHECK(list == 30 || (ground ? list == 31 : list == 22));
    if (list == 30)
      return ground && current == empty ? 0 : 1;
    return current == main ? 1 : 0;
  };
  s.begin = [&](CampaignTaskId list) { CHECK(!ground && list == 30); return 0u; };
  s.mana = [](CampaignTaskId id) { CHECK(id == 1); return 0x5ffu; };
  s.knownSpells = [&](CampaignTaskId id) {
    CHECK(ground && id == 1);
    return std::vector<unsigned>{55,current == main ? 41u : 40u};
  };
  s.addMetric = [&](int feature, int value, float weight, CampaignWizardScore &score) {
    if (ground)
      CHECK(feature == 125 && value == 5 && weight == 0.5f && score.input == 4);
    else
      CHECK(feature == 129 && value == 75 && weight == 5 && score.input == 0);
    score.value += 0.125f;
    ++metrics;
  };
  s.features = [&](CampaignWizardFeatureSubject lhs, CampaignWizardFeatureSubject rhs,
                   std::initializer_list<CampaignStatusFeature> terms, CampaignWizardScore &score) {
    if (ground) {
      CHECK(rhs.source == Source::opponentList && rhs.id == 30);
      if (current == main) {
        CHECK(lhs.source == Source::alliedList && lhs.id == 31);
        termsEqual(terms, {{-1,6},{-2,2},{-6,2},{-7,2},{-13,2},{-12,4},{59,4},{60,1},{64,1},{65,1},{71,1},{70,6}});
      } else {
        CHECK(lhs.source == Source::caster && lhs.id == 1);
        termsEqual(terms, {{59,4},{60,1},{62,1},{63,1},{70,6},{71,1}});
      }
      score.input = 4;
    } else if (rhs.id == 30) {
      CHECK(lhs.source == Source::caster && lhs.id == 1 && rhs.source == Source::opponentList);
      termsEqual(terms, {{-6,0.5f},{-7,0.5f},{64,0.5f},{65,0.5f},{60,1},{-66,1},{59,5},{70,3}});
    } else {
      CHECK(rhs.source == Source::opponentContext && rhs.id == 21);
      if (current == main) {
        CHECK(lhs.source == Source::opponentList && lhs.id == 22);
        termsEqual(terms, {{-1,0.5f},{-2,0.5f},{-6,0.5f},{-7,0.5f},{59,0.5f},{60,0.5f},{64,0.5f},{65,0.5f}});
      } else {
        CHECK(lhs.source == Source::caster && lhs.id == 1);
        termsEqual(terms, {{59,0.5f},{60,0.5f},{64,0.5f},{65,0.5f}});
      }
    }
    score.value += 0.0625f;
  };
  s.finalScore = [&](CampaignTaskId id, unsigned wanted, unsigned slots, CampaignWizardScore score) {
    CHECK(id == 1 && wanted == spell && slots == 1 && budget.count == 5);
    CHECK(std::abs(score.value - (ground ? current == main ? 0.2875f : 0.1875f : 0.25f)) < 1e-6f);
    ++finals;
    return score.value;
  };
  CHECK(!nextCampaignAreaDamageCandidate(task, 11, budget, s) && reads == 1 && searches == 0);
  CHECK(!nextCampaignAreaDamageCandidate(task, 10, budget, s) && searches == 1 &&
        reads == (ground ? 4u : 3u) && !areaCalls);
  CHECK(!task.resetStandSearch && task.standGrant == (ground ? 98 : 48));
  remaining = 1;
  CHECK(nextCampaignAreaDamageCandidate(task, 10, budget, s) && finals == 1 && searches == 2);
  saveCampaignAreaDamageWinner(task);
  const auto target = ground ? CampaignAreaDamageTarget{main} : CampaignAreaDamageTarget{CampaignTaskId{12}};
  CHECK(task.winner && task.winner->target == target && task.winner->stand == stand && task.winner->travel == 8);
  CHECK(nextCampaignAreaDamageCandidate(task, 10, budget, s) && finals == 2 && searches == 4 && current == second);
  CHECK(!nextCampaignAreaDamageCandidate(task, 10, budget, s));
  CHECK(areaCalls == 3 && ownedCalls == (ground ? 2u : 0u) && placements == (ground ? 5u : 0u) && metrics == 2);

  CampaignSphereLifetimeServices lifetime;
  lifetime.snapshotOrder = [](CampaignTaskId id) {
    CHECK(id == 1);
    return WizardPostMove{2,5,{-1,19,1}};
  };
  unsigned moves = 0;
  lifetime.moveToStand = [&](CampaignTaskId id, Cell dest) {
    CHECK(id == 1 && dest == stand && !task.issued);
    caster.action = 2;
    caster.motionSpeed = 576;
    ++moves;
  };
  lifetime.actor = p.common.actor;
  task.issued = true;
  CHECK(installCampaignAreaDamageLifetime(task, lifetime) == (ground ? 66 : 46) && moves == 1);
  task.scan.wait = 20;
  CHECK(installCampaignAreaDamageLifetime(task, lifetime) == (ground ? 70 : 50) && moves == 2);
  CampaignAreaDamageExecutionServices e;
  e.common.dimensions = dimensions;
  e.common.manaCost = 2;
  e.common.actor = p.common.actor;
  unsigned uses = 0, allows = 0, casts = 0, restores = 0, waits = 0, mana = 511;
  e.common.wait = [&](CampaignTaskId id, unsigned wanted, unsigned slots) {
    CHECK(id == 1 && wanted == spell && slots == 1);
    return waits++ == 0 ? 2 : 0;
  };
  e.common.mana = [&](CampaignTaskId id) { CHECK(id == 1); return mana; };
  e.common.useMana = [&](CampaignTaskId id) { CHECK(id == 1); ++uses; };
  e.common.canCast = [&](CampaignTaskId id, unsigned wanted, Cell start, Cell dest) {
    CHECK(ground && id == 1 && wanted == spell && start == stand && dest == main);
    return ++allows == 2;
  };
  e.canCastTarget = [&](CampaignTaskId id, unsigned wanted, Cell start, CampaignTaskId dest) {
    CHECK(!ground && id == 1 && wanted == spell && start == stand && dest == 12);
    return ++allows == 2;
  };
  e.common.terrainOffset = [&](Cell aim) { CHECK(ground && aim == main); return Cell{3,-2,5}; };
  e.common.castAt = [&](CampaignTaskId id, unsigned wanted, Cell dest) {
    CHECK(ground && id == 1 && wanted == spell && dest == (Cell{131,94,53}) && !task.issued && !restores);
    ++casts;
  };
  e.castTarget = [&](CampaignTaskId id, unsigned wanted, CampaignTaskId dest) {
    CHECK(!ground && id == 1 && wanted == spell && dest == 12 && !task.issued && !restores);
    ++casts;
  };
  e.common.restoreOrder = [&](CampaignTaskId id, const WizardPostMove &order) {
    CHECK(id == 1 && order.command == 2 && order.argument == 5 && order.destination == (Cell{15,3,1}));
    CHECK(casts == 1 && !task.issued);
    ++restores;
  };
  CHECK(executeCampaignAreaDamageTask(task, e) && !uses);
  CHECK(executeCampaignAreaDamageTask(task, e) && uses == 1);
  mana = 512;
  CHECK(executeCampaignAreaDamageTask(task, e) && !allows);
  caster.position = stand;
  CHECK(executeCampaignAreaDamageTask(task, e) && !allows);
  caster.action = 0;
  CHECK(executeCampaignAreaDamageTask(task, e) && allows == 1 && !casts);
  CHECK(executeCampaignAreaDamageTask(task, e) && allows == 2 && casts == 1 && restores == 1 && task.issued);
  CHECK(executeCampaignAreaDamageTask(task, e) && waits == 6 && casts == 1);
}
} // namespace

int main() {
  verify(CampaignAreaDamageSpell::pestilence, 32);
  verify(CampaignAreaDamageSpell::judgement, 46);
  std::cout << "portable campaign area-damage: " << checks << " checks\n";
}
