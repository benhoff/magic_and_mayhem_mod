#include "../apps/command-session/native_geometry.hpp"
#include "../apps/scene-session/battle_viewer.hpp"
#include "../apps/scene-session/encounter_hud_adapter.hpp"
#include "../apps/scene-session/encounter_scene.hpp"
#include "../apps/scene-session/native_source.hpp"
#include "../apps/native-encounter/encounter.hpp"
#include "../apps/native-encounter/encounter_cues.hpp"
#include "../assets/effect_animation_catalog.hpp"
#include "../game/simulation/pe32_spell_parity.hpp"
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

    require(s6Scene.printFxCatalog().programs.size() == 17u,
            "EncounterScene failed to load all 17 PrintFX programs from CFG/Encrypted/printfx.cfg");
    require(s6Scene.effectTypeCatalog().effects.size() == 89u,
            "EncounterScene failed to load all 89 FXA effects from CFG/Encrypted/effects.cfg");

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
    // Step until the arcing THROWCAST summon orb lands and materializes the Griffin.
    for (unsigned t = 0; t < 18 && s6Scene.activePrintFxCount() == 0u; ++t) {
      s6Scene.step();
      ++totalFrames;
    }
    require(s6Scene.activePrintFxCount() > 0u && s6Scene.lastPrintFxActorCount() > 0u,
            "Newly summoned Griffin did not trigger PrintFX summon playback");

    // Verify flying Griffin visual altitude lift & GPU projected ground shadow,
    // plus grounded wizard projected shadow.
    {
      int griffinSlot = -1;
      const auto &creatures = s6Scene.committed().world.creatures;
      for (unsigned s = 0; s < creatures.size(); ++s) {
        if (creatures[s].ai.active && creatures[s].ai.health > 0 && creatures[s].ai.type == 4u) {
          griffinSlot = int(s);
          break;
        }
      }
      require(griffinSlot >= 0, "Summoned flying Griffin not found in live creatures");

      const scene::SceneFrameEntry *wizBody = nullptr;
      const scene::SceneFrameEntry *griffinBody = nullptr;
      for (const auto &entry : s6Scene.frame().queue) {
        if (!entry.actor || !entry.draw.visible)
          continue;
        if (entry.actor->slot == 0u && !wizBody)
          wizBody = &entry;
        if (entry.actor->slot == unsigned(griffinSlot) && !griffinBody)
          griffinBody = &entry;
      }
      require(wizBody != nullptr && griffinBody != nullptr,
              "Wizard or Griffin body draw missing from SceneFramePlan queue");

      // Verify newly summoned Griffin's PrintFX summon shimmer pass uses
      // destination-pixel CompositeMode::displace (PE32 PRT_SHIMMER_8) rather
      // than a second opaque placeSource sprite copy (which causes double creatures).
      require(griffinBody->draw.composite.mode == render::CompositeMode::quarterSource &&
                  !griffinBody->draw.rowEffect.has_value(),
              "Summoned Griffin Pass 1 should start as translucent trans25 without rowEffect");
      require(!griffinBody->continuations.empty(),
              "Summoned Griffin should emit a shimmer continuation pass");
      bool sawDisplaceShimmer = false;
      for (const auto &cont : griffinBody->continuations) {
        require(!cont.rowEffect.has_value(),
                "Summoned Griffin shimmer continuation must not re-blit a second sprite via rowEffect/placeSource");
        if (cont.composite.mode == render::CompositeMode::displace) {
          require(cont.wholeOpaqueRunClipping && cont.composite.retainOutsideDisplacement &&
                      cont.composite.rowPeriod > 0u && cont.composite.rowPeriod <= 16u,
                  "Summoned Griffin displace shimmer pass has invalid parameters");
          sawDisplaceShimmer = true;
        }
      }
      require(sawDisplaceShimmer,
              "Summoned Griffin shimmer continuation must use CompositeMode::displace");

      bool sawWizGroundedShadow = false;
      bool sawGriffinAltitudeShadow = false;
      for (const auto &entry : s6Scene.frame().queue) {
        if (entry.draw.composite.mode != render::CompositeMode::projectedShadow ||
            !entry.draw.visible)
          continue;
        if (entry.draw.resource == wizBody->draw.resource &&
            entry.draw.anchorX == wizBody->draw.anchorX &&
            std::abs(entry.draw.anchorY - wizBody->draw.anchorY) <= 4) {
          sawWizGroundedShadow = true;
        }
        if (entry.draw.resource == griffinBody->draw.resource &&
            entry.draw.anchorX == griffinBody->draw.anchorX &&
            entry.draw.anchorY - griffinBody->draw.anchorY >= 16) {
          sawGriffinAltitudeShadow = true;
        }
      }
      if (!sawWizGroundedShadow || !sawGriffinAltitudeShadow) {
        const auto &w = creatures.at(0);
        const auto &g = creatures.at(unsigned(griffinSlot));
        std::cerr << "Shadow debug: wiz pos=(" << w.ai.position.x << "," << w.ai.position.y
                  << "," << w.ai.position.z << ") fineZ=" << w.finePosition.z
                  << " body=(" << wizBody->draw.anchorX << "," << wizBody->draw.anchorY
                  << ") griffin pos=(" << g.ai.position.x << "," << g.ai.position.y
                  << "," << g.ai.position.z << ") fineZ=" << g.finePosition.z
                  << " body=(" << griffinBody->draw.anchorX << "," << griffinBody->draw.anchorY
                  << ")\n";
        for (const auto &entry : s6Scene.frame().queue) {
          if (entry.draw.composite.mode == render::CompositeMode::projectedShadow) {
            std::cerr << "  shadow vis=" << entry.draw.visible
                      << " anchor=(" << entry.draw.anchorX << "," << entry.draw.anchorY
                      << ") resMatchW=" << (entry.draw.resource == wizBody->draw.resource)
                      << " resMatchG=" << (entry.draw.resource == griffinBody->draw.resource)
                      << "\n";
          }
        }
      }
      require(sawWizGroundedShadow,
              "Grounded wizard missing GPU projectedShadow draw at ground level");
      require(sawGriffinAltitudeShadow,
              "Flying Griffin missing altitude-offset GPU projectedShadow draw (>=16px below body)");
    }

    // Cast Invisibility (85) on our wizard and step through 3-tick windup + 23-tick PE32
    // LOF_PARTICLE warmup (0x00518080) -> check status in HUD.
    s6Scene.cast(st0->wizard, 85, st0->wizard);
    for (unsigned t = 0; t < 28; ++t) {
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
    require(s6Scene.lastPrintFxActorCount() > 0u,
            "Invisibility status did not bind PrintFX trans25 step on wizard");

    // Cast Iron Skin (74) on our wizard to verify Colour-LUT (metal) GPU palette swap
    // and live PE32 1,792-slot VFX particle emission & chaos.cfg retail tuning.
    {
      const auto &vfxCfg = s6Scene.pe32VfxConfig();
      require(vfxCfg.bloodLevel == 50 && vfxCfg.percentAsGore == 100 &&
                  vfxCfg.goreTimeOnFloor == 300 && vfxCfg.particlesPerFrame == 4 &&
                  vfxCfg.pestFlyTopSpeed == 8 && vfxCfg.indirectSpellParticlePeriod == 3,
              "EncounterScene must parse retail chaos.cfg PE32 VFX particle parameters");
      require(s6Scene.pe32SelectTolerance() == render::kPe32RetailSelectTolerance,
              "EncounterScene must parse retail chaos.cfg SelectTolerence = 45");
      // Verify exact pixel-for-pixel 4-rotation projection parity & inverse tile pick round-trip.
      const auto projDims = s6Scene.committed().world.dimensions;
      const auto projWizCell = s6Scene.committed().world.creatures.at(0).ai.position;
      const game::Point probeCell{projWizCell.x, projWizCell.y, projWizCell.z};
      for (int rot = 0; rot < 4; ++rot) {
        const auto pe32Pt = s6Scene.projectCellToScreen(probeCell);
        require(pe32Pt.has_value(), "EncounterScene::projectCellToScreen failed");
        const reconstruction::TerrainViewProjection legacyProj(
            unsigned(projDims.x), unsigned(projDims.y), s6Scene.scene().camera());
        const auto legacyPt = legacyProj.project(
            probeCell.x * 32 + 16, probeCell.y * 32 + 16, probeCell.z * 16);
        require(int(pe32Pt->x()) == legacyPt[0] && int(pe32Pt->y()) == legacyPt[1],
                "Pe32IsoCamera projection must match TerrainViewProjection pixel-for-pixel across all 4 rotations");
        const auto picked = s6Scene.pickGroundPe32(
            int(pe32Pt->x()), int(pe32Pt->y()), probeCell.z);
        require(picked.has_value() && picked->x == probeCell.x && picked->y == probeCell.y &&
                    picked->z == probeCell.z,
                "EncounterScene::pickGroundPe32 must invert projection across all 4 rotations");
        s6Scene.rotateCamera(true);
      }
      // Verify SelectTolerence proximity actor picking on an off-sprite pixel where
      // the wizard is the closest selectable creature within SelectTolerence=45px
      // (a summoned ally like the Griffin may stand on an adjacent tile, so pick a
      // candidate offset around the wizard that is strictly closest to the wizard).
      const auto wizScreen = s6Scene.projectCellToScreen(probeCell);
      require(wizScreen.has_value(), "wizard screen projection available");
      const auto &stPick = s6Scene.committed();
      const auto isoCam = s6Scene.pe32IsoCamera();
      const auto wizCenter = [&]() {
        const auto fine = s6Scene.interpolatedActorFineCenter(st0->wizard);
        const auto &w = stPick.world.creatures.at(st0->wizard.slot);
        const int sx = fine ? fine->x : w.finePosition.x;
        const int sy = fine ? fine->y : w.finePosition.y;
        const int sz = fine ? fine->z : w.finePosition.z;
        return render::pe32ProjectSubTile(isoCam, sx, sy, sz, projDims.x, projDims.y);
      }();
      auto isWizardClosestAt = [&](int px, int py) {
        const std::int64_t wdx = std::int64_t(px) - wizCenter.x;
        const std::int64_t wdy = std::int64_t(py) - wizCenter.y;
        const std::int64_t wizDistSq = wdx * wdx + wdy * wdy;
        for (unsigned s = 0; s < stPick.world.creatures.size(); ++s) {
          if (s == st0->wizard.slot)
            continue;
          const auto &cr = stPick.world.creatures[s];
          if (!cr.ai.active || cr.ai.health == 0)
            continue;
          const scene::SceneIdentity cid{game::Family::creature, s, stPick.generations.at(s)};
          if (!s6Scene.selectable(cid) || !s6Scene.actorVisibleToLocal(stPick, s))
            continue;
          const auto fine = s6Scene.interpolatedActorFineCenter(cid);
          const auto p = render::pe32ProjectSubTile(
              isoCam, fine ? fine->x : cr.finePosition.x,
              fine ? fine->y : cr.finePosition.y,
              fine ? fine->z : cr.finePosition.z, projDims.x, projDims.y);
          const std::int64_t cdx = std::int64_t(px) - p.x;
          const std::int64_t cdy = std::int64_t(py) - p.y;
          if (cdx * cdx + cdy * cdy <= wizDistSq)
            return false;
        }
        return true;
      };
      int nearX = std::clamp(wizCenter.x - 20, s6Scene.viewport().left + 1,
                             s6Scene.viewport().right - 2);
      int nearY = std::clamp(wizCenter.y, s6Scene.viewport().top + 1,
                             s6Scene.viewport().bottom - 2);
      for (const auto &[ox, oy] : std::array<std::pair<int, int>, 8>{
               {{-20, 0}, {0, -20}, {20, 0}, {0, 20},
                {-18, -14}, {18, -14}, {-18, 14}, {18, 14}}}) {
        const int cx = std::clamp(wizCenter.x + ox, s6Scene.viewport().left + 1,
                                  s6Scene.viewport().right - 2);
        const int cy = std::clamp(wizCenter.y + oy, s6Scene.viewport().top + 1,
                                  s6Scene.viewport().bottom - 2);
        if (!s6Scene.pickActor(cx, cy).has_value() && isWizardClosestAt(cx, cy)) {
          nearX = cx;
          nearY = cy;
          break;
        }
      }
      const auto proxPick = s6Scene.pickActorPe32(nearX, nearY);
      require(proxPick.has_value() && proxPick->slot == st0->wizard.slot,
              "EncounterScene::pickActorPe32 must select actor within PE32 SelectTolerence=45px");
      s6Scene.setPe32SelectTolerance(0);
      const auto zeroTolPick = s6Scene.pickActorPe32(nearX, nearY);
      require(!zeroTolPick.has_value(),
              "EncounterScene::pickActorPe32 must respect SelectTolerence=0 off-sprite");
      s6Scene.setPe32SelectTolerance(render::kPe32RetailSelectTolerance);
    }
    // Step through 3-tick windup + 18-tick PE32 Iron Skin warmup (0x005180c0).
    s6Scene.cast(st0->wizard, 74, st0->wizard);
    bool sawActivePe32ParticleDraws = false;
    for (unsigned t = 0; t < 24; ++t) {
      s6Scene.step();
      ++totalFrames;
      if (s6Scene.activePe32ParticleCount() > 0u &&
          s6Scene.lastVfxStats().pe32ParticleDraws > 0u) {
        sawActivePe32ParticleDraws = true;
      }
    }
    require(s6Scene.lastColorLutActorCount() > 0u,
            "Iron Skin status did not bind metal Colour-LUT on wizard");
    require(s6Scene.totalPe32ParticlesSpawned() > 0u && sawActivePe32ParticleDraws,
            "Live spell casting must spawn PE32 VFX particles and emit GPU SceneDraws");

    // Cast Storm Lightning (88) near wizard and verify PE32 3D fractal lightning pool
    // (0x004e08a0 / 0x00491810) spawns bolts and emits GPU additive SceneDraws.
    // Retail Chaos.exe Storm Lightning (0x0048dde1) uses a 7%/tick PRNG roll
    // (kPe32DefaultStormLightningStrength = 7) after the 3-tick cast windup, so
    // step up to 96 ticks (breaking on first strike) rather than 16 ticks.
    {
      const auto wizPosL = s6Scene.committed().world.creatures.at(0).ai.position;
      const auto dimsL = s6Scene.committed().world.dimensions;
      const game::Point stormCell{
          std::clamp(wizPosL.x + 2, 1, std::max(1, dimsL.x - 2)),
          std::clamp(wizPosL.y + 1, 1, std::max(1, dimsL.y - 2)),
          wizPosL.z};
      s6Scene.castAtCell(st0->wizard, 88, stormCell);
      bool sawPe32LightningDraws = false;
      for (unsigned t = 0; t < 96; ++t) {
        s6Scene.step();
        ++totalFrames;
        require(s6Scene.lastVfxStats().beams == 0u,
                "Storm Lightning (88) must not emit fallback 2D VfxBeam when Pe32LightningPool is active");
        if (s6Scene.activePe32LightningSegmentCount() > 0u &&
            s6Scene.lastVfxStats().pe32LightningDraws > 0u) {
          sawPe32LightningDraws = true;
          break;
        }
      }
      require(s6Scene.totalPe32LightningBoltsSpawned() > 0u && sawPe32LightningDraws,
              "Storm Lightning (88) must spawn PE32 3D fractal lightning bolts and emit GPU SceneDraws");
    }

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
    game::Point buryCell{
        std::clamp(wizPos.x + 1, 1, std::max(1, dims.x - 2)),
        std::clamp(wizPos.y + 1, 1, std::max(1, dims.y - 2)),
        wizPos.z};
    {
      const auto &stBury = s6Scene.committed();
      const auto curWiz = stBury.world.creatures.at(0).ai.position;
      if (encounter::checkPe32CastAdmissible(
              stBury, *s6Scene.encounterProfile(), 0u, 38u, std::nullopt,
              {buryCell.x, buryCell.y, buryCell.z}) != 0) {
        bool found = false;
        for (int r = 3; r <= 5 && !found; ++r) {
          for (int dy = -r; dy <= r && !found; ++dy) {
            for (int dx = -r; dx <= r && !found; ++dx) {
              if (std::max(std::abs(dx), std::abs(dy)) != r)
                continue;
              const int cx = std::clamp(curWiz.x + dx, 1, std::max(1, dims.x - 2));
              const int cy = std::clamp(curWiz.y + dy, 1, std::max(1, dims.y - 2));
              if (encounter::checkPe32CastAdmissible(
                      stBury, *s6Scene.encounterProfile(), 0u, 38u, std::nullopt,
                      {cx, cy, curWiz.z}) == 0) {
                buryCell = {cx, cy, curWiz.z};
                found = true;
              }
            }
          }
        }
        require(found, "no PE32-admissible clear ground tile found near wizard for Bury (38)");
      }
    }
    auto countVisibleSolidInBuryColumns = [&]() {
      std::size_t count = 0;
      const auto &cells = s6Scene.committed().native.cells;
      const auto &terrain = s6Scene.profile()->terrain;
      for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
          const int nx = buryCell.x + dx;
          const int ny = buryCell.y + dy;
          if (nx < 0 || nx >= dims.x || ny < 0 || ny >= dims.y)
            continue;
          for (int z = 0; z < dims.z; ++z) {
            const std::size_t idx =
                (std::size_t(z) * std::size_t(dims.y) + std::size_t(ny)) *
                    std::size_t(dims.x) +
                std::size_t(nx);
            const auto &cell = cells[idx];
            if (cell.kind != 0 && cell.kind < terrain.size() &&
                terrain[cell.kind].classification_94 >= 16 &&
                !(cell.links & 0x80u) && !(cell.flags & 0x4000u))
              ++count;
          }
        }
      }
      return count;
    };
    const std::size_t solidBeforeBury = countVisibleSolidInBuryColumns();
    const std::uint64_t buryBurstsBefore = s6Scene.totalBuryBurstVisualsSpawned();
    s6Scene.castAtCell(st0->wizard, 38, buryCell);
    for (unsigned t = 0; t < 20 && s6Scene.totalBuryBurstVisualsSpawned() == buryBurstsBefore; ++t) {
      s6Scene.step();
      ++totalFrames;
    }
    // Exact Chaos.exe 0x0048d198 -> 0x0049f5c0(mode=2) -> 0x004a049c:
    // retail Bury (originalRules) emits the staggered ANI_51 sparkle burst
    // (ET=44 -> ET=45) without raising synthetic 3x3 solid terrain walls.
    require(s6Scene.totalBuryBurstVisualsSpawned() > buryBurstsBefore,
            "Bury (38) ground cast did not spawn ANI_51 burst visuals");
    const std::size_t solidAfterBury = countVisibleSolidInBuryColumns();
    require(solidAfterBury == solidBeforeBury,
            "Bury (38) under originalRules must not raise spurious 3D solid terrain walls");

    // Cast a genuinely luminous spell (Fireball 71 -> [FXA_3], LightSourceDiameter = 4)
    // to verify FXA GPU dynamic point light draws (burning ground Fire ET 14 / [FXA_14]
    // and Totem [FXA_33] have LightSourceDiameter = 0 in Chaos.exe effects.cfg).
    if (s6Scene.lastVfxStats().dynamicLights == 0u) {
      const auto wizNow = s6Scene.committed().world.creatures.at(st0->wizard.slot).ai.position;
      const auto dimsNow = s6Scene.committed().world.dimensions;
      const game::Point fireballTarget{
          std::clamp(wizNow.x + 6, 1, std::max(1, dimsNow.x - 2)),
          std::clamp(wizNow.y + 4, 1, std::max(1, dimsNow.y - 2)),
          wizNow.z};
      s6Scene.castAtCell(st0->wizard, 71, fireballTarget);
      for (unsigned t = 0; t < 10 && s6Scene.lastVfxStats().dynamicLights == 0u; ++t) {
        s6Scene.step();
        ++totalFrames;
      }
    }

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
    require(vfxStats.dynamicLights > 0u && vfxStats.dynamicLightDraws > 0u,
            "Active Fireball ([FXA_3]) spell did not emit FXA GPU dynamic point light draws");
    require(vfxStats.fowDraws > 0u || vfxStats.fowShadedTiles > 0u,
            "Active ownerVisibility did not apply GPU in-world Fog-of-War shading");
    {
      const auto &lcfg = s6Scene.pe32LightConfig();
      require(lcfg.ambientLight == -50 && lcfg.lightRamp == 7 &&
                  lcfg.indicatorLightLevel == -68 && lcfg.objectLightLevel == -90 &&
                  lcfg.fowAndLightsEnabled,
              "EncounterScene did not load retail chaos.cfg [GLOBAL_OPTIONS] light parameters");
      require(s6Scene.pe32LightFow() != nullptr &&
                  s6Scene.pe32LightVisibility().size() == s6Scene.minimapVisibility().size() &&
                  !s6Scene.pe32LightVisibility().empty(),
              "EncounterScene PE32 3D octant FOW/dynamic light grid not active");
      const bool hasBright = std::any_of(
          s6Scene.pe32LightVisibility().begin(), s6Scene.pe32LightVisibility().end(),
          [](std::uint8_t v) { return v >= 200u; });
      require(hasBright, "PE32 light/FOW visibility grid did not illuminate local wizard tiles");
      require(s6Scene.pe32PowerPointTimers().timer(0u, 0u) > 0u,
              "PE32 15x8 Places-of-Power timer matrix did not advance at 20 Hz");
    }
    require(s6Scene.inWorldAmbientEnvironment() &&
                s6Scene.activeWeather().kind != render::WeatherKind::none &&
                vfxStats.weatherDraws > 0u,
            "Realm battle did not emit GPU ambient weather draws");

    // Verify ambient weather toggle & override produce visible pixel changes
    // with zero CPU readbacks on presentGpu().
    {
      const auto imgWeatherOn = s6Scene.present();
      s6Scene.setInWorldAmbientEnvironment(false);
      require(s6Scene.lastVfxStats().weatherDraws == 0u &&
                  s6Scene.lastVfxStats().waterDraws == 0u,
              "Disabling ambient environment should emit 0 weather and water draws");
      const auto imgWeatherOff = s6Scene.present();
      std::size_t weatherChanged = 0;
      for (int y = 0; y < imgWeatherOn.height(); ++y) {
        const auto *rOn = reinterpret_cast<const QRgb *>(imgWeatherOn.constScanLine(y));
        const auto *rOff = reinterpret_cast<const QRgb *>(imgWeatherOff.constScanLine(y));
        for (int x = 0; x < imgWeatherOn.width(); ++x)
          if (rOn[x] != rOff[x])
            ++weatherChanged;
      }
      require(weatherChanged > 0u && weatherChanged >= vfxStats.weatherDraws,
              ("Ambient weather draws did not visibly alter rendered canvas pixels (changed=" +
               std::to_string(weatherChanged) + " weatherDraws=" +
               std::to_string(vfxStats.weatherDraws) + " tick=" +
               std::to_string(s6Scene.tick()) + ")").c_str());

      s6Scene.setInWorldAmbientEnvironment(true);
      auto snowCfg = render::weatherPresetForRealm(2u, 15u);
      s6Scene.setWeatherOverride(snowCfg);
      require(s6Scene.activeWeather().kind == render::WeatherKind::snow &&
                  s6Scene.lastVfxStats().weatherDraws > 0u,
              "setWeatherOverride(snow) did not switch active weather draws");
      s6Scene.setWeatherOverride(std::nullopt);
    }

    // Verify decoupled fixed-20Hz simulation + interpolated multi-frame rendering
    // with zero GPU-to-CPU readbacks.
    {
      const auto ticksBefore = s6Scene.tick();
      const auto framesBefore = s6Scene.renderedFrameCount();
      const auto readbacksBefore = s6Scene.renderStats().rgbaReadbacks;
      require(s6Scene.stepSimulationOnly(),
              "EncounterScene::stepSimulationOnly failed to advance simulation tick");
      require(s6Scene.tick() == ticksBefore + 1u &&
                  s6Scene.renderedFrameCount() == framesBefore,
              "stepSimulationOnly must advance sim tick without triggering render");
      s6Scene.renderInterpolated(0.25);
      require(std::abs(s6Scene.lastInterpolationAlpha() - 0.25) < 1e-6,
              "renderInterpolated(0.25) alpha mismatch");
      s6Scene.renderInterpolated(0.75);
      s6Scene.renderInterpolated(1.0);
      require(s6Scene.tick() == ticksBefore + 1u &&
                  s6Scene.renderedFrameCount() == framesBefore + 3u,
              "3 interpolated frames must render without advancing fixed 20Hz simulation");
      auto gpuInterp = s6Scene.presentGpu();
      require(!gpuInterp.size().isEmpty() &&
                  s6Scene.renderStats().rgbaReadbacks == readbacksBefore,
              "interpolated presentGpu triggered unexpected CPU readbacks");
    }

    // Verify animated water-tile shimmer & shoreline foam + embers on water-bearing
    // Greek/REGION6 (Styx, waterLevel=5) with zero GPU readbacks.
    {
      encounter::InstalledMissionLoadOptions styxOpts;
      styxOpts.realm = "Greek";
      styxOpts.regionId = 6;
      styxOpts.difficulty = 1;
      styxOpts.seed = 23u;
      styxOpts.regionSeed = 23u;
      styxOpts.autoCompleteDialogue = true;
      styxOpts.startEnemyWizardDormant = true;
      styxOpts.stitchFullRegion = true;
      styxOpts.loadCampaignWizardProfiles = true;
      styxOpts.poolCapacity = 24u;
      styxOpts.startingMana = 200u;

      auto styxScene = scene::EncounterScene::createMission(install, styxOpts);
      styxScene.setInWorldFogOfWar(false); // Unshroud water tiles across viewport
      // Center camera on an open River Styx water cell (z=5, kind=0, not underground 0x4000,
      // and no terrain block above z=5).
      {
        const auto &sc = styxScene.committed();
        const auto sd = sc.world.dimensions;
        std::optional<game::Point> riverCell;
        for (int y = 4; y < sd.y - 4 && !riverCell; ++y) {
          for (int x = 4; x < sd.x - 4 && !riverCell; ++x) {
            const auto &c5 = sc.native.cells[(5u * std::size_t(sd.y) + std::size_t(y)) *
                                                 std::size_t(sd.x) +
                                             std::size_t(x)];
            if (c5.kind != 0 || (c5.flags & 0x4000u))
              continue;
            bool covered = false;
            for (int z = 5; z < sd.z; ++z) {
              if (sc.native.cells[(std::size_t(z) * std::size_t(sd.y) + std::size_t(y)) *
                                      std::size_t(sd.x) +
                                  std::size_t(x)]
                      .kind != 0) {
                covered = true;
                break;
              }
            }
            if (!covered)
              riverCell = game::Point{x, y, 5};
          }
        }
        require(riverCell.has_value(), "Could not locate open River Styx water cell on Greek/REGION6");
        styxScene.centerCameraOnCell(*riverCell);
      }
      styxScene.step();
      ++totalFrames;
      require(styxScene.activeWeather().kind == render::WeatherKind::embers,
              "Greek/REGION6 Styx should resolve WeatherKind::embers preset");
      const auto styxStats = styxScene.lastVfxStats();
      // SceneSession renders authentic Z-occluded PRT_WATER ripples directly,
      // suppressing the unoccluded screen-space water overlay (waterDraws == 0).
      require(styxStats.weatherDraws > 0u && styxStats.waterDraws == 0u,
              "Greek/REGION6 Styx should emit GPU ember draws with screen-space water overlay suppressed");
      const auto rbBefore = styxScene.renderStats().rgbaReadbacks;
      auto gpuStyx = styxScene.presentGpu();
      require(!gpuStyx.size().isEmpty(), "Styx GPU-direct frame is empty");
      require(styxScene.renderStats().rgbaReadbacks == rbBefore,
              "GPU-direct presentGpu with water shimmer & weather triggered CPU readbacks");
      const auto imgStyxOn = styxScene.present();
      styxScene.setInWorldAmbientEnvironment(false);
      require(styxScene.lastVfxStats().waterDraws == 0u &&
                  styxScene.lastVfxStats().weatherDraws == 0u,
              "Disabling ambient environment on Styx should clear water and weather draws");
      const auto imgStyxOff = styxScene.present();
      std::size_t styxDiff = 0;
      for (int y = 0; y < imgStyxOn.height(); ++y) {
        const auto *rOn = reinterpret_cast<const QRgb *>(imgStyxOn.constScanLine(y));
        const auto *rOff = reinterpret_cast<const QRgb *>(imgStyxOff.constScanLine(y));
        for (int x = 0; x < imgStyxOn.width(); ++x)
          if (rOn[x] != rOff[x])
            ++styxDiff;
      }
      require(styxDiff > 100u,
              "Styx animated water shimmer and embers did not visibly alter rendered pixels");
    }

    // Compare present() with GPU VFX on vs off (without QPainter overlays):
    // additive VFX must measurably brighten pixels on the rendered RGB565 canvas.
    const auto imgVfxOn = s6Scene.present();
    require(nonBlackFraction(imgVfxOn) > 0.15, "S5+S6 spellbook scene frame is blank");
    s6Scene.setInWorldSpellVfx(false);
    const auto imgVfxOff = s6Scene.present();
    require(s6Scene.lastVfxStats().vfxDraws == 0u &&
                s6Scene.lastVfxStats().dynamicLightDraws == 0u,
            "Disabling inWorldSpellVfx should emit 0 VFX and 0 dynamic light draws");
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
    // measurably darkened while visible terrain around the wizard remains
    // brightly illuminated under the authentic PE32 octant light gradient
    // (LightRamp=7, AmbientLight=-50).
    s6Scene.setInWorldSpellVfx(true);
    s6Scene.setInWorldFogOfWar(false);
    const auto imgFowOff = s6Scene.present();
    require(s6Scene.lastVfxStats().fowDraws == 0u &&
                s6Scene.lastVfxStats().fowShadedTiles == 0u,
            "Disabling inWorldFogOfWar should emit 0 FOW draws and 0 shaded tiles");
    s6Scene.setInWorldFogOfWar(true);
    const auto imgFowOn = s6Scene.present();
    std::size_t darkenedByFow = 0;
    std::size_t centerPixels = 0;
    std::size_t centerBright = 0;
    std::int64_t centerSumOn = 0;
    std::int64_t centerSumOff = 0;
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
        if (std::abs(x - cx) <= 24 && std::abs(y - cy) <= 24) {
          ++centerPixels;
          centerSumOn += sumOn;
          centerSumOff += sumOff;
          if (sumOn * 100 >= sumOff * 75)
            ++centerBright;
        }
      }
    }
    require(darkenedByFow > 2000u,
            "GPU in-world Fog-of-War did not measurably darken unexplored terrain");
    require(centerPixels > 0u && centerBright > 1500u &&
                centerSumOn * 100 >= centerSumOff * 70,
            "GPU in-world Fog-of-War unexpectedly darkened visible pixels around the wizard");

    // Paint HUD/sprite overlays atop the GPU-VFX+FOW frame.
    auto imgS6 = imgFowOn;
    {
      QPainter painter(&imgS6);
      scene::paintEncounterOverlays(painter, s6Scene, view.selection, view.mode);
    }

    // Cold-save & reopen S5+S6 spellbook scene cleanly.
    const auto tmpS6 =
        std::filesystem::temp_directory_path() / "mnm_realm_s5s6_spellbook.mnw";
    {
      std::error_code ec;
      std::filesystem::remove(tmpS6, ec);
    }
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

    // Verify authentic CREATURE_27 Hermes sprite & wingbeat animation during dialogue pause.
    require(mScene.hasAuthenticHermesSprite(),
            "EncounterScene must load authentic Creatures/Hermes.spr + Hermes.ani");
    mScene.applyDialogueFocus(*mScene.missionStatus()->pendingDialogue);
    require(mScene.hasActiveHermesVisual(),
            "Hermes dialogue focus must activate in-world animated Hermes sprite");
    const auto hermesTickBefore = mScene.tick();
    const int hermesStartZ = mScene.hermesFineZ();
    const QImage hermesFrame0 = mScene.present();
    for (unsigned stepIdx = 0; stepIdx < 16; ++stepIdx)
      mScene.stepDialogueVisualsOnly();
    const QImage hermesFrame16 = mScene.present();
    require(mScene.tick() == hermesTickBefore,
            "stepDialogueVisualsOnly must not advance simulation ticks during dialogue pause");
    require(mScene.hermesAnimTicks() >= 16u && mScene.hermesFineZ() < hermesStartZ,
            "Hermes must swoop down and animate wingbeats while dialogue is paused");
    require(mScene.isHermesPerched() && mScene.hermesFineZ() == mScene.hermesGroundFineZ(),
            "Hermes must land squarely on the ground when speaking");
    require(hermesFrame0 != hermesFrame16,
            "Hermes animation must produce visually changing rendered frames");
    const auto perchedPos = mScene.hermesFinePosition();
    mScene.clearDialogueFocus(true);
    require(mScene.isHermesDeparting(),
            "Hermes must begin takeoff immediately after dialogue OK dismissal");
    mScene.stepDialogueVisualsOnly();
    const auto takeoffPos = mScene.hermesFinePosition();
    require(takeoffPos.z > perchedPos.z &&
                (takeoffPos.x != perchedPos.x || takeoffPos.y != perchedPos.y),
            "Hermes must lift off and fly diagonally away after clicking OK");
    for (unsigned dep = 0; dep < 36 && mScene.hasActiveHermesVisual(); ++dep)
      mScene.stepDialogueVisualsOnly();
    require(!mScene.hasActiveHermesVisual(),
            "Hermes must smoothly fly upward and depart after dialogue dismissal");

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

    // Render overlays & verify interactive world objects, hover hints, and
    // right-click open portal walk-exit + reward surfacing in HUD.
    auto mImg = reopenedMission.present();
    require(nonBlackFraction(mImg) > 0.15, "reopened mission frame is blank");
    {
      QPainter painter(&mImg);
      scene::paintEncounterOverlays(painter, reopenedMission, mView.selection, mView.mode);
    }

    // Spawn interactive mana artifact, chest, and destructible crate near Cornelius,
    // verify picking + cursor hover hints, and right-click each to interact/destroy.
    {
      // Clear any chained scripted intro dialogue (e.g. Hermes EVENT_4) before ordering movement.
      for (unsigned d = 0; d < 8; ++d) {
        if (const auto ms = reopenedMission.missionStatus();
            ms && ms->pausedForDialogue && ms->pendingDialogue) {
          reopenedMission.acknowledgeMissionDialogue(ms->pendingDialogue->eventId);
        } else {
          break;
        }
      }
      const auto &cNow = reopenedMission.committed();
      const auto dims = cNow.world.dimensions;
      const auto &wizActor = cNow.world.creatures.at(0);
      const auto wizPos = wizActor.ai.position;
      auto mutCont = cNow;
      command_session::NativeCreatureGeometry geom(mutCont, *reopenedMission.profile());
      std::vector<command_session::model::Cell> openStands;
      for (int r = 3; r <= 7 && openStands.size() < 3; ++r) {
        for (int dy = -r; dy <= r && openStands.size() < 3; ++dy) {
          for (int dx = -r; dx <= r && openStands.size() < 3; ++dx) {
            if (std::max(std::abs(dx), std::abs(dy)) != r)
              continue;
            const int x = wizPos.x + dx;
            const int y = wizPos.y + dy;
            if (x < 2 || x >= dims.x - 2 || y < 2 || y >= dims.y - 2)
              continue;
            for (int dz : {0, 1, -1, 2, -2}) {
              const int z = wizPos.z + dz;
              if (z < 1 || z >= dims.z - 2)
                continue;
              const command_session::model::Cell q{x, y, z};
              if (!geom.legal(wizActor, q) || !geom.ground(wizActor, q))
                continue;
              bool tooClose = false;
              for (const auto &prev : openStands) {
                if (std::max(std::abs(prev.x - x), std::abs(prev.y - y)) < 2)
                  tooClose = true;
              }
              for (const auto &actor : cNow.world.creatures) {
                if (!actor.ai.active || actor.ai.health == 0)
                  continue;
                if (std::max(std::abs(actor.ai.position.x - x),
                             std::abs(actor.ai.position.y - y)) < 3)
                  tooClose = true;
              }
              if (!tooClose)
                openStands.push_back(q);
              break;
            }
          }
        }
      }
      require(openStands.size() == 3, "could not locate 3 walkable ground stands near Cornelius");

      command_session::NativeWorldObject manaObj;
      manaObj.category = command_session::NativeWorldObjectKind::manaArtifact;
      manaObj.objectType = 19u;
      manaObj.position = openStands[0];
      manaObj.magnitude = 25u;
      const unsigned manaObjId = reopenedMission.spawnWorldObject(manaObj);

      command_session::NativeWorldObject chestObj;
      chestObj.category = command_session::NativeWorldObjectKind::chest;
      chestObj.objectType = 62u;
      chestObj.position = openStands[1];
      chestObj.magnitude = 20u;
      const unsigned chestObjId = reopenedMission.spawnWorldObject(chestObj);

      command_session::NativeWorldObject crateObj;
      crateObj.category = command_session::NativeWorldObjectKind::destructible;
      crateObj.objectType = 62u;
      crateObj.position = openStands[2];
      crateObj.health = 18u;
      crateObj.maximumHealth = 18u;
      crateObj.magnitude = 15u;
      const unsigned crateObjId = reopenedMission.spawnWorldObject(crateObj);

      reopenedMission.centerCameraOnCell({wizPos.x, wizPos.y, wizPos.z});

      const auto manaScreen = reopenedMission.projectCellToScreen(
          {manaObj.position.x, manaObj.position.y, manaObj.position.z});
      const auto chestScreen = reopenedMission.projectCellToScreen(
          {chestObj.position.x, chestObj.position.y, chestObj.position.z});
      const auto crateScreen = reopenedMission.projectCellToScreen(
          {crateObj.position.x, crateObj.position.y, crateObj.position.z});
      require(manaScreen && chestScreen && crateScreen,
              "failed to project spawned world objects to screen");

      const int mx = int(std::round(manaScreen->x())), my = int(std::round(manaScreen->y())) - 6;
      const int cx = int(std::round(chestScreen->x())), cy = int(std::round(chestScreen->y())) - 6;
      const int kx = int(std::round(crateScreen->x())), ky = int(std::round(crateScreen->y())) - 6;

      const auto pickedMana = reopenedMission.pickWorldObject(mx, my);
      const auto pickedChest = reopenedMission.pickWorldObject(cx, cy);
      const auto pickedCrate = reopenedMission.pickWorldObject(kx, ky);
      require(pickedMana.has_value() && pickedMana->id == manaObjId &&
                  pickedMana->category == command_session::NativeWorldObjectKind::manaArtifact,
              "pickWorldObject failed on mana artifact");
      require(pickedChest.has_value() && pickedChest->id == chestObjId &&
                  pickedChest->category == command_session::NativeWorldObjectKind::chest,
              "pickWorldObject failed on treasure chest");
      require(pickedCrate.has_value() && pickedCrate->id == crateObjId && pickedCrate->destructible,
              "pickWorldObject failed on destructible crate");

      const auto manaHint = scene::resolveEncounterHoverHint(reopenedMission, mx, my, true);
      const auto chestHint = scene::resolveEncounterHoverHint(reopenedMission, cx, cy, true);
      const auto crateHint = scene::resolveEncounterHoverHint(reopenedMission, kx, ky, true);
      require(manaHint.cursor == hud::CursorKind::pickupObject,
              "hover hint for mana artifact should be pickupObject");
      require(chestHint.cursor == hud::CursorKind::openChest,
              "hover hint for treasure chest should be openChest");
      require(crateHint.cursor == hud::CursorKind::attack,
              "hover hint for destructible crate should be attack");

      // Right-click mana artifact -> walk & collect.
      const unsigned itemsBefore = reopenedMission.battle()->itemsCollected;
      const auto flushMissionDialogues = [&]() {
        for (unsigned d = 0; d < 8; ++d) {
          if (const auto ms = reopenedMission.missionStatus();
              ms && ms->pausedForDialogue && ms->pendingDialogue) {
            reopenedMission.acknowledgeMissionDialogue(ms->pendingDialogue->eventId);
          } else {
            break;
          }
        }
      };
      flushMissionDialogues();
      require(reopenedMission.requestOrder(mb0->wizard, mx, my).has_value(),
              "requestOrder on mana artifact rejected");
      for (unsigned t = 0; t < 120; ++t) {
        reopenedMission.step();
        ++totalFrames;
        flushMissionDialogues();
        if (!reopenedMission.committed().native.worldObjects.at(manaObjId).active)
          break;
      }
      require(!reopenedMission.committed().native.worldObjects.at(manaObjId).active &&
                  reopenedMission.battle()->itemsCollected > itemsBefore,
              "right-clicking mana artifact did not collect it");

      // Right-click chest -> walk & open.
      flushMissionDialogues();
      reopenedMission.centerCameraOnCell({chestObj.position.x, chestObj.position.y, chestObj.position.z});
      const auto chestScreen2 = reopenedMission.projectCellToScreen(
          {chestObj.position.x, chestObj.position.y, chestObj.position.z});
      require(reopenedMission.requestOrder(mb0->wizard,
                                           int(std::round(chestScreen2->x())),
                                           int(std::round(chestScreen2->y())) - 6)
                  .has_value(),
              "requestOrder on treasure chest rejected");
      for (unsigned t = 0; t < 120; ++t) {
        reopenedMission.step();
        ++totalFrames;
        flushMissionDialogues();
        if (!reopenedMission.committed().native.worldObjects.at(chestObjId).active)
          break;
      }
      require(!reopenedMission.committed().native.worldObjects.at(chestObjId).active,
              "right-clicking treasure chest did not open it");

      // Right-click destructible crate -> walk adjacent, damage, destroy & spawn food drop!
      flushMissionDialogues();
      const std::size_t objCountBeforeBreak = reopenedMission.committed().native.worldObjects.size();
      reopenedMission.centerCameraOnCell({crateObj.position.x, crateObj.position.y, crateObj.position.z});
      const auto crateScreen2 = reopenedMission.projectCellToScreen(
          {crateObj.position.x, crateObj.position.y, crateObj.position.z});
      require(reopenedMission.requestOrder(mb0->wizard,
                                           int(std::round(crateScreen2->x())),
                                           int(std::round(crateScreen2->y())) - 6)
                  .has_value(),
              "requestOrder on destructible crate rejected");
      for (unsigned t = 0; t < 140; ++t) {
        reopenedMission.step();
        ++totalFrames;
        flushMissionDialogues();
        if (!reopenedMission.committed().native.worldObjects.at(crateObjId).active)
          break;
      }
      require(!reopenedMission.committed().native.worldObjects.at(crateObjId).active &&
                  reopenedMission.committed().native.worldObjects.at(crateObjId).health == 0 &&
                  reopenedMission.committed().native.worldObjects.size() > objCountBeforeBreak,
              "right-clicking destructible crate did not break it and spawn loot drop");
    }

    // Award an ingredient + open Camulos exit portal, then verify pickPortal,
    // portal hover hint, right-click portal walk-exit, and HUD reward surfacing!
    reopenedMission.missionSession()->awardIngredient(4u); // Holly (mitems.cfg id 4)
    for (unsigned t = 0; t < 500; ++t) {
      if (reopenedMission.missionSession()->findActor("Camulos") != nullptr)
        break;
      if (const auto b = reopenedMission.battle();
          b && b->result == scene::BattleResult::playing && b->health < 150u &&
          !b->pendingCast && b->mana >= b->cureCost) {
        try {
          reopenedMission.cast(b->wizard, 41u, b->wizard);
        } catch (const std::exception &) {
        }
      }
      reopenedMission.step();
      ++totalFrames;
      if (const auto ms = reopenedMission.missionStatus();
          ms && ms->pausedForDialogue && ms->pendingDialogue) {
        reopenedMission.acknowledgeMissionDialogue(ms->pendingDialogue->eventId);
      }
    }
    require(reopenedMission.missionSession()->findActor("Camulos") != nullptr,
            "Camulos did not deploy before portal test");
    require(reopenedMission.missionSession()->defeatActor("Camulos"),
            "failed to defeat Camulos to open mission exit portal");
    reopenedMission.step();
    ++totalFrames;
    for (unsigned d = 0; d < 8; ++d) {
      if (const auto ms = reopenedMission.missionStatus();
          ms && ms->pausedForDialogue && ms->pendingDialogue) {
        reopenedMission.acknowledgeMissionDialogue(ms->pendingDialogue->eventId);
      } else {
        break;
      }
    }
    const auto msOpen = reopenedMission.missionStatus();
    require(msOpen.has_value() && !msOpen->portals.empty() && msOpen->portals.front().open,
            "defeating Camulos did not open exit portal");
    const auto portal = msOpen->portals.front();
    // Spawn a dropped ingredient (Tincal = 99) directly on the open portal tile,
    // step once so it nudges onto an adjacent tile, then verify hover + right-click
    // prioritize collecting the adjacent ingredient WITHOUT triggering portal exit!
    {
      command_session::NativeWorldObject tincal;
      tincal.active = true;
      tincal.objectType = 99u; // Tincal (ingredient 2)
      tincal.category = command_session::NativeWorldObjectKind::manaArtifact;
      tincal.position = portal.arenaPosition;
      tincal.magnitude = 1u;
      const unsigned tincalId = reopenedMission.spawnWorldObject(std::move(tincal));
      reopenedMission.step();
      ++totalFrames;
      for (unsigned d = 0; d < 8; ++d) {
        if (const auto ms = reopenedMission.missionStatus();
            ms && ms->pausedForDialogue && ms->pendingDialogue) {
          reopenedMission.acknowledgeMissionDialogue(ms->pendingDialogue->eventId);
        } else {
          break;
        }
      }
      const auto &droppedObj = reopenedMission.committed().native.worldObjects.at(tincalId);
      require(droppedObj.active && !(droppedObj.position == portal.arenaPosition),
              "ingredient spawned on open portal tile was not nudged onto adjacent cell");
      const auto &pDims0 = reopenedMission.committed().world.dimensions;
      const game::Point pickupStart{
          std::clamp(droppedObj.position.x - 2, 2, std::max(2, pDims0.x - 3)),
          droppedObj.position.y,
          droppedObj.position.z};
      require(reopenedMission.missionSession()->relocateActor("Cornelius", pickupStart),
              "failed to relocate Cornelius near adjacent dropped ingredient");
      reopenedMission.centerCameraOnCell(
          {droppedObj.position.x, droppedObj.position.y, droppedObj.position.z});
      const auto ingScreen = reopenedMission.projectCellToScreen(
          {droppedObj.position.x, droppedObj.position.y, droppedObj.position.z});
      require(ingScreen.has_value(), "failed to project dropped ingredient beside portal");
      const int ix = int(std::round(ingScreen->x()));
      const int iy = int(std::round(ingScreen->y())) - 6;
      const auto ingHint = scene::resolveEncounterHoverHint(reopenedMission, ix, iy, true);
      require(ingHint.cursor == hud::CursorKind::pickupObject &&
                  ingHint.label.startsWith(QStringLiteral("Collect")),
              "hover hint for ingredient beside open portal was hijacked by portal");
      const auto ingOrder = reopenedMission.requestOrder(mb0->wizard, ix, iy);
      require(ingOrder.has_value(), "requestOrder on ingredient beside open portal rejected");
      for (unsigned t = 0; t < 160; ++t) {
        reopenedMission.step();
        ++totalFrames;
        if (const auto ms = reopenedMission.missionStatus();
            ms && ms->pausedForDialogue && ms->pendingDialogue) {
          reopenedMission.acknowledgeMissionDialogue(ms->pendingDialogue->eventId);
        }
        if (!reopenedMission.committed().native.worldObjects.at(tincalId).active)
          break;
      }
      require(!reopenedMission.committed().native.worldObjects.at(tincalId).active,
              "right-clicking ingredient beside open portal did not collect it");
      require(reopenedMission.missionSession()->awardedIngredients().count(2u) == 1u,
              "collecting dropped Tincal beside open portal did not award ingredient 2");
      require(reopenedMission.battle()->result == scene::BattleResult::playing &&
                  !reopenedMission.missionStatus()->exitedViaPortal,
              "collecting ingredient beside open portal prematurely exited mission");
    }
    // Place Cornelius 3 cells away from the open portal so we test real right-click walk-in.
    const auto &pDims = reopenedMission.committed().world.dimensions;
    const game::Point walkStart{
        std::clamp(portal.arenaPosition.x - 3, 2, std::max(2, pDims.x - 3)),
        portal.arenaPosition.y,
        portal.arenaPosition.z};
    require(reopenedMission.missionSession()->relocateActor("Cornelius", walkStart),
            "failed to relocate Cornelius near exit portal");
    reopenedMission.centerCameraOnCell(
        {portal.arenaPosition.x, portal.arenaPosition.y, portal.arenaPosition.z});
    const auto portalScreen = reopenedMission.projectCellToScreen(
        {portal.arenaPosition.x, portal.arenaPosition.y, portal.arenaPosition.z});
    require(portalScreen.has_value(), "failed to project open portal to screen");
    const int px = int(std::round(portalScreen->x()));
    const int py = int(std::round(portalScreen->y())) - 6;
    require(reopenedMission.pickPortal(px, py).has_value(),
            "pickPortal failed on open campaign portal");
    const auto portalHint = scene::resolveEncounterHoverHint(reopenedMission, px, py, true);
    require(portalHint.cursor == hud::CursorKind::move &&
                portalHint.label.contains(QStringLiteral("Portal")),
            "hover hint for open portal missing move cursor or Portal label");

    require(reopenedMission.requestOrder(mb0->wizard, px, py).has_value(),
            "requestOrder on open mission portal rejected");
    for (unsigned t = 0; t < 220; ++t) {
      reopenedMission.step();
      ++totalFrames;
      if (const auto ms = reopenedMission.missionStatus();
          ms && ms->pausedForDialogue && ms->pendingDialogue) {
        reopenedMission.acknowledgeMissionDialogue(ms->pendingDialogue->eventId);
      }
      if (reopenedMission.battle()->result == scene::BattleResult::victory)
        break;
    }
    require(reopenedMission.battle()->result == scene::BattleResult::victory &&
                reopenedMission.missionStatus()->exitedViaPortal,
            "right-clicking open mission portal did not walk Cornelius into portal victory");
    const auto mHudWin = scene::buildEncounterHudSnapshot(reopenedMission, mView);
    bool sawIngredientsObj = false;
    for (const auto &obj : mHudWin.objectives) {
      if (obj.id == QStringLiteral("mission_ingredients") &&
          obj.text.contains(QStringLiteral("Holly")))
        sawIngredientsObj = true;
    }
    require(mHudWin.outcome == hud::BattleOutcome::victory &&
                mHudWin.outcomeTitle.contains(QStringLiteral("The Forest of Pain")) &&
                mHudWin.outcomeDetail.contains(QStringLiteral("exited through the portal")) &&
                mHudWin.activeAlert.has_value() && sawIngredientsObj,
            "mission victory, portal exit, or acquired ingredients not surfaced in HudSnapshot");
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

  // 7. Interactive Doors & Gates in EncounterScene (spawn, pick, hover hint,
  //    right-click walk/open, overlay paint, and MNMMIS01 v2 checkpoint round-trip).
  {
    encounter::InstalledMissionLoadOptions opts;
    opts.realm = "Celtic";
    opts.regionId = 1;
    opts.seed = 73u;
    opts.stitchFullRegion = false;
    opts.autoCompleteDialogue = true;
    opts.startEnemyWizardDormant = true;
    auto doorScene = scene::EncounterScene::createMissionUnique(install, opts);
    require(doorScene && doorScene->isCampaignMission() && doorScene->missionSession(),
            "failed to create mission scene for door interaction test");
    const auto st = doorScene->battle();
    require(st.has_value(), "door test scene missing battle status");
    const auto &c0 = doorScene->committed();
    const auto wizPos = c0.world.creatures.at(0).ai.position;
    const game::Point gatePos{std::clamp(wizPos.x + 1, 1, c0.world.dimensions.x - 2),
                              wizPos.y, wizPos.z};
    doorScene->centerCameraOnCell({wizPos.x, wizPos.y, wizPos.z});

    game::DoorInstance gate;
    gate.name = "Dungeon Gate";
    gate.doorTypeId = 0;
    gate.minCorner = gatePos;
    gate.maxCorner = gatePos;
    gate.tileHeight = 2;
    gate.state = game::DoorState::closed;
    gate.lockMode = game::DoorLockMode::keyObject;
    gate.requiredObjectNum = 77;
    const std::uint32_t gateId = doorScene->spawnDoor(gate);

    const auto screenPt = doorScene->projectCellToScreen(gatePos);
    require(screenPt.has_value(), "failed to project Dungeon Gate to screen");
    const int gx = int(std::round(screenPt->x()));
    const int gy = int(std::round(screenPt->y())) - 8;

    const auto picked = doorScene->pickDoor(gx, gy);
    require(picked.has_value() && picked->id == gateId,
            "pickDoor failed to pick spawned Dungeon Gate");

    // Hovering locked gate without key -> invalidTarget cursor.
    const auto lockedHint = scene::resolveEncounterHoverHint(*doorScene, gx, gy, true);
    require(lockedHint.cursor == hud::CursorKind::invalidTarget &&
                lockedHint.label.contains(QStringLiteral("Locked")),
            "locked door hover hint must use invalidTarget cursor");

    // Grant key #77 -> hover flips to openChest ("Unlock & Open Dungeon Gate").
    doorScene->missionSession()->grantItem(77);
    const auto keyHint = scene::resolveEncounterHoverHint(*doorScene, gx, gy, true);
    require(keyHint.cursor == hud::CursorKind::openChest &&
                keyHint.label.contains(QStringLiteral("Unlock")),
            "keyed door hover hint must use openChest cursor");

    // Right-clicking adjacent gate unlocks & opens it immediately.
    const auto order = doorScene->requestGroup({st->wizard}, gx, gy,
                                               encounter::Formation::line,
                                               encounter::Directive::automatic, false);
    require(order.has_value(), "right-clicking Dungeon Gate must return an order target");
    for (int t = 0; t < 10; ++t) {
      doorScene->step();
      ++totalFrames;
    }
    const auto msAfter = doorScene->missionStatus();
    require(msAfter.has_value() && !msAfter->doors.empty(),
            "missionStatus must expose spawned doors");
    bool gateIsOpen = false;
    for (const auto &d : msAfter->doors) {
      if (d.id == gateId && d.state == game::DoorState::open)
        gateIsOpen = true;
    }
    require(gateIsOpen, "Dungeon Gate did not open after right-click interaction");
    auto gateImg = doorScene->present();
    {
      QPainter painter(&gateImg);
      scene::paintEncounterOverlays(painter, *doorScene, {st->wizard},
                                    encounter::BattleMode::roster);
    }
    require(nonBlackFraction(gateImg) > 0.10, "door scene frame with overlays is blank");
  }

  // 8. Authentic Chaos.exe Place-of-Power charging (Effect Type 0x11 Effects5 seq 6
  //    TRANSPARENT 4-pass blend + continuous terrain.ani seq 16 frames 285..291).
  {
    encounter::InstalledMissionLoadOptions opts;
    opts.realm = "Celtic";
    opts.regionId = 1;
    opts.seed = 17u;
    opts.stitchFullRegion = true;
    opts.autoCompleteDialogue = true;
    opts.startEnemyWizardDormant = true;
    auto popScene = scene::EncounterScene::createMissionUnique(install, opts);
    require(popScene && popScene->isCampaignMission(),
            "failed to create stitched Celtic Region 1 mission for PoP charging test");
    const auto st0 = popScene->battle();
    require(st0.has_value() && !st0->realmPowerSites.empty(),
            "stitched Celtic Region 1 missing Place of Power sites");
    // Pick the Place of Power closest to Cornelius.
    const auto wiz0 = popScene->committed().world.creatures.at(0).ai.position;
    game::Point popStand = st0->realmPowerSites.front().stand;
    int bestDist = 1 << 20;
    for (const auto &site : st0->realmPowerSites) {
      const int d = std::abs(site.stand.x - wiz0.x) + std::abs(site.stand.y - wiz0.y);
      if (d < bestDist) {
        bestDist = d;
        popStand = site.stand;
      }
    }
    popScene->centerCameraOnCell(popStand);
    // Right-clicking the visual center of the Place of Power must issue a normal
    // ground Move order to popStand (with ground beacon, never picking object 61),
    // and the Move order arrow must land at the exact visual center of the PoP
    // rune stone across all 4 camera rotations (16px above legacy TerrainViewProjection).
    {
      const auto rawPt = popScene->projectCellToScreen(popStand);
      require(rawPt.has_value(), "failed to project Place of Power stand");
      const int clickX = int(std::lround(rawPt->x()));
      const int clickY = int(std::lround(rawPt->y() - 16.0));
      require(!popScene->pickWorldObject(clickX, clickY).has_value(),
              "Place of Power marker (object 61) must not be picked as a collectible world object");
      const auto clickedOrder = popScene->requestGroup(
          {st0->wizard}, clickX, clickY,
          encounter::Formation::line,
          encounter::Directive::automatic, false);
      require(clickedOrder.has_value() &&
                  std::holds_alternative<game::Point>(*clickedOrder) &&
                  std::get<game::Point>(*clickedOrder) == popStand,
              "right-clicking Place of Power visual center must order Move to popStand");
      require(popScene->hasActiveGroundOrderBeacon(),
              "right-clicking Place of Power must trigger ground order beacon");
      for (int rot = 0; rot < 4; ++rot) {
        const auto pt = popScene->projectCellToScreen(popStand);
        require(pt.has_value(), "failed to project Place of Power stand during rotation check");
        const auto lines = scene::collectNativeOrderLines(*popScene, {st0->wizard});
        require(lines.size() == 1 &&
                    lines.front().kind == scene::NativeOrderLineKind::move &&
                    lines.front().destinationCell.has_value() &&
                    *lines.front().destinationCell == popStand,
                "Place of Power Move order must emit one move line to popStand");
        const QPointF expectedCenter(pt->x(), pt->y() - 16.0);
        require(std::hypot(lines.front().to.x() - expectedCenter.x(),
                           lines.front().to.y() - expectedCenter.y()) < 0.01,
                "Place of Power Move arrow must land at visual center of PoP top stone in all 4 views");
        popScene->rotateCamera(true);
      }
    }
    bool reachedPop = false;
    unsigned ticksOnPop = 0u;
    bool sawEffects5Transparent = false;
    std::size_t maxEffects5Passes = 0u;
    for (int t = 0; t < 360; ++t) {
      popScene->step();
      ++totalFrames;
      const auto st = popScene->battle();
      bool onPop = false;
      if (st) {
        for (const auto &site : st->realmPowerSites) {
          if (site.stand == popStand && site.player >= 0 && !site.contested)
            onPop = true;
        }
      }
      if (onPop) {
        reachedPop = true;
        ++ticksOnPop;
        for (const auto &row : popScene->frame().queue) {
          if (row.draw.resource.kind == assets::ResourceKind::effect &&
              row.draw.resource.name == "effects5" &&
              row.kind == 2 &&
              row.draw.frame >= 134u && row.draw.frame <= 214u) {
            sawEffects5Transparent = true;
            maxEffects5Passes = std::max(maxEffects5Passes, 1u + row.continuations.size());
          }
          // Terrain PoP stone must never morph to seq 17 (293..295).
          if (row.ordinaryTerrainBody &&
              row.draw.frame >= 293u && row.draw.frame <= 295u) {
            throw std::runtime_error(
                "Place of Power terrain tile morphed to unrelated seq 17 frame 293..295");
          }
        }
        if (ticksOnPop == 18u) {
          if (const char *outPng = std::getenv("MNM_CAPTURE_POP_PNG");
              outPng && outPng[0] != '\0') {
            popScene->centerCameraOnCell(popStand);
            const auto full = popScene->present();
            const auto pt = popScene->projectCellToScreen(popStand);
            if (pt) {
              const int cx = int(std::round(pt->x()));
              const int cy = int(std::round(pt->y()));
              const QRect crop(std::clamp(cx - 160, 0, std::max(0, full.width() - 320)),
                               std::clamp(cy - 160, 0, std::max(0, full.height() - 320)),
                               std::min(320, full.width()),
                               std::min(320, full.height()));
              full.copy(crop).save(QString::fromUtf8(outPng));
            }
          }
          break;
        }
      }
    }
    require(reachedPop, "Cornelius did not reach Celtic Region 1 Place of Power");
    require(sawEffects5Transparent && maxEffects5Passes == 4u,
            "Place of Power charging must emit authentic 4-pass TRANSPARENT Effects5 seq 6");
  }

  // Native selected-unit order lines (Move, Follow/Guard, Attack grouping,
  // 4-view camera projection, 60/120 Hz subframe interpolation, targetRect scaling,
  // arrival clearing, enemy omission, and hidden-target suppression).
  {
    const auto matchesKindColor = [](QColor c, scene::NativeOrderLineKind kind) {
      if (c.alpha() < 80)
        return false;
      if (kind == scene::NativeOrderLineKind::move)
        return c.blue() > c.red() + 60 && c.green() > c.red() + 40;
      if (kind == scene::NativeOrderLineKind::attack)
        return c.red() > c.green() + 60;
      return c.green() > c.red() + 40;
    };
    const auto hasColorNear = [&](const QImage &img, QPointF pt,
                                  scene::NativeOrderLineKind kind, int radius = 4) {
      const int cx = int(std::lround(pt.x()));
      const int cy = int(std::lround(pt.y()));
      for (int dy = -radius; dy <= radius; ++dy) {
        for (int dx = -radius; dx <= radius; ++dx) {
          const int x = cx + dx;
          const int y = cy + dy;
          if (x >= 0 && x < img.width() && y >= 0 && y < img.height() &&
              matchesKindColor(img.pixelColor(x, y), kind))
            return true;
        }
      }
      return false;
    };
    const auto renderOverlayOnly = [](const scene::EncounterScene &s,
                                      const std::vector<scene::SceneIdentity> &sel,
                                      const QRectF &targetRect = {},
                                      QSize imageSize = {}) {
      const auto vp = s.viewport();
      const QSize sz = imageSize.isEmpty() ? QSize(vp.right - vp.left, vp.bottom - vp.top)
                                           : imageSize;
      QImage img(sz, QImage::Format_ARGB32);
      img.fill(Qt::transparent);
      QPainter painter(&img);
      scene::paintEncounterOverlays(painter, s, sel, encounter::BattleMode::roster, targetRect);
      return img;
    };

    encounter::RealmBattleRequest req;
    req.realm = "Celtic/Forest";
    req.section = "CFsec01";
    req.summonRoster = {1, 5};
    req.poolCapacity = 12;
    req.startingMana = 400;
    req.humanPlayer = true;
    auto realmState = encounter::newRealmBattle(install, req, 17);
    scene::EncounterScene orderScene(install, std::move(realmState));
    const auto rStatus = orderScene.battle();
    require(rStatus.has_value(), "order-lines realm battle missing status");
    const scene::SceneIdentity rWiz = rStatus->wizard;
    const scene::SceneIdentity rEnemyWiz{
        game::Family::creature, rStatus->enemyWizardSlot,
        orderScene.committed().generations.at(rStatus->enemyWizardSlot)};

    require(scene::collectNativeOrderLines(orderScene, {}).empty(),
            "empty selection must emit no order lines");
    require(scene::collectNativeOrderLines(orderScene, {rWiz}).empty(),
            "idle wizard must emit no order lines");

    // Summon two friendly creatures while wizard is idle.
    orderScene.cast(rWiz, 1);
    for (int i = 0; i < 6; ++i)
      orderScene.step();
    orderScene.cast(rWiz, 5);
    for (int i = 0; i < 6; ++i)
      orderScene.step();

    std::vector<scene::SceneIdentity> allies;
    {
      const auto &rc = orderScene.committed();
      for (unsigned slot = 0; slot < rc.world.creatures.size(); ++slot) {
        const auto &a = rc.world.creatures[slot].ai;
        if (slot == rWiz.slot || !a.active || a.health == 0 || a.owner != 0)
          continue;
        const scene::SceneIdentity id{game::Family::creature, slot, rc.generations.at(slot)};
        if (orderScene.selectable(id))
          allies.push_back(id);
      }
    }
    require(allies.size() >= 2, "expected 2 summoned creatures for order-lines test");
    const scene::SceneIdentity allyA = allies[0];
    const scene::SceneIdentity allyB = allies[1];

    // 1. Wizard Move order: deduplication, cyan midpoint/circle pixels, scaled targetRect,
    //    camera rotation, 60/120 Hz subframe interpolation, and arrival clearing.
    const auto rPos = orderScene.committed().world.creatures.at(rWiz.slot).ai.position;
    std::optional<game::Point> rOrdered;
    for (int dist = 2; dist <= 5 && !rOrdered; ++dist) {
      for (int dy = -dist; dy <= dist && !rOrdered; ++dy) {
        for (int dx = -dist; dx <= dist && !rOrdered; ++dx) {
          if (std::abs(dx) + std::abs(dy) != dist)
            continue;
          const game::Point candidate{rPos.x + dx, rPos.y + dy, rPos.z};
          rOrdered = orderScene.requestGroupAtCell(
              {rWiz}, candidate, encounter::Formation::line, encounter::Directive::automatic, false);
        }
      }
    }
    require(rOrdered.has_value(), "wizard move order failed in order-lines test");
    orderScene.centerCameraOnCell({(rPos.x + rOrdered->x) / 2, (rPos.y + rOrdered->y) / 2, rPos.z});
    const auto wizLines = scene::collectNativeOrderLines(orderScene, {rWiz, rWiz});
    require(wizLines.size() == 1 &&
                wizLines.front().kind == scene::NativeOrderLineKind::move &&
                wizLines.front().slot == rWiz.slot + 1u &&
                wizLines.front().destinationCell.has_value(),
            "moving wizard must emit one deduplicated move order line with destinationCell");
    // Verify 3D center-of-mass anchoring: wizard start point must be lifted above ground feet.
    {
      const auto &w = orderScene.committed().world.creatures.at(rWiz.slot);
      const auto wizGround = orderScene.projectCellToScreen(
          {w.ai.position.x, w.ai.position.y, w.ai.position.z});
      require(wizGround.has_value() && wizLines.front().from.y() < wizGround->y() - 12.0,
              "wizard order line must anchor at 3D center of mass above ground feet");
    }
    {
      const QImage overlay = renderOverlayOnly(orderScene, {rWiz});
      const QPointF mid = (wizLines.front().from + wizLines.front().to) * 0.5;
      require(hasColorNear(overlay, mid, scene::NativeOrderLineKind::move),
              "paintEncounterOverlays must paint cyan move line midpoint");
      require(hasColorNear(overlay, wizLines.front().to, scene::NativeOrderLineKind::move, 7),
              "paintEncounterOverlays must paint cyan destination circle");
      const QImage deselected = renderOverlayOnly(orderScene, {});
      require(!hasColorNear(deselected, mid, scene::NativeOrderLineKind::move),
              "deselected overlay must not paint wizard move line");

      // Verify scaled + letterboxed targetRect mapping (PureNativeBattleWindow path).
      const auto vp = orderScene.viewport();
      const double sceneW = double(vp.right - vp.left);
      const double sceneH = double(vp.bottom - vp.top);
      const QRectF target(40.0, 60.0, sceneW * 0.5, sceneH * 0.5);
      const QImage scaled = renderOverlayOnly(orderScene, {rWiz}, target, QSize(720, 480));
      const QPointF scaledMid(target.left() + mid.x() * 0.5, target.top() + mid.y() * 0.5);
      require(hasColorNear(scaled, scaledMid, scene::NativeOrderLineKind::move),
              "scaled/letterboxed targetRect must map order line accurately");
    }

    const QPointF view0To = wizLines.front().to;
    orderScene.rotateCamera(true);
    const auto rotLines = scene::collectNativeOrderLines(orderScene, {rWiz});
    require(rotLines.size() == 1 && rotLines.front().to != view0To,
            "camera rotation must re-project order line endpoints");
    orderScene.rotateCamera(false);

    bool sawSubframeInterp = false;
    bool arrived = false;
    for (int i = 0; i < 120; ++i) {
      require(orderScene.stepSimulationOnly(), "stepSimulationOnly failed in order-lines test");
      orderScene.renderInterpolated(0.0);
      const auto at0 = scene::collectNativeOrderLines(orderScene, {rWiz});
      orderScene.renderInterpolated(1.0);
      const auto at1 = scene::collectNativeOrderLines(orderScene, {rWiz});
      if (at0.size() == 1 && at1.size() == 1 && at0.front().from != at1.front().from)
        sawSubframeInterp = true;
      if (at1.empty()) {
        arrived = true;
        break;
      }
    }
    require(sawSubframeInterp, "order line start must interpolate smoothly across subframes");
    require(arrived, "arriving at destination must clear wizard move order line");

    // 2. Follow / Guard order: green dashed line with diamond endpoint marker.
    require(orderScene.requestGroupTarget({allyA}, rWiz, false, true), "guard order failed");
    const auto followLines = scene::collectNativeOrderLines(orderScene, {allyA});
    require(followLines.size() == 1 &&
                followLines.front().kind == scene::NativeOrderLineKind::follow,
            "guarding creature must emit one follow order line");
    {
      const QImage overlay = renderOverlayOnly(orderScene, {allyA});
      require(hasColorNear(overlay, followLines.front().to, scene::NativeOrderLineKind::follow, 7),
              "paintEncounterOverlays must paint green follow endpoint diamond");
    }

    // 3. Enemy unit selection must never leak enemy orders.
    require(orderScene.mutateSandboxState([&](command_session::Continuation &s) {
      auto &ew = s.world.creatures.at(rEnemyWiz.slot);
      ew.ai.behavior = 2;
      ew.destination = {std::min(ew.ai.position.x + 3, s.world.dimensions.x - 1),
                        ew.ai.position.y, ew.ai.position.z};
    }), "mutateSandboxState for enemy move failed");
    require(scene::collectNativeOrderLines(orderScene, {rEnemyWiz}).empty(),
            "enemy unit selection must never emit order lines");

    // 4. Shared-destination Attack grouping & stealthed/unrevealed enemy suppression.
    require(orderScene.mutateSandboxState([&](command_session::Continuation &s) {
      auto &a = s.world.creatures.at(allyA.slot);
      auto &b = s.world.creatures.at(allyB.slot);
      auto &e = s.world.creatures.at(rEnemyWiz.slot);
      const int z = a.ai.position.z;
      a.ai.position = {10, 8, z};
      a.finePosition = {10 * 32, 8 * 32, z * 16};
      b.ai.position = {10, 18, z};
      b.finePosition = {10 * 32, 18 * 32, z * 16};
      e.ai.position = {20, 13, z};
      e.finePosition = {20 * 32, 13 * 32, z * 16};
      e.ai.visible[0] = 1;
      e.specialVision = 0;
      s.execution.at(allyA.slot).follow = -1;
      s.execution.at(allyB.slot).follow = -1;
      a.ai.behavior = 3;
      a.ai.pending = 0;
      a.ai.target = int(rEnemyWiz.slot);
      b.ai.behavior = 3;
      b.ai.pending = 0;
      b.ai.target = int(rEnemyWiz.slot);
    }), "mutateSandboxState for shared attack failed");
    orderScene.setInWorldFogOfWar(false);
    orderScene.centerCameraOnCell(
        {15, 13, orderScene.committed().world.creatures.at(allyA.slot).ai.position.z});
    const auto attackLines = scene::collectNativeOrderLines(orderScene, {allyA, allyB});
    require(attackLines.size() == 2 &&
                attackLines[0].kind == scene::NativeOrderLineKind::attack &&
                attackLines[1].kind == scene::NativeOrderLineKind::attack &&
                attackLines[0].to == attackLines[1].to,
            "shared attack target must emit two attack lines to same endpoint");
    {
      const QImage overlay = renderOverlayOnly(orderScene, {allyA, allyB});
      const QPointF centroid = (attackLines[0].from + attackLines[1].from) * 0.5;
      const QPointF sharedMid = (centroid + attackLines[0].to) * 0.5;
      const QPointF indivMidA = (attackLines[0].from + attackLines[0].to) * 0.5;
      const QPointF indivMidB = (attackLines[1].from + attackLines[1].to) * 0.5;
      require(hasColorNear(overlay, sharedMid, scene::NativeOrderLineKind::attack),
              "shared attack target must draw one grouped red line from centroid");
      require(hasColorNear(overlay, attackLines[0].to, scene::NativeOrderLineKind::attack, 7),
              "shared attack target must draw red cross marker");
      require(!hasColorNear(overlay, indivMidA, scene::NativeOrderLineKind::attack, 3) &&
                  !hasColorNear(overlay, indivMidB, scene::NativeOrderLineKind::attack, 3),
              "shared attack target must suppress individual creature rays");
    }

    require(orderScene.mutateSandboxState([&](command_session::Continuation &s) {
      auto &e = s.world.creatures.at(rEnemyWiz.slot);
      e.specialVision = 1;
      e.ai.visible[0] = 0;
    }), "mutateSandboxState for hidden enemy failed");
    require(scene::collectNativeOrderLines(orderScene, {allyA, allyB}).empty(),
            "stealthed/unrevealed enemy target must not leak an attack order line");

    // 5. Formation Move clustering: adjacent destination cells collapse into ONE
    //    clean cyan line from group center of mass to formation center, while
    //    genuinely split destinations remain separate lines.
    require(orderScene.mutateSandboxState([&](command_session::Continuation &s) {
      auto &a = s.world.creatures.at(allyA.slot);
      auto &b = s.world.creatures.at(allyB.slot);
      const int z = a.ai.position.z;
      a.ai.position = {8, 6, z};
      a.finePosition = {8 * 32, 6 * 32, z * 16};
      b.ai.position = {8, 18, z};
      b.finePosition = {8 * 32, 18 * 32, z * 16};
      s.execution.at(allyA.slot).follow = -1;
      s.execution.at(allyB.slot).follow = -1;
      a.ai.behavior = 2;
      a.ai.pending = 0;
      a.destination = {18, 12, z};
      b.ai.behavior = 2;
      b.ai.pending = 0;
      b.destination = {19, 12, z}; // Adjacent formation slot (dx=1)
    }), "mutateSandboxState for formation move failed");
    orderScene.centerCameraOnCell(
        {14, 12, orderScene.committed().world.creatures.at(allyA.slot).ai.position.z});
    const auto formLines = scene::collectNativeOrderLines(orderScene, {allyA, allyB});
    require(formLines.size() == 2 &&
                formLines[0].kind == scene::NativeOrderLineKind::move &&
                formLines[1].kind == scene::NativeOrderLineKind::move,
            "formation move must collect two individual move lines");
    const auto formGrouped = scene::groupNativeOrderLines(formLines);
    const auto formGroupedRev = scene::groupNativeOrderLines({formLines[1], formLines[0]});
    require(formGrouped.size() == 1 && formGrouped.front().memberCount == 2u &&
                formGroupedRev.size() == 1 &&
                std::hypot(formGrouped.front().from.x() - formGroupedRev.front().from.x(),
                           formGrouped.front().from.y() - formGroupedRev.front().from.y()) < 0.01 &&
                std::hypot(formGrouped.front().to.x() - formGroupedRev.front().to.x(),
                           formGrouped.front().to.y() - formGroupedRev.front().to.y()) < 0.01,
            "adjacent formation move must collapse deterministically to one grouped line");
    {
      const QImage overlay = renderOverlayOnly(orderScene, {allyA, allyB});
      const QPointF sharedMid = (formGrouped.front().from + formGrouped.front().to) * 0.5;
      const QPointF indivMidA = (formLines[0].from + formLines[0].to) * 0.5;
      const QPointF indivMidB = (formLines[1].from + formLines[1].to) * 0.5;
      require(hasColorNear(overlay, sharedMid, scene::NativeOrderLineKind::move),
              "formation move must draw one grouped cyan line from center of mass");
      require(hasColorNear(overlay, formGrouped.front().to, scene::NativeOrderLineKind::move, 7),
              "formation move must draw single destination circle at formation center");
      require(!hasColorNear(overlay, indivMidA, scene::NativeOrderLineKind::move, 3) &&
                  !hasColorNear(overlay, indivMidB, scene::NativeOrderLineKind::move, 3),
              "formation move must suppress separate individual rays");
    }

    // Multi-unit formation chain (4 adjacent cells spanning >2 tiles total) must
    // still collapse to 1 connected component, while a distant unit stays separate.
    {
      const int z = 3;
      const std::vector<scene::NativeOrderLine> chain = {
          {1, scene::NativeOrderLineKind::move, {100, 100}, {300, 100}, game::Point{10, 10, z}},
          {2, scene::NativeOrderLineKind::move, {100, 140}, {320, 110}, game::Point{12, 10, z}},
          {3, scene::NativeOrderLineKind::move, {100, 180}, {340, 120}, game::Point{14, 10, z}},
          {4, scene::NativeOrderLineKind::move, {100, 220}, {360, 130}, game::Point{16, 10, z}},
          {5, scene::NativeOrderLineKind::move, {100, 300}, {500, 300}, game::Point{25, 22, z}},
      };
      const auto clustered = scene::groupNativeOrderLines(chain);
      require(clustered.size() == 2 &&
                  ((clustered[0].memberCount == 4u && clustered[1].memberCount == 1u) ||
                   (clustered[0].memberCount == 1u && clustered[1].memberCount == 4u)),
              "connected formation chain must merge to 1 arrow while distant destination stays separate");
    }

    // Flying creature anchor must rise above ground-level anchor by flight lift.
    {
      const auto groundCenter = orderScene.interpolatedActorFineCenter(allyA);
      require(groundCenter.has_value(), "expected ground center-of-mass for allyA");
      require(orderScene.mutateSandboxState([&](command_session::Continuation &s) {
        s.world.creatures.at(allyA.slot).ai.flying = 1;
      }), "mutateSandboxState for flying ally failed");
      const auto flyingCenter = orderScene.interpolatedActorFineCenter(allyA);
      require(flyingCenter.has_value() && flyingCenter->z >= groundCenter->z + 16,
              "flying creature center-of-mass anchor must include visual flight lift");
    }

    // 6. Autonomous creature status badges (Retreat=2, Escape=6, Return=7 in behavior 11):
    //    labels, hidden-threat redaction, amber shield vs neutral return arrow pixels,
    //    650 ms entry pulse then steady, unselected compact vs selected/hovered label,
    //    and offscreen omission.
    {
      require(scene::nativeCreatureStatusLabel(
                  {1, scene::NativeCreatureStatusKind::retreat, 1, 0, {}, true}) ==
                  QStringLiteral("Retreating"),
              "retreat without threat must say Retreating without inventing fear cause");
      require(scene::nativeCreatureStatusLabel(
                  {1, scene::NativeCreatureStatusKind::retreat, 1, 19, {}, true}) ==
                  QStringLiteral("Retreating from Dragon"),
              "retreat with visible Dragon threat must include threat name");
      require(scene::nativeCreatureStatusLabel(
                  {1, scene::NativeCreatureStatusKind::escape, 1, 0, {}, true}) ==
                  QStringLiteral("Escaping danger"),
              "escape label mismatch");
      require(scene::nativeCreatureStatusLabel(
                  {1, scene::NativeCreatureStatusKind::returning, 1, 0, {}, true}) ==
                  QStringLiteral("Returning to position"),
              "return label mismatch");

      require(orderScene.mutateSandboxState([&](command_session::Continuation &s) {
        auto &a = s.world.creatures.at(allyA.slot);
        auto &b = s.world.creatures.at(allyB.slot);
        auto &e = s.world.creatures.at(rEnemyWiz.slot);
        const int z = a.ai.position.z;
        a.ai.flying = 0;
        a.ai.position = {14, 12, z};
        a.finePosition = {14 * 32, 12 * 32, z * 16};
        a.ai.behavior = 11;
        a.ai.pending = 0;
        a.substate = 2; // Retreat
        a.ai.target = int(rEnemyWiz.slot);
        b.ai.position = {18, 12, z};
        b.finePosition = {18 * 32, 12 * 32, z * 16};
        b.ai.behavior = 11;
        b.ai.pending = 0;
        b.substate = 7; // Returning
        b.ai.target = -1;
        e.ai.position = {20, 13, z};
        e.finePosition = {20 * 32, 13 * 32, z * 16};
        e.ai.visible[0] = 1;
        e.specialVision = 0;
      }), "mutateSandboxState for creature status badges failed");
      orderScene.centerCameraOnCell(
          {16, 12, orderScene.committed().world.creatures.at(allyA.slot).ai.position.z});

      const auto statuses = scene::collectNativeCreatureStatuses(orderScene, {});
      require(statuses.size() == 2, "expected 2 autonomous status badges for unselected owned units");
      const auto &stRetreat =
          statuses[0].kind == scene::NativeCreatureStatusKind::retreat ? statuses[0] : statuses[1];
      const auto &stReturn =
          statuses[0].kind == scene::NativeCreatureStatusKind::returning ? statuses[0] : statuses[1];
      require(!stRetreat.selected && stRetreat.targetType == 1u &&
                  scene::nativeCreatureStatusLabel(stRetreat) ==
                      QStringLiteral("Retreating from Wizard"),
              "visible enemy wizard threat must populate Retreating from Wizard");
      require(!stReturn.selected && stReturn.targetType == 0u,
              "returning status must have targetType 0");

      const auto amberCount = [](const QImage &img, QPointF pt) {
        unsigned n = 0;
        const int cx = int(std::lround(pt.x()));
        const int cy = int(std::lround(pt.y()));
        for (int dy = -12; dy <= 12; ++dy) {
          for (int dx = -12; dx <= 12; ++dx) {
            const int x = cx + dx, y = cy + dy;
            if (x < 0 || x >= img.width() || y < 0 || y >= img.height())
              continue;
            const QColor c = img.pixelColor(x, y);
            if (c.alpha() > 80 && c.red() > 180 && c.green() > 110 && c.blue() < 110)
              ++n;
          }
        }
        return n;
      };
      const auto neutralCount = [](const QImage &img, QPointF pt) {
        unsigned n = 0;
        const int cx = int(std::lround(pt.x()));
        const int cy = int(std::lround(pt.y()));
        for (int dy = -12; dy <= 12; ++dy) {
          for (int dx = -12; dx <= 12; ++dx) {
            const int x = cx + dx, y = cy + dy;
            if (x < 0 || x >= img.width() || y < 0 || y >= img.height())
              continue;
            const QColor c = img.pixelColor(x, y);
            if (c.alpha() > 80 && c.blue() > 160 && c.red() > 110 && c.red() < 220)
              ++n;
          }
        }
        return n;
      };
      const auto labelPixelsRightOf = [](const QImage &img, QPointF badgeCenter) {
        unsigned n = 0;
        const int x0 = std::max(0, int(std::lround(badgeCenter.x())) + 14);
        const int x1 = std::min(img.width(), int(std::lround(badgeCenter.x())) + 130);
        const int y0 = std::max(0, int(std::lround(badgeCenter.y())) - 10);
        const int y1 = std::min(img.height(), int(std::lround(badgeCenter.y())) + 10);
        for (int y = y0; y < y1; ++y) {
          for (int x = x0; x < x1; ++x) {
            const QColor c = img.pixelColor(x, y);
            if (c.alpha() > 120 && c.red() > 200 && c.green() > 190 && c.blue() > 160)
              ++n;
          }
        }
        return n;
      };

      const QPointF retreatBadge(stRetreat.anchor.x(), stRetreat.anchor.y() - 24.0);
      const QPointF returnBadge(stReturn.anchor.x(), stReturn.anchor.y() - 24.0);
      const auto vp = orderScene.viewport();
      const auto paintWithState = [&](const std::vector<scene::SceneIdentity> &sel,
                                      scene::NativeStatusOverlayState *st) {
        QImage img(vp.right - vp.left, vp.bottom - vp.top, QImage::Format_ARGB32);
        img.fill(Qt::transparent);
        QPainter p(&img);
        scene::paintEncounterOverlays(p, orderScene, sel, encounter::BattleMode::roster, {}, false,
                                      st);
        return img;
      };

      scene::NativeStatusOverlayState pulseState;
      pulseState.sessionNonce = 1;
      pulseState.nowMs = 100;
      const QImage imgUnselected = paintWithState({}, &pulseState);
      require(pulseState.anyPulsing, "newly entered status badge must start bounded pulse");
      require(amberCount(imgUnselected, retreatBadge) > 8u,
              "unselected retreating creature must paint amber shield badge");
      require(neutralCount(imgUnselected, returnBadge) > 8u,
              "unselected returning creature must paint blue-gray return arrow badge");
      require(labelPixelsRightOf(imgUnselected, retreatBadge) == 0u,
              "unselected unhovered badge must remain compact without text box");

      // Hovering over the retreat badge reveals its text explanation.
      pulseState.nowMs = 900;
      pulseState.cursorScenePos = retreatBadge;
      const QImage imgHovered = paintWithState({}, &pulseState);
      require(!pulseState.anyPulsing, "pulse must settle after 650 ms");
      require(labelPixelsRightOf(imgHovered, retreatBadge) > 20u,
              "hovering retreat badge must reveal readable status label");

      // Selecting the retreating creature reveals its label even without hover.
      pulseState.cursorScenePos.reset();
      const QImage imgSelected = paintWithState({allyA}, &pulseState);
      require(labelPixelsRightOf(imgSelected, retreatBadge) > 20u,
              "selected retreating creature must display status label");

      // Hidden/stealthed enemy threat must redact target species name.
      require(orderScene.mutateSandboxState([&](command_session::Continuation &s) {
        auto &e = s.world.creatures.at(rEnemyWiz.slot);
        e.specialVision = 1;
        e.ai.visible[0] = 0;
      }), "mutateSandboxState for hidden threat redaction failed");
      const auto redacted = scene::collectNativeCreatureStatuses(orderScene, {allyA});
      const auto itR = std::find_if(redacted.begin(), redacted.end(), [](const auto &s) {
        return s.kind == scene::NativeCreatureStatusKind::retreat;
      });
      require(itR != redacted.end() && itR->targetType == 0u &&
                  scene::nativeCreatureStatusLabel(*itR) == QStringLiteral("Retreating"),
              "hidden threat must redact species name to plain Retreating");
    }

    // 7. Toroidal map wrapping in EncounterScene: camera wrap priorities,
    //    cross-seam fog reveal, wrapped entity-vs-terrain depth sorting across
    //    all 4 views, wrapped order-line grouping, and unwrapped minimap quad.
    {
      const auto dims = orderScene.committed().world.dimensions;
      const auto initCam = orderScene.scene().camera();
      require(initCam.wrapColumnPriority == std::int32_t(dims.x) * 32 &&
                  initCam.wrapRowPriority == std::int32_t(dims.y) * 32,
              "EncounterScene must configure toroidal wrapColumnPriority/wrapRowPriority");

      // Cross-seam Move formation clustering across x=0|width-1.
      {
        const std::vector<scene::NativeOrderLine> seamOrders = {
            {1, scene::NativeOrderLineKind::move, {100, 100}, {200, 100}, game::Point{0, 10, 2}},
            {2, scene::NativeOrderLineKind::move, {120, 100}, {220, 100},
             game::Point{dims.x - 1, 10, 2}},
        };
        const auto groupedSeam = scene::groupNativeOrderLines(seamOrders, dims.x, dims.y);
        require(groupedSeam.size() == 1 && groupedSeam.front().memberCount == 2u,
                "adjacent move orders straddling x=0|width-1 must group into 1 arrow");
      }

      // centerCameraOnCell with negative coordinates must wrap toroidally.
      orderScene.centerCameraOnCell({-1, -1, 2});
      const auto wrappedCam = orderScene.scene().camera();
      require(wrappedCam.column == dims.x - 1 && wrappedCam.row == dims.y - 1,
              "centerCameraOnCell must wrap coordinates modulo map dimensions");

      // Place allyA at x=0, center camera across the seam, and check all 4 views:
      // wrapped fog reveals x=dims.x-1, minimap quad is unwrapped (< 0), and
      // allyA's pickSnapshot depth strictly exceeds its supporting floor tile.
      const int seamY = 10;
      const int seamZ = orderScene.committed().world.creatures.at(allyA.slot).ai.position.z;
      require(orderScene.mutateSandboxState([&](command_session::Continuation &s) {
        auto &a = s.world.creatures.at(allyA.slot);
        a.ai.active = 1;
        a.ai.health = 100;
        a.ai.position = {0, seamY, seamZ};
        a.finePosition = {0, seamY * 32, seamZ * 16};
        a.ai.behavior = 1;
        a.ai.pending = 0;
        a.ai.motion = 0;
      }), "mutateSandboxState for seam entity placement failed");

      const auto &vis = orderScene.minimapVisibility();
      require(vis.size() == std::size_t(dims.x) * std::size_t(dims.y),
              "minimapVisibility must cover full map");
      require(vis[std::size_t(seamY) * std::size_t(dims.x) + std::size_t(dims.x - 1)] == 2u,
              "ally at x=0 must reveal fog of war across seam onto x=width-1");

      for (unsigned v = 0; v < 4u; ++v) {
        auto cam = orderScene.scene().camera();
        cam.view = v;
        orderScene.setCamera(cam);
        // Center slightly inside x=dims.x-2 so x=0 sits on the wrapped half in views 0/3,
        // and x=dims.x-1 sits on the wrapped half in views 1/2.
        orderScene.centerCameraOnCell({(v == 0u || v == 3u) ? (dims.x - 2) : 1, seamY, seamZ});
        const auto &snap = orderScene.frame().pickSnapshot;
        require(snap != nullptr, "pickSnapshot missing at seam");
        std::optional<std::int32_t> allyDepth;
        std::optional<std::int32_t> floorDepth;
        for (const auto &e : snap->entries) {
          if (e.kind == scene::ScenePickSnapshot::EntryKind::creature && e.a == allyA.slot)
            allyDepth = allyDepth ? std::max(*allyDepth, e.depth) : e.depth;
          if (e.kind == scene::ScenePickSnapshot::EntryKind::terrain &&
              (e.a % unsigned(dims.x)) == 0u && (e.b % unsigned(dims.y)) == unsigned(seamY) &&
              int(e.c) <= seamZ) {
            floorDepth = floorDepth ? std::max(*floorDepth, e.depth) : e.depth;
          }
        }
        require(allyDepth.has_value(), "ally at x=0 must appear in pickSnapshot across seam");
        if (floorDepth.has_value()) {
          require(*allyDepth > *floorDepth,
                  "wrapped ally at x=0 must sort in front of its supporting floor tile in all 4 views");
        }
      }

      orderScene.centerCameraOnCell({0, seamY, seamZ});
      const auto hudSnap = scene::buildEncounterHudSnapshot(orderScene, {});
      require(hudSnap.minimap.cameraViewportQuad.has_value(),
              "minimap snapshot must provide cameraViewportQuad");
      bool hasNegativeCorner = false;
      for (const auto &pt : *hudSnap.minimap.cameraViewportQuad) {
        if (pt.x() < 0.0)
          hasNegativeCorner = true;
      }
      require(hasNegativeCorner,
              "minimap cameraViewportQuad centered at x=0 must stay unwrapped (< 0) for seam wrap");
    }
  }

  // 9. Creature LOS visibility under explored shroud (Chaos.exe 0x4f8960 / 0x52b540):
  //    Once an enemy creature leaves the player's line of sight and its owner
  //    visibility countdown (ai.visible[0]) reaches 0, it must disappear from
  //    the 3D world queue, pick snapshot, proximity picker, and HUD/minimap
  //    even if it remains on explored shroud terrain (not unexplored FOW).
  {
    encounter::RealmBattleRequest req;
    req.realm = "Celtic/Forest";
    req.section = "CFsec01";
    req.summonRoster = {1, 5};
    req.poolCapacity = 8;
    req.startingMana = 200;
    req.humanPlayer = true;
    auto state = encounter::newRealmBattle(install, req, 17);
    scene::EncounterScene visScene(install, std::move(state));
    require(visScene.inWorldFogOfWar(), "visScene must start with FOW enabled");
    const auto status = visScene.battle();
    require(status.has_value() && status->enemyWizardSlot == 1u,
            "visScene missing enemy wizard at slot 1");
    const unsigned enemySlot = status->enemyWizardSlot;
    const auto dims = visScene.committed().world.dimensions;
    const auto enemyId = scene::SceneIdentity{
        game::Family::creature, enemySlot,
        visScene.committed().generations.at(enemySlot)};
    const auto playerId = status->wizard;
    const auto enemyPos = visScene.committed().world.creatures.at(enemySlot).ai.position;
    const auto playerStartPos = visScene.committed().world.creatures.at(playerId.slot).ai.position;

    auto enemyInQueue = [&]() {
      for (const auto &e : visScene.frame().queue) {
        if (e.actor == enemyId && e.draw.visible)
          return true;
      }
      return false;
    };
    auto enemyInPickSnapshot = [&]() {
      if (!visScene.frame().pickSnapshot)
        return false;
      for (const auto &e : visScene.frame().pickSnapshot->entries) {
        if (e.kind == scene::ScenePickSnapshot::EntryKind::creature && e.a == enemySlot)
          return true;
      }
      return false;
    };
    auto enemyInHudUnits = [&]() {
      const auto snap = scene::buildEncounterHudSnapshot(visScene, {});
      for (const auto &u : snap.units) {
        if (u.id.slot == enemySlot)
          return true;
      }
      return false;
    };
    auto playerInQueue = [&]() {
      for (const auto &e : visScene.frame().queue) {
        if (e.actor == playerId && e.draw.visible)
          return true;
      }
      return false;
    };

    // Place player right beside enemy so enemy tile becomes explored & lit, and enemy is sighted.
    visScene.centerCameraOnCell({enemyPos.x, enemyPos.y, enemyPos.z});
    require(visScene.mutateSandboxState([&](command_session::Continuation &c) {
      auto &p = c.world.creatures.at(playerId.slot);
      auto &e = c.world.creatures.at(enemySlot);
      if (c.native.ownerVisibility) {
        for (auto &def : c.native.ownerVisibility->definitions)
          def.range = 5;
      }
      p.ai.position = {(enemyPos.x + 1) % dims.x, enemyPos.y, enemyPos.z};
      p.finePosition = {p.ai.position.x * 32, p.ai.position.y * 32, p.ai.position.z * 16};
      p.ai.motion = 0;
      p.ai.behavior = 1;
      p.ai.pending = 0;
      p.ai.engaged = 0;
      p.ai.incoming = 0;
      p.ai.readiness = 0;
      p.ai.target = -1;
      e.ai.motion = 0;
      e.ai.behavior = 1;
      e.ai.pending = 0;
      e.ai.engaged = 0;
      e.ai.incoming = 0;
      e.ai.readiness = 0;
      e.ai.target = -1;
      e.ai.visible[0] = 30u;
    }), "mutateSandboxState for initial sighting failed");

    const std::size_t enemyFlat =
        std::size_t(enemyPos.y) * std::size_t(dims.x) + std::size_t(enemyPos.x);
    require(visScene.actorVisibleToLocal(enemySlot),
            "sighted enemy must report actorVisibleToLocal == true");
    require(enemyInQueue() && enemyInPickSnapshot() && enemyInHudUnits(),
            "sighted enemy must be drawn, pickable, and listed on HUD/minimap");
    require(visScene.minimapVisibility().at(enemyFlat) == 2u,
            "enemy cell must be live-revealed while player stands adjacent");
    const auto enemyScreen = visScene.projectCellToScreen({enemyPos.x, enemyPos.y, enemyPos.z});
    require(enemyScreen.has_value(), "failed to project enemy screen position");
    require(visScene.pickActorPe32(int(std::lround(enemyScreen->x())),
                                   int(std::lround(enemyScreen->y()))) == enemyId,
            "sighted enemy must be pickable via pickActorPe32");

    // Move player far away (opposite side of map, well beyond sight range 5) so the
    // enemy stays on explored shroud terrain (not unexplored FOW) and let
    // UpdateVisibility naturally tick ai.visible[0] down to 0.
    const auto farPos = command_session::model::Cell{
        (enemyPos.x + dims.x / 2) % dims.x,
        (enemyPos.y + dims.y / 2) % dims.y,
        playerStartPos.z};
    require(visScene.mutateSandboxState([&](command_session::Continuation &c) {
      auto &p = c.world.creatures.at(playerId.slot);
      p.ai.position = farPos;
      p.finePosition = {farPos.x * 32, farPos.y * 32, farPos.z * 16};
      p.ai.motion = 0;
      p.ai.behavior = 1;
      p.ai.pending = 0;
      p.ai.engaged = 0;
      p.ai.incoming = 0;
      p.ai.readiness = 0;
      p.ai.target = -1;
      // Keep enemy stationary on the explored tile.
      auto &e = c.world.creatures.at(enemySlot);
      e.ai.position = enemyPos;
      e.finePosition = {enemyPos.x * 32, enemyPos.y * 32, enemyPos.z * 16};
      e.ai.motion = 0;
      e.ai.behavior = 1;
      e.ai.pending = 0;
      e.ai.engaged = 0;
      e.ai.incoming = 0;
      e.ai.readiness = 0;
      e.ai.target = -1;
      // Move any allied guards with player so only player sight applies.
      for (unsigned s = 0; s < c.world.creatures.size(); ++s) {
        if (s != playerId.slot && s != enemySlot && c.world.creatures[s].ai.owner == 0) {
          c.world.creatures[s].ai.position = farPos;
          c.world.creatures[s].finePosition = p.finePosition;
          c.world.creatures[s].ai.motion = 0;
          c.world.creatures[s].ai.behavior = 1;
          c.world.creatures[s].ai.pending = 0;
          c.world.creatures[s].ai.target = -1;
        }
      }
    }), "mutateSandboxState for moving player out of sight failed");

    for (unsigned t = 0; t < 40u; ++t) {
      visScene.step();
      if (visScene.committed().world.creatures.at(enemySlot).ai.visible[0] == 0u)
        break;
    }
    const auto &enemyAfter = visScene.committed().world.creatures.at(enemySlot);
    const std::size_t enemyAfterFlat =
        std::size_t(enemyAfter.ai.position.y) * std::size_t(dims.x) +
        std::size_t(enemyAfter.ai.position.x);
    visScene.centerCameraOnCell(
        {enemyAfter.ai.position.x, enemyAfter.ai.position.y, enemyAfter.ai.position.z});
    require(enemyAfter.ai.visible[0] == 0u,
            "out-of-sight enemy ai.visible[0] must decay to 0");
    require(visScene.minimapVisibility().at(enemyAfterFlat) == 1u,
            "out-of-sight enemy must still be standing on explored shroud (state 1, not unexplored 0)");
    require(!visScene.actorVisibleToLocal(enemySlot),
            "out-of-sight enemy on explored shroud must report actorVisibleToLocal == false");
    require(!enemyInQueue(),
            "out-of-sight enemy on explored shroud must NOT be emitted to 3D frame queue");
    require(!enemyInPickSnapshot(),
            "out-of-sight enemy on explored shroud must NOT appear in pickSnapshot");
    require(!enemyInHudUnits(),
            "out-of-sight enemy on explored shroud must NOT appear in HUD/minimap units");
    const auto hiddenScreen = visScene.projectCellToScreen(
        {enemyAfter.ai.position.x, enemyAfter.ai.position.y, enemyAfter.ai.position.z});
    require(hiddenScreen.has_value(), "failed to project hidden enemy screen position");
    require(!(visScene.pickActorPe32(int(std::lround(hiddenScreen->x())),
                                     int(std::lround(hiddenScreen->y()))) == enemyId),
            "out-of-sight enemy on explored shroud must NOT be pickable via pickActorPe32");

    // Verify FOW toggle off immediately reveals the hidden enemy, and toggling back hides it again.
    visScene.setInWorldFogOfWar(false);
    require(visScene.actorVisibleToLocal(enemySlot) && enemyInQueue() &&
                enemyInPickSnapshot() && enemyInHudUnits(),
            "disabling FOW must immediately reveal out-of-sight enemy");
    visScene.setInWorldFogOfWar(true);
    require(!visScene.actorVisibleToLocal(enemySlot) && !enemyInQueue() &&
                !enemyInPickSnapshot() && !enemyInHudUnits(),
            "re-enabling FOW must immediately hide out-of-sight enemy again");

    // Verify player's own wizard stays visible when centered on player.
    const auto curPlayerPos = visScene.committed().world.creatures.at(playerId.slot).ai.position;
    visScene.centerCameraOnCell({curPlayerPos.x, curPlayerPos.y, curPlayerPos.z});
    require(visScene.actorVisibleToLocal(playerId.slot) && playerInQueue(),
            "player's own wizard must remain visible with FOW enabled");
  }

  // 11. Place-of-Power FOW illumination invariant: once the local player loses
  //     sight of a PoP (e.g. a nearby creature dies or leaves), an enemy-occupied
  //     PoP must NOT stay illuminated in pe32LightFow, must NOT emit Effect 0x11
  //     charging mist, and must NOT leak enemy occupancy into HUD/minimap state.
  {
    encounter::RealmBattleRequest popFowReq;
    popFowReq.realm = "Celtic/Forest";
    popFowReq.section = "CFsec01";
    popFowReq.summonRoster = {1, 2, 11};
    popFowReq.poolCapacity = 10;
    popFowReq.startingMana = 0;
    popFowReq.humanPlayer = true;
    popFowReq.powerPointsOnly = true;
    auto popFowState = encounter::newRealmBattle(install, popFowReq, 29);
    scene::EncounterScene popFowScene(install, std::move(popFowState));
    const auto st0 = popFowScene.battle();
    require(st0.has_value() && !st0->realmPowerSites.empty(),
            "CFsec01 missing Place of Power for FOW illumination test");
    const auto popStand = st0->realmPowerSites.front().stand;
    const auto dims = popFowScene.committed().world.dimensions;
    const std::size_t popFlat =
        std::size_t(popStand.y) * std::size_t(dims.x) + std::size_t(popStand.x);
    const unsigned enemySlot = st0->enemyWizardSlot;

    // Pick a near walkable cell on the same level, and the farthest walkable cell
    // on the map (maximizing toroidal Euclidean distance so it is strictly outside
    // both ViewRange and PE32 FOW radius 17).
    auto findSurfaceZ = [&](int x, int y, bool sameLevel) -> std::optional<int> {
      const auto &cells = popFowScene.committed().native.cells;
      for (int z = dims.z - 1; z >= 1; --z) {
        if (sameLevel && std::abs(z - popStand.z) > 1)
          continue;
        const std::size_t idx =
            (std::size_t(z) * std::size_t(dims.y) + std::size_t(y)) * std::size_t(dims.x) +
            std::size_t(x);
        const std::size_t below =
            (std::size_t(z - 1) * std::size_t(dims.y) + std::size_t(y)) * std::size_t(dims.x) +
            std::size_t(x);
        if (idx < cells.size() && below < cells.size() &&
            cells[below].kind != 0u && (cells[idx].flags & 0x0080u) == 0u) {
          return z;
        }
      }
      return std::nullopt;
    };
    std::optional<game::Point> nearCell;
    std::optional<game::Point> farCell;
    int bestFarD2 = -1;
    for (int y = 0; y < dims.y; ++y) {
      for (int x = 0; x < dims.x; ++x) {
        const int dx = std::min(std::abs(x - popStand.x), dims.x - std::abs(x - popStand.x));
        const int dy = std::min(std::abs(y - popStand.y), dims.y - std::abs(y - popStand.y));
        const int cheb = std::max(dx, dy);
        if (!nearCell && cheb >= 2 && cheb <= 4) {
          if (const auto z = findSurfaceZ(x, y, true))
            nearCell = game::Point{x, y, *z};
        }
        const int d2 = dx * dx + dy * dy;
        if (d2 > bestFarD2) {
          if (const auto z = findSurfaceZ(x, y, false)) {
            bestFarD2 = d2;
            farCell = game::Point{x, y, *z};
          }
        }
      }
    }
    require(nearCell.has_value() && farCell.has_value() && bestFarD2 >= 20 * 20,
            "failed to locate near/far walkable cells for PoP FOW test");

    auto hasPopChargeEffectInQueue = [&]() -> bool {
      for (const auto &row : popFowScene.frame().queue) {
        if (row.draw.resource.kind == assets::ResourceKind::effect &&
            row.draw.resource.name == "effects5" &&
            row.kind == 2 &&
            row.draw.frame >= 134u && row.draw.frame <= 214u) {
          return true;
        }
      }
      return false;
    };

    auto pinPositions = [&](const game::Point &playerPos, bool killNonWizardFriendly) {
      require(popFowScene.mutateSandboxState([&](command_session::Continuation &c) {
        auto &e = c.world.creatures.at(enemySlot);
        e.ai.position = {popStand.x, popStand.y, popStand.z};
        e.finePosition = {popStand.x * 32, popStand.y * 32, popStand.z * 16};
        e.ai.motion = 0;
        e.ai.behavior = 1;
        e.ai.target = -1;
        e.ai.engaged = 0;
        e.ai.pending = 0;
        for (unsigned s = 0; s < c.world.creatures.size(); ++s) {
          auto &cr = c.world.creatures[s];
          if (!cr.ai.active || cr.ai.health == 0)
            continue;
          if (cr.ai.owner == 0) {
            if (killNonWizardFriendly && s != 0u) {
              cr.ai.health = 0;
              cr.ai.active = false;
              continue;
            }
            cr.ai.position = {playerPos.x, playerPos.y, playerPos.z};
            cr.finePosition = {playerPos.x * 32, playerPos.y * 32, playerPos.z * 16};
            cr.ai.motion = 0;
            cr.ai.behavior = 1;
            cr.ai.target = -1;
            cr.ai.engaged = 0;
            cr.ai.pending = 0;
          }
        }
      }, false), "mutateSandboxState for PoP FOW pin failed");
    };

    // Phase A: Place enemy wizard on the PoP while player wizard stands nearby (visible).
    popFowScene.centerCameraOnCell(popStand);
    for (unsigned t = 0; t < 12u; ++t) {
      pinPositions(*nearCell, false);
      popFowScene.step();
      ++totalFrames;
    }
    require(popFowScene.minimapVisibility().at(popFlat) == 2u,
            "nearby player unit must reveal PoP cell as live-visible (2)");
    require(popFowScene.actorVisibleToLocal(enemySlot),
            "enemy wizard occupying nearby PoP must be visible to local player");
    require(popFowScene.pe32LightFow() != nullptr &&
                popFowScene.pe32LightFow()->displayAt(popStand.x, popStand.y, popStand.z) >
                    popFowScene.pe32LightConfig().ambientLight,
            "visible PoP must be brighter than explored shroud ambient light");
    require(hasPopChargeEffectInQueue(),
            "visible enemy-occupied PoP must render Effect 0x11 charging mist");
    {
      scene::EncounterHudViewState view;
      view.revision = 1;
      view.mode = encounter::BattleMode::power;
      const auto hudVis = scene::buildEncounterHudSnapshot(popFowScene, view);
      bool sawEnemyPop = false;
      for (const auto &p : hudVis.placesOfPower) {
        if (p.cell.x == popStand.x && p.cell.y == popStand.y &&
            p.owner == hud::Faction::enemy) {
          sawEnemyPop = true;
        }
      }
      require(sawEnemyPop, "visible enemy-occupied PoP must report enemy ownership in HUD");
    }

    // Phase B: Remove player sight from the PoP (player moves out of sight and any
    // nearby friendly creature dies while enemy remains on the PoP). After FOW
    // amortisation completes, the PoP must drop to explored shroud with NO
    // illumination, NO Effect 0x11, and NO HUD leak.
    popFowScene.centerCameraOnCell(popStand);
    for (unsigned t = 0; t < 24u; ++t) {
      pinPositions(*farCell, true);
      popFowScene.step();
      ++totalFrames;
    }
    const int popVisAfter = int(popFowScene.minimapVisibility().at(popFlat));
    if (popVisAfter != 1) {
      std::string diag = "out-of-sight previously seen PoP must be explored shroud (1), got " +
                         std::to_string(popVisAfter) + " dims=" + std::to_string(dims.x) + "x" +
                         std::to_string(dims.y) + " far=(" + std::to_string(farCell->x) + "," +
                         std::to_string(farCell->y) + ") pop=(" + std::to_string(popStand.x) + "," +
                         std::to_string(popStand.y) + ") obs=" +
                         std::to_string(popFowScene.committed().native.observationPoints.size()) +
                         " creatures=[";
      const auto &crList = popFowScene.committed().world.creatures;
      const auto &vDefs = popFowScene.committed().native.ownerVisibility
                              ? popFowScene.committed().native.ownerVisibility->definitions
                              : std::vector<command_session::model::SightDefinition>{};
      for (unsigned s = 0; s < crList.size(); ++s) {
        const auto &a = crList[s].ai;
        if (!a.active || a.health == 0)
          continue;
        const int rng = s < vDefs.size() ? vDefs[s].range : -1;
        diag += "s" + std::to_string(s) + ":o" + std::to_string(a.owner) + "@(" +
                std::to_string(a.position.x) + "," + std::to_string(a.position.y) + "," +
                std::to_string(a.position.z) + ")r=" + std::to_string(rng) + " ";
      }
      diag += "]";
      require(false, diag.c_str());
    }
    const int shroudedLight =
        popFowScene.pe32LightFow()->displayAt(popStand.x, popStand.y, popStand.z);
    require(shroudedLight <= popFowScene.pe32LightConfig().ambientLight,
            ("shrouded enemy-occupied PoP must NOT remain illuminated above shroud ambient light (got " +
             std::to_string(shroudedLight) + ")").c_str());
    require(popFowScene.pe32LightVisibility().at(popFlat) <= 128u,
            "shrouded enemy-occupied PoP must NOT export live (>128) FOW light visibility");
    require(!hasPopChargeEffectInQueue(),
            "shrouded enemy-occupied PoP must NOT render Effect 0x11 charging mist");
    {
      scene::EncounterHudViewState view;
      view.revision = 2;
      view.mode = encounter::BattleMode::power;
      const auto hudHidden = scene::buildEncounterHudSnapshot(popFowScene, view);
      for (const auto &p : hudHidden.placesOfPower) {
        if (p.cell.x == popStand.x && p.cell.y == popStand.y) {
          require(p.owner == hud::Faction::neutral && !p.contested && !p.holder.has_value(),
                  "shrouded enemy-occupied PoP must NOT leak enemy ownership/holder in HUD");
        }
      }
    }
  }

  // Regression: Medieval Region 16 (Dinas Emrys, 100x100, 7 wizards) exercises
  // Lightning/Chain/Storm/Bolt Lightning shock (execution.block855 = 1), which
  // requires bindings_.secondaryAuxiliary -> MaintenanceAnimation::response so
  // native_source.cpp does not throw "Native secondary ANI producer is unclassified".
  {
    encounter::InstalledMissionLoadOptions dinasOpts;
    dinasOpts.realm = "Medieval";
    dinasOpts.regionId = 16;
    dinasOpts.difficulty = 1;
    dinasOpts.seed = 17u;
    dinasOpts.regionSeed = 17u;
    dinasOpts.poolCapacity = 96u;
    dinasOpts.stitchFullRegion = true;
    dinasOpts.startEnemyWizardDormant = false;
    dinasOpts.loadCampaignWizardProfiles = true;
    dinasOpts.autoCompleteDialogue = true;
    auto dinasScene = scene::EncounterScene::createMissionUnique(install, dinasOpts);
    bool sawShockedSecondary = false;
    for (unsigned t = 0; t < 30u; ++t) {
      dinasScene->step();
      ++totalFrames;
      const auto frame = dinasScene->presentGpu();
      require(!frame.size().isEmpty(), "Dinas Emrys presentGpu returned empty frame");
      for (const auto &ex : dinasScene->committed().execution) {
        if (ex.block855 != 0u)
          sawShockedSecondary = true;
      }
    }
    // Also exercise decoupled interpolated 60 Hz subframes (terrain compose cache +
    // incremental shared-terrain ping-pong + lazy plan-backed pickActor + multi-page atlas).
    for (unsigned t = 0; t < 5u; ++t) {
      (void)dinasScene->stepSimulationOnly();
      for (double alpha : {1.0 / 3.0, 2.0 / 3.0, 1.0}) {
        dinasScene->renderInterpolated(alpha);
        ++totalFrames;
        const auto frame = dinasScene->presentGpu();
        require(!frame.size().isEmpty(), "Dinas Emrys interpolated presentGpu returned empty frame");
      }
    }
    const auto dinasPick = dinasScene->pickActor(560, 320);
    (void)dinasPick;
    require(dinasScene->hasExcaliburOverlayVisuals(),
            "Installed EncounterScene must bind [ANI_36] Excalibur floating sword overlay visuals");
    require(dinasScene->scene().cacheStats().evictions == 0u,
            "Dinas Emrys 100x100 regression must not evict SpriteAtlas pages");
    require(dinasScene->renderStats().rgbaReadbacks == 0u,
            "Dinas Emrys regression must maintain zero CPU rgbaReadbacks");
    (void)sawShockedSecondary;

    // Regression: Excalibur [ANI_36] overlay (kind=31, priority=8, shadeBoost=+32, addChildOffset)
    // + world-space owner faction marker pin (Sprites/markers.spr 26+color, priority=11, kind=31,
    // shadeBoost=+32, IndicatorLightLevel gate) + Illusion/Wraith/Unsummon/.sav PrintFX parity.
    {
      auto c = dinasScene->committed();
      c.world.localOwner = 0;
      c.native.tick = 18u; // (18 + 0) % 10 == 8 -> shimmer2 phase of PRINTFX_7 / PRINTFX_12
      c.native.wizards.reset();
      c.native.projectiles.clear();
      c.native.worldObjects.clear();
      c.actions.objects = {};
      require(c.world.creatures.size() >= 5u && c.maintenance.size() >= 5u &&
                  c.generations.size() >= 5u,
              "Dinas Emrys continuation must have at least 5 creature slots");
      for (std::size_t k = 5u; k < c.world.creatures.size(); ++k)
        c.world.creatures[k].ai.active = false;
      for (std::size_t k = 0u; k < 5u; ++k) {
        c.native.animation[k].body = {};
        c.native.animation[k].overlay = {};
        c.world.creatures[k].animationKind = 0u;
        c.execution[k].block855 = 0u;
      }

      // Slot 0: local-owner illusion (block7c=1, owner=0) -> PRINTFX_7 shimmer2, no owner pin
      auto &s0 = c.world.creatures[0];
      s0.ai.active = true;
      s0.ai.slot = 0u;
      s0.ai.type = 7u;
      s0.ai.owner = 0;
      s0.ai.health = 100u;
      s0.ai.action = 1u;
      s0.block7c = 1u;
      s0.specialVision = 0u;
      c.maintenance[0].lifespan = 0;
      c.maintenance[0].status8cd = 0;
      c.generations[0] = 1u;

      // Slot 1: enemy illusion unicorn with Excalibur (block7c=1, owner=1, animationKind=1)
      // -> opaque body (no pale/trans50), Excalibur [ANI_36] (priority=8, kind=31, shadeBoost=32),
      //    and Ariadne purple owner pin (frame=26+5=31, priority=11, kind=31, shadeBoost=32).
      auto &s1 = c.world.creatures[1];
      s1.ai.active = true;
      s1.ai.slot = 1u;
      s1.ai.type = 7u;
      s1.ai.owner = 1;
      s1.ai.health = 160u;
      s1.ai.action = 1u;
      s1.block7c = 1u;
      s1.specialVision = 0u;
      s1.animationKind = 1u;
      c.maintenance[1].lifespan = 0;
      c.maintenance[1].status8cd = 0;
      c.maintenance[1].status821 = 500u;
      c.native.animation[1].overlay.bound = false;
      c.generations[1] = 1u;

      // Slot 2: Wraith (type=13, specialVision=100, owner=2) -> PRINTFX_3 (trans50, NOT trans25),
      // and Wandering red owner pin (frame=26+1=27).
      auto &s2 = c.world.creatures[2];
      s2.ai.active = true;
      s2.ai.slot = 2u;
      s2.ai.type = 13u;
      s2.ai.owner = 2;
      s2.ai.health = 75u;
      s2.ai.action = 1u;
      s2.block7c = 0u;
      s2.specialVision = 100u;
      c.maintenance[2].lifespan = 0;
      c.maintenance[2].status8cd = 0;
      c.generations[2] = 1u;

      // Slot 3: Unsummoning/disbelieved enemy illusion (status8cd=-3) -> PRINTFX_8 water fade.
      auto &s3 = c.world.creatures[3];
      s3.ai.active = true;
      s3.ai.slot = 3u;
      s3.ai.type = 7u;
      s3.ai.owner = 1;
      s3.ai.health = 160u;
      s3.ai.action = 1u;
      s3.block7c = 1u;
      s3.specialVision = 0u;
      c.maintenance[3].lifespan = 0;
      c.maintenance[3].status8cd = -3;
      c.generations[3] = 1u;

      // Slot 4: Selected enemy creature (owner=1) -> owner pin suppressed.
      auto &s4 = c.world.creatures[4];
      s4.ai.active = true;
      s4.ai.slot = 4u;
      s4.ai.type = 7u;
      s4.ai.owner = 1;
      s4.ai.health = 160u;
      s4.ai.action = 1u;
      s4.block7c = 0u;
      c.maintenance[4].lifespan = 0;
      c.maintenance[4].status8cd = 0;
      c.generations[4] = 1u;

      scene::NativeSceneSourceBindings b;
      b.profileStamp = c.native.profileStamp;
      b.animations.push_back(assets::ResourceId{assets::ResourceKind::creature, "body"});
      b.enableStatusPrintFx = true;
      b.ownerMarkerResource = assets::ResourceId{assets::ResourceKind::ui, "owner_markers"};
      b.ownerMarkerFrameCount = 38u;
      b.ownerMarkerMinShade = -68;
      b.ownerMarkerColors = {{0u, 5u, 1u, 3u, 4u, 6u, 7u, 2u}};
      b.selectedCreatureSlots.insert(4u);
      scene::NativeSceneSourceBindings::EffectAniVisual exVis;
      exVis.resource = assets::ResourceId{assets::ResourceKind::effect, "effects2"};
      exVis.sequence = 40u;
      // Real effectani.cfg [ANI_36] has SpritePrinter = NORMAL (0); appendExcaliburOverlayLayer
      // must still emit kind=31 (Chaos.exe 0x004faaee push 0x1f team-color hilt gem).
      exVis.printer = 0u;
      exVis.lit = true;
      exVis.cycleStates.push_back(reconstruction::AnimationControllerState{});
      b.excaliburOverlayVisuals[0] = exVis;
      for (std::size_t k = 0; k < 28u; ++k)
        b.overlayPoints[k] = reconstruction::AttachmentPoint::first;

      const auto snap = scene::nativeSceneSnapshot(c, b, 1u, 1u, 0u, nullptr);
      auto findCreature = [&](unsigned slot) -> const scene::SceneEntitySource * {
        for (const auto &ent : snap.entities) {
          if (ent.identity.family == game::Family::creature && ent.identity.slot == slot)
            return &ent;
        }
        return nullptr;
      };

      const auto *e0 = findCreature(0u);
      require(e0 && !e0->layers.empty(), "slot 0 local illusion entity missing");
      require(e0->layers[0].printFxStep.has_value() &&
                  e0->layers[0].printFxStep->pass1 == assets::SpritePrintType::normal &&
                  e0->layers[0].printFxStep->pass2 == assets::SpritePrintType::shimmer2,
              "local illusion (block7c=1, owner=localOwner) must render PRINTFX_7 shimmer2");
      for (const auto &ly : e0->layers)
        require(ly.channel != 8u, "local owner unit must not emit enemy owner marker pin");

      const auto *e1 = findCreature(1u);
      require(e1 && !e1->layers.empty(), "slot 1 enemy illusion entity missing");
      require(!e1->layers[0].printFxStep.has_value() &&
                  e1->layers[0].colorLut == render::ColorLutEffect::normal,
              "enemy illusion without active PrintFX must stay visually opaque");
      bool sawExcalibur = false;
      bool sawOwnerPin = false;
      for (const auto &ly : e1->layers) {
        if (ly.channel == 7u) {
          sawExcalibur = (ly.priority == 8 && ly.kind == 31 && ly.shadeBoost == 32 &&
                          ly.addChildOffset && ly.attachment == reconstruction::AttachmentPoint::first);
        } else if (ly.channel == 8u) {
          sawOwnerPin = (ly.priority == 11 && ly.kind == 31 && ly.shadeBoost == 32 &&
                         ly.minVisibleShade == std::optional<int>{-68} &&
                         ly.animation.fixedFrame == std::optional<std::uint32_t>{31u} &&
                         ly.attachment == reconstruction::AttachmentPoint::first);
        }
      }
      require(sawExcalibur, "Excalibur [ANI_36] layer must emit kind=31, priority=8, shadeBoost=32, addChildOffset=true");
      require(sawOwnerPin, "Ariadne enemy unit must emit purple owner pin frame 31 (26+5) at priority 11, kind 31");

      const auto *e2 = findCreature(2u);
      require(e2 && !e2->layers.empty(), "slot 2 wraith entity missing");
      require(e2->layers[0].printFxStep.has_value() &&
                  e2->layers[0].printFxStep->pass1 == assets::SpritePrintType::trans50,
              "Wraith (type=13, specialVision=100) must use PRINTFX_3 trans50, not trans25");
      bool sawRedPin = false;
      for (const auto &ly : e2->layers) {
        if (ly.channel == 8u && ly.animation.fixedFrame == std::optional<std::uint32_t>{27u})
          sawRedPin = true;
      }
      require(sawRedPin, "Wandering enemy unit must emit red owner pin frame 27 (26+1)");

      const auto *e3 = findCreature(3u);
      require(e3 && !e3->layers.empty(), "slot 3 unsummoning illusion entity missing");
      require(e3->layers[0].printFxStep.has_value() &&
                  e3->layers[0].printFxStep->pass1 == assets::SpritePrintType::trans50 &&
                  e3->layers[0].printFxStep->pass2 == assets::SpritePrintType::water,
              "Unsummoning illusion (status8cd < 0) must render PRINTFX_8 water fade");

      const auto *e4 = findCreature(4u);
      require(e4 != nullptr, "slot 4 selected enemy entity missing");
      for (const auto &ly : e4->layers)
        require(ly.channel != 8u, "Selected creature must hide world-space owner marker pin");
    }

    // Regression: Ornithopter mode 3 ([ANI_22] 0x6898d0+0x160, NOT [ANI_44] Scythian Bow),
    // Chaos.exe 0x004fb150..0x004fb264 priority=5/kind=31/shadeBoost=32/addChildOffset/halfHeight,
    // and grounded Ornithopter (flag104=1, flight809>0, ai.flying=0) must NOT falsely lift +24px.
    {
      const auto orniSpec = dinasScene->boundOrnithopterSpecial();
      require(orniSpec.has_value(),
              "Installed EncounterScene must bind [ANI_22] Ornithopter wing special view");
      auto storeRes = assets::AssetStore::create(install);
      require(std::holds_alternative<assets::AssetStore>(storeRes),
              "Failed to open AssetStore for effectani.cfg verification");
      const auto fxCat = assets::loadEffectAnimationCatalog(std::get<assets::AssetStore>(storeRes));
      const auto &parsedRecipes = fxCat.recipes;
      require(parsedRecipes.entries.size() > 44u, "effectani.cfg missing ANI_22/ANI_44");
      const auto &ani22 = parsedRecipes.entries[22u];
      const auto &ani44 = parsedRecipes.entries[44u];
      const std::string expectedWingRes = "effects" + std::to_string(ani22.assetIndex);
      require(orniSpec->first.name == expectedWingRes && orniSpec->second == ani22.sequence,
              "Ornithopter mode-3 special must bind [ANI_22] wings, not [ANI_44] Scythian Bow");
      require(orniSpec->first.name != ("effects" + std::to_string(ani44.assetIndex)) ||
                  orniSpec->second != ani44.sequence,
              "Ornithopter mode-3 special must not alias [ANI_44] Scythian Bow");

      auto c = dinasScene->committed();
      c.world.localOwner = 0;
      c.native.tick = 15u;
      c.native.wizards.reset();
      c.native.projectiles.clear();
      c.native.worldObjects.clear();
      c.actions.objects = {};
      if (c.world.creatures.size() < 2u)
        c.world.creatures.resize(2u);
      if (c.maintenance.size() < 2u)
        c.maintenance.resize(2u);
      if (c.execution.size() < 2u)
        c.execution.resize(2u);
      if (c.generations.size() < 2u)
        c.generations.resize(2u, 1u);
      if (c.native.animation.size() < 2u)
        c.native.animation.resize(2u);
      if (c.actions.motion.size() < 2u)
        c.actions.motion.resize(2u);
      for (std::size_t k = 2u; k < c.world.creatures.size(); ++k)
        c.world.creatures[k].ai.active = false;
      for (std::size_t k = 0u; k < 2u; ++k) {
        c.native.animation[k].body = {};
        c.native.animation[k].overlay = {};
        c.execution[k].block855 = 0u;
      }

      // Slot 0: grounded width=1 wizard with Ornithopter equipped (ai.flying=0, flag104=1, flight809=200)
      auto &w0 = c.world.creatures[0];
      w0.ai.active = true;
      w0.ai.slot = 0u;
      w0.ai.type = 0u;
      w0.ai.owner = 0;
      w0.ai.health = 200u;
      w0.width = 1u;
      w0.ai.flying = 0u;
      w0.flag104 = 1u;
      w0.animationKind = 3u;
      w0.ai.position = {4, 4, 0};
      w0.finePosition = {4 * 32, 4 * 32, 0};
      c.maintenance[0].flight809 = 200u;
      c.maintenance[0].status819 = 0u;
      c.execution[0].animationFacing = 2u;
      c.generations[0] = 1u;
      // Even if overlay is bound on mode 3, native_source must NOT double-emit channel 4.
      c.native.animation[0].overlay.bound = true;
      c.native.animation[0].overlay.asset = 0u;
      c.native.animation[0].overlay.sequence = ani22.sequence + 2u;

      // Slot 1: airborne width=2 creature with Ornithopter (ai.flying=1)
      auto &w1 = c.world.creatures[1];
      w1.ai.active = true;
      w1.ai.slot = 1u;
      w1.ai.type = 7u;
      w1.ai.owner = 0;
      w1.ai.health = 200u;
      w1.width = 2u;
      w1.ai.flying = 1u;
      w1.flag104 = 1u;
      w1.animationKind = 3u;
      w1.ai.position = {5, 4, 0};
      w1.finePosition = {5 * 32, 4 * 32, 0};
      c.maintenance[1].flight809 = 200u;
      c.maintenance[1].status819 = 0u;
      c.execution[1].animationFacing = 3u;
      c.generations[1] = 1u;

      scene::NativeSceneSourceBindings b;
      b.profileStamp = c.native.profileStamp;
      b.animations.push_back(assets::ResourceId{assets::ResourceKind::creature, "body"});
      b.visualElevationAndShadows = true;
      b.specialCatalog.push_back(orniSpec->first);
      for (std::size_t k = 0; k < 28u; ++k) {
        b.overlayPoints[k] = reconstruction::AttachmentPoint::first;
        b.special[k] = reconstruction::CreatureSpecialView{orniSpec->second, 0u};
      }

      const auto snap = scene::nativeSceneSnapshot(c, b, 1u, 1u, 0u, nullptr);
      const scene::SceneEntitySource *e0 = nullptr;
      const scene::SceneEntitySource *e1 = nullptr;
      for (const auto &ent : snap.entities) {
        if (ent.identity.family == game::Family::creature && ent.identity.slot == 0u)
          e0 = &ent;
        else if (ent.identity.family == game::Family::creature && ent.identity.slot == 1u)
          e1 = &ent;
      }
      require(e0 != nullptr && e1 != nullptr, "Ornithopter test entities missing from snapshot");
      require(e0->fine.z == 0,
              "Grounded Ornithopter wizard (ai.flying=0, flag104=1, flight809>0) must stay on ground");
      require(e1->fine.z >= 20,
              "Airborne Ornithopter creature (ai.flying=1) must receive flight elevation lift");
      bool sawW0Wing = false;
      bool sawW0Chan4 = false;
      for (const auto &ly : e0->layers) {
        if (ly.channel == 4u)
          sawW0Chan4 = true;
        if (ly.channel == 1u) {
          sawW0Wing = (ly.priority == 5 && ly.kind == 31 && ly.shadeBoost == 32 &&
                       ly.addChildOffset && ly.addHalfSpriteHeight &&
                       ly.attachment == reconstruction::AttachmentPoint::first &&
                       ly.animation.resource == orniSpec->first &&
                       ly.animation.sequence == ani22.sequence + 2u);
        }
      }
      require(sawW0Wing && !sawW0Chan4,
              "Width=1 Ornithopter must emit single channel-1 wing layer (prio=5, kind=31, shade+32, halfHeight, first)");
      bool sawW1Wing = false;
      for (const auto &ly : e1->layers) {
        if (ly.channel == 1u) {
          sawW1Wing = (ly.priority == 5 && ly.kind == 31 && ly.shadeBoost == 32 &&
                       ly.addChildOffset && !ly.addHalfSpriteHeight &&
                       ly.attachment == reconstruction::AttachmentPoint::second);
        }
      }
      require(sawW1Wing,
              "Width=2 Ornithopter must use AttachmentPoint::second without halfHeight offset");
    }

    // Verify Family::missileEffect slot-bank disjointness under heavy multi-cell hazard,
    // tornado, projectile, wizard-death, and >65535 transient-effect slot stress (Greek_R2 fix).
    {
      auto c = dinasScene->committed();
      c.world.localOwner = 0;
      c.native.tick = 42u;
      for (auto &cr : c.world.creatures)
        cr.ai.active = false;
      c.native.projectiles.clear();
      c.native.worldObjects.clear();
      c.actions.objects = {};
      c.native.wizards.emplace();

      auto makeTrail = [&](int yBase, std::size_t count) {
        const int maxX = std::max(2, c.world.dimensions.x - 2);
        const int maxY = std::max(2, c.world.dimensions.y - 2);
        std::vector<command_session::model::Cell> cells;
        cells.reserve(count);
        for (std::size_t i = 0; i < count; ++i)
          cells.push_back({int(i % std::size_t(maxX - 1)) + 1,
                           std::min(maxY - 1, yBase + int(i / std::size_t(maxX - 1))), 1});
        return cells;
      };

      // 45-cell Fire zone (>32), 45-cell Gooey Blob (>32), and 9-layer Tornado funnel (36 quads).
      command_session::NativeWizardEffect fireEf;
      fireEf.active = true;
      fireEf.generation = 1u;
      fireEf.spell = 58u;
      fireEf.placement.type = 14u;
      command_session::NativeExtendedEffect fireEx;
      fireEx.kind = command_session::NativeExtendedEffectKind::persistentZone;
      fireEx.owner = 0u;
      fireEx.aim = {1, 1, 1};
      fireEx.appliedCount = 17u;
      fireEx.hopsRemaining = 64u;
      fireEx.trailCells = makeTrail(1, 45u);
      fireEf.extended = fireEx;
      c.native.wizards->effects.push_back(fireEf);

      command_session::NativeWizardEffect blobEf;
      blobEf.active = true;
      blobEf.generation = 1u;
      blobEf.spell = 33u;
      command_session::NativeExtendedEffect blobEx;
      blobEx.kind = command_session::NativeExtendedEffectKind::persistentZone;
      blobEx.owner = 0u;
      blobEx.aim = {1, 5, 1};
      blobEx.appliedCount = 2u;
      blobEx.remainingTicks = 40u;
      blobEx.trailCells = makeTrail(5, 45u);
      blobEf.extended = blobEx;
      c.native.wizards->effects.push_back(blobEf);

      command_session::NativeWizardEffect tornEf;
      tornEf.active = true;
      tornEf.generation = 1u;
      tornEf.spell = 75u;
      command_session::NativeExtendedEffect tornEx;
      tornEx.kind = command_session::NativeExtendedEffectKind::persistentZone;
      tornEx.owner = 0u;
      tornEx.aim = {10, 10, 1};
      tornEx.appliedCount = 9u;
      tornEx.remainingTicks = 40u;
      tornEf.extended = tornEx;
      c.native.wizards->effects.push_back(tornEf);

      for (unsigned pi = 0; pi < 8u; ++pi) {
        command_session::NativeCreatureProjectile pr;
        pr.active = true;
        pr.generation = 1u;
        pr.spell = 93u;
        pr.placement.active = true;
        pr.placement.position = {2u + pi, 2u, 2u};
        pr.placement.units = {(2u + pi) * 32u + 16u, 80u, 32u};
        c.native.projectiles.push_back(pr);
      }

      scene::NativeSceneSourceBindings b;
      b.profileStamp = c.native.profileStamp;
      b.animations.push_back(assets::ResourceId{assets::ResourceKind::creature, "body"});
      reconstruction::AnimationControllerState animState;
      animState.forward.active = true;
      animState.forward.displayedRecord = 0u;

      scene::NativeSceneSourceBindings::EffectAniVisual eVis;
      eVis.resource = assets::ResourceId{assets::ResourceKind::effect, "effects3"};
      eVis.sequence = 0u;
      eVis.printer = 2u;
      eVis.lit = false;
      eVis.cycleStates.push_back(animState);
      b.fireFlameVisuals[0] = eVis;
      b.extendedSpellVisuals[58u] = eVis;
      b.extendedSpellVisuals[33u] = eVis;
      b.extendedSpellVisuals[75u] = eVis;
      for (auto &tv : b.tornadoFunnelVisuals)
        tv = eVis;

      scene::NativeSceneSourceBindings::CreatureProjectileVisual pVis;
      pVis.resource = assets::ResourceId{assets::ResourceKind::effect, "effects4"};
      pVis.sequence = 0u;
      pVis.effectType = 4u;
      b.creatureProjectileVisuals[93u] = pVis;

      for (unsigned wi = 0; wi < 8u; ++wi) {
        scene::NativeSceneSourceBindings::WizardDeathSpriteVisual dv;
        dv.slotId = (wi % 2u == 0u) ? 70000u : 5u; // Deliberately colliding & >65535
        dv.generation = 1u;
        dv.effectType = 22u;
        dv.fine = {160, 160, 32};
        dv.resource = eVis.resource;
        dv.sequence = 0u;
        dv.continuation = animState;
        b.wizardDeathVisuals.push_back(dv);
      }
      for (unsigned ti = 0; ti < 2600u; ++ti) {
        scene::NativeSceneSourceBindings::TransientEffectSpriteVisual tv;
        tv.slotId = (ti % 3u == 0u) ? (60000u + ti) : (ti % 2u == 0u ? 30000u : 42u);
        tv.generation = 1u;
        tv.effectType = 45u;
        tv.fine = {160, 160, 32};
        tv.resource = eVis.resource;
        tv.sequence = 0u;
        tv.printer = 2u;
        tv.continuation = animState;
        b.transientEffectVisuals.push_back(tv);
      }

      const auto snap = scene::nativeSceneSnapshot(c, b, 1u, 1u, 0u, nullptr);
      std::set<std::uint64_t> seenSlots;
      std::size_t missileCount = 0u;
      for (const auto &ent : snap.entities) {
        require(ent.identity.slot <= 65535u && ent.identity.generation != 0u,
                "Scene entity identity slot exceeded 65535 or generation was 0");
        const std::uint64_t key =
            (std::uint64_t(static_cast<std::uint8_t>(ent.identity.family)) << 32) |
            std::uint64_t(ent.identity.slot);
        require(seenSlots.insert(key).second,
                "Duplicate (family, slot) detected in nativeSceneSnapshot under stress");
        if (ent.identity.family == game::Family::missileEffect)
          ++missileCount;
      }
      require(missileCount == 45u + 45u + 36u + 8u + 8u + 2600u,
              "Stress snapshot must emit all Fire, Blob, Tornado, Projectile, Death, and Transient effects without collision");

      // Exact Chaos.exe Fire lighting: ET 14 (FXA_14, burning ground tiles) emits 0 lights;
      // brief ET 24 (FXA_24) ignition spawner emits 1 light at cast origin.
      assets::EffectTypeCatalog fxCat;
      fxCat.effects.push_back({14u, 0, false, false});
      fxCat.effects.push_back({24u, 5, false, false});
      const auto dims = c.world.dimensions;
      reconstruction::TerrainCamera cam{};
      cam.column = 1;
      cam.row = 1;
      cam.view = 0;
      const render::Rect vp{0, 0, 800, 600};
      const auto lightsEt14 = scene::buildEncounterDynamicLights(
          c, cam, vp, &fxCat);
      require(lightsEt14.empty(),
              "Burning ground Fire (ET 14 / FXA_14) must emit 0 dynamic point lights");
      c.native.wizards->effects[0].placement.type = 24u;
      c.native.wizards->effects[0].extended->appliedCount = 2u;
      c.native.wizards->effects[0].extended->hopsRemaining = 0u;
      const auto lightsEt24 = scene::buildEncounterDynamicLights(
          c, cam, vp, &fxCat);
      require(lightsEt24.size() == 1u,
              "Brief Fire ignition spawner (ET 24 / FXA_24) must emit 1 dynamic point light at origin");
      (void)dims;
    }

    // Verify .sav re-anchor seeding of Disenchant (43) [ANI_48] (EFFECTS1 seq 13)
    // sparkle curtain from disenchantNodes (exact Chaos.exe 0x00489200: 43 -> ANI_48, 38 -> ANI_51).
    {
      encounter::RealmBattleRequest dreq;
      dreq.realm = "Celtic/Forest";
      dreq.section = "CFsec01";
      dreq.summonRoster = {1u, 2u};
      dreq.poolCapacity = 16u;
      dreq.startingMana = 200u;
      dreq.humanPlayer = true;
      auto dstate = encounter::newRealmBattle(install, dreq, 19u);
      scene::EncounterScene dscene(install, std::move(dstate));
      require(dscene.mutateSandboxState(
                  [](command_session::Continuation &dc) {
                    require(dc.native.wizards.has_value(),
                            "Disenchant seed test missing wizard state");
                    const auto wizPos = dc.world.creatures.at(0).ai.position;
                    dc.native.wizards->disenchantNodes.push_back(
                        {dc.native.tick + 6u, wizPos, 20, 0u}); // Active ET 45 frame 7
                    dc.native.wizards->disenchantNodes.push_back(
                        {dc.native.tick + 20u, {wizPos.x + 1, wizPos.y, wizPos.z}, 15, 0u}); // Delayed ET 44
                  },
                  /*resetVisualTrackers=*/true),
              "mutateSandboxState failed for Disenchant re-anchor seed test");
      require(dscene.totalBuryBurstVisualsSpawned() == 1u,
              "EncounterScene::seedPrintFxTracker must seed [ANI_48] sparkle visuals from restored disenchantNodes");
      bool sawEffects1Disenchant = false;
      for (const auto &row : dscene.frame().queue) {
        if (row.draw.resource.kind == assets::ResourceKind::effect &&
            row.draw.resource.name == "effects1" && row.kind == 2) {
          sawEffects1Disenchant = true;
          break;
        }
      }
      require(sawEffects1Disenchant,
              "Restored Disenchant (43) sparkle must render [ANI_48] (effects1, kind=2 TRANSPARENT)");
      dscene.step();
    }

    // Verify Fire (ET 14 / [FXA_14]) ClippedToHeight detail-level hiding (Chaos.exe
    // 0x0049a600 at 0x0049a73a..0x0049a76c) and exact cell Z-projection (0x00494ab0:219
    // + 0x004f8960:359: entity.cell.z == cz and entity.fine.z == cz*16 + 16 independent of
    // terrainHeights[tileKind]).
    {
      command_session::Continuation fc{};
      fc.world.dimensions = {8, 8, 8};
      fc.world.localOwner = 0;
      fc.native.present = true;
      fc.native.tick = 10u;
      fc.native.profileStamp = {1u, 1u};
      fc.native.cells.assign(8u * 8u * 8u, {});
      // Ground tile at (2,2,1) with detail tier 1 (links & 3 == 1), half-height surfaceH=8.
      const std::size_t groundIdx = (1u * 8u + 2u) * 8u + 2u;
      fc.native.cells[groundIdx].kind = 1u;
      fc.native.cells[groundIdx].links = 1u;
      // Tree canopy tile at (2,2,4) with detail tier 2 (links & 3 == 2).
      const std::size_t treeIdx = (4u * 8u + 2u) * 8u + 2u;
      fc.native.cells[treeIdx].kind = 2u;
      fc.native.cells[treeIdx].links = 2u;
      fc.native.wizards.emplace();
      command_session::NativeWizardEffect fireEff{};
      fireEff.active = true;
      fireEff.spell = 58u;
      fireEff.generation = 1u;
      fireEff.placement.active = true;
      fireEff.placement.type = 14u;
      fireEff.extended.emplace();
      fireEff.extended->kind = command_session::NativeExtendedEffectKind::persistentZone;
      fireEff.extended->owner = 0u;
      fireEff.extended->aim = {2, 2, 1};
      fireEff.extended->trailCells = {{2, 2, 1}, {2, 2, 4}};
      fc.native.wizards->effects.push_back(std::move(fireEff));

      scene::NativeSceneSourceBindings fb{};
      fb.profileStamp = fc.native.profileStamp;
      fb.animations.push_back(assets::ResourceId{assets::ResourceKind::creature, "body"});
      fb.terrainHeights = {0, 8, 16};
      fb.terrainFireTier = {3u, 1u, 0u};
      reconstruction::AnimationControllerState fAnim{};
      fAnim.forward.active = true;
      fAnim.forward.displayedRecord = 0u;
      scene::NativeSceneSourceBindings::EffectAniVisual fVis{};
      fVis.resource = {assets::ResourceKind::effect, "effects3"};
      fVis.sequence = 0u;
      fVis.printer = 2u;
      fVis.lit = false;
      fVis.cycleStates.push_back(fAnim);
      fb.fireFlameVisuals.fill(fVis);
      fb.extendedSpellVisuals[58u] = fVis;
      fb.fireClippedToHeight = true;

      // At detailLevel=2, both ground (tier 1) and tree canopy (tier 2) flames render,
      // with exact cell.z == cz and fine.z == cz*16 + 16 (NOT cz*16 + surfaceH=8!).
      fb.terrainDetailLevel = 2u;
      const auto snapDet2 = scene::nativeSceneSnapshot(fc, fb, 1u, 1u, 0u, nullptr);
      std::vector<std::pair<int, int>> fireZDet2;
      for (const auto &ent : snapDet2.entities) {
        if (ent.identity.family == game::Family::missileEffect && ent.type == 58u)
          fireZDet2.emplace_back(ent.cell.z, ent.fine.z);
      }
      require(fireZDet2.size() == 2u,
              "Fire at detailLevel=2 must emit both tier-1 ground and tier-2 tree flames");
      require(fireZDet2[0].first == 1 && fireZDet2[0].second == 32,
              "Ground Fire (cz=1, surfaceH=8) must keep cell.z=1 and fine.z=32 (exact visit.anchorY)");
      require(fireZDet2[1].first == 4 && fireZDet2[1].second == 80,
              "Tree Fire (cz=4) must keep cell.z=4 and fine.z=80 (exact visit.anchorY)");

      // At detailLevel=1 (e.g. Celtic_R2 t=1026 det=1), tier-2 tree canopy flame must be hidden!
      fb.terrainDetailLevel = 1u;
      const auto snapDet1 = scene::nativeSceneSnapshot(fc, fb, 1u, 2u, 0u, nullptr);
      std::vector<int> fireCellZDet1;
      for (const auto &ent : snapDet1.entities) {
        if (ent.identity.family == game::Family::missileEffect && ent.type == 58u)
          fireCellZDet1.push_back(ent.cell.z);
      }
      require(fireCellZDet1.size() == 1u && fireCellZDet1[0] == 1,
              "Fire [FXA_14] ClippedToHeight must hide tier-2 tree flame at detailLevel=1");
    }

    // Verify Celtic R6 (The Misty Marshes) terrain.ani swamp bubble sequences (32..34)
    // honor exact NoCdAnimationPlayer per-frame opcode 1 delays (11 ticks calm frame 423
    // before popping 424..431, NOT 1 tick) AND respect savedWorldCounter on re-anchor.
    {
      encounter::InstalledMissionLoadOptions swOpts;
      swOpts.realm = "Celtic";
      swOpts.regionId = 6;
      swOpts.stitchFullRegion = true;
      swOpts.regionSeed = 17u;
      auto swScene = scene::EncounterScene::createMissionUnique(install, swOpts);
      require(swScene != nullptr && swScene->missionSession() != nullptr,
              "Celtic R6 EncounterScene creation failed");
      // Verify seq 32 linked swamp bubble cell stays on calm frame 423 across ticks 0..10
      // before advancing to frame 424 at tick 11 (exact Swamp terrain.ani op (1,10),(0,423),(1,1),(0,424)).
      const auto &profile = swScene->missionSession()->profile();
      std::optional<std::size_t> seq32Cell;
      for (const auto &[cellIdx, seqId] : profile.linkedTerrainAnimations) {
        if (seqId == 32u) {
          seq32Cell = cellIdx;
          break;
        }
      }
      require(seq32Cell.has_value(), "Celtic R6 must contain at least one terrain.ani seq 32 swamp bubble");
      // Step 11 ticks from tick 0 -> ticks 0..10 must hold frame 423, tick 11 must advance to 424!
      const auto *baseMap0 = swScene->currentTerrainMap();
      require(baseMap0 != nullptr && *seq32Cell < baseMap0->cells.size(),
              "Celtic R6 EncounterScene missing cached terrain map");
      require(baseMap0->cells[*seq32Cell].definition == 423u,
              "Celtic R6 seq 32 swamp bubble must start on calm frame 423 at tick 0");
      for (int t = 1; t <= 10; ++t) {
        swScene->step();
        const auto *mapT = swScene->currentTerrainMap();
        require(mapT != nullptr && mapT->cells[*seq32Cell].definition == 423u,
                "Celtic R6 seq 32 swamp bubble must hold calm frame 423 for 11 ticks (delay=10)");
      }
      swScene->step(); // tick 11
      require(swScene->currentTerrainMap() != nullptr &&
                  swScene->currentTerrainMap()->cells[*seq32Cell].definition == 424u,
              "Celtic R6 seq 32 swamp bubble must transition to frame 424 at tick 11");

      // Verify savedWorldCounter offsets animated terrain tiles AND ownerMarkerColors
      // survive openMissionFromBytes: at native.tick=11 + savedWorldCounter=4 =>
      // animWorldTick=15 => frame 426 (without savedWorldCounter, tick 11 is frame 424).
      auto cp = swScene->missionSession()->exportCheckpoint();
      cp.savedWorldCounter = 4u;
      const auto cpBytes = encounter::encodeMissionCheckpoint(cp);
      auto swResumed = scene::EncounterScene::openMissionFromBytes(install, swOpts, cpBytes);
      require(swResumed != nullptr && swResumed->currentTerrainMap() != nullptr,
              "Celtic R6 openMissionFromBytes failed");
      require(swResumed->currentTerrainMap()->cells[*seq32Cell].definition == 426u,
              "Celtic R6 prepareSharedTerrain must offset animated terrain tiles by savedWorldCounter");
      const int dagdaOwner = swResumed->missionSession()->ownerForArmy("Dagda");
      const int wanderingOwner = swResumed->missionSession()->ownerForArmy("Wandering");
      require(dagdaOwner > 0 && wanderingOwner > 0,
              "Celtic R6 resumed mission must retain Dagda and Wandering owners");
      require(swResumed->boundOwnerMarkerColors()[static_cast<std::size_t>(dagdaOwner)] == 1u &&
                  swResumed->boundOwnerMarkerColors()[static_cast<std::size_t>(wanderingOwner)] == 3u,
              "EncounterScene::openMissionFromBytes must bind authentic Celtic R6 ownerMarkerColors");

      // Verify MNMMIS01 v13 savedLightningSegments hydrate directly into EncounterScene's
      // Pe32LightningPool without double-spawning and count down cleanly on step().
      cp.savedLightningSegments.clear();
      encounter::CampaignMissionCheckpoint::SavedLightningSegment ls;
      ls.x0 = 160; ls.y0 = 160; ls.z0 = 232;
      ls.x1 = 160; ls.y1 = 160; ls.z1 = 32;
      ls.remainingTicks = 2;
      ls.style = 0;
      cp.savedLightningSegments.push_back(ls);
      const auto lsBytes = encounter::encodeMissionCheckpoint(cp);
      auto lsScene = scene::EncounterScene::openMissionFromBytes(install, swOpts, lsBytes);
      require(lsScene != nullptr && lsScene->pe32Lightning() != nullptr &&
                  lsScene->pe32Lightning()->activeCount() == 1u,
              "EncounterScene::openMissionFromBytes must restore saved 0x004e0fd0 lightning segments into pe32Lightning_");
      lsScene->step();
      require(lsScene->pe32Lightning()->activeCount() == 1u,
              "Restored lightning segment (remainingTicks=2) must survive 1 tick");
      lsScene->step();
      require(lsScene->pe32Lightning()->activeCount() == 0u,
              "Restored lightning segment (remainingTicks=2) must expire after 2 ticks");

      // Verify MNMMIS01 v14 savedCreaturePrintFx survives openMissionFromBytes into
      // EncounterScene::seedPrintFxTracker (fixes invisible/illusion PrintFX loss on .sav re-anchors).
      cp.savedCreaturePrintFx.clear();
      encounter::CampaignMissionCheckpoint::SavedCreaturePrintFx pfx{};
      pfx.programId = 6u; // PrintFxId::illusionNormal (in-flight / persistent PrintFX)
      pfx.stepIndex = 0u;
      pfx.stepTick = 0u;
      pfx.colorLutPalette = 0u;
      cp.savedCreaturePrintFx[0u] = pfx;
      const auto pfxBytes = encounter::encodeMissionCheckpoint(cp);
      auto pfxScene = scene::EncounterScene::openMissionFromBytes(install, swOpts, pfxBytes);
      require(pfxScene != nullptr && pfxScene->missionSession() != nullptr &&
                  pfxScene->missionSession()->savedCreaturePrintFx().count(0u) == 1u,
              "EncounterScene::openMissionFromBytes must preserve MNMMIS01 v14 savedCreaturePrintFx");
      require(pfxScene->activePrintFxCount() >= 1u,
              "EncounterScene::seedPrintFxTracker must hydrate activePrintFx_ from MNMMIS01 v14 savedCreaturePrintFx");

      // Verify SPELL_62 Super Fireball / SPELL_89 Explode kPe32SoundBlastExplode cue
      // spawns the staggered 3D [ANI_59] BlastWave explosion cloud (Medieval_R2 t=604).
      {
        const auto expBefore = pfxScene->totalExplosionVisualsSpawned();
        const auto &comm = pfxScene->committed();
        const auto wizPos = comm.world.creatures.at(0).ai.position;
        encounter::recordSimulationCue(
            comm, {0u, comm.native.tick, encounter::SimulationCueKind::effectCue,
                   game::kPe32SoundBlastExplode, 0u, 62u, wizPos});
        pfxScene->step();
        require(pfxScene->totalExplosionVisualsSpawned() > expBefore,
                "SPELL_62 kPe32SoundBlastExplode cue must spawn 3D [ANI_59] BlastWave explosion cloud");
      }

      // Regression (Greek_R10 t=270): overlapping Bury/Disenchant BlastWave sparkle curtains
      // (up to 2x1875 > SceneAnimationLimits::receivers=3072) must render via zero-allocation
      // fixedFrame + fixedFrameOffset without exhausting SceneAnimationBindings or limits.entities.
      {
        const auto buryBefore = pfxScene->totalBuryBurstVisualsSpawned();
        const auto &comm = pfxScene->committed();
        const auto wizPos = comm.world.creatures.at(0).ai.position;
        auto offsetPos = wizPos;
        offsetPos.x = std::clamp(wizPos.x + 1, 0, std::max(0, comm.world.dimensions.x - 1));
        encounter::recordSimulationCue(
            comm, {0u, comm.native.tick, encounter::SimulationCueKind::effectCue,
                   game::kPe32SoundBlastExplode, 0u, 38u, wizPos});
        encounter::recordSimulationCue(
            comm, {0u, comm.native.tick, encounter::SimulationCueKind::effectCue,
                   game::kPe32SoundBlastExplode, 0u, 43u, offsetPos});
        for (int t = 0; t < 4; ++t)
          pfxScene->step();
        require(pfxScene->totalBuryBurstVisualsSpawned() >= buryBefore + 2u,
                "Overlapping Bury + Disenchant BlastWave curtains must both spawn and step without Scene animation retained budget failure");

        auto snapCont = pfxScene->committed();
        snapCont.native.wizards.reset();
        snapCont.native.projectiles.clear();
        snapCont.native.worldObjects.clear();
        snapCont.actions.objects = {};
        for (auto &cr : snapCont.world.creatures)
          cr.ai.active = false;
        scene::NativeSceneSourceBindings tb;
        tb.profileStamp = snapCont.native.profileStamp;
        scene::NativeSceneSourceBindings::TransientEffectSpriteVisual tv;
        tv.slotId = 0u;
        tv.generation = 1u;
        tv.effectType = 45u;
        tv.fine = {64, 64, 16};
        tv.resource = assets::ResourceId{assets::ResourceKind::effect, "effects5"};
        tv.sequence = 8u;
        tv.printer = 2u;
        tv.lit = false;
        tv.fixedFrame = 218u;
        tv.fixedFrameOffset = reconstruction::AnimationOffset{3, -5};
        tb.transientEffectVisuals.push_back(tv);
        const auto snap = scene::nativeSceneSnapshot(snapCont, tb, 1u, 1u, 0u, nullptr);
        bool sawFixedTransient = false;
        for (const auto &ent : snap.entities) {
          if (ent.identity.family == game::Family::missileEffect && !ent.layers.empty()) {
            const auto &an = ent.layers[0].animation;
            if (an.fixedFrame == std::optional<std::uint32_t>{218u} &&
                an.fixedFrameOffset.has_value() &&
                an.fixedFrameOffset->x == 3 && an.fixedFrameOffset->y == -5 &&
                !an.continuation.has_value()) {
              sawFixedTransient = true;
            }
          }
        }
        require(sawFixedTransient,
                "TransientEffectSpriteVisual with fixedFrame must emit direct SPR frame without ANI continuation");
      }

      // Regression (Celtic_R1 reanchor_ms_10_t541.sav): openMissionFromBytes when
      // loaded.profile.bytes != cp.simulationState.campaign (e.g. different extraSpells)
      // must re-populate wizardAnimMotionSamples and map appended wizard ANI indices in
      // realmSceneManifest so rival wizard body.asset >= stampedAnimationCount never throws
      // "Native scene ANI asset registry", and must restore actorMotionOverrides.
      {
        encounter::InstalledMissionLoadOptions wizOpts;
        wizOpts.realm = "Celtic";
        wizOpts.regionId = 1;
        wizOpts.difficulty = 1;
        wizOpts.seed = 18u;
        wizOpts.stitchFullRegion = true;
        wizOpts.loadCampaignWizardProfiles = true;
        wizOpts.extraSpells = {72u};
        auto loadedWiz = encounter::loadInstalledCampaignMission(install, wizOpts);
        require(!loadedWiz.profile.wizardAnimMotionSamples.empty() &&
                    loadedWiz.profile.native.stampedAnimationCount > 0u &&
                    loadedWiz.profile.native.animation.size() >
                        loadedWiz.profile.native.stampedAnimationCount,
                "Campaign mission profile must append rival wizard ANI banks after stampedAnimationCount");
        auto wizSess = loadedWiz.start(wizOpts.seed);
        const auto sampleIt = loadedWiz.profile.wizardAnimMotionSamples.begin();
        const unsigned appendedAsset = sampleIt->second.animationAsset;
        require(appendedAsset >= loadedWiz.profile.native.stampedAnimationCount,
                "Rival wizard animationAsset must sit past stampedAnimationCount");
        auto wizCp = wizSess.exportCheckpoint();
        // Force slot 0's body animation asset to an appended rival-wizard ANI index
        // inside the checkpoint state, then resume with mismatched options (no extraSpells)
        // so openMissionFromBytes takes the decodeInputs(cp.simulationState.campaign) branch.
        auto &simCont = wizSess.session().continuation();
        auto mutatedCp = wizCp;
        auto rt = encounter::runtime(loadedWiz.profile, {}, {}, true);
        auto live = command_session::LiveSession::fromState(mutatedCp.simulationState, rt);
        live.mutate([&](command_session::Continuation &c) {
          require(!c.native.animation.empty(), "Continuation animation array must be non-empty");
          c.native.animation[0].body.bound = true;
          c.native.animation[0].body.asset = appendedAsset;
          c.native.animation[0].body.sequence = 0u;
        });
        mutatedCp.simulationState = live.exportState();
        (void)simCont;
        const auto wizBytes = encounter::encodeMissionCheckpoint(mutatedCp);
        encounter::InstalledMissionLoadOptions mismatchedOpts = wizOpts;
        mismatchedOpts.extraSpells.clear();
        auto resumedScene = scene::EncounterScene::openMissionFromBytes(
            install, mismatchedOpts, wizBytes);
        require(resumedScene != nullptr && resumedScene->missionSession() != nullptr,
                "EncounterScene::openMissionFromBytes must survive appended wizard ANI asset across campaign bytes mismatch");
        const QImage img = resumedScene->present();
        require(!img.isNull() && img.width() > 0 && img.height() > 0,
                "Resumed scene with appended wizard ANI asset must render cleanly");

        // Regression (Greek_R10 t=281 & Medieval_R4 t=77): non-Bury spell=38 terrainEdit
        // carriers (ET 0x2f lifespan-expire creature sink, ET 22 saved wizard death slot,
        // ET 0x0b Holy Water) must NOT spawn 1,875-sparkle Bury curtains or emit extended
        // Bury entities in nativeSceneSnapshot, while genuine SPELL_38 Bury terrain edits
        // still spawn their Bury sparkle curtain.
        {
          auto cpNonBury = wizCp;
          auto rtNonBury = encounter::runtime(loadedWiz.profile, {}, {}, true);
          auto liveNonBury =
              command_session::LiveSession::fromState(cpNonBury.simulationState, rtNonBury);
          liveNonBury.mutate([&](command_session::Continuation &c) {
            require(c.native.wizards.has_value(), "Wizard state must exist");
            const auto pos = c.world.creatures.at(0).ai.position;
            const reconstruction::combat::Cell cell{pos.x, pos.y, pos.z};
            auto addNonBury = [&](unsigned ptype, unsigned hops, unsigned gen) {
              command_session::NativeWizardEffect ef;
              ef.active = true;
              ef.generation = gen;
              ef.spell = 38u;
              ef.placement.active = true;
              ef.placement.type = ptype;
              command_session::NativeExtendedEffect ex;
              ex.kind = command_session::NativeExtendedEffectKind::terrainEdit;
              ex.source = 0u;
              ex.owner = 0u;
              ex.origin = cell;
              ex.aim = cell;
              ex.radius = 0u;
              ex.hopsRemaining = hops;
              ex.remainingTicks = 19u;
              ex.resolved = true;
              ef.extended = ex;
              bool placed = false;
              for (auto &slot : c.native.wizards->effects) {
                if (!slot.active) {
                  slot = std::move(ef);
                  placed = true;
                  break;
                }
              }
              require(placed, "Wizard effects pool must have free slots for test");
            };
            addNonBury(47u, 0u, 901u);   // ET 0x2f lifespan-expire sink
            addNonBury(22u, 22u, 902u);  // ET 22 saved wizard death slot
            addNonBury(0x0bu, 0u, 903u); // ET 0x0b Holy Water
          });
          // Verify nativeSceneSnapshot skips all three non-Bury terrainEdit slots.
          {
            auto snapCont = liveNonBury.continuation();
            snapCont.native.projectiles.clear();
            snapCont.native.worldObjects.clear();
            snapCont.actions.objects = {};
            for (auto &cr : snapCont.world.creatures)
              cr.ai.active = false;
            scene::NativeSceneSourceBindings tb;
            tb.profileStamp = snapCont.native.profileStamp;
            scene::NativeSceneSourceBindings::EffectAniVisual vis;
            vis.resource = assets::ResourceId{assets::ResourceKind::effect, "effects5"};
            vis.sequence = 8u;
            vis.printer = 2u;
            vis.cycleFrames = {
                scene::NativeSceneSourceBindings::EffectAniVisual::CycleFrame{218u, {}}};
            tb.extendedSpellVisuals[38u] = vis;
            const auto snap = scene::nativeSceneSnapshot(snapCont, tb, 1u, 1u, 0u, nullptr);
            for (const auto &ent : snap.entities) {
              require(ent.identity.family != game::Family::missileEffect ||
                          (ent.identity.generation != 901u &&
                           ent.identity.generation != 902u &&
                           ent.identity.generation != 903u),
                      "ET 0x2f, ET 22, and ET 0x0b spell=38 terrainEdit carriers must not emit Bury missileEffect entities");
            }
          }
          cpNonBury.simulationState = liveNonBury.exportState();
          auto nonBuryScene = scene::EncounterScene::openMissionFromBytes(
              install, wizOpts, encounter::encodeMissionCheckpoint(cpNonBury));
          const auto beforeBursts = nonBuryScene->totalBuryBurstVisualsSpawned();
          nonBuryScene->step();
          nonBuryScene->step();
          require(nonBuryScene->totalBuryBurstVisualsSpawned() == beforeBursts,
                  "ET 0x2f, ET 22, and ET 0x0b spell=38 terrainEdit carriers must not spawn Bury sparkle curtains");

          // Verify a genuine SPELL_38 Bury terrainEdit (placement.type=0, hops=0) DOES spawn.
          auto cpRealBury = wizCp;
          auto liveRealBury =
              command_session::LiveSession::fromState(cpRealBury.simulationState, rtNonBury);
          liveRealBury.mutate([&](command_session::Continuation &c) {
            const auto pos = c.world.creatures.at(0).ai.position;
            const reconstruction::combat::Cell cell{pos.x, pos.y, pos.z};
            command_session::NativeWizardEffect ef;
            ef.active = true;
            ef.generation = 904u;
            ef.spell = 38u;
            ef.placement.active = false;
            ef.placement.type = 0u;
            command_session::NativeExtendedEffect ex;
            ex.kind = command_session::NativeExtendedEffectKind::terrainEdit;
            ex.source = 0u;
            ex.owner = 0u;
            ex.origin = cell;
            ex.aim = cell;
            ex.radius = 0u;
            ex.hopsRemaining = 0u;
            ex.remainingTicks = 19u;
            ex.resolved = true;
            ef.extended = ex;
            bool placed = false;
            for (auto &slot : c.native.wizards->effects) {
              if (!slot.active) {
                slot = std::move(ef);
                placed = true;
                break;
              }
            }
            require(placed, "Wizard effects pool must have a free slot for Bury test");
          });
          cpRealBury.simulationState = liveRealBury.exportState();
          auto realBuryScene = scene::EncounterScene::openMissionFromBytes(
              install, wizOpts, encounter::encodeMissionCheckpoint(cpRealBury));
          const auto realBefore = realBuryScene->totalBuryBurstVisualsSpawned();
          realBuryScene->step();
          require(realBuryScene->totalBuryBurstVisualsSpawned() == realBefore + 1u,
                  "Genuine SPELL_38 Bury terrainEdit must still spawn its Bury sparkle curtain");
        }

        // Regression (Medieval_R4 t=29..37, Chaos.exe 0x004f8960 + 0x0049aa30):
        // Effect FOW visibility uses displayLight + 15 > ambientLight AND Effect::IgnoreFow
        // bypasses tile FOW whenever the effect's sourceCreature is visible to the local player.
        {
          const auto cleanWizBytes = encounter::encodeMissionCheckpoint(wizCp);
          auto fowHiddenSrc =
              scene::EncounterScene::openMissionFromBytes(install, wizOpts, cleanWizBytes);
          fowHiddenSrc->setInWorldFogOfWar(true);
          fowHiddenSrc->step();
          const auto *fowGrid = fowHiddenSrc->pe32LightFow();
          require(fowGrid != nullptr, "PE32 light FOW grid must be active in FOW scene");
          const auto dims = fowHiddenSrc->committed().world.dimensions;
          const int ambient = fowHiddenSrc->pe32LightConfig().ambientLight;
          // Pick a shrouded cell far from player wizard slot 0 whose neighborhood fails
          // Chaos.exe 0x004f8960 (displayLight + 15 <= ambientLight).
          const auto p0 = fowHiddenSrc->committed().world.creatures.at(0).ai.position;
          auto darkCell = p0;
          int bestDist = -1;
          for (int y = 0; y < dims.y; ++y) {
            for (int x = 0; x < dims.x; ++x) {
              const int z = std::clamp(p0.z, 0, std::max(0, dims.z - 1));
              if (static_cast<int>(fowGrid->displayAt(x, y, z)) + 15 <= ambient) {
                const int d = std::abs(x - p0.x) + std::abs(y - p0.y);
                if (d > bestDist) {
                  bestDist = d;
                  darkCell = {x, y, z};
                }
              }
            }
          }
          require(bestDist > 0, "Celtic R1 map must have at least one shrouded cell under FOW");

          // Spawn identical SPELL_38 Bury BlastWave at darkCell with unknown source vs visible slot 0.
          encounter::recordSimulationCue(
              fowHiddenSrc->committed(),
              {0u, fowHiddenSrc->committed().native.tick,
               encounter::SimulationCueKind::effectCue,
               game::kPe32SoundBlastExplode, UINT32_MAX, 38u, darkCell});
          fowHiddenSrc->step();
          fowHiddenSrc->step();
          (void)fowHiddenSrc->present();
          const std::size_t emittedHidden = fowHiddenSrc->emittedTransientEffectVisualCount();

          auto fowVisibleSrc =
              scene::EncounterScene::openMissionFromBytes(install, wizOpts, cleanWizBytes);
          fowVisibleSrc->setInWorldFogOfWar(true);
          fowVisibleSrc->step();
          encounter::recordSimulationCue(
              fowVisibleSrc->committed(),
              {0u, fowVisibleSrc->committed().native.tick,
               encounter::SimulationCueKind::effectCue,
               game::kPe32SoundBlastExplode, 0u, 38u, darkCell});
          fowVisibleSrc->step();
          fowVisibleSrc->step();
          (void)fowVisibleSrc->present();
          const std::size_t emittedVisible = fowVisibleSrc->emittedTransientEffectVisualCount();
          require(emittedVisible > emittedHidden && emittedVisible > 0u,
                  "Effect::IgnoreFow (0x0049aa30) must emit shrouded Bury sparkles when sourceCreature is visible to local player");
        }
      }
    }
  }

  const auto totalMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::steady_clock::now() - started)
                           .count();
  std::cout << "realm-battle-scene-test PASS: realms=3 mnmmap01=CSsec00 battle_viewer=ok s5_s6_spellbook=ok s7b_mission=ok multi_wizard_mp=ok order_lines=ok creature_los_vis=ok pop_fow_light=ok"
            << " casts=" << totalCasts
            << " power_sites=" << totalPowerSites
            << " frames=" << totalFrames
            << " total_ms=" << totalMs << '\n';
  return 0;
} catch (const std::exception &error) {
  std::cerr << "realm-battle-scene-test FAIL: " << error.what() << '\n';
  return 1;
}
