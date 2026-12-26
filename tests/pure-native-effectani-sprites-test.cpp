#include "../apps/scene-session/encounter_hud_adapter.hpp"
#include "../apps/scene-session/encounter_scene.hpp"
#include "../apps/native-encounter/encounter.hpp"
#include "../assets/effect_animation_catalog.hpp"
#include "../assets/encrypted_cfg_catalog.hpp"
#include <QApplication>
#include <QPainter>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace mnm;

void require(bool condition, const std::string &message) {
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
  require(argc == 2, "usage: pure-native-effectani-sprites-test INSTALL_ROOT");
  const std::filesystem::path install(argv[1]);

  // 1. Create a full-spellbook realm battle scene with all 13 Effects0..12 registered.
  encounter::RealmBattleRequest req;
  req.realm = "Celtic/Forest";
  req.section = "CFsec01";
  req.summonRoster = {1u, 2u, 6u, 8u, 11u, 17u}; // Law/Chaos/Neutral, 1x1 & 2x2, Phoenix & Hellhound
  req.poolCapacity = 24;
  req.startingMana = 2000;
  req.humanPlayer = true;
  req.enableFullSpellbook = true;
  req.playerControlLimit = 14u;
  req.extraSpells = {
      1u, 2u, 6u, 8u, 11u, 17u,
      33u, 34u, 35u, 38u, 41u, 42u, 43u, 44u, 50u, 52u, 54u, 58u,
      62u, 68u, 69u, 70u, 71u, 72u, 73u, 74u, 75u, 77u, 79u, 81u,
      82u, 87u, 88u, 89u, 91u, 92u};
  auto state = encounter::newRealmBattle(install, req, 73u);
  scene::EncounterScene scene(install, std::move(state));

  require(scene.loadedEffectAniRecipeCount() == 222u,
          "expected 222 loaded effectani.cfg recipes, got " +
              std::to_string(scene.loadedEffectAniRecipeCount()));

  // 1b. Verify exact Chaos.exe 0x00522880 (SP.080.platform-artwork) [ANI_90] binding:
  //     Effects11 seq 2 (1x1: 12 windup frames starting at 82, 26 sustain frames, 11 winddown)
  //     and seq 3 (2x2: 11 windup frames starting at 108, 26 sustain frames, 11 winddown).
  {
    const auto &plats = scene.bindings().levitatePlatformVisuals;
    require(plats[0].has_value() && plats[1].has_value(),
            "expected both 1x1 (seq 2) and 2x2 (seq 3) Levitate platform visuals from ANI_90");
    require(plats[0]->resource.name == "effects11" && plats[0]->sequence == 2u &&
                plats[0]->printer == 31u && plats[0]->windup.size() == 12u &&
                plats[0]->windup.front().frame == 82u && plats[0]->windup.back().frame == 95u &&
                plats[0]->sustain.size() == 26u && plats[0]->sustain[3].frame == 99u &&
                plats[0]->sustain[3].halfHeight == 16 && plats[0]->winddown.size() == 11u,
            "unexpected 1x1 Levitate platform ANI_90 sequence 2 layout");
    require(plats[1]->resource.name == "effects11" && plats[1]->sequence == 3u &&
                plats[1]->printer == 31u && plats[1]->windup.size() == 11u &&
                plats[1]->windup.front().frame == 108u && plats[1]->sustain.size() == 26u &&
                plats[1]->sustain.front().dy == 9 && plats[1]->winddown.size() == 11u,
            "unexpected 2x2 Levitate platform ANI_90 sequence 3 layout");
    require(scene.hasAuthenticSpellEffectSprite(80u),
            "expected spell 80 (Levitate) to be registered in authenticSpellIds_");
    // Render a levitating non-flying unit through SceneSession and verify the ANI_90
    // Effects11 platform draw (and projected shadow) appear in scene.frame().draws, then clear.
    scene.mutateSandboxState([](command_session::Continuation &c) {
      if (!c.maintenance.empty())
        c.maintenance[0].status819 = 40u;
    });
    const auto wp0 = scene.committed().world.creatures.at(0).ai.position;
    scene.centerCameraOnCell({wp0.x, wp0.y, wp0.z});
    scene.renderInterpolated(1.0);
    bool sawPlatformDraw = false;
    bool sawPlatformShadow = false;
    std::int32_t platformKey = 0;
    std::optional<std::int32_t> bodyKey;
    for (const auto &entry : scene.frame().queue) {
      const auto &d = entry.draw;
      if (d.resource.kind == assets::ResourceKind::effect && d.resource.name == "effects11" &&
          d.frame >= 93u && d.frame <= 107u) {
        if (d.composite.mode == render::CompositeMode::projectedShadow) {
          sawPlatformShadow = true;
        } else {
          sawPlatformDraw = true;
          platformKey = entry.key;
        }
      } else if (entry.actor && entry.actor->family == game::Family::creature &&
                 entry.actor->slot == 0u &&
                 d.composite.mode != render::CompositeMode::projectedShadow) {
        bodyKey = entry.key;
      }
    }
    require(sawPlatformDraw && sawPlatformShadow && bodyKey.has_value() && platformKey < *bodyKey,
            "expected live SceneSession ANI_90 Levitate platform draw behind creature body + shadow");
    scene.mutateSandboxState([](command_session::Continuation &c) {
      if (!c.maintenance.empty())
        c.maintenance[0].status819 = 0u;
    });
    scene.renderInterpolated(1.0);
    bool stillHasPlatform = false;
    for (const auto &entry : scene.frame().queue) {
      const auto &d = entry.draw;
      if (d.resource.kind == assets::ResourceKind::effect && d.resource.name == "effects11" &&
          d.frame >= 93u && d.frame <= 107u)
        stillHasPlatform = true;
    }
    require(!stillHasPlatform, "Levitate platform draw must clear when status819 returns to 0");
  }

  // 2. Verify all 120 ANI_102..221 recipes & every active objects.cfg OBJECT_0..122 sprite.
  auto storeRes = assets::AssetStore::create(install);
  require(std::holds_alternative<assets::AssetStore>(storeRes), "failed to open install AssetStore");
  const auto &store = std::get<assets::AssetStore>(storeRes);
  const auto effectCatalog = assets::loadEffectAnimationCatalog(store);
  require(effectCatalog.recipes.entries.size() == 222u, "effectani.cfg must have 222 entries");
  for (std::size_t ord = 102u; ord <= 221u; ++ord) {
    const auto &r = effectCatalog.recipes.entries[ord];
    require(r.assetIndex == 6u || (ord == 121u && r.assetIndex == 1u && r.sequence == 10u),
            "unexpected assetIndex for ANI_" + std::to_string(ord));
  }

  auto objCatRes = assets::loadObjectCatalog(store);
  require(std::holds_alternative<assets::ObjectCatalog>(objCatRes), "failed to load objects.cfg");
  const auto &objCatalog = std::get<assets::ObjectCatalog>(objCatRes);
  require(objCatalog.objects.size() == 123u, "expected 123 objects in objects.cfg");

  unsigned activeObjectSpriteCount = 0u;
  for (const auto &spec : objCatalog.objects) {
    if (spec.animNum <= 0)
      continue;
    ++activeObjectSpriteCount;
    require(scene.hasAuthenticObjectSprite(spec.id),
            "missing authentic sprite for OBJECT_" + std::to_string(spec.id));
    require(scene.hasDepthSortedObjectSprite(spec.id),
            "missing depth-sorted sprite for OBJECT_" + std::to_string(spec.id));
    const QImage img = scene.artAtlas().worldObjectSprite(spec.id, 0u);
    require(!img.isNull() && img.width() > 0 && img.height() > 0,
            "failed to decode authentic QImage for OBJECT_" + std::to_string(spec.id));
  }
  std::cout << "[1/6] Checking all 120 ANI_102..221 and 108 active objects.cfg sprites...\n" << std::flush;
  require(activeObjectSpriteCount == 108u,
          "expected 108 active AnimNum objects in objects.cfg, got " +
              std::to_string(activeObjectSpriteCount));

  // 3. Verify canonical battletooltip.cfg object display names & pickWorldObject().
  const std::vector<std::pair<unsigned, std::string>> expectedNames = {
      {0u, "Meat"},
      {1u, "Bread"},
      {7u, "Gauntlet of Might"},
      {10u, "Thor's Hammer"},
      {19u, "Mana Sprite"},
      {45u, "Summon Dragon"},
      {50u, "Chest"},
      {52u, "Chest Key"},
      {72u, "Skeleton Effigy"},
      {120u, "The Grail"},
      {121u, "The Golden Fleece"},
      {122u, "The Emerald Tablet"},
  };
  for (const auto &[objType, expected] : expectedNames) {
    const std::string actual = scene.worldObjectDisplayName(objType);
    require(actual == expected,
            "worldObjectDisplayName(" + std::to_string(objType) + ") expected '" + expected +
                "', got '" + actual + "'");
  }

  // Spawn real world objects (including TRANSPARENT ANI_121 Mana Sprite and EFFECTS6 relics),
  // render depth-sorted sprites through SceneSession, and verify pickWorldObject labels.
  const auto &initial = scene.committed();
  const auto wizPos = initial.world.creatures.at(0).ai.position;
  const auto dims = initial.world.dimensions;
  auto clampCell = [&](int dx, int dy) -> command_session::model::Cell {
    return {std::clamp(wizPos.x + dx, 1, dims.x - 2),
            std::clamp(wizPos.y + dy, 1, dims.y - 2),
            wizPos.z};
  };
  struct SpawnSpec {
    unsigned objType;
    command_session::NativeWorldObjectKind cat;
    int dx, dy;
    const char *label;
  };
  const std::vector<SpawnSpec> spawns = {
      {0u, command_session::NativeWorldObjectKind::food, 2, 0, "Meat"},
      {7u, command_session::NativeWorldObjectKind::manaArtifact, 3, 0, "Gauntlet of Might"},
      {19u, command_session::NativeWorldObjectKind::manaArtifact, 2, 1, "Mana Sprite"},
      {50u, command_session::NativeWorldObjectKind::chest, 3, 1, "Chest"},
      {120u, command_session::NativeWorldObjectKind::talisman, 2, 2, "The Grail"},
  };
  for (const auto &sp : spawns) {
    command_session::NativeWorldObject obj;
    obj.category = sp.cat;
    obj.objectType = sp.objType;
    obj.position = clampCell(sp.dx, sp.dy);
    obj.magnitude = 10u;
    (void)scene.spawnWorldObject(obj);
  }
  std::cout << "[2/6] Checking canonical battletooltip.cfg names & depth-sorted world objects...\n" << std::flush;
  scene.centerCameraOnCell({wizPos.x + 1, wizPos.y + 1, wizPos.z});
  scene.renderInterpolated(1.0);
  require(nonBlackFraction(scene.present()) > 0.10, "rendered frame with world objects is dark");

  for (const auto &sp : spawns) {
    const auto cell = clampCell(sp.dx, sp.dy);
    const auto screenPt = scene.projectCellToScreen({cell.x, cell.y, cell.z});
    require(screenPt.has_value(), "failed to project spawned world object");
    const auto picked = scene.pickWorldObject(
        int(std::round(screenPt->x())), int(std::round(screenPt->y())) - 6);
    require(picked.has_value(), std::string("pickWorldObject missed ") + sp.label);
    require(picked->label == sp.label,
            std::string("pickWorldObject label mismatch: expected '") + sp.label + "', got '" +
                picked->label + "'");
  }
  scene.step();

  // 4. Verify all extended wizard spell effectani.cfg bindings & atlas lookups.
  //    Note: Lightning (72, ET 0x15), Chain Lightning (87, ET 0x30), and Storm
  //    Lightning (88, ET 0x09) clear their sprite animation in Chaos.exe (0x00464c80)
  //    and render strictly via Pe32LightningPool (0x004e08a0) — never a ground sprite.
  //    Likewise, all 5 totems (65 Pestilence, 69 Totem of Life, 70 Guardian,
  //    91 Totem of Fear, 92 Lorelei) render natively via stacked 3D Terrain.ttd
  //    pillar tiles [0x14d..0x16d] (Chaos.exe 0x0048fdd0) — never bogus ANI_24/25/26 icons.
  const std::vector<unsigned> spriteExtendedSpells = {
      33u, 34u, 35u, 38u, 43u, 44u, 46u, 50u, 54u, 58u, 62u, 68u,
      71u, 74u, 75u, 77u, 79u, 81u, 82u, 89u};
  for (unsigned sp : spriteExtendedSpells) {
    require(scene.hasAuthenticSpellEffectSprite(sp),
            "missing authentic spell effect sprite for SPELL_" + std::to_string(sp));
    require(scene.hasDepthSortedSpellEffectSprite(sp),
            "missing depth-sorted spell effect sprite for SPELL_" + std::to_string(sp));
    const QImage img = scene.artAtlas().effectSprite(
        unsigned(command_session::NativeExtendedEffectKind::persistentZone), sp, 0u);
    require(!img.isNull() && img.width() > 0 && img.height() > 0,
            "failed to decode authentic QImage for SPELL_" + std::to_string(sp));
  }
  for (unsigned sp : {65u, 69u, 70u, 91u, 92u}) {
    require(scene.hasAuthenticSpellEffectSprite(sp),
            "missing authentic 3D terrain-pillar registration for totem SPELL_" +
                std::to_string(sp));
    require(!scene.hasDepthSortedSpellEffectSprite(sp),
            "totem SPELL_" + std::to_string(sp) +
                " must render via 3D Terrain.ttd pillars, not bogus ANI_24/25/26 sprites");
  }
  for (unsigned sp : {72u, 87u, 88u}) {
    require(scene.hasAuthenticSpellEffectSprite(sp),
            "missing authentic 3D lightning registration for SPELL_" + std::to_string(sp));
    require(!scene.hasDepthSortedSpellEffectSprite(sp),
            "SPELL_" + std::to_string(sp) +
                " must not bind a ground sprite (Chaos.exe clears animation via 0x00464c80)");
  }
  require(scene.hasAuthenticBurningFlameSprite(),
          "missing authentic ANI_6 EFFECTS3 burning-creature flame sprite");
  {
    const auto it46 = scene.bindings().extendedSpellVisuals.find(46u);
    require(it46 != scene.bindings().extendedSpellVisuals.end() &&
                it46->second.resource.name == "effects10" && it46->second.sequence == 0u,
            "SPELL_46 Gorgon Stare must bind ANI_32 (EFFECTS10 seq 0)");
    const auto it81 = scene.bindings().extendedSpellVisuals.find(81u);
    require(it81 != scene.bindings().extendedSpellVisuals.end() &&
                it81->second.resource.name == "effects10" && it81->second.sequence == 1u,
            "SPELL_81 Judgement must bind ANI_58 (EFFECTS10 seq 1)");
    for (std::size_t k = 0; k < scene.bindings().tornadoFunnelVisuals.size(); ++k) {
      require(scene.bindings().tornadoFunnelVisuals[k].has_value() &&
                  scene.bindings().tornadoFunnelVisuals[k]->resource.name == "effects4" &&
                  scene.bindings().tornadoFunnelVisuals[k]->sequence == 2u + k,
              "SPELL_75 Tornado must load all 16 EFFECTS4 funnel sequences (2..17)");
    }
    const auto it58 = scene.bindings().extendedSpellVisuals.find(58u);
    require(it58 != scene.bindings().extendedSpellVisuals.end() && it58->second.printer == 2u,
            "SPELL_58 Fire must bind TRANSPARENT (printer=2) ANI_6 flame, not opaque ANI_59");
    require(scene.bindings().fireFlameVisuals[0].has_value() &&
                scene.bindings().fireFlameVisuals[3].has_value(),
            "SPELL_58 Fire must load all 4 ANI_6 flammability flame tiers (EFFECTS3 seq 0..3)");
  }
  for (unsigned sp : {1u, 2u, 6u, 8u, 17u, 23u, 41u, 42u, 52u, 73u, 93u, 94u, 95u, 96u, 98u, 99u, 100u}) {
    require(scene.hasAuthenticSpellEffectSprite(sp),
            "missing authentic spell sprite for SPELL_" + std::to_string(sp));
  }

  std::cout << "[3/6] Checking extended spell recipes & casting summon bursts...\n" << std::flush;
  // 5. Cast summon spells -> verify authentic SUMMON_CREATURE (E41 ANI_14..19) bursts spawn & render!
  // Zero enemy wizard mana so the enemy AI does not Fireball-nuke newly summoned Brownies
  // on their exact spawn tick while this sprite-pipeline test steps through all 6 stages.
  scene.mutateSandboxState([](command_session::Continuation &c) {
    if (c.native.wizards && c.native.wizards->admission.resource.size() > 1u)
      c.native.wizards->admission.resource[1] = 0u;
  });
  const auto status0 = scene.battle();
  require(status0.has_value(), "expected valid BattleStatus");
  const scene::SceneIdentity wizard = status0->wizard;

  const std::uint64_t summonsBefore = scene.totalSummonBurstVisualsSpawned();
  scene.cast(wizard, 1u); // Law 1x1 Brownie (ANI_15) via THROWCAST arcing orb
  for (int t = 0; t < 32 && scene.totalSummonBurstVisualsSpawned() == summonsBefore; ++t) {
    scene.stepSimulationOnly();
    scene.renderInterpolated(1.0);
  }
  require(scene.totalSummonBurstVisualsSpawned() > summonsBefore,
          "expected SUMMON_CREATURE burst on Brownie summon");

  const std::uint64_t summonsAfterFirst = scene.totalSummonBurstVisualsSpawned();
  for (int t = 0; t < 20; ++t) {
    if (auto b = scene.battle(); b && !b->pendingCast)
      break;
    scene.stepSimulationOnly();
  }
  scene.cast(wizard, 8u); // Chaos 2x2 Hellhound (ANI_17) via THROWCAST arcing orb
  for (int t = 0; t < 36 && scene.totalSummonBurstVisualsSpawned() == summonsAfterFirst; ++t) {
    scene.stepSimulationOnly();
    scene.renderInterpolated(1.0);
  }
  require(scene.totalSummonBurstVisualsSpawned() > summonsAfterFirst,
          "expected SUMMON_CREATURE burst on Hellhound summon");

  std::cout << "[4/6] Casting & rendering extended wizard spells through SceneSession...\n" << std::flush;
  // 6. Cast extended wizard spells (ground AoE, totems, projectiles, buffs) -> render through SceneSession!
  const game::Point aimNear{std::clamp(wizPos.x + 3, 1, dims.x - 2),
                            std::clamp(wizPos.y + 2, 1, dims.y - 2),
                            wizPos.z};
  for (unsigned sp : {33u, 34u, 35u, 58u, 68u, 69u, 70u, 75u, 77u, 81u, 91u, 92u, 38u, 43u, 72u}) {
    try {
      scene.castAtCell(wizard, sp, aimNear);
      scene.stepSimulationOnly();
      scene.renderInterpolated(1.0);
    } catch (const std::exception &) {
      scene.stepSimulationOnly();
    }
  }
  // Buff spells on wizard
  for (unsigned sp : {74u, 82u}) {
    try {
      scene.cast(wizard, sp, wizard);
      scene.stepSimulationOnly();
      scene.renderInterpolated(1.0);
    } catch (const std::exception &) {
      scene.stepSimulationOnly();
    }
  }

  // 6b. Cast Bury (38) -> wait for THROWCAST arrival -> verify staggered ANI_51 sparkle curtain spawns!
  const std::uint64_t buryBefore = scene.totalBuryBurstVisualsSpawned();
  for (int t = 0; t < 24; ++t) {
    if (auto b = scene.battle(); b && !b->pendingCast)
      break;
    scene.stepSimulationOnly();
  }
  // Pick a clear, PE32-admissible ground tile near the wizard (aimNear may have
  // been occupied or obstructed during the earlier showcase casts).
  game::Point buryAim = aimNear;
  {
    const auto &st = scene.committed();
    const auto wp = st.world.creatures.at(0).ai.position;
    bool found = false;
    for (int r = 2; r <= 5 && !found; ++r) {
      for (int dy = -r; dy <= r && !found; ++dy) {
        for (int dx = -r; dx <= r && !found; ++dx) {
          if (std::max(std::abs(dx), std::abs(dy)) != r)
            continue;
          const int cx = std::clamp(wp.x + dx, 1, dims.x - 2);
          const int cy = std::clamp(wp.y + dy, 1, dims.y - 2);
          const int cz = wp.z;
          if (encounter::checkPe32CastAdmissible(
                  st, *scene.encounterProfile(), 0u, 38u, std::nullopt,
                  {cx, cy, cz}) == 0) {
            buryAim = {cx, cy, cz};
            found = true;
          }
        }
      }
    }
    require(found, "no PE32-admissible clear ground tile found near wizard for Bury (38)");
  }
  scene.castAtCell(wizard, 38u, buryAim);
  for (int t = 0; t < 36 && scene.totalBuryBurstVisualsSpawned() == buryBefore; ++t) {
    scene.stepSimulationOnly();
    scene.renderInterpolated(1.0);
  }
  require(scene.totalBuryBurstVisualsSpawned() > buryBefore,
          "expected staggered ANI_51 Bury sparkle curtain burst on SPELL_38 impact");

  // Paint HUD overlay over live scene with active world objects & extended spell effects.
  QImage canvas = scene.present().convertToFormat(QImage::Format_ARGB32);
  require(nonBlackFraction(canvas) > 0.10, "scene frame with extended spells is dark");
  {
    QPainter painter(&canvas);
    scene::paintEncounterOverlays(painter, scene, {wizard}, encounter::BattleMode::roster);
  }

  std::cout << "[5/6] Casting Fireball (71) -> verifying EXPLODE (E13 ANI_6) burst...\n" << std::flush;
  // 7. Cast Fireball (71) -> step until impact -> verify EXPLODE (E13 ANI_6) burst spawns!
  for (int t = 0; t < 20; ++t) {
    if (auto b = scene.battle(); b && !b->pendingCast)
      break;
    scene.stepSimulationOnly();
  }
  std::optional<scene::SceneIdentity> enemyTarget;
  {
    const auto &st = scene.committed();
    const auto wp = st.world.creatures.at(0).ai.position;
    int bestDist = 1 << 30;
    for (unsigned i = 1; i < st.world.creatures.size(); ++i) {
      const auto &ai = st.world.creatures[i].ai;
      if (ai.active && ai.health > 0 && ai.owner != 0 &&
          i < st.generations.size() && st.generations[i] != 0u) {
        const int d = std::abs(ai.position.x - wp.x) + std::abs(ai.position.y - wp.y);
        if (d < bestDist) {
          bestDist = d;
          enemyTarget = scene::SceneIdentity{game::Family::creature, i, st.generations[i]};
        }
      }
    }
  }
  require(enemyTarget.has_value(), "expected a living enemy target for Fireball (71)");
  scene.mutateSandboxState([&](command_session::Continuation &c) {
    // Retire lingering [4/6] showcase effects so the 16-slot PE32 effect pool has
    // headroom for the Fireball (71) and Lucifer's Farewell (79) burst probes.
    if (c.native.wizards) {
      for (auto &ef : c.native.wizards->effects)
        ef.active = false;
    }
    const auto wp = c.world.creatures.at(0).ai.position;
    auto &en = c.world.creatures.at(enemyTarget->slot);
    if (std::abs(en.ai.position.x - wp.x) + std::abs(en.ai.position.y - wp.y) > 4) {
      en.ai.position = {std::clamp(wp.x + 3, 1, dims.x - 2), wp.y, wp.z};
      en.finePosition = {en.ai.position.x * 32, en.ai.position.y * 32, en.ai.position.z * 16};
    }
  });
  const std::uint64_t explosionsBefore = scene.totalExplosionVisualsSpawned();
  scene.cast(wizard, 71u, *enemyTarget);
  scene.stepSimulationOnly();
  scene.renderInterpolated(1.0); // Renders Fireball ANI_0 in flight!
  for (int t = 0; t < 80 && scene.totalExplosionVisualsSpawned() == explosionsBefore; ++t)
    scene.stepSimulationOnly();
  scene.renderInterpolated(1.0); // Renders EXPLODE ANI_6 + dynamic light flash!
  require(scene.totalExplosionVisualsSpawned() > explosionsBefore,
          "expected EXPLODE burst when Fireball (71) impacts/ends");

  std::cout << "[6/6] Casting Lucifer's Farewell (79) -> verifying LARGE_EXPLOSION (E45 ANI_56)...\n" << std::flush;
  // 8. Cast Lucifer's Farewell (79) on our summoned ally -> verify LARGE_EXPLOSION (E45 ANI_56)!
  const std::uint64_t explosionsBeforeLf = scene.totalExplosionVisualsSpawned();
  std::optional<scene::SceneIdentity> allyCreature;
  {
    const auto &st = scene.committed();
    for (unsigned i = 1; i < st.world.creatures.size(); ++i) {
      const auto &ai = st.world.creatures[i].ai;
      if (ai.active && ai.health > 0 && ai.owner == 0 && ai.type != 0u &&
          i < st.generations.size() && st.generations[i] != 0u) {
        allyCreature = scene::SceneIdentity{game::Family::creature, i, st.generations[i]};
        break;
      }
    }
  }
  require(allyCreature.has_value(), "expected a living summoned ally creature for Lucifer's Farewell");
  for (int t = 0; t < 20; ++t) {
    if (auto b = scene.battle(); b && !b->pendingCast)
      break;
    scene.stepSimulationOnly();
  }
  scene.cast(wizard, 79u, *allyCreature);
  for (int t = 0; t < 25 && scene.totalExplosionVisualsSpawned() == explosionsBeforeLf; ++t)
    scene.stepSimulationOnly();
  scene.renderInterpolated(1.0);
  require(scene.totalExplosionVisualsSpawned() > explosionsBeforeLf,
          "expected LARGE_EXPLOSION burst when Lucifer's Farewell (79) resolves");

  // Step a few more ticks so transient bursts animate & retire cleanly.
  for (int t = 0; t < 30; ++t)
    scene.stepSimulationOnly();
  scene.renderInterpolated(1.0);

  // 9. Regression (Greek_R10 crash): >3072 simultaneous BlastWave sparkles
  //    must prepare and compose cleanly using fixedFrame without overflowing
  //    SceneAnimationLimits::receivers (3072).
  scene.mutateSandboxState([](command_session::Continuation &c) {
    if (!c.native.wizards)
      return;
    const auto dims = c.world.dimensions;
    const unsigned fireTick = c.native.tick + 12u;
    for (unsigned i = 0u; i < 3500u; ++i) {
      const int x = int(i % std::max<unsigned>(1u, unsigned(dims.x)));
      const int y = int((i / std::max<unsigned>(1u, unsigned(dims.x))) %
                        std::max<unsigned>(1u, unsigned(dims.y)));
      c.native.wizards->disenchantNodes.push_back({fireTick, {x, y, 2}, 40, 0u});
    }
  });
  scene.renderInterpolated(1.0);
  require(!scene.frame().queue.empty(),
          "expected >3072 simultaneous BlastWave sparkles to compose cleanly without hitting receiver cap");

  std::cout << "pure-native-effectani-sprites-test PASS: recipes="
            << scene.loadedEffectAniRecipeCount()
            << " activeObjects=" << activeObjectSpriteCount
            << " extendedSpells=" << (spriteExtendedSpells.size() + 3u)
            << " summonBursts=" << scene.totalSummonBurstVisualsSpawned()
            << " explosionBursts=" << scene.totalExplosionVisualsSpawned() << "\n";
  return 0;
} catch (const std::exception &ex) {
  std::cerr << "pure-native-effectani-sprites-test FAIL: " << ex.what() << "\n";
  return 1;
}
