#include "../apps/command-session/native_geometry.hpp"
#include "../apps/command-session/native_owner_sources.hpp"
#include "../apps/command-session/native_owner_visibility.hpp"
#include "../apps/command-session/runtime.hpp"
#include "../apps/native-encounter/campaign_mission.hpp"
#include "../apps/native-encounter/commander.hpp"
#include "../apps/native-encounter/encounter.hpp"
#include "../apps/native-encounter/encounter_combat_api.hpp"
#include "../apps/native-encounter/species.hpp"
#include "../apps/qt-shell/pure_native_battle_audio.hpp"
#include "../apps/scene-session/encounter_hud_adapter.hpp"
#include "../apps/scene-session/encounter_scene.hpp"

#ifdef QT_NO_KEYWORDS
#define signals Q_SIGNALS
#define slots Q_SLOTS
#endif
#include "../apps/qt-shell/pure_native_quick_battle.hpp"
#ifdef QT_NO_KEYWORDS
#undef signals
#undef slots
#endif
#include <QApplication>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

namespace cs = mnm::command_session;
namespace enc = mnm::encounter;
namespace game = mnm::game;
namespace scene = mnm::scene;
namespace shell = mnm::shell;

void require(bool cond, const std::string &msg) {
  if (!cond)
    throw std::runtime_error("FAIL: " + msg);
}

// ============================================================================
// Arm 1: Non-Army_0 Single-Player Campaign Maps (All 37 Regions + Deep Live)
// ============================================================================
void runArm1NonArmy0CampaignMaps(const std::filesystem::path &installRoot) {
  std::cout << "[Arm 1] Auditing non-Army_0 campaign maps (all 37 regions + deep live)...\n";

  struct RegionRef {
    std::string realm;
    int regionId;
    bool expectNonArmy0;
  };
  std::vector<RegionRef> deepRegions = {
      {"Greek", 9, true},     // Mount Erymanthos: Army_0 = Wandering, Army_1 = Cornelius
      {"Celtic", 3, true},    // Army_0 = NULL, Army_1 = Cornelius
      {"Celtic", 5, true},    // Army_0 = WANDERING, Army_1 = Cornelius
      {"Celtic", 8, true},    // Army_0 = WANDERING, Army_1 = Cornelius
      {"Greek", 2, true},     // Army_0 = Aeolus, Army_1 = Cornelius
      {"Greek", 5, true},     // Army_0 = Mobus, Army_1 = Cornelius
      {"Medieval", 9, true},  // 8 armies, Army_0 = Wandering, Army_1 = Cornelius
      {"Medieval", 14, true}, // Army_0 = Hostile, Army_1 = Cornelius
      {"Celtic", 1, false},   // Control: Army_0 = Cornelius
  };

  unsigned totalChecked = 0u;
  unsigned nonArmy0Count = 0u;
  for (const auto &spec : std::vector<std::pair<std::string, int>>{
           {"Celtic", 9}, {"Greek", 12}, {"Medieval", 16}}) {
    for (int r = 1; r <= spec.second; ++r) {
      enc::InstalledMissionLoadOptions opts;
      opts.realm = spec.first;
      opts.regionId = r;
      opts.stitchFullRegion = true;
      opts.autoCompleteDialogue = true;
      opts.difficulty = 1;
      auto loaded = enc::loadInstalledCampaignMission(installRoot, opts);
      require(loaded.missionConfig.playerArmy == "Cornelius" ||
                  loaded.missionConfig.playerArmy == "CORNELIUS",
              spec.first + " R" + std::to_string(r) +
                  ": playerArmy should resolve to Cornelius, got " +
                  loaded.missionConfig.playerArmy);
      auto itCorn = loaded.missionConfig.pe32ArmyIndices.find("cornelius");
      require(itCorn != loaded.missionConfig.pe32ArmyIndices.end(),
              spec.first + " R" + std::to_string(r) + ": Cornelius missing from pe32ArmyIndices");
      if (itCorn->second != 0)
        ++nonArmy0Count;
      ++totalChecked;
    }
  }
  require(totalChecked == 37u, "Expected 37 campaign regions audited");
  require(nonArmy0Count >= 20u,
          "Expected >= 20 non-Army_0 campaign regions, got " + std::to_string(nonArmy0Count));

  // Deep stitched live runs on representative non-Army_0 regions including Greek R9 Mount Erymanthos.
  for (const auto &dr : deepRegions) {
    enc::InstalledMissionLoadOptions opts;
    opts.realm = dr.realm;
    opts.regionId = dr.regionId;
    opts.stitchFullRegion = true;
    opts.autoCompleteDialogue = true;
    opts.difficulty = 1;
    opts.regionSeed = 17u;
    auto loaded = enc::loadInstalledCampaignMission(installRoot, opts);
    auto itCorn = loaded.missionConfig.pe32ArmyIndices.find("cornelius");
    require(itCorn != loaded.missionConfig.pe32ArmyIndices.end(),
            dr.realm + " R" + std::to_string(dr.regionId) + ": missing Cornelius PE32 index");
    if (dr.expectNonArmy0) {
      require(itCorn->second != 0,
              dr.realm + " R" + std::to_string(dr.regionId) +
                  ": expected non-zero PE32 Army index for Cornelius");
    }

    auto mission = loaded.start(17u);
    const int corneliusNativeOwner = mission.ownerForArmy("Cornelius");
    require(corneliusNativeOwner == 0,
            dr.realm + " R" + std::to_string(dr.regionId) +
                ": Cornelius native owner must map to 0");
    if (dr.realm == "Greek" && dr.regionId == 9) {
      const int wanderingOwner = mission.ownerForArmy("Wandering");
      require(wanderingOwner > 0 && wanderingOwner < 8,
              "Greek R9: Wandering must map to non-zero owner");
      const auto &c0 = mission.continuation();
      require(c0.world.relation[0][unsigned(wanderingOwner)] == 0,
              "Greek R9: Wandering must be hostile to Cornelius");
      // Verify MPS Wandering creatures were NOT misassigned to Cornelius (owner 0).
      unsigned wanderingCreatures = 0u;
      unsigned unexpectedPlayerCreatures = 0u;
      for (std::size_t s = 1u; s < c0.world.creatures.size(); ++s) {
        const auto &a = c0.world.creatures[s].ai;
        if (!a.active || !a.health)
          continue;
        if (a.owner == wanderingOwner)
          ++wanderingCreatures;
        if (a.owner == 0 && a.type != 0u && a.type != 27u)
          ++unexpectedPlayerCreatures;
      }
      require(unexpectedPlayerCreatures == 0u,
              "Greek R9: zero MPS Wandering creatures may be assigned to Cornelius");
      std::cout << "  Greek R9 Mount Erymanthos: pe32Cornelius=Army_" << itCorn->second
                << " nativeWanderingOwner=" << wanderingOwner
                << " wanderingCreatures=" << wanderingCreatures << "\n";
    }

    for (int t = 0; t < 35; ++t) {
      mission.step();
    }
    const auto &cAfter = mission.continuation();
    require(cAfter.world.localOwner == 0 && cAfter.world.creatures[0].ai.owner == 0,
            dr.realm + " R" + std::to_string(dr.regionId) + ": localOwner/wizard0 invariant");
    const auto audioSnap = shell::captureBattleAudioSnapshot(
        cAfter, std::nullopt, nullptr, &loaded.profile.native.terrain, loaded.profile.waterLevel);
    require(audioSnap.localOwner == 0 && audioSnap.playerWizardMana.has_value(),
            dr.realm + " R" + std::to_string(dr.regionId) + ": audio snapshot valid");
  }
  std::cout << "  [Arm 1 PASS] Audited all " << totalChecked << " campaign regions ("
            << nonArmy0Count << " non-Army_0) + " << deepRegions.size()
            << " deep stitched live runs.\n";
}

// ============================================================================
// Arm 2: Non-Slot-0 Human Single-Player Quick Battles (Human at Slots 1, 3, 7)
// ============================================================================
void runArm2NonSlot0HumanQuickBattles(const std::filesystem::path &installRoot) {
  std::cout << "[Arm 2] Testing non-slot-0 human Quick Battles (human at slots 1, 3, 7)...\n";

  struct CaseSpec {
    unsigned wizardCount;
    unsigned humanSlot;
  };
  const std::vector<CaseSpec> cases = {
      {2u, 1u},
      {4u, 3u},
      {8u, 7u},
  };

  for (const auto &cspec : cases) {
    const std::string tag =
        "QB(" + std::to_string(cspec.wizardCount) + "w,human=" + std::to_string(cspec.humanSlot) +
        ")";
    enc::RealmBattleRequest req;
    req.realm = "Celtic/Forest";
    req.section = "CFsec01";
    req.summonRoster = {10u, 17u, 19u}; // Zombie, Crocodile, Faun
    req.poolCapacity = 32u;
    req.startingMana = 150u;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = true;
    req.powerPointsOnly = false;
    req.quickBattleLives = 2u;
    req.quickBattleHealth = 360u;
    req.quickBattleControlLimit = 14u;
    req.quickBattleNoInitialGuards = false;
    req.playerMaxHealth = 360u;
    req.grantIngredients = {1u, 11u}; // 1=Cure/Fireball, 11=Zombie/etc.
    req.extraSpells = {17u, 41u, 42u, 73u};

    std::array<unsigned, 8> hc{};
    hc[cspec.humanSlot] = 0u;
    hc[0] = 20u; // Give slot-0 AI a 20% handicap to distinguish its stats from human slot!
    req.quickBattleHandicaps = hc;

    req.wizards.resize(cspec.wizardCount);
    for (unsigned w = 0u; w < cspec.wizardCount; ++w) {
      req.wizards[w].team = w; // FFA
      req.wizards[w].human = (w == cspec.humanSlot);
      req.wizards[w].useAuthenticSpellbook = false;
      req.initialGuards.push_back({10u, w});
    }

    const auto bytes = enc::loadRealmBattleInputs(installRoot, req);
    const auto profile = enc::decodeInputs(bytes);
    const auto &cInit = profile.initial;

    // 1. Verify localOwner, environment.localOwner, maintenance.localOwner, human[]
    require(cInit.world.localOwner == int(cspec.humanSlot),
            tag + ": c.world.localOwner must equal humanSlot");
    require(cInit.environment.localOwner == int(cspec.humanSlot),
            tag + ": c.environment.localOwner must equal humanSlot");
    require(profile.native.maintenance.localOwner == int(cspec.humanSlot),
            tag + ": profile.native.maintenance.localOwner must equal humanSlot");
    require(cInit.world.human[cspec.humanSlot] && !cInit.world.human[0],
            tag + ": human flags mismatch");

    // Verify handicap applied to slot-0 AI (20%) while humanSlot has 0% handicap
    require(cInit.world.creatures[0].ai.maximumHealth == 288u,
            tag + ": slot-0 AI HP should be 360 - 20% = 288, got " +
                std::to_string(cInit.world.creatures[0].ai.maximumHealth));
    require(cInit.world.creatures[cspec.humanSlot].ai.maximumHealth == 360u,
            tag + ": human wizard HP should be 360, got " +
                std::to_string(cInit.world.creatures[cspec.humanSlot].ai.maximumHealth));
    require(cInit.native.wizards->admission.resource[cspec.humanSlot] == 150u * 256u,
            tag + ": human wizard mana should be 150*256");
    require(cInit.native.wizards->admission.resource[0] == 120u * 256u,
            tag + ": slot-0 AI mana should be 120*256");

    // 2. LiveSession: verify human spellcasting (BUG-1!) works from non-zero slot!
    auto rt = enc::runtime(profile);
    cs::LiveSession live(rt, 17u);
    const unsigned humanWizSlot = cspec.humanSlot;
    const unsigned humanGuardSlot = cspec.wizardCount + cspec.humanSlot;
    const unsigned aiGuardSlot = cspec.wizardCount + 0u;

    const unsigned manaBeforeCast =
        live.continuation().native.wizards->admission.resource[humanWizSlot];
    const unsigned ai0ManaBeforeCast = live.continuation().native.wizards->admission.resource[0];
    const unsigned castsBefore = live.continuation().native.wizards->casts;

    // Cast Summon Zombie (10) from human wizard at humanWizSlot (aiming at a nearby open cell
    // if self-tile throw arc is obstructed by overhead forest canopy, as players do in-game)!
    const auto &cPreCast = live.continuation();
    const auto wizCell = cPreCast.world.creatures[humanWizSlot].ai.position;
    game::Point summonAim{wizCell.x, wizCell.y, wizCell.z};
    {
      cs::Continuation cProbe = cPreCast;
      cs::NativeCreatureGeometry gProbe(cProbe, profile.native);
      const auto &guardProbe = cProbe.world.creatures[humanGuardSlot];
      bool foundAim = false;
      for (int r = 1; r <= 3 && !foundAim; ++r) {
        for (int dy = -r; dy <= r && !foundAim; ++dy) {
          for (int dx = -r; dx <= r && !foundAim; ++dx) {
            if (std::max(std::abs(dx), std::abs(dy)) != r)
              continue;
            for (int dz : {0, 1, -1}) {
              const cs::model::Cell cand{wizCell.x + dx, wizCell.y + dy, wizCell.z + dz};
              if (cand.x >= 1 && cand.x < cProbe.world.dimensions.x - 2 && cand.y >= 1 &&
                  cand.y < cProbe.world.dimensions.y - 2 && cand.z >= 1 &&
                  cand.z < cProbe.world.dimensions.z - 1 && gProbe.legal(guardProbe, cand) &&
                  gProbe.ground(guardProbe, cand) &&
                  enc::checkPe32CastAdmissible(cPreCast, profile, humanWizSlot, 10u, std::nullopt,
                                               cand) == 0) {
                summonAim = {cand.x, cand.y, cand.z};
                foundAim = true;
                break;
              }
            }
          }
        }
      }
    }
    game::CreatureIntent castIntent;
    castIntent.actor = {humanWizSlot, live.continuation().generations[humanWizSlot]};
    castIntent.kind = game::CreatureOrderKind::cast;
    castIntent.spell = 10u;
    castIntent.position = summonAim;
    try {
      live.command(castIntent);
    } catch (const std::exception &e) {
      const auto &cd = live.continuation();
      const auto &w = cd.world.creatures[humanWizSlot];
      unsigned freeSum = 0u;
      for (unsigned s = 0; s < cd.world.creatures.size(); ++s)
        if (cs::nativeWorldSummonAvailable(cd, s))
          ++freeSum;
      throw std::runtime_error(
          tag + ": castIntent failed (" + e.what() + ") wizPos=(" +
          std::to_string(w.ai.position.x) + "," + std::to_string(w.ai.position.y) + "," +
          std::to_string(w.ai.position.z) + ") aim=(" + std::to_string(summonAim.x) + "," +
          std::to_string(summonAim.y) + "," + std::to_string(summonAim.z) + ") dims=(" +
          std::to_string(cd.world.dimensions.x) + "," + std::to_string(cd.world.dimensions.y) +
          "," + std::to_string(cd.world.dimensions.z) + ") freeSum=" + std::to_string(freeSum) +
          " mana=" + std::to_string(cd.native.wizards->admission.resource[humanWizSlot] / 256u) +
          " cost10=" + std::to_string(cd.native.wizards->admission.spells[10].cost) +
          " learned10=" + std::to_string(cd.native.wizards->controllers[humanWizSlot].learned[10]) +
          " ctrlLim=" +
          std::to_string(cd.native.wizards->controllers[humanWizSlot].spellbook.controlLimit));
    }

    require(live.continuation().native.wizards->casts == castsBefore + 1u,
            tag + ": human spellcast from non-slot-0 wizard must succeed");
    require(live.continuation().native.wizards->admission.resource[humanWizSlot] < manaBeforeCast,
            tag + ": human spellcast must deduct mana from humanWizSlot");
    require(live.continuation().native.wizards->admission.resource[0] == ai0ManaBeforeCast,
            tag + ": human spellcast must NOT deduct mana from AI slot 0");

    // Casting as AI slot 0 via playerCast must be rejected!
    bool aiCastRejected = false;
    try {
      game::CreatureIntent badCast;
      badCast.actor = {0u, live.continuation().generations[0]};
      badCast.kind = game::CreatureOrderKind::cast;
      badCast.spell = 17u;
      live.command(badCast);
    } catch (const std::invalid_argument &) {
      aiCastRejected = true;
    }
    require(aiCastRejected, tag + ": human cast command on AI slot 0 must be rejected");

    // 3. Verify commander::moveGroup works for humanSlot's guard and rejects AI slot 0's guard!
    const auto &cCmd = live.continuation();
    const game::Handle humanGuardHandle{humanGuardSlot, cCmd.generations[humanGuardSlot]};
    const game::Handle aiGuardHandle{aiGuardSlot, cCmd.generations[aiGuardSlot]};
    // Find a nearby legal stand for humanGuard (allowing +/-1 Z elevation steps)
    cs::Continuation cGeom = cCmd;
    cs::NativeCreatureGeometry geom(cGeom, profile.native);
    const auto gPos = cCmd.world.creatures[humanGuardSlot].ai.position;
    std::optional<game::Point> moveGoal;
    for (int radius = 1; radius <= 6 && !moveGoal; ++radius) {
      for (int dy = -radius; dy <= radius && !moveGoal; ++dy) {
        for (int dx = -radius; dx <= radius && !moveGoal; ++dx) {
          if (std::max(std::abs(dx), std::abs(dy)) != radius)
            continue;
          for (int dz : {0, 1, -1}) {
            const cs::model::Cell cand{gPos.x + dx, gPos.y + dy, gPos.z + dz};
            if (cand.x >= 1 && cand.x < cCmd.world.dimensions.x - 2 && cand.y >= 1 &&
                cand.y < cCmd.world.dimensions.y - 2 && cand.z >= 1 &&
                cand.z < cCmd.world.dimensions.z - 1 &&
                geom.legal(cCmd.world.creatures[humanGuardSlot], cand) &&
                geom.ground(cCmd.world.creatures[humanGuardSlot], cand)) {
              moveGoal = game::Point{cand.x, cand.y, cand.z};
              break;
            }
          }
        }
      }
    }
    require(moveGoal.has_value(), tag + ": could not find legal move cell near human guard");
    require(enc::moveGroup(live, rt, profile.native, {humanGuardHandle}, *moveGoal,
                           enc::Formation::line, false, false),
            tag + ": commander::moveGroup must accept non-slot-0 human guard");
    require(!enc::moveGroup(live, rt, profile.native, {aiGuardHandle}, *moveGoal,
                            enc::Formation::line, false, false),
            tag + ": commander::moveGroup must reject AI slot 0 guard");

    // 4. Step ticks and verify FOW ownerVisibility tracks localPlayer == humanSlot!
    for (int t = 0; t < 15; ++t)
      live.step();
    const auto &cStepped = live.continuation();
    require(cStepped.native.ownerVisibility.has_value(), tag + ": ownerVisibility present");
    require(cStepped.native.ownerVisibility->scan.localPlayer == int(cspec.humanSlot),
            tag + ": ownerVisibility scan.localPlayer must stay humanSlot, got " +
                std::to_string(cStepped.native.ownerVisibility->scan.localPlayer));

    // 5. Verify realmPowerSites classifies humanSlot as player and slot 0 as enemy!
    if (profile.mps && !profile.mps->powerPoints.empty()) {
      cs::Continuation popState = cStepped;
      const auto popCell = profile.mps->powerPoints.front();
      for (auto &cr : popState.world.creatures) {
        if (cr.ai.active)
          cr.ai.position = {1, 1, cr.ai.position.z};
      }
      popState.world.creatures[humanWizSlot].ai.position = popCell;
      const auto sitesPlayer = enc::realmPowerSites(popState, profile);
      require(!sitesPlayer.empty() && sitesPlayer[0].control == enc::ManaControl::player &&
                  sitesPlayer[0].player == int(humanWizSlot),
              tag + ": realmPowerSites must report ManaControl::player for non-slot-0 human");

      popState.world.creatures[humanWizSlot].ai.position = {1, 1, popCell.z};
      popState.world.creatures[0].ai.position = popCell;
      const auto sitesEnemy = enc::realmPowerSites(popState, profile);
      require(!sitesEnemy.empty() && sitesEnemy[0].control == enc::ManaControl::enemy &&
                  sitesEnemy[0].enemy == 0,
              tag + ": realmPowerSites must report ManaControl::enemy for AI slot 0");
    }

    // 6. Verify captureBattleAudioSnapshot tracks localOwner, playerWizardMana, voices, and dark FOW!
    {
      cs::Continuation audioState = cStepped;
      audioState.native.wizards->admission.resource[0] = 77u * 256u;
      audioState.native.wizards->admission.resource[humanWizSlot] = 133u * 256u;
      // Hide slot 0 from humanSlot (visible[humanSlot] == 0) while keeping visible[0] == 30!
      audioState.world.creatures[0].ai.visible[0] = 30;
      audioState.world.creatures[0].ai.visible[humanWizSlot] = 0;
      const auto snap = shell::captureBattleAudioSnapshot(
          audioState, std::nullopt, nullptr, &profile.native.terrain, profile.waterLevel);
      require(snap.localOwner == int(cspec.humanSlot),
              tag + ": audio snapshot localOwner mismatch");
      require(snap.playerWizardMana.has_value() && *snap.playerWizardMana == 133u * 256u,
              tag + ": audio snapshot playerWizardMana must read humanSlot resource, not slot 0");
      require(snap.playerWizardAlive && snap.playerWizardVoice == 0u,
              tag + ": audio snapshot playerWizardVoice must be Ywiz (0) for humanSlot");
      require(snap.enemyWizardAlive && snap.enemyWizardVoice == 3u,
              tag + ": audio snapshot enemyWizardVoice must be Ewiz (3) for AI slot 0");
      bool checkedSlot0Dark = false;
      for (const auto &ch : snap.activeCreatureHealth) {
        if (ch.slot == 0u) {
          require(ch.emitter.inDarkness,
                  tag + ": AI slot 0 with visible[humanSlot]==0 must be marked inDarkness");
          checkedSlot0Dark = true;
        }
      }
      require(checkedSlot0Dark, tag + ": slot 0 missing from activeCreatureHealth");
    }

    // 7. Verify guardAllies() intercepts AI slot-0 attacker attacking humanSlot's wizard!
    {
      cs::LiveSession guardLive(rt, 17u);
      guardLive.mutate([&](cs::Continuation &c) {
        const auto wizPos = c.world.creatures[humanWizSlot].ai.position;
        auto &guard = c.world.creatures[humanGuardSlot];
        auto &aiAttacker = c.world.creatures[aiGuardSlot];
        cs::NativeCreatureGeometry g(c, profile.native);
        // Unreserve both before moving to legal nearby stands within distance <= 4 of wizard.
        g.reserve(guard, guard.ai.position, false);
        g.reserve(aiAttacker, aiAttacker.ai.position, false);
        auto findNearWiz = [&](const cs::model::AutonomousCreature &a,
                               std::optional<cs::model::Cell> avoid) -> cs::model::Cell {
          for (int r = 1; r <= 4; ++r) {
            for (int dy = -r; dy <= r; ++dy) {
              for (int dx = -r; dx <= r; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != r)
                  continue;
                for (int dz : {0, 1, -1}) {
                  const cs::model::Cell cand{wizPos.x + dx, wizPos.y + dy, wizPos.z + dz};
                  if (avoid && cand == *avoid)
                    continue;
                  if (cand.x >= 1 && cand.x < c.world.dimensions.x - 2 && cand.y >= 1 &&
                      cand.y < c.world.dimensions.y - 2 && cand.z >= 1 &&
                      cand.z < c.world.dimensions.z - 1 && g.legal(a, cand) && g.ground(a, cand)) {
                    return cand;
                  }
                }
              }
            }
          }
          return a.ai.position;
        };
        const auto gCell = findNearWiz(guard, std::nullopt);
        guard.ai.position = gCell;
        guard.destination = gCell;
        g.snap(guard, gCell);
        g.reserve(guard, gCell, true);
        guard.ai.motion = false;
        guard.ai.engaged = 0;
        guard.ai.behavior = 1;
        guard.ai.pending = 0;
        guard.ai.target = -1;
        c.execution[humanGuardSlot].follow = int(humanWizSlot);

        const auto aCell = findNearWiz(aiAttacker, gCell);
        aiAttacker.ai.position = aCell;
        aiAttacker.destination = aCell;
        g.snap(aiAttacker, aCell);
        g.reserve(aiAttacker, aCell, true);
        aiAttacker.ai.target = int(humanWizSlot);
        aiAttacker.ai.behavior = 3;
        aiAttacker.ai.visible[humanWizSlot] = 30;
        aiAttacker.ai.visible[0] = 30;
      });
      // Advance to tick 1 (s.tick % 5 == 1 fires guardAllies()).
      guardLive.step();
      const auto &guardAfter = guardLive.continuation().world.creatures[humanGuardSlot];
      const auto &atkAfter = guardLive.continuation().world.creatures[aiGuardSlot];
      require(guardAfter.ai.target == int(aiGuardSlot) &&
                  (guardAfter.ai.behavior == 3u || guardAfter.ai.pending == 3u),
              tag + ": guardAllies() must intercept AI slot-0 attacker targeting non-slot-0 human"
                    " (guardTarget=" + std::to_string(guardAfter.ai.target) +
                    " guardBeh=" + std::to_string(guardAfter.ai.behavior) +
                    " atkTarget=" + std::to_string(atkAfter.ai.target) +
                    " atkVis=" + std::to_string(atkAfter.ai.visible[humanWizSlot]) + ")");
    }

    // 8. Verify EncounterScene + HUD adapter + setLocalOwner with non-slot-0 human!
    {
      auto state = enc::newRealmBattle(installRoot, req, 17u);
      scene::EncounterScene encScene(installRoot, std::move(state));
      require(encScene.localOwner() == int(cspec.humanSlot),
              tag + ": EncounterScene::localOwner must equal humanSlot");
      const auto bStatus = encScene.battle();
      require(bStatus.has_value(), tag + ": EncounterScene::battle() must succeed for non-slot-0 human");
      require(bStatus->localOwner == int(cspec.humanSlot),
              tag + ": BattleStatus::localOwner must equal humanSlot");
      require(bStatus->wizard.slot == humanWizSlot,
              tag + ": BattleStatus::wizard.slot must equal humanWizSlot");
      require(bStatus->mana == 150u,
              tag + ": BattleStatus::mana must equal humanSlot mana (150), got " +
                  std::to_string(bStatus->mana));
      require(bStatus->health == 360u,
              tag + ": BattleStatus::health must equal humanSlot HP (360)");
      require(bStatus->wizards.size() == cspec.wizardCount,
              tag + ": BattleStatus::wizards count mismatch");
      require(bStatus->wizards[0].mana == 120u && bStatus->wizards[humanWizSlot].mana == 150u,
              tag + ": wizard summaries mana mismatch");

      scene::EncounterHudViewState viewState;
      const auto hudSnap = scene::buildEncounterHudSnapshot(encScene, viewState);
      require(hudSnap.wizard.id.has_value() && hudSnap.wizard.id->slot == humanWizSlot,
              tag + ": HUD snapshot wizard ID must point to humanWizSlot");
      require(hudSnap.wizard.mana == 150u && hudSnap.wizard.health == 360u,
              tag + ": HUD snapshot mana/health mismatch for non-slot-0 human");

      // Test setLocalOwner updates world.localOwner, environment.localOwner, and ownerVisibility!
      require(encScene.setLocalOwner(0), tag + ": setLocalOwner(0) should succeed");
      require(encScene.committed().world.localOwner == 0 &&
                  encScene.committed().environment.localOwner == 0 &&
                  encScene.committed().native.ownerVisibility->scan.localPlayer == 0,
              tag + ": setLocalOwner(0) must sync world, environment, and ownerVisibility");
      require(encScene.setLocalOwner(int(cspec.humanSlot)),
              tag + ": setLocalOwner(humanSlot) restore should succeed");
      require(encScene.committed().world.localOwner == int(cspec.humanSlot) &&
                  encScene.committed().environment.localOwner == int(cspec.humanSlot) &&
                  encScene.committed().native.ownerVisibility->scan.localPlayer ==
                      int(cspec.humanSlot),
              tag + ": setLocalOwner(humanSlot) must restore all 3 localOwner fields");
    }
  }
  std::cout << "  [Arm 2 PASS] Non-slot-0 human Quick Battles verified across slots 1, 3, and 7.\n";
}

// ============================================================================
// Arm 3: Quick Battle Edge Permutations
//   3A: All 8 Wizard Slots (FFA, 2-Teams, 1-vs-7) + 8-Slot Handicaps (0..50%)
//   3B: Multi-Life Respawn, Exhaustion & Sole-Respawning-Survivor Win (BUG-6)
//   3C: GameTime Expiry (Score Leader Win vs Tied Draw) & Simultaneous Death Draw
//   3D: UK SP1 Balance Toggle (sp1Balance=false vs sp1Balance=true)
// ============================================================================
void runArm3QuickBattlePermutations(const std::filesystem::path &installRoot) {
  std::cout << "[Arm 3] Testing Quick Battle edge permutations...\n";

  // --- 3A: All 8 slots (FFA, 2-Teams, 1-vs-7) + 8-slot handicaps via PureNativeQuickBattleConfig ---
  {
    const auto maps = shell::catalogQuickBattleMaps(installRoot);
    const auto names = shell::loadQuickBattleWizardNames(installRoot);
    const auto defaults = shell::loadQuickBattleSetupDefaults(installRoot);
    auto cfg = shell::createDefaultQuickBattleConfig(
        maps, names, defaults ? &defaults->singlePlayer : nullptr);
    cfg.wizardCount = 8u;
    cfg.startingMana = 200u;
    cfg.wizardHealth = 400u;
    cfg.controlLimit = 20u;
    cfg.lives = 3u;
    cfg.gameTime = 5u;
    cfg.handicaps = {0u, 10u, 20u, 25u, 30u, 40u, 50u, 15u};

    for (const auto mode : {shell::QuickBattleTeamMode::FreeForAll,
                            shell::QuickBattleTeamMode::TwoTeams,
                            shell::QuickBattleTeamMode::PlayerVsAll}) {
      cfg.teamMode = mode;
      PureNativeEmbeddedBattleSpec spec;
      QString err;
      require(shell::buildQuickBattleEmbeddedSpec(
                  cfg, maps, installRoot, false, true, GlViewport::Scaling::Sharp,
                  &spec, &err, false),
              "buildQuickBattleEmbeddedSpec failed: " + err.toStdString());
      require(spec.wizards.size() == 8u, "8-wizard spec must contain 8 wizards");
      require(spec.quickBattleHandicaps.has_value(), "8-wizard spec must propagate handicaps");
      for (std::size_t i = 0u; i < 8u; ++i) {
        require((*spec.quickBattleHandicaps)[i] == cfg.handicaps[i],
                "8-slot handicap mismatch at slot " + std::to_string(i));
      }

      // Build and decode the actual RealmBattleRequest for all 8 wizards + handicaps.
      enc::RealmBattleRequest req;
      req.realm = "Celtic/Forest";
      req.section = "CFsec01";
      req.summonRoster = {10u, 17u, 19u};
      req.poolCapacity = 32u;
      req.startingMana = cfg.startingMana;
      req.enableFullSpellbook = true;
      req.enableStrategicAI = true;
      req.quickBattleHealth = cfg.wizardHealth;
      req.quickBattleControlLimit = cfg.controlLimit;
      req.quickBattleLives = cfg.lives;
      req.quickBattleGameTime = cfg.gameTime;
      req.quickBattleHandicaps = cfg.handicaps;
      req.quickBattleNoInitialGuards = true;
      for (unsigned w = 0u; w < 8u; ++w) {
        req.wizards.push_back({"", spec.wizards[w].team, (w == 5u), false});
      }
      const auto bytes = enc::loadRealmBattleInputs(installRoot, req);
      const auto prof = enc::decodeInputs(bytes);
      const auto &c0 = prof.initial;
      require(c0.world.localOwner == 5, "8w 1-vs-7/team test: localOwner must be 5");
      require(c0.native.wizards->controllers.size() == 8u &&
                  c0.native.wizards->quickBattleRuntimes.size() == 8u,
              "8w: expected 8 controllers and 8 QB runtimes");
      for (unsigned w = 0u; w < 8u; ++w) {
        const unsigned h = cfg.handicaps[w];
        const unsigned expHp = 400u - (400u * h) / 100u;
        const unsigned expMana = 200u - (200u * h) / 100u;
        const unsigned expCtrl = 20u - (20u * h) / 100u;
        require(c0.world.creatures[w].ai.maximumHealth == expHp,
                "8w handicap HP mismatch at slot " + std::to_string(w));
        require(c0.native.wizards->controllers[w].maximumMana == expMana,
                "8w handicap MaxMana mismatch at slot " + std::to_string(w));
        require(c0.native.wizards->admission.resource[w] == expMana * 256u,
                "8w handicap StartMana mismatch at slot " + std::to_string(w));
        require(c0.native.wizards->controllers[w].spellbook.controlLimit == expCtrl,
                "8w handicap ControlLimit mismatch at slot " + std::to_string(w));
        require(c0.native.wizards->quickBattleRuntimes[w].remainingLives == 3u,
                "8w initial lives must be 3");
      }
      require(c0.native.wizards->quickBattleRemainingTicks == 5u * 60u * 15u,
              "8w GameTime 5m must initialize 4500 ticks");

      // Step 25 ticks cleanly in headless simulation.
      auto rt = enc::runtime(prof);
      cs::LiveSession live(rt, 42u);
      for (int t = 0; t < 25; ++t)
        live.step();
      require(live.continuation().native.wizards->quickBattleRemainingTicks == 4500u - 25u,
              "8w GameTime countdown must decrement once per tick");
    }
    std::cout << "  [3A PASS] 8-wizard FFA / 2-Teams / 1-vs-7 + 8-slot handicaps (0..50%) verified.\n";
  }

  // --- 3B: Multi-Life Respawn + Sole-Respawning-Survivor Win Regression (BUG-6!) ---
  {
    enc::RealmBattleRequest req;
    req.realm = "Celtic/Forest";
    req.section = "CFsec01";
    req.summonRoster = {10u, 17u};
    req.poolCapacity = 16u;
    req.startingMana = 150u;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = false;
    req.quickBattleHealth = 200u;
    req.quickBattleLives = 3u;
    req.quickBattleNoInitialGuards = true;
    // Human at slot 1, AI at slot 0!
    req.wizards = {{"", 0u, false, false}, {"", 1u, true, false}};
    const auto bytes = enc::loadRealmBattleInputs(installRoot, req);
    const auto prof = enc::decodeInputs(bytes);
    auto rt = enc::runtime(prof);
    cs::LiveSession live(rt, 99u);

    // 1. Kill human slot 1 (life 3 -> 2) via lethal damage through runtime mutation + tick.
    live.mutate([](cs::Continuation &c) {
      c.world.creatures[1].ai.health = 1u;
      c.maintenance[1].status8d5 = 10u; // Lethal poison tick on next tick
      c.maintenance[1].status8d9 = 0u;
      c.maintenance[1].status8dd = 0u;
    });
    for (int t = 0; t < 10 && live.continuation().world.creatures[1].ai.health > 0u; ++t)
      live.step();
    {
      const auto &c = live.continuation();
      const auto &qb = c.native.wizards->quickBattleRuntimes;
      require(c.world.creatures[1].ai.health == 0u && qb[1].remainingLives == 2u &&
                  qb[1].respawnTimerTicks > 0u,
              "3B: human slot 1 death on life 3 should leave 2 lives & active respawn timer");
      const auto outMid = enc::evaluateBattleOutcome(c, 1);
      require(outMid.result == enc::BattleResult::ongoing,
              "3B: battle must stay ongoing while human slot 1 awaits respawn");
    }

    // 2. While human slot 1 is STILL dead awaiting respawn, exhaust AI slot 0's last life!
    live.mutate([](cs::Continuation &c) {
      c.native.wizards->quickBattleRuntimes[0].remainingLives = 1u;
      c.world.creatures[0].ai.health = 1u;
      c.maintenance[0].status8d5 = 10u;
      c.maintenance[0].status8d9 = 0u;
      c.maintenance[0].status8dd = 1u;
    });
    for (int t = 0; t < 10 && live.continuation().world.creatures[0].ai.health > 0u; ++t)
      live.step();
    {
      const auto &c = live.continuation();
      require(c.world.creatures[0].ai.health == 0u && c.world.creatures[1].ai.health == 0u,
              "3B: both wizards should be dead on map at instant of AI final-life death");
      const auto outHuman = enc::evaluateBattleOutcome(c, 1);
      const auto outAi = enc::evaluateBattleOutcome(c, 0);
      require(outHuman.result == enc::BattleResult::victory && outHuman.winningOwner == 1,
              "3B (BUG-6): respawning sole survivor (slot 1) MUST win, not draw/defeat!");
      require(outAi.result == enc::BattleResult::defeat && outAi.winningOwner == 1,
              "3B (BUG-6): eliminated AI slot 0 must see defeat");
    }

    // 3. Also test full 50-tick respawn cycle in a clean session.
    cs::LiveSession respawnLive(rt, 100u);
    respawnLive.mutate([](cs::Continuation &c) {
      c.world.creatures[1].ai.health = 1u;
      c.maintenance[1].status8d5 = 10u;
      c.maintenance[1].status8d9 = 0u;
      c.maintenance[1].status8dd = 0u;
    });
    for (int t = 0; t < 10 && respawnLive.continuation().world.creatures[1].ai.health > 0u; ++t)
      respawnLive.step();
    require(respawnLive.continuation().world.creatures[1].ai.health == 0u,
            "3B respawn: slot 1 should die first");
    for (int t = 0; t < 52; ++t)
      respawnLive.step();
    require(respawnLive.continuation().world.creatures[1].ai.active &&
                respawnLive.continuation().world.creatures[1].ai.health == 200u,
            "3B respawn: slot 1 must respawn at full HP after 50 ticks");
    std::cout << "  [3B PASS] Multi-life respawn & sole-respawning-survivor victory (BUG-6) verified.\n";
  }

  // --- 3C: GameTime Expiry (Score Win vs Tied Draw) & Simultaneous Death Draw ---
  {
    enc::RealmBattleRequest req;
    req.realm = "Celtic/Forest";
    req.section = "CFsec01";
    req.summonRoster = {10u, 17u};
    req.poolCapacity = 16u;
    req.startingMana = 150u;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = false;
    req.quickBattleHealth = 200u;
    req.quickBattleLives = 2u;
    req.quickBattleGameTime = 1u; // 1 minute = 900 ticks
    req.quickBattleNoInitialGuards = true;
    req.wizards = {{"", 0u, false, false}, {"", 1u, true, false}};
    const auto bytes = enc::loadRealmBattleInputs(installRoot, req);
    const auto prof = enc::decodeInputs(bytes);
    auto rt = enc::runtime(prof);

    // 3C-1: Timer expiry with clear score lead for non-slot-0 human (slot 1)
    {
      cs::LiveSession live(rt, 77u);
      live.mutate([](cs::Continuation &c) {
        c.native.wizards->quickBattleRuntimes[1].score = 120;
        c.native.wizards->quickBattleRuntimes[0].score = -120;
        c.native.wizards->quickBattleRemainingTicks = 2u;
      });
      live.step();
      require(!live.continuation().native.wizards->quickBattleTimeExpired,
              "3C-1: timer should not expire with 1 tick left");
      live.step();
      const auto &c = live.continuation();
      require(c.native.wizards->quickBattleTimeExpired &&
                  c.native.wizards->quickBattleRemainingTicks == 0u,
              "3C-1: timer should expire cleanly at 0");
      require(c.native.wizards->quickBattleRuntimes[0].remainingLives == 0u &&
                  c.native.wizards->quickBattleRuntimes[1].remainingLives == 0u,
              "3C-1: expiry zeroes remainingLives");
      const auto outHuman = enc::evaluateBattleOutcome(c, 1);
      const auto outAi = enc::evaluateBattleOutcome(c, 0);
      require(outHuman.result == enc::BattleResult::victory && outHuman.winningOwner == 1,
              "3C-1: score leader slot 1 must win on timer expiry");
      require(outAi.result == enc::BattleResult::defeat && outAi.winningOwner == 1,
              "3C-1: trailing slot 0 must lose on timer expiry");
    }

    // 3C-2: Timer expiry with tied top score -> Draw
    {
      cs::LiveSession live(rt, 78u);
      live.mutate([](cs::Continuation &c) {
        c.native.wizards->quickBattleRuntimes[0].score = 50;
        c.native.wizards->quickBattleRuntimes[1].score = 50;
        c.native.wizards->quickBattleRemainingTicks = 1u;
      });
      live.step();
      const auto outDraw = enc::evaluateBattleOutcome(live.continuation(), 1);
      require(outDraw.result == enc::BattleResult::draw && outDraw.winningOwner == -1,
              "3C-2: tied top score on timer expiry must yield BattleResult::draw");
    }

    // 3C-3: Simultaneous death with 1 life left -> Draw
    {
      enc::RealmBattleRequest req1 = req;
      req1.quickBattleLives = 1u;
      req1.quickBattleGameTime = 0u;
      const auto bytes1 = enc::loadRealmBattleInputs(installRoot, req1);
      const auto prof1 = enc::decodeInputs(bytes1);
      cs::LiveSession live(enc::runtime(prof1), 79u);
      live.mutate([](cs::Continuation &c) {
        c.world.creatures[0].ai.health = 1u;
        c.world.creatures[1].ai.health = 1u;
        c.maintenance[0].status8d5 = 10u;
        c.maintenance[0].status8d9 = 0u;
        c.maintenance[0].status8dd = 1u;
        c.maintenance[1].status8d5 = 10u;
        c.maintenance[1].status8d9 = 0u;
        c.maintenance[1].status8dd = 0u;
      });
      for (int t = 0; t < 10 && (live.continuation().world.creatures[0].ai.health > 0u ||
                                 live.continuation().world.creatures[1].ai.health > 0u);
           ++t) {
        live.step();
      }
      const auto outDraw = enc::evaluateBattleOutcome(live.continuation(), 1);
      require(outDraw.result == enc::BattleResult::draw && outDraw.livingWizards == 0u,
              "3C-3: simultaneous final-life death must yield BattleResult::draw");
    }
    std::cout << "  [3C PASS] GameTime expiry (score win + tied draw) & simultaneous death draw verified.\n";
  }

  // --- 3D: UK SP1 Balance Toggle (sp1Balance = false vs true in Quick Battle) ---
  {
    auto makeQbProfile = [&](bool sp1) {
      enc::RealmBattleRequest req;
      req.realm = "Celtic/Forest";
      req.section = "CFsec01";
      req.summonRoster = enc::allCreatureSpecies();
      req.poolCapacity = 32u;
      req.startingMana = 200u;
      req.enableFullSpellbook = true;
      req.enableStrategicAI = true;
      req.quickBattleHealth = 400u;
      req.quickBattleLives = 1u;
      req.quickBattleNoInitialGuards = true;
      req.sp1Balance = sp1;
      req.wizards = {{"", 0u, false, false}, {"", 1u, true, false}};
      return enc::decodeInputs(enc::loadRealmBattleInputs(installRoot, req));
    };
    const auto profV10 = makeQbProfile(false);
    const auto profSp1 = makeQbProfile(true);

    // Count measurable SP1 balance deltas across spells & creature stats!
    unsigned spellDeltas = 0u;
    const auto &s10 = profV10.initial.native.wizards->spells;
    const auto &sSp1 = profSp1.initial.native.wizards->spells;
    const auto &a10 = profV10.initial.native.wizards->admission.spells;
    const auto &aSp1 = profSp1.initial.native.wizards->admission.spells;
    for (std::size_t i = 0u; i < s10.size() && i < sSp1.size(); ++i) {
      if (s10[i].magnitude != sSp1[i].magnitude || s10[i].duration != sSp1[i].duration ||
          s10[i].range != sSp1[i].range || a10[i].cost != aSp1[i].cost) {
        ++spellDeltas;
      }
    }
    unsigned creatureDeltas = 0u;
    for (const auto &[spId, sp10] : profV10.dynamicSpecies) {
      const auto it = profSp1.dynamicSpecies.find(spId);
      if (it != profSp1.dynamicSpecies.end() &&
          (sp10.maximumHealth != it->second.maximumHealth ||
           sp10.hth != it->second.hth)) {
        ++creatureDeltas;
      }
    }
    require(spellDeltas > 0u || creatureDeltas > 0u,
            "3D: UK SP1 balance toggle must apply observable spell/creature balance deltas in Quick Battle");

    // Step both modes cleanly for 20 ticks.
    cs::LiveSession liveV10(enc::runtime(profV10), 17u);
    cs::LiveSession liveSp1(enc::runtime(profSp1), 17u);
    for (int t = 0; t < 20; ++t) {
      liveV10.step();
      liveSp1.step();
    }
    std::cout << "  [3D PASS] UK SP1 balance toggle in Quick Battle verified (spellDeltas="
              << spellDeltas << ", creatureDeltas=" << creatureDeltas << ").\n";
  }
}

} // namespace

int main(int argc, char **argv) {
  QApplication app(argc, argv);
  try {
    const std::filesystem::path installRoot =
        argc > 1 ? std::filesystem::path(argv[1])
                 : std::filesystem::path("working/game-clean");
    const std::string onlyArm = argc > 2 ? std::string(argv[2]) : std::string{};
    require(std::filesystem::exists(installRoot / "Realms/Greek/Greek.cfg"),
            "Install root missing Realms/Greek/Greek.cfg: " + installRoot.string());

    if (onlyArm.empty() || onlyArm == "--arm1")
      runArm1NonArmy0CampaignMaps(installRoot);
    if (onlyArm.empty() || onlyArm == "--arm2")
      runArm2NonSlot0HumanQuickBattles(installRoot);
    if (onlyArm.empty() || onlyArm == "--arm3")
      runArm3QuickBattlePermutations(installRoot);

    std::cout << "ALL NON-SLOT-0 & QUICK BATTLE PERMUTATION CHECKS PASSED!\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << ex.what() << "\n";
    return 1;
  }
}
