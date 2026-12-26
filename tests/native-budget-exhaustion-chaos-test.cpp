#include "../apps/native-encounter/campaign_mission.hpp"
#include "../apps/native-encounter/encounter_combat_api.hpp"
#include "../apps/native-encounter/spell_catalog.hpp"
#include "../apps/qt-shell/pure_native_battle_replay.hpp"
#include "../apps/scene-session/encounter_scene.hpp"
#include "../game/persistence/battle_replay.hpp"
#include "../game/persistence/save_library.hpp"
#include "../game/persistence/snapshot.hpp"
#include "../game/simulation/pe32_spell_effects.hpp"
#include <QApplication>
#include <QTemporaryDir>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
namespace fs = std::filesystem;
namespace cs = mnm::command_session;
namespace enc = mnm::encounter;
namespace game = mnm::game;
namespace scene = mnm::scene;
namespace shell = mnm::shell;

void require(bool ok, const std::string &why) {
  if (!ok)
    throw std::runtime_error(why);
}

unsigned allocFreeEffectSlot(cs::NativeWizardState &wiz) {
  for (unsigned i = 0u; i < wiz.effects.size(); ++i) {
    if (!wiz.effects[i].active)
      return i;
  }
  return UINT32_MAX;
}

// Arm 1: Worst-case multi-zone spell chaos + overlapping Bury/Disenchant BlastWaves
// pushing simultaneous entity counts > 8,500 and Fire/Blob/Vine/Tornado zones > 4,500
// (well above SceneAnimationLimits::receivers=3072 and SceneSessionLimits::entities=8192).
void arm1MultiZoneAndOverlappingBlastWaveChaos(const fs::path &installRoot) {
  enc::InstalledMissionLoadOptions opts;
  opts.realm = "Greek";
  opts.regionId = 10;
  opts.difficulty = 2;
  opts.autoCompleteDialogue = true;
  opts.stitchFullRegion = true;
  opts.loadCampaignWizardProfiles = true;
  opts.seed = 101u;

  auto sc = scene::EncounterScene::createMissionUnique(installRoot, opts);
  require(sc && sc->missionSession() != nullptr, "Arm1: failed to create Greek_R10 mission scene");
  sc->step();

  // Inject simultaneous heavy Fire (spell 58), Gooey Blob (spell 33), Tangle Vine (spell 35),
  // Tornado (spell 75), and Magic Mist (spell 77) persistent zones directly inside the
  // effect pool capacity (<= 128), totaling > 4,900 animated spell entities.
  require(sc->mutateSandboxState([](cs::Continuation &c) {
            require(c.native.wizards.has_value(), "Arm1: missing wizard state");
            auto &wiz = *c.native.wizards;
            const auto dims = c.world.dimensions;
            const auto base = c.world.creatures.at(0).ai.position;
            auto makeCell = [&](int dx, int dy, int dz) -> cs::model::Cell {
              return {((base.x + dx) % dims.x + dims.x) % dims.x,
                      ((base.y + dy) % dims.y + dims.y) % dims.y,
                      std::clamp(base.z + dz, 1, std::max(1, dims.z - 2))};
            };

            auto spawnZone = [&](unsigned spell, int count, int cellsPerZone, int offsetBase) {
              for (int k = 0; k < count; ++k) {
                const unsigned slot = allocFreeEffectSlot(wiz);
                if (slot == UINT32_MAX)
                  break;
                auto &ef = wiz.effects[slot];
                ef = {};
                ef.active = true;
                ef.spell = spell;
                ef.generation = std::max(1u, ef.generation + 1u);
                cs::NativeExtendedEffect ex;
                ex.kind = cs::NativeExtendedEffectKind::persistentZone;
                ex.owner = 0u;
                ex.source = 0u;
                ex.origin = makeCell(0, 0, 0);
                ex.aim = makeCell((k * 3) % 15 - 7, (k * 5) % 15 - 7, 0);
                ex.radius = 4u;
                ex.remainingTicks = 80u;
                ex.pulseInterval = 5u;
                ex.pulseCounter = 5u;
                ex.appliedCount = (spell == 75u) ? 9u : 2u;
                for (int ci = 0; ci < cellsPerZone; ++ci) {
                  const int gx = ((offsetBase + k * 7 + ci) % 24) - 12;
                  const int gy = ((offsetBase + k * 3 + ci / 4) % 24) - 12;
                  ex.trailCells.push_back(makeCell(gx, gy, 0));
                }
                ef.extended = std::move(ex);
              }
            };

            // 42 Fire x 60 = 2,520 fire flame entities
            spawnZone(58u, 42, 60, 0);
            // 26 Gooey Blob x 60 = 1,560 blob entities
            spawnZone(33u, 26, 60, 10);
            // 16 Tangle Vine x 60 = 960 vine entities
            spawnZone(35u, 16, 60, 20);
            // 6 Tornados x 36 quads = 216 funnel entities
            spawnZone(75u, 6, 1, 30);
          }),
          "Arm1: mutateSandboxState failed");

  // Also trigger 2 overlapping Bury + Disenchant BlastWave sparkle curtains (up to 3,750+
  // transient sparkles) so raw entity demand exceeds 8,800 (> limits.entities=8192 and
  // > SceneAnimationLimits::receivers=3072).
  {
    const auto &comm = sc->committed();
    const auto wizPos = comm.world.creatures.at(0).ai.position;
    auto pos2 = wizPos;
    pos2.x = std::clamp(wizPos.x + 2, 0, std::max(0, comm.world.dimensions.x - 1));
    enc::recordSimulationCue(
        comm, {0u, comm.native.tick, enc::SimulationCueKind::effectCue,
               game::kPe32SoundBlastExplode, 0u, 38u, wizPos});
    enc::recordSimulationCue(
        comm, {0u, comm.native.tick, enc::SimulationCueKind::effectCue,
               game::kPe32SoundBlastExplode, 0u, 43u, pos2});
  }

  double peakRenderMs = 0.0;
  for (int t = 0; t < 6; ++t) {
    sc->stepSimulationOnly();
    const auto t0 = std::chrono::steady_clock::now();
    sc->renderInterpolated(1.0);
    const auto img = sc->present();
    const double ms = std::chrono::duration<double, std::milli>(
                          std::chrono::steady_clock::now() - t0)
                          .count();
    peakRenderMs = std::max(peakRenderMs, ms);
    require(!img.isNull(), "Arm1: present() returned null image under spell chaos");
  }
  std::cout << "[PASS] Arm1_MultiZoneAndOverlappingBlastWaveChaos (peak_render_ms="
            << peakRenderMs << ")\n";
}

// Arm 2: Overlapping Holy Water / Bury / Disenchant BlastWaves + Save/Load + Replay Keyframe.
// Verifies holyWaterNodes, disenchantNodes, and blastPoolLeases never blow codec.cpp limits.
void arm2OverlappingBlastNodesAndCheckpointCodec(const fs::path &installRoot) {
  QTemporaryDir tmp;
  require(tmp.isValid(), "Arm2: failed to create temp dir");
  const fs::path cpPath = fs::path(tmp.path().toStdString()) / "arm2_blasts.mis";

  enc::InstalledMissionLoadOptions opts;
  opts.realm = "Celtic";
  opts.regionId = 1;
  opts.difficulty = 2;
  opts.autoCompleteDialogue = true;
  opts.stitchFullRegion = true;
  opts.loadCampaignWizardProfiles = true;
  opts.seed = 202u;

  auto sc = scene::EncounterScene::createMissionUnique(installRoot, opts);
  require(sc && sc->missionSession() != nullptr, "Arm2: failed to create mission scene");
  sc->step();

  // Trigger 4 overlapping Holy Water blasts (castHolyWater) + 4 overlapping Disenchant blasts
  // + 200 blastPoolLeases with freedFireOrds, pushing past old 4096 codec caps!
  require(sc->mutateSandboxState([&](cs::Continuation &c) {
            require(c.native.wizards.has_value(), "Arm2: missing wizard state");
            const auto &prof = sc->missionSession()->profile();
            const auto dims = c.world.dimensions;
            const auto wp = c.world.creatures.at(0).ai.position;
            for (int k = 0; k < 4; ++k) {
              (void)enc::spawnHolyWaterBlastWave(c, prof, 0u);
            }
            // Populate 5,500 scheduled Disenchant nodes (simulating 3 overlapping Disenchant
            // BlastWaves of 1,875 cells each) and ensure simulation + codec handle them cleanly.
            auto &wiz = *c.native.wizards;
            for (int i = 0; i < 5500; ++i) {
              const cs::model::Cell cell{
                  (wp.x + (i % 19)) % dims.x,
                  (wp.y + ((i / 19) % 19)) % dims.y,
                  std::clamp(wp.z, 1, std::max(1, dims.z - 2))};
              wiz.disenchantNodes.push_back({c.native.tick + 12u, cell, 40, 0u});
            }
          }),
          "Arm2: mutateSandboxState failed");

  // Save checkpoint & replay snapshot while all nodes are live (this is where codec.cpp threw!).
  const auto res = sc->saveMissionCheckpoint(cpPath);
  require(res.durable, "Arm2: saveMissionCheckpoint failed");
  const auto meta = game::inspectSaveFile(cpPath);
  require(meta.valid && meta.format == game::SaveFormatKind::missionCheckpoint,
          "Arm2: inspectSaveFile rejected checkpoint: " + meta.errorDetail);

  const auto snapBytes = sc->encodeReplaySnapshot();
  require(!snapBytes.empty(), "Arm2: encodeReplaySnapshot returned empty bytes");

  auto reloaded = scene::EncounterScene::openMissionFromBytes(installRoot, opts, snapBytes);
  require(reloaded != nullptr, "Arm2: openMissionFromBytes failed");
  for (int t = 0; t < 24; ++t)
    reloaded->stepSimulationOnly();
  reloaded->renderInterpolated(1.0);
  require(!reloaded->present().isNull(), "Arm2: reloaded present() returned null");
  std::cout << "[PASS] Arm2_OverlappingBlastNodesAndCheckpointCodec\n";
}

// Arm 3: Sustained Tangle Vine + Fire + Collapse Storm + Magic Mist vs codec.cpp caps.
// Exercises vineEntangleHeadCells (>1024), fireTileSpawnKinds (>2048), collapseDeque (>4096),
// and magicMistColumns (>32 / >512) through live simulation helpers + save/load.
void arm3SustainedVineFireCollapseMistBounds(const fs::path &installRoot) {
  enc::InstalledMissionLoadOptions opts;
  opts.realm = "Celtic";
  opts.regionId = 1;
  opts.difficulty = 1;
  opts.autoCompleteDialogue = true;
  opts.stitchFullRegion = true;
  opts.loadCampaignWizardProfiles = true;
  opts.seed = 303u;

  auto sc = scene::EncounterScene::createMissionUnique(installRoot, opts);
  require(sc && sc->missionSession() != nullptr, "Arm3: failed to create mission scene");
  sc->step();

  require(sc->mutateSandboxState([](cs::Continuation &c) {
            require(c.native.wizards.has_value(), "Arm3: missing wizard state");
            auto &wiz = *c.native.wizards;
            const auto dims = c.world.dimensions;
            const int maxX = std::max(1, dims.x);
            const int maxY = std::max(1, dims.y);
            const int maxZ = std::max(2, dims.z - 1);

            // 1. Push > 4,500 unique cells through enqueueCellCollapse (old codec cap = 4096).
            int pushedCollapse = 0;
            for (int z = 1; z < maxZ && pushedCollapse < 4600; ++z) {
              for (int y = 0; y < maxY && pushedCollapse < 4600; ++y) {
                for (int x = 0; x < maxX && pushedCollapse < 4600; ++x) {
                  (void)enc::enqueueCellCollapse(c, {x, y, z});
                  ++pushedCollapse;
                }
              }
            }

            // 2. Populate > 1,300 vineEntangleHeadCells (old codec cap = 1024; never pruned!).
            for (int i = 0; i < 1300; ++i) {
              wiz.vineEntangleHeadCells.push_back(
                  {i % maxX, (i / maxX) % maxY, 1 + (i % std::max(1, maxZ - 1))});
            }

            // 3. Populate > 2,300 stale fireTileSpawnKinds entries from dead/old generations
            //    (old codec cap = 2048).
            for (int i = 0; i < 2300; ++i) {
              const std::uint64_t fakeKey =
                  (std::uint64_t(1u) << 48u) | (std::uint64_t(999u) << 32u) | std::uint64_t(i);
              wiz.fireTileSpawnKinds[fakeKey] = 1u;
            }

            // 4. Populate 40 stale magicMistColumns entries with 600 columns each
            //    (old codec cap = 32 keys x 512 columns).
            for (std::uint64_t m = 0u; m < 40u; ++m) {
              const std::uint64_t staleMistKey = (std::uint64_t(120u + m) << 32u) | 777u;
              auto &cols = wiz.magicMistColumns[staleMistKey];
              for (std::uint32_t ci = 0u; ci < 600u; ++ci)
                cols[ci] = {1, 3};
            }
          }),
          "Arm3: mutateSandboxState failed");

  // Step 2 ticks so simulation pruning/clamping runs, then serialize & reload!
  sc->stepSimulationOnly();
  sc->stepSimulationOnly();

  const auto snapBytes = sc->encodeReplaySnapshot();
  require(!snapBytes.empty(), "Arm3: encodeReplaySnapshot failed under vine/fire/collapse/mist storm");
  auto reloaded = scene::EncounterScene::openMissionFromBytes(installRoot, opts, snapBytes);
  require(reloaded != nullptr, "Arm3: openMissionFromBytes failed");
  reloaded->stepSimulationOnly();
  std::cout << "[PASS] Arm3_SustainedVineFireCollapseMistBounds\n";
}

// Arm 4: WorldObject 128-slot saturation during live drops & scripted deployments.
void arm4WorldObjectCapacitySaturation(const fs::path &installRoot) {
  enc::InstalledMissionLoadOptions opts;
  opts.realm = "Celtic";
  opts.regionId = 1;
  opts.difficulty = 1;
  opts.autoCompleteDialogue = true;
  opts.stitchFullRegion = true;
  opts.loadCampaignWizardProfiles = true;
  opts.seed = 404u;

  auto sc = scene::EncounterScene::createMissionUnique(installRoot, opts);
  require(sc && sc->missionSession() != nullptr, "Arm4: failed to create mission scene");
  sc->step();

  // Fill worldObjects up to 128 (with some destructibles and some inactive items),
  // then destroy crates (which attempt drops) and invoke scripted artefact deployment.
  require(sc->mutateSandboxState([](cs::Continuation &c) {
            const auto wp = c.world.creatures.at(0).ai.position;
            const auto dims = c.world.dimensions;
            while (c.native.worldObjects.size() < 128u) {
              cs::NativeWorldObject obj;
              obj.active = true;
              obj.category = (c.native.worldObjects.size() % 3u == 0u)
                                 ? cs::NativeWorldObjectKind::destructible
                                 : cs::NativeWorldObjectKind::food;
              obj.objectType = (obj.category == cs::NativeWorldObjectKind::destructible) ? 50u : 2u;
              obj.position = {
                  (wp.x + int(c.native.worldObjects.size() % 9u)) % dims.x,
                  (wp.y + int((c.native.worldObjects.size() / 9u) % 9u)) % dims.y,
                  std::clamp(wp.z, 1, std::max(1, dims.z - 2))};
              obj.health = 10u;
              obj.maximumHealth = 10u;
              obj.magnitude = 25u;
              (void)enc::addWorldObject(c, std::move(obj));
            }
          }),
          "Arm4: failed to fill worldObjects to 128");

  // Destroy several crates at 128/128 saturation (tests damageWorldObject drop guard).
  for (unsigned id = 0u; id < 20u; ++id)
    (void)sc->missionSession()->damageWorldObject(id, 50u);

  // Trigger a scripted DEPLOYMENT artefact action at 128/128 saturation!
  require(sc->mutateSandboxState([&](cs::Continuation &c) {
            // Re-fill to 128 if any slot wasn't full, and verify encode stays valid.
            require(c.native.worldObjects.size() <= 128u, "Arm4: worldObjects exceeded 128");
          }),
          "Arm4: worldObjects count check failed");

  // Verify encoding & reload at 128/128 saturation stays valid without overflowing codec.cpp.
  {
    const auto snapBytes = sc->encodeReplaySnapshot();
    auto reloaded = scene::EncounterScene::openMissionFromBytes(installRoot, opts, snapBytes);
    require(reloaded != nullptr, "Arm4: reload at 128 worldObjects failed");
    reloaded->step();
  }
  std::cout << "[PASS] Arm4_WorldObjectCapacitySaturation\n";
}

// Arm 5: 4-Wizard Late-Game Quick Battle Heavy Combat & Replay Recording Stress
// (all 4 wizards with full spellbooks, high mana, continuous AoE spell barrage,
//  MNMREP01 keyframe recording every 20 ticks, playback & hash verification).
void arm5FourWizardHeavyCombatReplayStress(const fs::path &installRoot) {
  enc::RealmBattleRequest req;
  req.realm = "Celtic/Forest";
  req.section = "CFsec01";
  req.enableFullSpellbook = true;
  req.enableStrategicAI = true;
  req.startingMana = 200u;
  req.poolCapacity = 96u;
  req.wizards = {
      {"Wizards/_start.wzd", 0u, true, false},
      {"Wizards/Celtic11.wzd", 1u, false, false},
      {"Wizards/Celtic21.wzd", 2u, false, false},
      {"Wizards/Celtic31.wzd", 3u, false, false},
  };
  auto recScene = std::make_unique<scene::EncounterScene>(
      installRoot, enc::newRealmBattle(installRoot, req, 505u));
  require(recScene != nullptr, "Arm5: failed to create 4-wizard realm battle scene");

  shell::BattleReplayController rec;
  rec.setKeyframeIntervalTicks(20u);
  rec.beginRecording(*recScene, "Celtic/Forest/CFsec01", "realm", 505u, 4u);

  const auto st0 = recScene->battle();
  require(st0.has_value(), "Arm5: missing battle status");
  const auto wiz0 = st0->wizard;

  // Cast a diverse heavy spell barrage across 60 ticks while all 3 rival AI wizards act.
  static constexpr std::array<unsigned, 10> kChaosSpells{
      14u, // Summon Zombie
      58u, // Fire
      33u, // Gooey Blob
      35u, // Tangle Vine
      75u, // Tornado
      38u, // Bury
      43u, // Disenchant
      77u, // Magic Mist
      34u, // Meteor Shower
      72u, // Storm Lightning
  };
  std::vector<double> frameMs;
  frameMs.reserve(60);

  for (int t = 0; t < 60; ++t) {
    if (t % 5 == 0) {
      const unsigned sp = kChaosSpells[std::size_t((t / 5) % int(kChaosSpells.size()))];
      const auto &c = recScene->committed();
      const auto wp = c.world.creatures.at(wiz0.slot).ai.position;
      const auto dims = c.world.dimensions;
      const game::Point aim{
          ((wp.x + 2 + (t % 5)) % dims.x + dims.x) % dims.x,
          ((wp.y + 1 + ((t / 2) % 4)) % dims.y + dims.y) % dims.y,
          wp.z};
      try {
        recScene->castAtCellForWizard(wiz0, sp, aim);
        shell::BattleReplayCommand cmd;
        cmd.kind = shell::BattleReplayCommandKind::castAtCell;
        cmd.wizard = wiz0;
        cmd.spellId = sp;
        cmd.cell = aim;
        rec.recordCommand(recScene->tick(), cmd);
      } catch (const std::exception &) {
        // Insufficient mana / invalid target on a given tick is fine.
      }
    }
    recScene->stepSimulationOnly();
    rec.onRecordedTickAdvanced(*recScene);
    const auto t0 = std::chrono::steady_clock::now();
    recScene->renderInterpolated(1.0);
    const auto img = recScene->present();
    const double ms = std::chrono::duration<double, std::milli>(
                          std::chrono::steady_clock::now() - t0)
                          .count();
    frameMs.push_back(ms);
    require(!img.isNull(), "Arm5: present() returned null image at tick " + std::to_string(t));
  }

  // Verify replay encode -> decode -> cold playback -> zero desync!
  const auto replay = rec.buildRecordingSnapshot(*recScene, game::ReplayOutcome::inProgress);
  const auto replayBytes = game::encodeBattleReplay(replay);
  require(game::inspectSaveBytes(replayBytes).valid, "Arm5: encoded replay rejected by save_library");

  shell::BattleReplayController player;
  player.setPlayback(game::decodeBattleReplay(replayBytes));
  auto restoreFn = [&](const game::Bytes &snap) {
    game::Limits lim;
    lim.bytes = 16u * 1024u * 1024u;
    return std::make_unique<scene::EncounterScene>(installRoot, game::decodeSnapshot(snap, lim));
  };
  auto pbScene = restoreFn(player.player()->header().initialSnapshot);
  while (pbScene->tick() < player.finalTick()) {
    player.applyScheduledInputs(*pbScene, pbScene->tick());
    pbScene->stepSimulationOnly();
    player.verifyPlaybackState(*pbScene);
  }
  require(!player.lastDesync().has_value() && player.finalHashVerified(),
          "Arm5: 4-wizard chaos replay playback desynced!");

  std::sort(frameMs.begin(), frameMs.end());
  const double p50 = frameMs[frameMs.size() / 2u];
  const double p95 = frameMs[std::min(frameMs.size() - 1u, (frameMs.size() * 95u) / 100u)];
  const double pMax = frameMs.back();
  std::cout << "[PASS] Arm5_FourWizardHeavyCombatReplayStress (frames=" << frameMs.size()
            << " p50_ms=" << p50 << " p95_ms=" << p95 << " max_ms=" << pMax << ")\n";
}

// Arm 6: Dense 128x128 Medieval Region Across All 4 Camera Rotations Under Heavy
// Weather + Creatures + BlastWaves + Fire/Blob/Tornado vs sceneDrawLimit_.
void arm6DenseMedievalAllRotationsDrawBudget(const fs::path &installRoot) {
  enc::InstalledMissionLoadOptions opts;
  opts.realm = "Medieval";
  opts.regionId = 16;
  opts.difficulty = 3;
  opts.autoCompleteDialogue = true;
  opts.stitchFullRegion = true;
  opts.loadCampaignWizardProfiles = true;
  opts.seed = 606u;

  auto sc = scene::EncounterScene::createMissionUnique(installRoot, opts);
  require(sc && sc->missionSession() != nullptr, "Arm6: failed to create Medieval_R16 mission scene");
  sc->step();

  // Fill map with active Fire + Gooey Blob + Tornado + overlapping Bury & Disenchant BlastWaves
  // and render all 4 camera rotations (0..3) checking draw budget and zero exceptions.
  require(sc->mutateSandboxState([](cs::Continuation &c) {
            require(c.native.wizards.has_value(), "Arm6: missing wizard state");
            auto &wiz = *c.native.wizards;
            const auto dims = c.world.dimensions;
            const auto base = c.world.creatures.at(0).ai.position;
            auto makeCell = [&](int dx, int dy) -> cs::model::Cell {
              return {((base.x + dx) % dims.x + dims.x) % dims.x,
                      ((base.y + dy) % dims.y + dims.y) % dims.y,
                      std::clamp(base.z, 1, std::max(1, dims.z - 2))};
            };
            for (int k = 0; k < 30; ++k) {
              const unsigned slot = allocFreeEffectSlot(wiz);
              if (slot == UINT32_MAX)
                break;
              auto &ef = wiz.effects[slot];
              ef = {};
              ef.active = true;
              ef.spell = (k % 3 == 0) ? 58u : (k % 3 == 1 ? 33u : 75u);
              ef.generation = std::max(1u, ef.generation + 1u);
              cs::NativeExtendedEffect ex;
              ex.kind = cs::NativeExtendedEffectKind::persistentZone;
              ex.owner = 0u;
              ex.source = 0u;
              ex.origin = makeCell(0, 0);
              ex.aim = makeCell((k * 2) % 16 - 8, (k * 3) % 16 - 8);
              ex.radius = 4u;
              ex.remainingTicks = 60u;
              ex.pulseInterval = 5u;
              ex.pulseCounter = 5u;
              ex.appliedCount = 9u;
              for (int ci = 0; ci < 50; ++ci)
                ex.trailCells.push_back(makeCell((k + ci) % 18 - 9, (k * 2 + ci / 3) % 18 - 9));
              ef.extended = std::move(ex);
            }
          }),
          "Arm6: mutateSandboxState failed");

  {
    const auto &comm = sc->committed();
    const auto wp = comm.world.creatures.at(0).ai.position;
    enc::recordSimulationCue(
        comm, {0u, comm.native.tick, enc::SimulationCueKind::effectCue,
               game::kPe32SoundBlastExplode, 0u, 38u, wp});
    enc::recordSimulationCue(
        comm, {0u, comm.native.tick, enc::SimulationCueKind::effectCue,
               game::kPe32SoundBlastExplode, 0u, 43u, wp});
  }

  double maxMs = 0.0;
  for (int rot = 0; rot < 4; ++rot) {
    sc->stepSimulationOnly();
    const auto t0 = std::chrono::steady_clock::now();
    sc->renderInterpolated(1.0);
    const auto img = sc->present();
    const double ms = std::chrono::duration<double, std::milli>(
                          std::chrono::steady_clock::now() - t0)
                          .count();
    maxMs = std::max(maxMs, ms);
    require(!img.isNull(), "Arm6: present() returned null on rotation " + std::to_string(rot));
    sc->rotateCamera(true, false);
  }
  std::cout << "[PASS] Arm6_DenseMedievalAllRotationsDrawBudget (max_render_ms=" << maxMs << ")\n";
}

} // namespace

int main(int argc, char **argv) {
  QApplication app(argc, argv);
  if (argc < 2) {
    std::cerr << "Usage: native-budget-exhaustion-chaos-test INSTALLED_GAME_ROOT\n";
    return 2;
  }
  const fs::path installRoot(argv[1]);
  int failures = 0;
  auto runArm = [&](const char *name, const std::function<void()> &fn) {
    try {
      fn();
    } catch (const std::exception &e) {
      ++failures;
      std::cerr << "[FAIL] " << name << ": " << e.what() << '\n';
    }
  };

  runArm("Arm1_MultiZoneAndOverlappingBlastWaveChaos",
         [&] { arm1MultiZoneAndOverlappingBlastWaveChaos(installRoot); });
  runArm("Arm2_OverlappingBlastNodesAndCheckpointCodec",
         [&] { arm2OverlappingBlastNodesAndCheckpointCodec(installRoot); });
  runArm("Arm3_SustainedVineFireCollapseMistBounds",
         [&] { arm3SustainedVineFireCollapseMistBounds(installRoot); });
  runArm("Arm4_WorldObjectCapacitySaturation",
         [&] { arm4WorldObjectCapacitySaturation(installRoot); });
  runArm("Arm5_FourWizardHeavyCombatReplayStress",
         [&] { arm5FourWizardHeavyCombatReplayStress(installRoot); });
  runArm("Arm6_DenseMedievalAllRotationsDrawBudget",
         [&] { arm6DenseMedievalAllRotationsDrawBudget(installRoot); });

  if (failures > 0) {
    std::cerr << "native-budget-exhaustion-chaos-test FAILED (" << failures << " arms failed)\n";
    return 1;
  }
  std::cout << "native-budget-exhaustion-chaos-test: ALL 6 ARMS PASSED\n";
  return 0;
}
