#include "../apps/scene-session/battle_viewer.hpp"
#include "../apps/scene-session/encounter_hud_adapter.hpp"
#include "../apps/scene-session/encounter_scene.hpp"
#include "../apps/native-encounter/encounter.hpp"
#include <QApplication>
#include <QPainter>
#include <array>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace mnm;

void require(bool condition, const char *message) {
  if (!condition)
    throw std::runtime_error(message);
}

double nonBlackFraction(const QImage &img) {
  if (img.isNull() || img.width() <= 0 || img.height() <= 0)
    return 0.0;
  const QImage rgb = img.convertToFormat(QImage::Format_RGBA8888);
  std::size_t lit = 0;
  const std::size_t total = std::size_t(rgb.width()) * std::size_t(rgb.height());
  for (int y = 0; y < rgb.height(); ++y) {
    const auto *row = rgb.constScanLine(y);
    for (int x = 0; x < rgb.width(); ++x) {
      if (row[x * 4 + 0] > 4 || row[x * 4 + 1] > 4 || row[x * 4 + 2] > 4)
        ++lit;
    }
  }
  return double(lit) / double(total);
}

} // namespace

int main(int argc, char **argv) try {
  QApplication app(argc, argv);
  require(argc == 2, "usage: realm-battle-scene-test INSTALL_ROOT");
  const std::filesystem::path install(argv[1]);
  const auto started = std::chrono::steady_clock::now();

  // 1. Render, cast dynamic summons, build HUD, paint overlays, and cold-reopen
  //    across Celtic, Greek, and Medieval realms in EncounterScene.
  struct RealmSceneCase {
    const char *realm;
    const char *section;
    std::vector<unsigned> roster;
    std::vector<unsigned> casts;
    unsigned seed;
  };
  const std::vector<RealmSceneCase> cases = {
      {"Celtic/Forest", "CFsec01", encounter::ordinaryGroundSpecies(), {1, 2, 5, 7, 21}, 17},
      {"Greek/Plains", "GPsec01", {2, 5, 16, 19}, {2, 16}, 29},
      {"Medieval/Camelot", "MCsec00", {1, 5, 7, 21}, {7, 21}, 41},
  };

  unsigned totalFrames = 0, totalCasts = 0, totalPowerSites = 0;
  for (const auto &rc : cases) {
    encounter::RealmBattleRequest req;
    req.realm = rc.realm;
    req.section = rc.section;
    req.summonRoster = rc.roster;
    req.poolCapacity = 12;
    req.startingMana = 400;
    req.humanPlayer = true;
    auto state = encounter::newRealmBattle(install, req, rc.seed);
    scene::EncounterScene scene(install, std::move(state));

    const auto status = scene.battle();
    require(status.has_value(), "realm battle scene missing BattleStatus");
    require(status->enemyWizardSlot == 1, "expected MNMBAT01 enemy wizard at slot 1");
    require(status->realmLabel == std::string(rc.realm) + "/" + rc.section,
            "realm label mismatch");
    require(status->summonSpells.size() == rc.roster.size(),
            "summon spell count mismatch");
    require(!status->realmPowerSites.empty(), "expected MPS power sites");
    totalPowerSites += unsigned(status->realmPowerSites.size());

    const auto img0 = scene.present();
    require(img0.width() == 1120 && img0.height() == 640, "unexpected viewport size");
    require(nonBlackFraction(img0) > 0.15, "rendered realm scene frame is mostly blank");

    // Cast dynamic multi-species summons live through EncounterScene.
    for (unsigned sp : rc.casts) {
      scene.cast(status->wizard, sp);
      ++totalCasts;
    }

    // Step and rotate camera to prove multi-view rendering across species.
    for (unsigned t = 0; t < 4; ++t) {
      scene.step();
      ++totalFrames;
    }
    scene.rotateCamera(true);
    auto imgRot = scene.present();
    require(nonBlackFraction(imgRot) > 0.15, "rotated realm scene frame is blank");

    // Verify HUD snapshot & overlay painting.
    scene::EncounterHudViewState view;
    view.revision = 1;
    view.mode = encounter::BattleMode::roster;
    view.commanderEnabled = true;
    view.selection = {status->wizard};
    const auto hud = scene::buildEncounterHudSnapshot(scene, view);
    require(hud.wizard.spells.size() == rc.roster.size() + 3,
            "HUD spell count should equal roster summons + Blood Lust + Cure + Magic Sphere");
    require(hud.placesOfPower.size() == status->realmPowerSites.size(),
            "HUD placesOfPower count mismatch");
    require(hud.wizard.enemyWizardMaxHealth ==
                scene.committed().world.creatures.at(1).ai.maximumHealth,
            "HUD enemy wizard max health mismatch");
    {
      QPainter painter(&imgRot);
      scene::paintEncounterOverlays(painter, scene, view.selection, view.mode);
    }

    // Save & cold-reopen via EncounterScene::open().
    const auto tmpSave =
        std::filesystem::temp_directory_path() /
        ("mnm_realm_scene_" + std::string(rc.section) + ".mnw");
    const auto saved = scene.save(tmpSave);
    require(saved.durable, "realm scene save failed");
    auto reopened = scene::EncounterScene::open(install, tmpSave);
    std::filesystem::remove(tmpSave);
    const auto reStatus = reopened.battle();
    require(reStatus.has_value() && reStatus->realmLabel == status->realmLabel &&
                reopened.tick() == scene.tick() &&
                reStatus->mana == scene.battle()->mana,
            "reopened realm scene diverged");
    reopened.step();
    require(nonBlackFraction(reopened.present()) > 0.15,
            "reopened realm scene rendered blank");
  }

  // 2. Non-wizard MNMMAP01 skirmish opens and renders cleanly in EncounterScene.
  {
    encounter::RealmMapRequest mapReq;
    mapReq.realm = "Celtic/Swamp";
    mapReq.section = "CSsec00";
    auto mapBytes = encounter::loadRealmMapSkirmishInputs(
        install, mapReq, {{3, 0}, {19, 0}, {16, 1}, {21, 1}});
    auto mapProfile = encounter::decodeInputs(mapBytes);
    auto mapState = encounter::createLive(mapProfile, 17).exportState();
    scene::EncounterScene mapScene(install, std::move(mapState));
    require(!mapScene.battle().has_value(), "MNMMAP01 skirmish should not report wizard battle");
    require(nonBlackFraction(mapScene.present()) > 0.15, "MNMMAP01 frame is blank");
    for (unsigned t = 0; t < 4; ++t) {
      mapScene.step();
      ++totalFrames;
    }
  }

  // 3. BattleViewer interactive widget initializes cleanly for BOTH
  //    MNMBAT01 RealmBattleRequest and legacy BattleMode::roster.
  {
    encounter::RealmBattleRequest req;
    req.realm = "Celtic/Forest";
    req.section = "CFsec01";
    req.summonRoster = encounter::ordinaryGroundSpecies();
    req.humanPlayer = true;
    scene::BattleViewer viewer(install, {}, encounter::BattleMode::roster, 17, req);
    viewer.setCommander(true);
    require(viewer.windowTitle().contains("Celtic/Forest/CFsec01"),
            "BattleViewer window title missing realm label");
    const auto status = viewer.session().battle();
    require(status.has_value() && status->summonSpells.size() == 9,
            "BattleViewer session missing all 9 ground summon spells");

    scene::BattleViewer legacy(install, {}, encounter::BattleMode::roster, 17);
    legacy.setCommander(true);
    const auto legacyStatus = legacy.session().battle();
    require(legacyStatus.has_value() && legacyStatus->enemyWizardSlot == 3 &&
                legacyStatus->roster && legacyStatus->realmLabel.empty(),
            "legacy BattleViewer roster regression");
  }

  // 4. Stage S5 + S6 full spellbook, all 23 species, alignment balance,
  //    cast windup/interruption, ground-targeted casts, extended effects
  //    (Fireball, Chain Lightning, Fire hazard, Totem, Meteor Shower, Bury
  //    terrain update, Invisibility, Gorgon Stare, Levitate), and map items.
  {
    encounter::RealmBattleRequest req;
    req.realm = "Celtic/Forest";
    req.section = "CFsec01";
    req.summonRoster = encounter::allCreatureSpecies();
    req.poolCapacity = 24;
    req.startingMana = 600;
    req.humanPlayer = true;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = true;
    req.defaultCastWindup = 3;
    req.talismans = {5u, 5u, 5u};
    req.playerControlLimit = 14u;
    std::array<int, 63> customAssign{};
    customAssign.fill(-1);
    customAssign[0] = 2;  // Law slot 0 -> Mandrake
    customAssign[21] = 5; // Neutral slot 0 -> Bat Wing
    customAssign[42] = 3; // Chaos slot 0 -> Dragon Scale
    req.playerTalismanAssignments = customAssign;
    req.grantIngredients = {1, 2, 3, 5, 6, 7, 8, 12, 13, 14, 15, 16, 17, 18};
    req.extraSpells = {33, 34, 38, 43, 46, 52, 54, 55, 58, 65, 69, 70,
                       71, 72, 74, 78, 80, 82, 83, 84, 85, 86, 87, 88, 91};
    auto state = encounter::newRealmBattle(install, req, 19);
    scene::EncounterScene s6Scene(install, std::move(state));

    const auto st0 = s6Scene.battle();
    require(st0.has_value() && st0->spellbookEnabled,
            "S6 scene missing spellbookEnabled in BattleStatus");
    require(st0->controlLimit == 14u && st0->talismanAssignments[0] == 2 &&
                st0->talismanAssignments[21] == 5 && st0->talismanAssignments[42] == 3,
            "MNMBAT01 custom playerControlLimit/playerTalismanAssignments not applied");
    require(st0->summonSpells.size() == 23,
            "S5+S6 scene should expose all 23 creature summons");
    require(st0->learnedSpells.size() >= 45,
            "S5+S6 scene should expose full learned spellbook");
    require(st0->talismanCounts[0] == 5 && st0->talismanCounts[1] == 5 &&
                st0->talismanCounts[2] == 5,
            "S6 talisman counts mismatch");

    // Verify real installed sprite art atlas decoded cleanly from Sprites/*.spr + portraits.
    const auto &art = s6Scene.artAtlas();
    require(!art.spellIcons.empty() && !art.creaturePortraits.empty() &&
                !art.wizardPortrait.isNull() && !art.manaShardFrames.empty() &&
                !art.magicItemFrames.empty(),
            "EncounterArtAtlas failed to decode installed Sprites/*.spr / WizardFace0.JPG");

    // Verify HUD snapshot exposes spellbook, talismans, alignment, ground targets,
    // real sprite portraits/icons, and fog-of-war minimap visibility.
    scene::EncounterHudViewState view;
    view.revision = 1;
    view.mode = encounter::BattleMode::roster;
    view.commanderEnabled = true;
    view.selection = {st0->wizard};
    const auto hud0 = scene::buildEncounterHudSnapshot(s6Scene, view);
    require(hud0.wizard.spellbookEnabled, "HUD snapshot missing spellbookEnabled");
    require(hud0.wizard.talismans.size() == 3, "HUD snapshot missing 3 talismans");
    require(!hud0.wizard.portrait.isNull(), "HUD wizard portrait missing WizardFace0.JPG");
    const auto mapDims = s6Scene.committed().world.dimensions;
    require(hud0.minimap.visibility.size() == std::size_t(mapDims.x) * std::size_t(mapDims.y),
            "HUD minimap FoW visibility grid size mismatch");
    std::size_t visCells = 0, unexploredCells = 0;
    for (std::uint8_t v : hud0.minimap.visibility) {
      if (v == 2u)
        ++visCells;
      else if (v == 0u)
        ++unexploredCells;
    }
    require(visCells > 20 && unexploredCells > 20,
            "HUD minimap FoW should have both visible cells near wizard and unexplored cells");
    bool sawPlayerUnitPortrait = false;
    bool leakedHiddenEnemy = false;
    for (const auto &u : hud0.units) {
      if (u.id.slot == 0 && !u.portrait.isNull())
        sawPlayerUnitPortrait = true;
      if (u.id.slot == 1) {
        const auto &enemyAi = s6Scene.committed().world.creatures.at(1).ai;
        const std::size_t eIdx =
            std::size_t(enemyAi.position.y) * std::size_t(mapDims.x) + std::size_t(enemyAi.position.x);
        const bool enemyCellVisible =
            eIdx < hud0.minimap.visibility.size() && hud0.minimap.visibility[eIdx] == 2u;
        if (!enemyAi.visible[0] && !enemyCellVisible)
          leakedHiddenEnemy = true;
      }
    }
    require(sawPlayerUnitPortrait, "HUD player wizard unit missing portrait");
    require(!leakedHiddenEnemy, "HUD leaked hidden enemy wizard outside fog of war");
    bool sawBuryGround = false, sawDragon = false, sawSpellIcon = false;
    for (const auto &sp : hud0.wizard.spells) {
      if (!sp.icon.isNull())
        sawSpellIcon = true;
      if (sp.spellId == 38 && sp.targetsGround)
        sawBuryGround = true;
      if (sp.spellId == 18)
        sawDragon = true;
    }
    require(sawBuryGround && sawDragon && sawSpellIcon,
            "HUD spellbook missing Bury ground-target, Summon Dragon, or SplIcons.spr icon");

    // Cast Summon Griffin (4) with 3-tick windup -> verify pendingCast visible in HUD,
    // then step until cast completes.
    s6Scene.cast(st0->wizard, 4);
    const auto stWindup = s6Scene.battle();
    require(stWindup.has_value() && stWindup->pendingCast.has_value() &&
                stWindup->pendingCast->spellId == 4 &&
                stWindup->pendingCast->remainingTicks == 3,
            "pending cast windup not exposed in BattleStatus");
    const auto hudWindup = scene::buildEncounterHudSnapshot(s6Scene, view);
    require(hudWindup.wizard.pendingCast.has_value() &&
                hudWindup.wizard.pendingCast->spellId == 4,
            "pending cast windup not exposed in HudSnapshot");
    for (unsigned t = 0; t < 4; ++t) {
      s6Scene.step();
      ++totalFrames;
    }
    require(!s6Scene.battle()->pendingCast.has_value(),
            "Summon Griffin windup did not finish");

    // Cast Invisibility (85) on our wizard and step through windup -> check status in HUD.
    s6Scene.cast(st0->wizard, 85, st0->wizard);
    for (unsigned t = 0; t < 4; ++t) {
      s6Scene.step();
      ++totalFrames;
    }
    const auto hudInvis = scene::buildEncounterHudSnapshot(s6Scene, view);
    bool sawInvisStatus = false;
    for (const auto &u : hudInvis.units) {
      if (u.id.slot == 0) {
        for (const auto &s : u.statuses)
          if (s.id == QStringLiteral("invisibility"))
            sawInvisStatus = true;
      }
    }
    require(sawInvisStatus, "Invisibility status not exposed on wizard in HUD");

    // Cast ground-targeted Fire (58), Totem of Life (69), and Bury (38) near wizard.
    const auto wizPos = s6Scene.committed().world.creatures.at(0).ai.position;
    const auto dims = s6Scene.committed().world.dimensions;
    const game::Point nearGround{
        std::clamp(wizPos.x + 2, 1, std::max(1, dims.x - 2)),
        std::clamp(wizPos.y, 1, std::max(1, dims.y - 2)),
        wizPos.z};
    s6Scene.castAtCell(st0->wizard, 58, nearGround);
    for (unsigned t = 0; t < 4; ++t) {
      s6Scene.step();
      ++totalFrames;
    }
    const game::Point totemCell{
        std::clamp(wizPos.x, 1, std::max(1, dims.x - 2)),
        std::clamp(wizPos.y + 2, 1, std::max(1, dims.y - 2)),
        wizPos.z};
    s6Scene.castAtCell(st0->wizard, 69, totemCell);
    for (unsigned t = 0; t < 4; ++t) {
      s6Scene.step();
      ++totalFrames;
    }
    const game::Point buryCell{
        std::clamp(wizPos.x + 1, 1, std::max(1, dims.x - 2)),
        std::clamp(wizPos.y + 1, 1, std::max(1, dims.y - 2)),
        wizPos.z};
    const unsigned editsBefore = s6Scene.battle()->terrainEdits;
    s6Scene.castAtCell(st0->wizard, 38, buryCell);
    for (unsigned t = 0; t < 5; ++t) {
      s6Scene.step();
      ++totalFrames;
    }
    require(s6Scene.battle()->terrainEdits > editsBefore,
            "Bury ground cast did not increment terrainEdits");

    // Render frame & verify pure-native GPU Spell VFX + GPU Feathered FOW directly
    // on the SceneRenderer canvas (WITHOUT QPainter overlays) and zero GPU readbacks!
    {
      const auto statsBeforeGpu = s6Scene.renderStats();
      auto gpuFrame = s6Scene.presentGpu();
      require(!gpuFrame.size().isEmpty(), "S5+S6 GPU-direct frame is empty");
      require(s6Scene.renderStats().rgbaReadbacks == statsBeforeGpu.rgbaReadbacks,
              "GPU-direct presentGpu with Spell VFX and FOW triggered unexpected CPU readbacks");
    }
    const auto vfxStats = s6Scene.lastVfxStats();
    require(vfxStats.groundRings >= 2u && vfxStats.vfxDraws > 0u,
            "Active Fire/Totem spells did not emit GPU Spell VFX draws");
    require(vfxStats.fowDraws > 0u,
            "Active ownerVisibility did not emit GPU in-world Fog-of-War draws");

    // Compare present() with GPU VFX on vs off (without QPainter overlays):
    // additive VFX must measurably brighten pixels on the rendered RGB565 canvas.
    const auto imgVfxOn = s6Scene.present();
    require(nonBlackFraction(imgVfxOn) > 0.15, "S5+S6 spellbook scene frame is blank");
    s6Scene.setInWorldSpellVfx(false);
    const auto imgVfxOff = s6Scene.present();
    require(s6Scene.lastVfxStats().vfxDraws == 0u,
            "Disabling inWorldSpellVfx should emit 0 VFX draws");
    std::size_t brightenedByVfx = 0;
    for (int y = 0; y < imgVfxOn.height(); ++y) {
      const auto *rowOn = reinterpret_cast<const QRgb *>(imgVfxOn.constScanLine(y));
      const auto *rowOff = reinterpret_cast<const QRgb *>(imgVfxOff.constScanLine(y));
      for (int x = 0; x < imgVfxOn.width(); ++x) {
        const int sumOn = qRed(rowOn[x]) + qGreen(rowOn[x]) + qBlue(rowOn[x]);
        const int sumOff = qRed(rowOff[x]) + qGreen(rowOff[x]) + qBlue(rowOff[x]);
        if (sumOn > sumOff + 12)
          ++brightenedByVfx;
      }
    }
    require(brightenedByVfx > 200u,
            "GPU additive Spell VFX did not measurably brighten the rendered canvas");

    // Compare present() with GPU FOW on vs off: unexplored regions must be
    // measurably darkened while visible pixels around the wizard stay untouched.
    s6Scene.setInWorldSpellVfx(true);
    s6Scene.setInWorldFogOfWar(false);
    const auto imgFowOff = s6Scene.present();
    require(s6Scene.lastVfxStats().fowDraws == 0u,
            "Disabling inWorldFogOfWar should emit 0 FOW draws");
    s6Scene.setInWorldFogOfWar(true);
    const auto imgFowOn = s6Scene.present();
    std::size_t darkenedByFow = 0;
    std::size_t untouchedCenter = 0;
    const int cx = imgFowOn.width() / 2;
    const int cy = imgFowOn.height() / 2;
    for (int y = 0; y < imgFowOn.height(); ++y) {
      const auto *rowOn = reinterpret_cast<const QRgb *>(imgFowOn.constScanLine(y));
      const auto *rowOff = reinterpret_cast<const QRgb *>(imgFowOff.constScanLine(y));
      for (int x = 0; x < imgFowOn.width(); ++x) {
        const int sumOn = qRed(rowOn[x]) + qGreen(rowOn[x]) + qBlue(rowOn[x]);
        const int sumOff = qRed(rowOff[x]) + qGreen(rowOff[x]) + qBlue(rowOff[x]);
        if (sumOn + 16 < sumOff)
          ++darkenedByFow;
        if (std::abs(x - cx) <= 24 && std::abs(y - cy) <= 24 && rowOn[x] == rowOff[x])
          ++untouchedCenter;
      }
    }
    require(darkenedByFow > 2000u,
            "GPU in-world Fog-of-War did not measurably darken unexplored terrain");
    require(untouchedCenter > 2000u,
            "GPU in-world Fog-of-War unexpectedly altered visible pixels around the wizard");

    // Paint HUD/sprite overlays atop the GPU-VFX+FOW frame.
    auto imgS6 = imgFowOn;
    {
      QPainter painter(&imgS6);
      scene::paintEncounterOverlays(painter, s6Scene, view.selection, view.mode);
    }

    // Cold-save & reopen S5+S6 spellbook scene cleanly.
    const auto tmpS6 =
        std::filesystem::temp_directory_path() / "mnm_realm_s5s6_spellbook.mnw";
    require(s6Scene.save(tmpS6).durable, "S5+S6 spellbook save failed");
    auto reopenedS6 = scene::EncounterScene::open(install, tmpS6);
    std::filesystem::remove(tmpS6);
    require(reopenedS6.battle().has_value() && reopenedS6.battle()->spellbookEnabled &&
                reopenedS6.battle()->controlLimit == 14u &&
                reopenedS6.battle()->talismanAssignments[0] == 2 &&
                reopenedS6.battle()->talismanAssignments[21] == 5 &&
                reopenedS6.battle()->talismanAssignments[42] == 3 &&
                reopenedS6.tick() == s6Scene.tick(),
            "reopened S5+S6 spellbook scene diverged");
    reopenedS6.step();
    require(nonBlackFraction(reopenedS6.present()) > 0.15,
            "reopened S5+S6 spellbook frame is blank");
  }

  // 5. Stage S7b scripted campaign mission ("The Forest of Pain", Celtic Region 1)
  //    inside EncounterScene: dormant rival wizard, Spellbox loadout, Hermes
  //    dialogue pause + real installed portrait, mid-dialogue MNMMIS01 cold
  //    checkpoint save/reopen, dialogue acknowledgement, portal overlay, and victory.
  {
    encounter::InstalledMissionLoadOptions mopts;
    mopts.realm = "Celtic";
    mopts.regionId = 1;
    mopts.difficulty = 1;
    mopts.seed = 23;
    mopts.autoCompleteDialogue = false;
    mopts.startEnemyWizardDormant = true;
    mopts.startingMana = 300;
    mopts.defaultCastWindup = 2;
    mopts.talismans = std::array<unsigned, 3>{2u, 2u, 2u};
    mopts.grantIngredients = {2u, 3u, 5u};
    mopts.extraSpells = {38u};
    std::array<int, 63> missionAssign{};
    missionAssign.fill(-1);
    missionAssign[0] = 2;
    missionAssign[21] = 5;
    missionAssign[42] = 3;
    mopts.playerTalismanAssignments = missionAssign;
    mopts.playerControlLimit = 14u;

    auto mScene = scene::EncounterScene::createMission(install, mopts);
    require(mScene.isCampaignMission(), "EncounterScene::createMission did not enable mission mode");
    const auto mst0 = mScene.missionStatus();
    require(mst0.has_value() && mst0->regionName.find("The Forest of Pain") != std::string::npos &&
                mst0->outcome == encounter::MissionOutcome::inProgress,
            "expected Celtic Region 1 The Forest of Pain in progress");
    const auto mb0 = mScene.battle();
    require(mb0.has_value() && mb0->result == scene::BattleResult::playing &&
                mb0->controlLimit == 14u && mb0->talismanAssignments[21] == 5,
            "scripted mission battle should stay playing with dormant rival and custom loadout");
    require(nonBlackFraction(mScene.present()) > 0.15, "mission initial frame is blank");

    // Step until Hermes's EVENT_3 scripted dialogue pauses the mission (~tick 100).
    std::uint32_t hermesEventId = 0;
    for (unsigned t = 0; t < 130; ++t) {
      mScene.step();
      ++totalFrames;
      if (const auto ms = mScene.missionStatus(); ms && ms->pausedForDialogue && ms->pendingDialogue) {
        hermesEventId = ms->pendingDialogue->eventId;
        break;
      }
    }
    require(hermesEventId != 0, "Forest of Pain Hermes dialogue did not trigger within 130 ticks");

    scene::EncounterHudViewState mView;
    mView.revision = 1;
    mView.mode = encounter::BattleMode::roster;
    mView.commanderEnabled = true;
    mView.selection = {mb0->wizard};
    const auto mHud = scene::buildEncounterHudSnapshot(mScene, mView);
    require(mHud.missionTitle.contains(QStringLiteral("The Forest of Pain")),
            "mission HUD title missing region name");
    require(mHud.dialogue.has_value() && mHud.dialogue->speaker == QStringLiteral("Hermes") &&
                !mHud.dialogue->text.isEmpty() && !mHud.dialogue->portrait.isNull(),
            "mission HUD missing Hermes dialogue text or installed Portraits/800x600 portrait");
    require(mHud.paused && mHud.objectives.size() >= 3,
            "mission HUD should pause on dialogue and populate scripted objectives");

    // Save mid-dialogue MNMMIS01 checkpoint & cold-reopen via EncounterScene::openMission.
    const auto tmpMission =
        std::filesystem::temp_directory_path() / "mnm_forest_of_pain_mid_dialogue.mnw";
    require(mScene.save(tmpMission).durable && encounter::isMissionCheckpointFile(tmpMission),
            "mission checkpoint save failed or missing MNMMIS01 magic");
    auto reopenedMission = scene::EncounterScene::openMission(install, mopts, tmpMission);
    std::filesystem::remove(tmpMission);
    const auto reMs = reopenedMission.missionStatus();
    require(reMs.has_value() && reMs->pausedForDialogue && reMs->pendingDialogue &&
                reMs->pendingDialogue->eventId == hermesEventId &&
                reopenedMission.tick() == mScene.tick(),
            "reopened MNMMIS01 mission diverged on mid-dialogue state");

    // Acknowledge Hermes dialogue -> simulation resumes cleanly.
    require(reopenedMission.acknowledgeMissionDialogue(hermesEventId),
            "acknowledgeMissionDialogue failed");
    require(!reopenedMission.missionStatus()->pausedForDialogue,
            "mission stayed paused after acknowledging Hermes dialogue");
    const auto tickAfterAck = reopenedMission.tick();
    reopenedMission.step();
    ++totalFrames;
    require(reopenedMission.tick() > tickAfterAck,
            "mission tick did not advance after acknowledging dialogue");

    // Render overlays & verify portal exit transitions mission + HUD to victory.
    auto mImg = reopenedMission.present();
    require(nonBlackFraction(mImg) > 0.15, "reopened mission frame is blank");
    {
      QPainter painter(&mImg);
      scene::paintEncounterOverlays(painter, reopenedMission, mView.selection, mView.mode);
    }
    require(reopenedMission.missionSession()->exitActorThroughPortal("Cornelius"),
            "Cornelius portal exit failed");
    require(reopenedMission.battle()->result == scene::BattleResult::victory,
            "mission victory not reflected in BattleStatus");
    const auto mHudWin = scene::buildEncounterHudSnapshot(reopenedMission, mView);
    require(mHudWin.outcome == hud::BattleOutcome::victory &&
                mHudWin.outcomeTitle.contains(QStringLiteral("The Forest of Pain")),
            "mission victory not reflected in HudSnapshot");
  }

  // 6. Multi-wizard (4-wizard 2v2 Teams & 8-wizard FFA) on installed stitched
  //    Multiplayer.cfg region directly in EncounterScene + 8-faction HUD/overlays.
  {
    const auto mpRegions = encounter::listMultiplayerRegions(install);
    require(!mpRegions.empty(), "Expected installed Multiplayer.cfg regions");
    const unsigned mpId = mpRegions.front().id;

    // 6a. 4-wizard 2v2 Team battle on Multiplayer/REGION<id>
    encounter::RealmBattleRequest req4;
    req4.realm = "Multiplayer";
    req4.regionId = mpId;
    req4.regionSeed = 41;
    req4.summonRoster = {1u, 2u, 4u, 7u, 11u, 17u, 19u};
    req4.poolCapacity = 24u;
    req4.startingMana = 200u;
    req4.enableFullSpellbook = true;
    req4.enableStrategicAI = true;
    req4.wizards = {
        {"", 0u, true, false},
        {"", 1u, false, false},
        {"", 0u, false, false}, // Allied teammate on Team 0
        {"", 1u, false, false},
    };
    scene::EncounterScene scene4(install, encounter::newRealmBattle(install, req4, 41u));
    const auto st4 = scene4.battle();
    require(st4.has_value() && st4->result == scene::BattleResult::playing &&
                st4->wizards.size() == 4u && st4->livingWizards == 4u &&
                st4->survivingFactions == 2u &&
                st4->wizards[0].team == 0u && st4->wizards[1].team == 1u &&
                st4->wizards[2].team == 0u && st4->wizards[3].team == 1u,
            "4-wizard 2v2 Multiplayer EncounterScene status mismatch");

    scene::EncounterHudViewState view4;
    view4.revision = 1;
    view4.mode = encounter::BattleMode::roster;
    view4.commanderEnabled = true;
    view4.selection = {st4->wizard};
    const auto hud4 = scene::buildEncounterHudSnapshot(scene4, view4);
    bool sawTeammateFriendly = false;
    for (const auto &u : hud4.units) {
      if (u.id.slot == 2u && u.faction == hud::Faction::friendly)
        sawTeammateFriendly = true;
    }
    require(sawTeammateFriendly, "Allied teammate wizard #2 should appear friendly in HUD");
    require(!hud4.objectives.empty() &&
                hud4.objectives.front().text.contains(QStringLiteral("rivals")),
            "Multi-wizard HUD primary objective should report rival count");

    for (unsigned t = 0; t < 3; ++t) {
      scene4.step();
      ++totalFrames;
    }
    auto img4 = scene4.present();
    require(nonBlackFraction(img4) > 0.15, "4-wizard stitched Multiplayer scene frame is blank");
    {
      QPainter painter(&img4);
      scene::paintEncounterOverlays(painter, scene4, view4.selection, view4.mode);
    }

    // Cold-save & reopen 4-wizard stitched Multiplayer scene.
    const auto tmpMp4 =
        std::filesystem::temp_directory_path() / "mnm_multiplayer_4wiz_2v2.mnw";
    require(scene4.save(tmpMp4).durable, "4-wizard Multiplayer save failed");
    auto reopened4 = scene::EncounterScene::open(install, tmpMp4);
    std::filesystem::remove(tmpMp4);
    const auto reSt4 = reopened4.battle();
    require(reSt4.has_value() && reSt4->wizards.size() == 4u &&
                reSt4->wizards[2].team == 0u && reopened4.tick() == scene4.tick(),
            "reopened 4-wizard Multiplayer scene diverged");

    // 6b. 8-wizard FFA on Multiplayer/REGION<id>
    encounter::RealmBattleRequest req8;
    req8.realm = "Multiplayer";
    req8.regionId = mpId;
    req8.regionSeed = 88;
    req8.summonRoster = {1u, 2u, 3u, 5u, 7u, 17u, 19u};
    req8.poolCapacity = 32u;
    req8.startingMana = 150u;
    req8.enableStrategicAI = true;
    for (unsigned w = 0u; w < 8u; ++w)
      req8.wizards.push_back({"", w, w == 0u, false});
    scene::EncounterScene scene8(install, encounter::newRealmBattle(install, req8, 88u));
    const auto st8 = scene8.battle();
    require(st8.has_value() && st8->result == scene::BattleResult::playing &&
                st8->wizards.size() == 8u && st8->livingWizards == 8u &&
                st8->survivingFactions == 8u,
            "8-wizard FFA Multiplayer EncounterScene status mismatch");
    for (unsigned t = 0; t < 2; ++t) {
      scene8.step();
      ++totalFrames;
    }
    require(nonBlackFraction(scene8.present()) > 0.15,
            "8-wizard FFA Multiplayer scene frame is blank");
  }

  const auto totalMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::steady_clock::now() - started)
                           .count();
  std::cout << "realm-battle-scene-test PASS: realms=3 mnmmap01=CSsec00 battle_viewer=ok s5_s6_spellbook=ok s7b_mission=ok multi_wizard_mp=ok"
            << " casts=" << totalCasts
            << " power_sites=" << totalPowerSites
            << " frames=" << totalFrames
            << " total_ms=" << totalMs << '\n';
  return 0;
} catch (const std::exception &error) {
  std::cerr << "realm-battle-scene-test FAIL: " << error.what() << '\n';
  return 1;
}
