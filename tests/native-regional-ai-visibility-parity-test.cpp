#include "../apps/command-session/native_owner_visibility.hpp"
#include "../apps/command-session/native_regional_danger.hpp"
#include "../apps/command-session/native_regional_graph.hpp"
#include "../apps/command-session/native_wizard_state.hpp"
#include "../apps/native-encounter/encounter.hpp"
#include "../reconstruction/creature-ai/regional_startup_graph.hpp"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace mnm;
namespace cs = mnm::command_session;
namespace m = mnm::reconstruction::combat;

void require(bool cond, const char *msg) {
  if (!cond)
    throw std::runtime_error(msg);
}

encounter::Profile makeProfile(
    const std::filesystem::path &install,
    std::vector<unsigned> roster,
    std::vector<encounter::SkirmishUnitSpec> guards,
    std::vector<unsigned> extraSpells = {}) {
  encounter::RealmBattleRequest req;
  req.realm = "Celtic/Plains";
  req.section = "CPsec01";
  req.summonRoster = std::move(roster);
  req.initialGuards = std::move(guards);
  req.poolCapacity = 8;
  req.startingMana = 400;
  req.humanPlayer = true;
  req.powerPointsOnly = true;
  req.enableFullSpellbook = true;
  req.enableStrategicAI = true;
  req.extraSpells = std::move(extraSpells);
  auto prof = encounter::decodeInputs(encounter::loadRealmBattleInputs(install, req));
  if (prof.initial.native.wizards) {
    prof.initial.native.wizards->admission.resource[1] = 0u;
    prof.initial.native.wizards->economy.manaGenerationPercent = 0;
    prof.initial.native.wizards->economy.manaRecovery = 0;
  }
  prof.pe32ManaSystemRules.manaGeneration = 0;
  prof.pe32ManaSystemRules.manaRecovery = 0;
  return prof;
}

void placeActor(cs::Continuation &c, const encounter::Profile &prof,
                unsigned slot, m::Cell dest) {
  cs::NativeCreatureGeometry geom(c, prof.native);
  auto &a = c.world.creatures.at(slot);
  if (a.ai.active)
    geom.reserve(a, a.ai.position, false);
  const auto d = c.world.dimensions;
  dest.x = std::clamp(dest.x, 1, d.x - 2);
  dest.y = std::clamp(dest.y, 1, d.y - 2);
  dest.z = std::clamp(dest.z, 1, d.z - 2);
  a.ai.position = dest;
  a.finePosition = {dest.x * 32, dest.y * 32, dest.z * 16};
  if (a.ai.active)
    geom.reserve(a, a.ai.position, true);
}

// 1. GAP-512B-20 (0x00523470 StrategicCreatureWork) + GAP-512B-57 (0x00523860 blockedColumns).
void testStrategicCreatureWorkAndRoamColumns(const std::filesystem::path &install) {
  auto prof = makeProfile(install, {1, 5, 18}, {{1, 0}, {1, 1}, {18, 1}});
  auto live = encounter::createLive(prof, 4101);
  live.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &commands) {
    auto fx = encounter::consequences(prof)(c);
    fx.bindCommands(commands);

    auto &ally = c.world.creatures.at(2);  // Brownie (owner 0)
    auto &enemy = c.world.creatures.at(3); // Brownie (owner 1)
    auto &flyer = c.world.creatures.at(4); // Dragon (owner 1)
    auto &exec = c.execution.at(2);

    const auto p0 = ally.ai.position;
    placeActor(c, prof, 3, {p0.x + 2, p0.y, p0.z});
    enemy.ai.visible[0] = 30u;
    flyer.ai.visible[0] = 0u;

    // (a) strategyGuard (+0x8e5) suppresses strategic target acquisition.
    ally.ai.behavior = 1u;
    ally.ai.target = -1;
    ally.ai.enemyRadius[enemy.ai.type] = 8;
    exec.fearBias = 0;
    exec.strategyGuard = 1u;
    fx.ownerWork(ally);
    require(ally.ai.behavior == 1u && ally.ai.target == -1,
            "GAP-512B-20 (0x00523484): strategyGuard must suppress strategicCreatureWork");

    // (b) radius <= 0 triggers flee/evade: disengages action 10, sets range=(5-radius)*2,
    //     target = enemy, substate = 2, behavior = 11 (which immediately begins flee motion
    //     via retreatLocal or stays in action 15).
    exec.strategyGuard = 0u;
    ally.ai.enemyRadius[enemy.ai.type] = -4;
    ally.ai.engaged = 1u;
    ally.ai.action = 10u;
    ally.ai.target = int(enemy.ai.slot);
    enemy.ai.incoming = 2u;
    fx.ownerWork(ally);
    require(ally.ai.engaged == 0u && enemy.ai.incoming == 1u &&
                ally.range == 18 && ally.ai.target == int(enemy.ai.slot) &&
                ally.substate == 2u && ally.ai.behavior == 11u &&
                (ally.ai.action == 15u || ally.ai.motion != 0u),
            "GAP-512B-20 (0x0052363b/0x00523665): radius <= 0 must disengage and enter flee substate 2");

    // (c) targetAdmitted (0x005235ff): ground melee rejects unreachable high-altitude flier
    //     and instead acquires reachable ground enemy further away.
    ally.ai.behavior = 1u;
    ally.ai.motion = 0u;
    ally.ai.target = -1;
    ally.substate = 0u;
    ally.ai.ranged = 0u;
    ally.ai.flying = 0u;
    ally.flag104 = 0u;
    flyer.ai.visible[0] = 30u;
    ally.ai.enemyRadius[flyer.ai.type] = 10;
    ally.ai.enemyRadius[enemy.ai.type] = 10;
    placeActor(c, prof, 4, {p0.x + 1, p0.y, std::min(c.world.dimensions.z - 2, p0.z + 6)});
    flyer.ai.flying = 1u;
    placeActor(c, prof, 3, {p0.x + 3, p0.y, p0.z});
    enemy.region = ally.region;
    fx.ownerWork(ally);
    require(ally.ai.target == int(enemy.ai.slot),
            "GAP-512B-20 (0x005235ff): ground melee must reject high-altitude flier and acquire reachable enemy");

    // (d) GAP-512B-57 (0x005239d5): blockedColumns populated from strategic.powerPoints
    //     excludes matching region columns during chooseRoamRegion.
    require(c.native.regions.size() > 2u, "expected multi-region graph for roam test");
    enemy.ai.visible[0] = 0u;
    flyer.ai.visible[0] = 0u;
    ally.ai.behavior = 1u;
    ally.ai.motion = 0u;
    ally.ai.target = -1;
    exec.roamHome = ally.ai.position;
    exec.roamRange = 40;
    exec.roamAnnulus = 1;
    exec.roamKind = 0;
    exec.roamInterval = 90;
    exec.roamCooldown = 0;
    // Block every region except one legal candidate to verify blockedColumns filtering.
    cs::NativeCreatureGeometry geom(c, prof.native);
    int allowedIdx = -1;
    for (int i = 0; i < int(c.native.regions.size()); ++i) {
      if (i == ally.region)
        continue;
      const auto pos = c.native.regions[unsigned(i)].position;
      if (geom.legal(ally, pos) &&
          m::creatureDistance(exec.roamHome, pos, c.world.dimensions) <= exec.roamRange * 2) {
        allowedIdx = i;
        break;
      }
    }
    require(allowedIdx >= 0, "expected at least one legal roam region");
    auto &pops = c.native.wizards->strategic.powerPoints;
    const auto savedPops = pops;
    pops.clear();
    for (int i = 0; i < int(c.native.regions.size()); ++i) {
      if (i != allowedIdx)
        pops.push_back(c.native.regions[unsigned(i)].position);
    }
    fx.ownerWork(ally);
    // If allowedIdx was reachable, move destination must never be any blocked column.
    if (ally.ai.behavior != 1u || !(ally.destination == ally.ai.position)) {
      for (const auto &bc : pops) {
        require(!(ally.destination.x == bc.x && ally.destination.y == bc.y &&
                  std::abs(ally.destination.z - bc.z) <= 1),
                "GAP-512B-57 (0x005239d5): chooseRoamRegion selected a blocked PoP column");
      }
    }
    pops = savedPops;
  });
}

// 2. GAP-512B-24 (Regional Danger: hazards, effects, wizard resource, regionalRiskPowers)
//    + GAP-512B-49 (0x0053f710 FinalizeStartupGraph class_94==0x10 & PoP region-ID binding).
void testRegionalDangerAndStartupGraphFinalization(const std::filesystem::path &install) {
  // (a) GAP-512B-49: exact 0x0053f7b3 class94==0x10 Z-offset helper.
  const m::Cell base{5, 6, 7};
  require(m::adjustStartupPowerPointCell(base, 0x10u, 20) == (m::Cell{5, 6, 8}),
          "GAP-512B-49 (0x0053f7b3): class_94 == 0x10 must step Z by +1");
  require(m::adjustStartupPowerPointCell(base, 0x00u, 20) == base,
          "GAP-512B-49 (0x0053f7b3): class_94 != 0x10 must preserve Z");

  auto prof = makeProfile(install, {1, 5}, {{1, 0}, {5, 1}}, {34, 65, 69, 70, 75, 88, 91, 92});
  require(prof.initial.native.wizards.has_value(), "expected wizards state");
  require(!prof.initial.native.wizards->strategic.powerPoints.empty(),
          "expected Places of Power in realm battle");
  require(prof.initial.native.wizards->strategic.powerPointRegions.size() ==
              prof.initial.native.wizards->strategic.powerPoints.size(),
          "GAP-512B-49 (0x0053f8be): enableRegionalNavigation must bind PoP region IDs");
  for (int rid : prof.initial.native.wizards->strategic.powerPointRegions) {
    require(rid >= 0 && unsigned(rid) < prof.initial.native.regions.size(),
            "GAP-512B-49 (0x0053f8be): bound PoP region ID out of range");
  }
  require(!m::navigationMaintenancePending(prof.initial.native.regionalMaintenance->state),
          "GAP-512B-49 (0x0053f961): startup finalization must drain maintenance");

  // (b) GAP-512B-49 capacity-full skip (0x0053f7ee) does not throw and still binds regions.
  {
    auto copy = prof.initial;
    const unsigned fullCap = unsigned(copy.native.regions.size());
    const auto bound = cs::finalizeNativeRegionalGraph(
        copy, prof.native, copy.native.wizards->strategic.powerPoints, fullCap);
    require(copy.native.regions.size() == fullCap &&
                bound.size() == copy.native.wizards->strategic.powerPoints.size(),
            "GAP-512B-49 (0x0053f7ee): full capacity must skip node append and still bind PoP regions");
  }

  // (c) GAP-512B-24: regionalRiskPowers, wizard mana resource sync, active effects, and hazards.
  auto live = encounter::createLive(prof, 4102);
  require(live.continuation().native.regionalRiskPowers[0] > 0u &&
              live.continuation().native.regionalRiskPowers[1] > 0u,
          "GAP-512B-24 (0x0053a522): regionalRiskPowers must populate from SPELL_91/92 SpellStrength");
  const m::Cell regPos = live.continuation().native.regions.at(0).position;
  live.mutate([&](cs::Continuation &c) {
    c.native.wizards->admission.resource[0] = 250u * 256u;
    auto &efs = c.native.wizards->effects;
    for (auto &ef : efs) {
      ef.active = false;
      ef.extended.reset();
    }
    if (efs.size() < 8u)
      efs.resize(8u);
    auto makeZone = [&](std::size_t idx, unsigned spell, unsigned owner, int dmg, unsigned rad,
                        cs::NativeExtendedEffectKind kind =
                            cs::NativeExtendedEffectKind::persistentZone) {
      cs::NativeWizardEffect ef;
      ef.active = true;
      ef.generation = unsigned(idx + 1u);
      ef.spell = spell;
      cs::NativeExtendedEffect ex;
      ex.kind = kind;
      ex.owner = owner;
      ex.source = owner;
      ex.aim = regPos;
      ex.origin = regPos;
      ex.damage = dmg;
      ex.radius = rad;
      ex.remainingTicks = 200u;
      ex.pulseInterval = 200u;
      ex.pulseCounter = 200u;
      ef.extended = ex;
      efs[idx] = ef;
    };
    makeZone(0, 65u, 0u, 10, 6u);  // 0x41 Pestilence (hostile to AI 1) -> danger[1][2] +10
    makeZone(1, 69u, 1u, 0, 8u);   // 0x45 Totem of Life (allied to AI 1) -> deduction[1][3] +30
    makeZone(2, 70u, 0u, 0, 8u);   // 0x46 Guardian (hostile to AI 1) -> danger[1][4] +20
    makeZone(3, 91u, 0u, 0, 8u);   // 0x5b Totem of Fear (hostile to AI 1) -> danger[1][5] +5
    makeZone(4, 92u, 0u, 0, 8u);   // 0x5c Lorelei (hostile to AI 1) -> danger[1][6] +20
    makeZone(5, 75u, 1u, 0, 6u);   // Tornado hazard -> dangerBase +10
    makeZone(6, 34u, 1u, 80, 6u,
             cs::NativeExtendedEffectKind::bombardment); // Meteor Shower controller -> dangerBase +8
    makeZone(7, 34u, 1u, 80, 6u,
             cs::NativeExtendedEffectKind::persistentZone); // Meteor explosion ET 36 -> must NOT register as hazard
  });

  // Step enough ticks for the round-robin danger & deduction producers to publish all owners + base.
  for (int t = 0; t < 48; ++t)
    live.step();
  const auto &c = live.continuation();
  require(c.native.regionalDanger.has_value(), "expected regionalDanger");
  const auto &in = c.native.regionalDanger->inputs;
  require(!in.enabled.at(0) && in.enabled.at(1),
          "Chaos.exe 0x0041a1d4/0x0041d2fb: human owner 0 must skip regional danger while AI owner 1 runs it");
  require(in.actors.at(0).resource == 250u * 256u,
          "GAP-512B-24 (0x00529fd9): observe() must sync actor.resource from wizard mana");
  require(in.effects.size() == 5u && in.hazards.size() == 2u,
          "GAP-512B-24 (0x0041f6a0/0x00420e20): observe() must populate active effects and hazards");
  const auto &r0 = c.native.regions.at(0);
  require(r0.dangerBase >= 18u,
          "GAP-512B-24 (0x00420e20): hazards must accumulate into region.dangerBase");
  for (unsigned ch = 0; ch < 7u; ++ch) {
    require(r0.danger[0][ch] == 0u && r0.deductedDanger[0][ch] == 0u,
            "Chaos.exe 0x0041a1d4/0x0041d2fb: human owner 0 must have zero danger/deduction");
  }
  require(r0.danger[1][2] >= 10u && r0.danger[1][4] >= 20u &&
              r0.danger[1][5] >= 5u && r0.danger[1][6] >= 20u,
          "GAP-512B-24 (0x0041f6a0): hostile spell effects must populate danger[aiOwner][2,4,5,6]");
  require(r0.deductedDanger[1][3] >= 30u,
          "GAP-512B-24 (0x004202e0): allied spell 0x45 must populate deductedDanger[aiOwner][3]");
}

// 3. GAP-512B-22 (0x00522ad0 PeriodicTerrain cloud query) + GAP-512B-44 (0x005244f0 live Valuation).
void testPeriodicTerrainAndLiveValuation(const std::filesystem::path &install) {
  auto prof = makeProfile(install, {1, 5}, {{1, 0}, {5, 1}}, {77});
  // Ensure low intelligence & periodicResistance on Brownie (1) for deterministic cloud trigger
  // (exact 0x00522d4c divides by CreatureDef.Intelligence +0x14, falling back to periodicResistance).
  prof.native.types[1].intelligence = 0u;
  prof.native.types[1].periodicResistance = 0u;
  cs::prepareNativeContinuation(prof.initial, prof.native);
  auto live = encounter::createLive(prof, 4103);

  // (a) GAP-512B-44: live schedule.valuation populates combatValue[0,2,5] with undead /3
  //     and Lord statusBonus (+50%).
  int baseVal0 = 0;
  live.mutate([&](cs::Continuation &c) {
    c.execution.at(2).dirtyValue = 1u;
    c.execution.at(2).bonusMode124 = 0u;
    c.execution.at(2).combatValue = {};
  });
  for (int t = 0; t < 25; ++t)
    live.step();
  {
    const auto &cv = live.continuation().execution.at(2).combatValue;
    require(cv[0] > 0 && cv[2] > 0 && cv[5] > 0,
            "GAP-512B-44 (0x005244f0): live schedule.valuation must compute non-zero combatValue[0,2,5]");
    baseVal0 = cv[0];
  }
  live.mutate([&](cs::Continuation &c) {
    c.execution.at(2).dirtyValue = 1u;
    c.execution.at(2).bonusMode124 = 1u; // Lord +50% (0x005e1910)
  });
  for (int t = 0; t < 25; ++t)
    live.step();
  require(live.continuation().execution.at(2).combatValue[0] > baseVal0,
          "GAP-512B-44 (0x005245a8): Lord statusBonus (+50%) must raise live combatValue[0]");

  // (b) GAP-512B-22: active Magic Mist (SPELL_77) triggers PeriodicTerrain relocation
  //     via 0x00534490 cloud query, and removing the Mist clears terrainRelocation.
  const auto bPos = live.continuation().world.creatures.at(2).ai.position;
  live.mutate([&](cs::Continuation &c) {
    auto &b = c.world.creatures.at(2);
    b.ai.behavior = 1u;
    b.blockDE3 = 0u;
    c.execution.at(2).terrainRelocation = 0u;
    auto &efs = c.native.wizards->effects;
    if (efs.empty())
      efs.resize(1u);
    cs::NativeWizardEffect mist;
    mist.active = true;
    mist.generation = 99u;
    mist.spell = 77u;
    cs::NativeExtendedEffect ex;
    ex.kind = cs::NativeExtendedEffectKind::persistentZone;
    ex.owner = 1u;
    ex.source = 1u;
    ex.aim = bPos;
    ex.origin = bPos;
    ex.radius = 4u;
    ex.appliedCount = 1u;
    ex.remainingTicks = 200u;
    ex.pulseInterval = 200u;
    ex.pulseCounter = 200u;
    mist.extended = ex;
    efs[0] = mist;
  });
  require(cs::nativeCellHasMagicMist(live.continuation(), bPos) &&
              cs::nativeMagicMistSightAttenuation(live.continuation()) == 100u,
          "GAP-512B-22/29 (0x00534490): active SPELL_77 must register in nativeCellHasMagicMist");
  bool sawRelocation = false;
  for (int t = 0; t < 30 && !sawRelocation; ++t) {
    live.step();
    if (live.continuation().execution.at(2).terrainRelocation != 0u)
      sawRelocation = true;
  }
  require(sawRelocation,
          "GAP-512B-22 (0x00522c7e/0x00522d60): creature inside Magic Mist must enter terrainRelocation");
  // Expire the Mist and verify PeriodicTerrain clears terrainRelocation on off-cloud check.
  live.mutate([](cs::Continuation &c) {
    for (auto &ef : c.native.wizards->effects) {
      if (ef.active && ef.spell == 77u) {
        ef.active = false;
        ef.extended.reset();
      }
    }
  });
  for (int t = 0; t < 25 && live.continuation().execution.at(2).terrainRelocation != 0u; ++t)
    live.step();
  require(live.continuation().execution.at(2).terrainRelocation == 0u,
          "GAP-512B-22 (0x00522b23): clearing Magic Mist must clear terrainRelocation");
}

// 4. GAP-512B-29 (0x004e169e Magic Mist LOS attenuation, 0x0052b79c Glasses of Vision
//    global reveal, and 0x0052b97c PoP +0xfc scorePendingFc claim flag).
void testVisibilityMistGlassesAndPopClaim(const std::filesystem::path &install) {
  auto prof = makeProfile(install, {1, 22}, {{1, 0}, {22, 0}, {1, 1}}, {77});
  auto live = encounter::createLive(prof, 4104);

  // (a) Magic Mist LOS attenuation (0x004e169e): blocks ordinary creature sight through mist,
  //     while Spying Eye (species 22, ignoreMist=true) sees through it.
  m::Cell observerPos{}, targetFine{}, mistCell{};
  live.mutate([&](cs::Continuation &c) {
    const auto p0 = c.world.creatures.at(0).ai.position;
    const auto d = c.world.dimensions;
    const int baseY = std::clamp(p0.y + 2, 2, d.y - 3);
    const int baseX = std::clamp(p0.x + 1, 2, d.x - 8);
    observerPos = {baseX, baseY, p0.z};
    const m::Cell targetCell{baseX + 5, baseY, p0.z};
    mistCell = {baseX + 2, baseY, p0.z};
    targetFine = {targetCell.x * 32 + 16, targetCell.y * 32 + 16, targetCell.z * 16 + 8};
    // Clear air along both sight lines so only Magic Mist can attenuate them.
    for (int y = baseY; y <= baseY + 1; ++y) {
      for (int x = baseX; x <= targetCell.x; ++x) {
        for (int z = p0.z; z <= std::min(d.z - 1, p0.z + 2); ++z) {
          const auto idx = (std::size_t(z) * std::size_t(d.y) + std::size_t(y)) *
                               std::size_t(d.x) +
                           std::size_t(x);
          c.native.cells[idx].kind = 0u;
        }
      }
    }
    placeActor(c, prof, 2, {baseX, baseY, p0.z});     // Ordinary Brownie (owner 0)
    placeActor(c, prof, 3, {baseX, baseY + 1, p0.z}); // Spying Eye (species 22, owner 0)
    for (auto &ef : c.native.wizards->effects) {
      ef.active = false;
      ef.extended.reset();
    }
  });
  require(cs::nativePointSight(live.continuation(), prof.native, 2u, targetFine),
          "GAP-512B-29 baseline: ordinary creature must see clear target before Magic Mist");
  live.mutate([&](cs::Continuation &c) {
    auto &efs = c.native.wizards->effects;
    if (efs.empty())
      efs.resize(1u);
    cs::NativeWizardEffect mist;
    mist.active = true;
    mist.generation = 101u;
    mist.spell = 77u;
    cs::NativeExtendedEffect ex;
    ex.kind = cs::NativeExtendedEffectKind::persistentZone;
    ex.owner = 1u;
    ex.source = 1u;
    ex.aim = mistCell;
    ex.origin = mistCell;
    ex.radius = 2u;
    ex.appliedCount = 1u;
    ex.remainingTicks = 200u;
    mist.extended = ex;
    efs[0] = mist;
  });
  require(!cs::nativePointSight(live.continuation(), prof.native, 2u, targetFine),
          "GAP-512B-29 (0x004e169e): Magic Mist attenuation (100/cell) must blind ordinary LOS ray");
  require(cs::nativePointSight(live.continuation(), prof.native, 3u, targetFine),
          "GAP-512B-29 (0x004e169e): Spying Eye (species 22) must ignore Magic Mist attenuation");

  // (b) Glasses of Vision (+0x819) global reveal (0x0052b79c).
  live.mutate([&](cs::Continuation &c) {
    // Clear mist and shrink sight ranges so ordinary LOS cannot reach slot 4.
    for (auto &ef : c.native.wizards->effects) {
      ef.active = false;
      ef.extended.reset();
    }
    for (auto &def : c.native.ownerVisibility->definitions)
      def.range = 1;
    const auto d = c.world.dimensions;
    const auto p0 = c.world.creatures.at(0).ai.position;
    placeActor(c, prof, 4, {(p0.x + d.x / 2) % d.x, (p0.y + d.y / 2) % d.y, p0.z});
    c.world.creatures.at(4).ai.visible[0] = 0u;
    c.world.creatures.at(4).specialVision = 0u;
    c.native.ownerVisibility->glassesVisionTicks[0] = 5u;
  });
  live.step();
  require(live.continuation().world.creatures.at(4).ai.visible[0] == 30u &&
              live.continuation().native.ownerVisibility->glassesVisionTicks[0] == 4u,
          "GAP-512B-29 (0x0052b79c): Glasses of Vision must globally reveal distant enemy and decrement timer");

  // (c) PoP +0xfc (scorePendingFc) claim flag (0x0052b97c):
  //     Only creature with scorePendingFc == true claims the PoP in Pass 1.
  live.mutate([&](cs::Continuation &c) {
    const auto pop = c.native.wizards->strategic.powerPoints.at(0);
    c.native.wizards->strategic.powerPoints = {pop};
    c.native.mapObservationIntel = {};
    // Pick unoccupied cells within radius 3 of pop (avoiding any wizard standing at pop).
    auto freeNear = [&](int dx, int dy) -> m::Cell {
      const auto d = c.world.dimensions;
      m::Cell q{std::clamp(pop.x + dx, 1, d.x - 2),
                std::clamp(pop.y + dy, 1, d.y - 2), pop.z};
      return q;
    };
    placeActor(c, prof, 2, freeNear(1, 1)); // Owner 0, within radius 3, scorePendingFc = false
    placeActor(c, prof, 4, freeNear(-1, 1)); // Owner 1, within radius 3, scorePendingFc = true
    for (auto &seg : c.actions.segments)
      seg.scorePendingFc = false;
    c.actions.segments.at(4).scorePendingFc = true;
    cs::updateNativeOwnerVisibility(c, prof.native);
  });
  const auto observed = cs::nativeObservedPowerPointHolder(live.continuation(), 0u, 0);
  require(observed.has_value() && *observed == 1,
          "GAP-512B-29 (0x0052b97c): Pass-1 PoP holder must honor creature +0xfc (scorePendingFc)");
}

// 5. GAP-512B-60 (0x00428b40 G04/G06), GAP-512B-41 (0x004eb8a0 G6 mist check),
//    and GAP-15 (0x00415c40 G04 skipPlanning + G07 timed/rdtsc mode).
void testOwnerBrainDriverRetirementAndTerrainResetParity(const std::filesystem::path &install) {
  // 1. 0x00428b40 G04 forced retirement & G06 {0.58f, 1.71f} 3-bucket feedback.
  {
    m::OwnerPreviousTask task{};
    task.started = 100;
    task.expires = 200;
    task.value = 1.0f; // skips low-progress branch
    task.baseline = 100.0f;
    task.attempts = 1;
    task.successes = 0; // progress = 100*(1/2)/100 = 0.50 <= 0.58 -> bucket 0
    m::OwnerReplacementPolicy pol{};
    pol.ownerAvailable = true;
    pol.ownerNumerator = 100;
    pol.ownerDenominator = 0; // current = 100 / (0 + 1) = 100
    const auto spNoForce = m::evaluateOwnerTaskRetirement(
        task, false, 120, pol, true, /*brainForcedRetire=*/true, /*singlePlayer=*/true, 3);
    require(!spNoForce.retired && !spNoForce.emitTrainingFeedback,
            "0x00428c25 singlePlayer suppresses forced retirement");
    const auto mpForce = m::evaluateOwnerTaskRetirement(
        task, false, 120, pol, true, /*brainForcedRetire=*/true, /*singlePlayer=*/false, 3);
    require(mpForce.retired && !mpForce.invokeExpiryVirtual &&
                mpForce.emitTrainingFeedback && mpForce.feedbackBucket == 0u,
            "0x00428c25/0x00428c67 MP forced retire emits bucket 0 for progress<=0.58");

    task.attempts = 0;
    task.successes = 0; // progress = 1.0 -> bucket 1
    const auto midRet = m::evaluateOwnerTaskRetirement(task, true, 120, pol, true, false, true, 1);
    require(midRet.retired && midRet.emitTrainingFeedback && midRet.feedbackBucket == 1u,
            "0x00428ceb progress 1.0 maps to feedback bucket 1");

    task.successes = 2; // progress = 3.0 > 1.71 -> bucket 2
    const auto highRet = m::evaluateOwnerTaskRetirement(task, false, 200, pol, true, false, true, 2);
    require(highRet.retired && highRet.invokeExpiryVirtual &&
                highRet.emitTrainingFeedback && highRet.feedbackBucket == 2u,
            "0x00428c2f/0x00428ceb expired task invokes expiry virtual & emits bucket 2");
  }

  // 2. 0x00415c40 G04 skipPlanning & G07 executionTimingMode == 1 (timed/rdtsc).
  {
    m::OwnerBrainDriver drv{};
    m::OwnerSourceStorage store{};
    store.pendingRoots = {10u};
    unsigned planCalls = 0u, execCalls = 0u, cleanupCalls = 0u;
    m::OwnerBrainDriverServices svc{};
    svc.cleanup = [&] { ++cleanupCalls; };
    svc.snapshot = [](bool) {};
    svc.sources = [] { return std::vector<unsigned>{10u}; };
    svc.hasTask = [](unsigned) { return false; };
    svc.plan = [&](unsigned, bool, int &b) { ++planCalls; --b; };
    svc.tasks = [] { return std::vector<unsigned>{1u, 2u, 3u}; };
    svc.execute = [&](unsigned, int &b) { ++execCalls; --b; };

    drv.skipPlanning = true;
    drv.executionTimingMode = 1u;
    unsigned timedAllowance = 2u;
    svc.timedBudgetRemaining = [&] {
      if (timedAllowance == 0u)
        return false;
      --timedAllowance;
      return true;
    };
    (void)m::advanceOwnerBrainDriver(drv, store, 10, svc, false);
    require(planCalls == 0u && cleanupCalls == 1u && execCalls == 2u && drv.execution.size() == 1u,
            "GAP-15 0x00415d3b/0x00416418: skipPlanning bypasses planning and timedMode executes 2 tasks");
  }

  // 3. 0x004eb8a0 G6 (0x00534520): resetNativeTerrainCells clears links bit 0x0080 when Magic Mist covers cell.
  {
    auto prof = makeProfile(install, {1, 21}, {{1, 0}, {21, 1}}, {77});
    auto live = encounter::createLive(prof, 9105);
    live.mutate([&](cs::Continuation &c) {
      const auto d = c.world.dimensions;
      const m::Cell target{std::clamp(c.world.creatures[0].ai.position.x + 1, 1, d.x - 2),
                           c.world.creatures[0].ai.position.y,
                           c.world.creatures[0].ai.position.z};
      const std::size_t idx =
          (std::size_t(target.z) * std::size_t(d.y) + std::size_t(target.y)) * std::size_t(d.x) +
          std::size_t(target.x);
      // Place Magic Mist (SPELL_77) over target cell.
      auto &ef = c.native.wizards->effects.at(0);
      ef = {};
      ef.active = true;
      ef.generation = 1u;
      ef.spell = 77u;
      cs::NativeExtendedEffect ex{};
      ex.kind = cs::NativeExtendedEffectKind::persistentZone;
      ex.aim = target;
      ex.origin = target;
      ex.radius = 2u;
      ex.appliedCount = 1u;
      ex.remainingTicks = 20u;
      ex.pulseInterval = 1u;
      ef.extended = ex;
      c.native.cells[idx].kind = 1u;
      c.native.cells[idx].occupant = 0xffffu;
      c.native.cells[idx].links |= 0x0080u;
      cs::resetNativeTerrainCells(c, prof.native, {target});
      require(c.native.cells[idx].kind == 0u && (c.native.cells[idx].links & 0x0080u) == 0u,
              "GAP-512B-41 (0x004eba13 -> 0x00534520): Magic Mist prevents setting empty-cell links bit 0x0080");

      // Clearing Magic Mist and resetting again sets links bit 0x0080.
      ef.active = false;
      ef.extended.reset();
      cs::resetNativeTerrainCells(c, prof.native, {target});
      require((c.native.cells[idx].links & 0x0080u) != 0u,
              "GAP-512B-41 (0x004eb8a0): unobstructed empty cell sets links bit 0x0080");
    });
  }
}

} // namespace

int main(int argc, char **argv) try {
  if (argc != 2)
    throw std::invalid_argument("usage: native-regional-ai-visibility-parity-test <install-root>");
  const std::filesystem::path install(argv[1]);
  testStrategicCreatureWorkAndRoamColumns(install);
  testRegionalDangerAndStartupGraphFinalization(install);
  testPeriodicTerrainAndLiveValuation(install);
  testVisibilityMistGlassesAndPopClaim(install);
  testOwnerBrainDriverRetirementAndTerrainResetParity(install);
  std::cout << "native-regional-ai-visibility-parity-test: all 5 suites passed\n";
  return 0;
} catch (const std::exception &e) {
  std::cerr << "native-regional-ai-visibility-parity-test FAIL: " << e.what() << "\n";
  return 1;
}
