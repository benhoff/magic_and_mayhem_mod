#include "../apps/command-session/native_geometry.hpp"
#include "../apps/native-encounter/campaign_mission.hpp"
#include "../apps/native-encounter/encounter.hpp"
#include "../apps/native-encounter/species.hpp"
#include "../apps/native-encounter/spell_catalog.hpp"
#include "../apps/qt-shell/pure_native_battle_audio.hpp"
#include "../apps/scene-session/encounter_hud_adapter.hpp"
#include "../apps/scene-session/encounter_scene.hpp"
#include "../audio/buffers.hpp"
#include "../audio/sound_catalog.hpp"
#include "../reconstruction/rendering/terrain_camera.hpp"
#include <QApplication>
#include <QPainter>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <limits>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
namespace cs = mnm::command_session;
namespace enc = mnm::encounter;
namespace game = mnm::game;
namespace scene = mnm::scene;
namespace shell = mnm::shell;
namespace audio = mnm::audio;
namespace render = mnm::render;
namespace fs = std::filesystem;

void require(bool ok, const std::string &msg) {
  if (!ok)
    throw std::runtime_error(msg);
}

struct SplitMix32 {
  std::uint32_t state = 0x12345678u;
  explicit SplitMix32(std::uint32_t seed) : state(seed ? seed : 0x9e3779b9u) {}
  std::uint32_t next() {
    state += 0x9e3779b9u;
    std::uint32_t z = state;
    z = (z ^ (z >> 16)) * 0x85ebca6bu;
    z = (z ^ (z >> 13)) * 0xc2b2ae35u;
    return z ^ (z >> 16);
  }
  unsigned range(unsigned n) { return n == 0u ? 0u : (next() % n); }
  int signedRange(int lo, int hi) {
    if (hi <= lo)
      return lo;
    return lo + int(next() % unsigned(hi - lo + 1));
  }
};

std::vector<unsigned> allPlayableSpells() {
  std::vector<unsigned> out;
  for (unsigned sid = 1u; sid <= 102u; ++sid) {
    if (cs::classifyWizardSpell(sid) != cs::NativeSpellCategory::none)
      out.push_back(sid);
  }
  return out;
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

scene::SceneIdentity identityForSlot(const cs::Continuation &c, unsigned slot) {
  if (slot < c.generations.size()) {
    return {game::Family::creature, slot, c.generations[slot]};
  }
  return {game::Family::creature, slot, 0u};
}

void sweepArtAtlas(const scene::EncounterArtAtlas &atlas) {
  unsigned nonNullSpells = 0;
  for (unsigned sid = 0; sid <= 104u; ++sid) {
    const QImage icon = atlas.spellIcon(sid);
    if (!icon.isNull())
      ++nonNullSpells;
  }
  require(nonNullSpells >= 40u, "EncounterArtAtlas spellIcon sweep returned too few icons");

  unsigned nonNullArtifacts = 0;
  for (unsigned oid = 0; oid <= 125u; ++oid) {
    const QImage icon = atlas.artifactIcon(oid);
    if (!icon.isNull())
      ++nonNullArtifacts;
  }
  require(nonNullArtifacts >= 20u, "EncounterArtAtlas artifactIcon sweep returned too few icons");

  for (unsigned sp = 0; sp <= 28u; ++sp)
    (void)atlas.unitPortrait(sp);

  for (unsigned kind = 0; kind <= 5u; ++kind) {
    for (unsigned item = 0; item <= 125u; item += 7u)
      (void)atlas.mapItemSprite(kind, item, kind * 3u + item);
  }
  for (unsigned idx = 0; idx <= 20u; ++idx)
    (void)atlas.markerFrame(idx);

  // Edge cases on mana orb icon (0 max, mana > max, cost > mana).
  (void)atlas.manaOrbIcon(0u, 0u, 0u);
  (void)atlas.manaOrbIcon(0u, 100u, 50u);
  (void)atlas.manaOrbIcon(150u, 100u, 200u);
  (void)atlas.manaOrbIcon(50u, 100u, 25u);

  for (unsigned oid = 0; oid <= 125u; ++oid) {
    (void)atlas.hasWorldObjectSprite(oid);
    (void)atlas.worldObjectSprite(oid, oid);
  }
  for (unsigned ek = 0; ek <= 12u; ++ek) {
    for (unsigned sid = 0; sid <= 104u; sid += 5u) {
      (void)atlas.hasSpellEffectSprite(sid);
      (void)atlas.effectSprite(ek, sid, ek + sid);
    }
  }
  (void)atlas.dialoguePortrait("");
  (void)atlas.dialoguePortrait("hermes");
  (void)atlas.dialoguePortrait("CORNELIUS");
  (void)atlas.dialoguePortrait("__nonexistent_portrait__");
}

void exercisePickingAndHud(const scene::EncounterScene &sc,
                           SplitMix32 &rng,
                           unsigned tick,
                           scene::NativeStatusOverlayState &statusOverlay,
                           const std::vector<scene::SceneIdentity> &staleHandles,
                           QImage &canvas) {
  const auto &c = sc.committed();
  const auto status = sc.battle();

  // Build mixed selection: living wizard + living/dead/stale/OOB handles.
  std::vector<scene::SceneIdentity> sel;
  if (status)
    sel.push_back(status->wizard);
  for (unsigned s = 0; s < c.world.creatures.size() && sel.size() < 6u; ++s) {
    if ((s + tick) % 3u == 0u)
      sel.push_back(identityForSlot(c, s));
  }
  for (const auto &stale : staleHandles) {
    if (sel.size() < 10u)
      sel.push_back(stale);
  }
  // Adversarial invalid & OOB handles.
  sel.push_back({game::Family::creature, 9999u, 77u});
  sel.push_back({game::Family::missileEffect, 0u, 0u});

  scene::EncounterHudViewState view;
  view.revision = tick + 1u;
  view.mode = enc::BattleMode::roster;
  view.paused = (tick % 5u == 0u);
  view.commanderEnabled = (tick % 2u == 0u);
  view.formation = (tick % 2u == 0u) ? mnm::hud::Formation::line : mnm::hud::Formation::column;
  view.selection = sel;
  if (!sel.empty())
    view.hoveredUnit = sel[rng.range(unsigned(sel.size()))];
  view.hoverScreenPos = QPoint(rng.signedRange(-100, 1300), rng.signedRange(-100, 800));
  if (tick % 3u == 0u)
    view.aimingSpellId = 71u;

  const auto hud = scene::buildEncounterHudSnapshot(sc, view);
  const auto d = c.world.dimensions;
  if (sc.inWorldFogOfWar() && !sc.minimapVisibility().empty()) {
    require(hud.minimap.visibility.size() == std::size_t(d.x) * std::size_t(d.y),
            "HUD minimap visibility grid size mismatch");
  } else if (!sc.inWorldFogOfWar()) {
    require(hud.minimap.visibility.empty(),
            "HUD minimap visibility must clear when in-world FOW is disabled");
  }

  // Paint overlays at native coordinates and scaled rects.
  statusOverlay.nowMs = qint64(tick) * 50;
  statusOverlay.cursorScenePos = QPointF(double(rng.range(1120u)), double(rng.range(640u)));
  {
    QPainter painter(&canvas);
    scene::paintEncounterOverlays(painter, sc, sel, enc::BattleMode::roster, {},
                                  (tick % 2u == 0u), &statusOverlay);
    scene::paintEncounterOverlays(painter, sc, sel, enc::BattleMode::standard,
                                  QRectF(13.0, 17.0, 640.0, 360.0),
                                  (tick % 2u == 1u), &statusOverlay);
  }

  // Pick & hover across in-bounds, corners, and adversarial out-of-bounds pixels.
  const std::array<QPoint, 8> probePoints{{
      {0, 0},
      {1119, 639},
      {560, 320},
      {-250, -250},
      {99999, -99999},
      {rng.signedRange(0, 1119), rng.signedRange(0, 639)},
      {rng.signedRange(0, 1119), rng.signedRange(0, 639)},
      {rng.signedRange(-50, 1200), rng.signedRange(-50, 700)},
  }};
  for (const auto &pt : probePoints) {
    (void)sc.pickActor(pt.x(), pt.y());
    (void)sc.pickActorPe32(pt.x(), pt.y());
    (void)sc.pickGround(pt.x(), pt.y());
    (void)sc.pickGroundPe32(pt.x(), pt.y());
    const auto obj = sc.pickWorldObject(pt.x(), pt.y());
    const auto portal = sc.pickPortal(pt.x(), pt.y());
    if (obj && portal)
      (void)sc.prefersWorldObjectOverPortal(pt.x(), pt.y(), *obj, *portal);
    (void)sc.pickDoor(pt.x(), pt.y());
    (void)scene::resolveEncounterHoverHint(sc, pt.x(), pt.y(), !sel.empty());
  }

  // Project random & boundary cells + interpolated centers.
  (void)sc.projectCellToScreen({0, 0, 0});
  (void)sc.projectCellToScreen({d.x - 1, d.y - 1, std::max(0, d.z - 1)});
  (void)sc.projectCellToScreen({-10, -10, -5});
  (void)sc.projectCellToScreen({d.x + 100, d.y + 100, d.z + 10});
  for (const auto &id : sel) {
    (void)sc.interpolatedActorFineCenter(id);
    (void)sc.ordersFor(id);
    (void)sc.selectable(id);
  }
}

void arm1All75SpellsAll23SpeciesSceneRenderAudio(const fs::path &install, std::uint32_t seed) {
  const auto t0 = std::chrono::steady_clock::now();
  SplitMix32 rng(seed ^ 0x11111111u);
  const auto spells = allPlayableSpells();
  require(spells.size() == 75u, "expected 75 playable spells");

  enc::RealmBattleRequest req;
  req.realm = "Greek/Plains";
  req.section = "GPsec01";
  req.summonRoster = enc::allCreatureSpecies();
  req.extraSpells = spells;
  req.wizards = {
      {"", 0u, true, false},
      {"", 1u, false, false},
      {"", 2u, false, false},
      {"", 3u, false, false},
  };
  req.poolCapacity = 10u;
  req.startingMana = 2500u;
  req.humanPlayer = true;
  req.enableFullSpellbook = true;
  req.enableStrategicAI = true;
  req.defaultCastWindup = 0u;
  req.talismans = {5u, 5u, 5u};
  req.playerControlLimit = 20u;

  auto initialState = enc::newRealmBattle(install, req, seed);
  scene::EncounterScene sc(install, std::move(initialState));
  sweepArtAtlas(sc.artAtlas());

  // Cluster wizards into a hot arena brawl and stock Wizard 0 with active artifacts.
  const std::array<unsigned, 8> artifacts{15u, 10u, 21u, 17u, 16u, 72u, 80u, 82u};
  sc.mutateSandboxState([&](cs::Continuation &c) {
    const auto d = c.world.dimensions;
    const auto p0 = c.world.creatures[0].ai.position;
    if (c.native.wizards) {
      for (std::size_t wi = 0; wi < c.native.wizards->controllers.size(); ++wi) {
        const unsigned slot = c.native.wizards->controllers[wi].actor;
        if (slot < c.world.creatures.size() && slot != 0u) {
          auto &w = c.world.creatures[slot].ai;
          const int ox = int((wi % 2u) ? 4 : -4);
          const int oy = int((wi / 2u) ? 4 : -3);
          const int nx = std::clamp(p0.x + ox, 2, std::max(2, d.x - 3));
          const int ny = std::clamp(p0.y + oy, 2, std::max(2, d.y - 3));
          if (w.active && w.health > 0) {
            w.position.x = nx;
            w.position.y = ny;
          }
        }
        if (wi < c.native.wizards->admission.resource.size()) {
          c.native.wizards->controllers[wi].maximumMana =
              std::max(c.native.wizards->controllers[wi].maximumMana, 3000u * 256u);
          c.native.wizards->admission.resource[wi] =
              c.native.wizards->controllers[wi].maximumMana;
        }
      }
      if (!c.world.creatures.empty()) {
        auto &a0 = c.world.creatures[0];
        a0.inventoryCount = 0u;
        for (std::size_t k = 0; k < a0.inventory.size() && k < artifacts.size(); ++k) {
          a0.inventory[k].available = 1u;
          a0.inventory[k].kind = artifacts[k];
          a0.inventory[k].count = 1u;
          a0.inventory[k].magnitude = 25u;
          ++a0.inventoryCount;
        }
      }
    }
  });

  // Start production PureNativeBattleAudio in silent mode + direct SoundCatalogPlayer.
  shell::PureNativeBattleAudio battleAudio;
  require(battleAudio.start(install, true), "Arm1: PureNativeBattleAudio failed to start");

  auto catalog = audio::SoundCatalog::load(install);
  auto storeRes = mnm::assets::AssetStore::create(install);
  require(std::holds_alternative<mnm::assets::AssetStore>(storeRes),
          "Arm1: AssetStore::create failed");
  audio::SoundCatalogPlayer directPlayer(
      catalog, std::get<mnm::assets::AssetStore>(std::move(storeRes)),
      48000u, 8u * 1024u * 1024u);

  std::vector<scene::SceneIdentity> staleHandles;
  scene::NativeStatusOverlayState statusOverlay{};
  std::vector<std::int16_t> mixedPcm;
  unsigned maxGenSeen = 0u;
  unsigned totalCastsAccepted = 0u;
  unsigned totalPcmBuffersMixed = 0u;
  unsigned totalFramesRendered = 0u;
  unsigned coldReopens = 0u;

  const std::array<render::WeatherKind, 7> weathers{
      render::WeatherKind::none,   render::WeatherKind::rain,
      render::WeatherKind::heavyStorm, render::WeatherKind::snow,
      render::WeatherKind::mist,   render::WeatherKind::embers,
      render::WeatherKind::fireflies,
  };

  auto prevAudioSnap = shell::captureBattleAudioSnapshot(
      sc.committed(), sc.battle(), &sc.minimapVisibility());

  constexpr unsigned kTicks = 75u;
  for (unsigned t = 0; t < kTicks; ++t) {
    const auto status = sc.battle();
    if (!status || status->result != scene::BattleResult::playing)
      break;

    // Keep Wizard 0 alive & flush with mana so all 75 spells fire through the renderer.
    if (t % 5u == 0u) {
      sc.mutateSandboxState([](cs::Continuation &c) {
        if (!c.world.creatures.empty()) {
          auto &w0 = c.world.creatures[0].ai;
          if (w0.active && w0.health > 0 && w0.health < w0.maximumHealth / 2u)
            w0.health = w0.maximumHealth;
        }
        if (c.native.wizards && !c.native.wizards->admission.resource.empty() &&
            !c.native.wizards->controllers.empty()) {
          c.native.wizards->controllers[0].maximumMana =
              std::max(c.native.wizards->controllers[0].maximumMana, 3000u * 256u);
          c.native.wizards->admission.resource[0] =
              c.native.wizards->controllers[0].maximumMana;
        }
      }, false);
    }

    // Fire spell #t from all 75 spells through EncounterScene public APIs.
    const unsigned sid = spells[t % spells.size()];
    const auto &cBefore = sc.committed();
    std::vector<scene::SceneIdentity> liveActors;
    for (unsigned s = 0; s < cBefore.world.creatures.size(); ++s) {
      const auto &cr = cBefore.world.creatures[s].ai;
      const unsigned gen = s < cBefore.generations.size() ? cBefore.generations[s] : 0u;
      if (gen > maxGenSeen)
        maxGenSeen = gen;
      if (cr.active && cr.health > 0) {
        liveActors.push_back(identityForSlot(cBefore, s));
      } else if (gen > 0u && staleHandles.size() < 24u) {
        staleHandles.push_back(identityForSlot(cBefore, s));
      }
    }

    const auto cat = cs::classifyWizardSpell(sid);
    try {
      if (cat == cs::NativeSpellCategory::summon || cat == cs::NativeSpellCategory::specialSummon) {
        sc.cast(status->wizard, sid);
      } else if (cat == cs::NativeSpellCategory::terrain ||
                 cat == cs::NativeSpellCategory::areaHazard ||
                 cat == cs::NativeSpellCategory::bombardment ||
                 cat == cs::NativeSpellCategory::totem ||
                 cat == cs::NativeSpellCategory::relocate) {
        const auto p0 = sc.committed().world.creatures[0].ai.position;
        const auto d = sc.committed().world.dimensions;
        const game::Point aim{
            std::clamp(p0.x + rng.signedRange(-5, 5), 1, std::max(1, d.x - 2)),
            std::clamp(p0.y + rng.signedRange(-5, 5), 1, std::max(1, d.y - 2)),
            p0.z,
        };
        if (t % 2u == 0u)
          sc.castAtCell(status->wizard, sid, aim);
        else
          sc.castAtGround(status->wizard, sid, rng.signedRange(200, 920), rng.signedRange(120, 520));
      } else if (!liveActors.empty()) {
        const auto target = liveActors[rng.range(unsigned(liveActors.size()))];
        sc.cast(status->wizard, sid, target);
      } else {
        sc.cast(status->wizard, sid);
      }
      ++totalCastsAccepted;
    } catch (const std::exception &) {
      // Rejected casts (insufficient mana, invalid target, cooldown) must leave scene intact.
    }

    // Activate timed artifacts in early ticks.
    if (t < artifacts.size())
      (void)sc.activateInventoryArtifact(status->wizard, t);

    // Spawn a dynamic world object & door periodically to stress sprite/overlay queues.
    if (t == 6u || t == 22u || t == 48u) {
      const auto p0 = sc.committed().world.creatures[0].ai.position;
      cs::NativeWorldObject obj;
      obj.objectType = (t == 6u) ? 5u : (t == 22u ? 12u : 15u);
      obj.category = (t == 6u) ? cs::NativeWorldObjectKind::food
                               : (t == 22u ? cs::NativeWorldObjectKind::chest
                                           : cs::NativeWorldObjectKind::manaArtifact);
      obj.position = {std::max(1, p0.x + 2), std::max(1, p0.y + 1), p0.z};
      obj.health = 20u;
      obj.maximumHealth = 20u;
      (void)sc.spawnWorldObject(obj);
    }
    if (t == 12u) {
      // Negative control: spawnDoor must refuse cleanly in non-mission skirmish scenes.
      const auto p0 = sc.committed().world.creatures[0].ai.position;
      game::DoorInstance door;
      door.id = 7001u;
      door.doorTypeId = 0u;
      door.state = game::DoorState::closed;
      door.minCorner = {std::max(1, p0.x - 2), std::max(1, p0.y + 2), p0.z};
      door.maxCorner = door.minCorner;
      bool refusedDoor = false;
      try {
        (void)sc.spawnDoor(door);
      } catch (const std::exception &) {
        refusedDoor = true;
      }
      require(refusedDoor, "Arm1: spawnDoor should refuse outside campaign mission");
    }

    // Issue movement/group/hover commands (re-read sc.committed() after cast/mutations).
    if (!liveActors.empty() && (t % 4u == 0u)) {
      const auto &cNow = sc.committed();
      std::vector<scene::SceneIdentity> grp;
      for (const auto &id : liveActors) {
        if (id.slot < cNow.world.creatures.size() &&
            cNow.world.creatures[id.slot].ai.owner == 0) {
          grp.push_back(id);
          if (grp.size() >= 4u)
            break;
        }
      }
      if (!grp.empty()) {
        (void)sc.requestGroup(grp, rng.signedRange(150, 950), rng.signedRange(100, 540),
                              (t % 8u == 0u) ? enc::Formation::line : enc::Formation::column,
                              enc::Directive::automatic, (t % 3u == 0u));
        if (t % 12u == 0u)
          (void)sc.stopGroup(grp);
      }
    }

    // Rotate camera, pan, toggle FOW / VFX / ambient / roof cut / weather presets.
    if (t % 4u == 0u)
      sc.rotateCamera((t % 8u) == 0u, false);
    if (t % 5u == 0u)
      sc.pan(rng.signedRange(-40, 40), rng.signedRange(-30, 30), false);
    if (t % 9u == 0u)
      sc.setInWorldFogOfWar((t / 9u) % 2u == 0u);
    if (t % 11u == 0u)
      sc.setInWorldSpellVfx((t / 11u) % 2u == 0u);
    if (t % 13u == 0u)
      sc.setInWorldAmbientEnvironment((t / 13u) % 2u == 0u);
    if (t % 15u == 0u)
      sc.setManualRoofRemoval((t / 15u) % 2u == 1u);
    if (t % 10u == 0u) {
      render::WeatherConfig wc;
      wc.kind = weathers[(t / 10u) % weathers.size()];
      wc.intensity = 0.8f;
      sc.setWeatherOverride(wc);
    } else if (t % 10u == 7u) {
      sc.setWeatherOverride(std::nullopt);
    }

    // Exercise decoupled stepSimulationOnly() + renderInterpolated(alpha) AND step().
    if (t % 2u == 0u) {
      sc.stepSimulationOnly();
      sc.renderInterpolated(0.5);
      totalFramesRendered += 1u;
    } else {
      sc.step();
      ++totalFramesRendered;
    }

    QImage frame = sc.present();
    require(!frame.isNull() && frame.width() == 1120 && frame.height() == 640,
            "Arm1: invalid frame dimensions at tick " + std::to_string(t));
    require(nonBlackFraction(frame) > 0.05,
            "Arm1: rendered frame blank at tick " + std::to_string(t));

    // HUD + overlay painting + picking + hover hints.
    exercisePickingAndHud(sc, rng, t, statusOverlay, staleHandles, frame);

    // Feed production PureNativeBattleAudio + direct SoundCatalogPlayer + offline PCM mix.
    const auto &cAfter = sc.committed();
    const auto p0 = cAfter.world.creatures[0].ai.position;
    const auto camView = std::uint8_t(sc.pe32IsoCamera().rotation & 3u);
    const audio::SpatialListener2D listener{
        float(p0.x), float(p0.y), camView, true, (t % 2u == 0u)};
    battleAudio.setListener(listener);
    battleAudio.advanceClockForTests(50u);
    const auto curAudioSnap = shell::captureBattleAudioSnapshot(
        cAfter, sc.battle(), &sc.minimapVisibility());
    battleAudio.observeTransition(prevAudioSnap, curAudioSnap);
    battleAudio.updateTerrainAmbient(shell::sampleTerrainAmbient(sc));
    battleAudio.setCountdownAlarmActive((t % 17u) == 0u);
    prevAudioSnap = curAudioSnap;

    // Direct SoundCatalogPlayer + offline stereo PCM synthesis.
    directPlayer.setListener(listener);
    const std::uint64_t nowMs = std::uint64_t(t) * 100u + 100u;
    const audio::SpatialEmitter2D emitter{
        float(p0.x + rng.signedRange(-12, 12)),
        float(p0.y + rng.signedRange(-12, 12)),
        (t % 7u == 0u),
        -300,
        static_cast<std::int8_t>(rng.signedRange(-127, 127)),
    };
    (void)directPlayer.playPe32SpellCast(sid, emitter, (t % 3u == 0u), nowMs, 0u);
    (void)directPlayer.playSpeciesAt(1u + (t % 23u), audio::SpeciesSoundAction::meleeAttack,
                                     emitter, nowMs, false, 0u);
    (void)directPlayer.playObjectAt(t % audio::kWorldObjectCount, audio::ObjectSoundAction::activate,
                                    emitter, nowMs, 0u);
    const auto mixErr = directPlayer.mixStereo(2400u, mixedPcm);
    require(mixErr == audio::Error::ok && mixedPcm.size() == 4800u,
            "Arm1: SoundCatalogPlayer::mixStereo failed at tick " + std::to_string(t));
    ++totalPcmBuffersMixed;

    // Mid-chaos replay snapshot in-place restore + cold save & EncounterScene::open().
    if (t == 35u) {
      const auto replayBytes = sc.encodeReplaySnapshot();
      require(!replayBytes.empty(), "Arm1: encodeReplaySnapshot returned empty bytes");
      require(sc.restoreReplaySnapshotInPlace(replayBytes),
              "Arm1: restoreReplaySnapshotInPlace failed");
      const auto postRestore = sc.present();
      require(nonBlackFraction(postRestore) > 0.05, "Arm1: blank frame after in-place restore");

      const auto tmpSave =
          fs::temp_directory_path() /
          ("mnm_scene_audio_arm1_" + std::to_string(seed) + ".mnw");
      const auto saved = sc.save(tmpSave);
      require(saved.durable, "Arm1: save() failed");
      auto reopened = scene::EncounterScene::open(install, tmpSave);
      fs::remove(tmpSave);
      reopened.step();
      QImage reImg = reopened.present();
      require(nonBlackFraction(reImg) > 0.05, "Arm1: blank frame after cold reopen");
      exercisePickingAndHud(reopened, rng, t + 1000u, statusOverlay, staleHandles, reImg);
      ++coldReopens;
    }
  }

  const auto battleAudioPlayed = battleAudio.playedCount();
  battleAudio.stop();
  require(totalCastsAccepted >= 20u,
          "Arm1: expected >= 20 spells accepted through EncounterScene, got " +
              std::to_string(totalCastsAccepted));
  require(battleAudioPlayed >= 5u,
          "Arm1: expected PureNativeBattleAudio to play >= 5 live transition cues, got " +
              std::to_string(battleAudioPlayed));
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now() - t0)
                      .count();
  std::cout << "[PASS] Arm1_All75Spells_All23Species_SceneRenderAudio seed=" << seed
            << " casts=" << totalCastsAccepted << " frames=" << totalFramesRendered
            << " pcmBufs=" << totalPcmBuffersMixed
            << " audioPlayed=" << battleAudioPlayed
            << " directPlayed=" << directPlayer.playedCount()
            << " maxGen=" << maxGenSeen << " coldReopens=" << coldReopens
            << " ms=" << ms << '\n';
}

void arm2TerrainEditFireCollapseBuryFowCacheChurn(const fs::path &install, std::uint32_t seed) {
  const auto t0 = std::chrono::steady_clock::now();
  SplitMix32 rng(seed ^ 0x22222222u);

  const std::vector<unsigned> terrainChaosSpells{
      38u, 58u, 62u, 89u, 34u, 75u, 77u, 43u, 33u, 35u, 80u, 81u, 90u, 79u, 72u, 87u, 88u};

  enc::RealmBattleRequest req;
  req.realm = "Celtic/Forest";
  req.section = "CFsec01";
  req.summonRoster = enc::allCreatureSpecies();
  req.extraSpells = allPlayableSpells();
  req.poolCapacity = 16u;
  req.startingMana = 3000u;
  req.humanPlayer = true;
  req.enableFullSpellbook = true;
  req.enableStrategicAI = true;
  req.defaultCastWindup = 0u;

  auto state = enc::newRealmBattle(install, req, seed);
  scene::EncounterScene sc(install, std::move(state));

  // Summon a tight cluster around Wizard 0 so Bury/Fire/Meteor/MagicMist hit terrain & bodies.
  sc.mutateSandboxState([](cs::Continuation &c) {
    if (c.native.wizards) {
      for (std::size_t wi = 0; wi < c.native.wizards->controllers.size() &&
                               wi < c.native.wizards->admission.resource.size(); ++wi) {
        c.native.wizards->controllers[wi].maximumMana =
            std::max(c.native.wizards->controllers[wi].maximumMana, 4000u * 256u);
        c.native.wizards->admission.resource[wi] =
            c.native.wizards->controllers[wi].maximumMana;
      }
    }
  });

  scene::NativeStatusOverlayState statusOverlay{};
  std::vector<scene::SceneIdentity> staleHandles;
  unsigned totalFrames = 0u;
  unsigned terrainEdits = 0u;

  constexpr unsigned kTicks = 50u;
  for (unsigned t = 0; t < kTicks; ++t) {
    const auto status = sc.battle();
    if (!status)
      break;
    if (status->result != scene::BattleResult::playing) {
      // Exercise post-outcome death/firework/portal visual-only ticker!
      for (int d = 0; d < 6; ++d) {
        sc.stepDeathEffectsOnly();
        const QImage postImg = sc.present();
        require(!postImg.isNull(), "Arm2: null frame during stepDeathEffectsOnly");
      }
      break;
    }

    if (t % 5u == 0u) {
      sc.mutateSandboxState([](cs::Continuation &c) {
        if (c.native.wizards && !c.native.wizards->admission.resource.empty() &&
            !c.native.wizards->controllers.empty()) {
          c.native.wizards->controllers[0].maximumMana =
              std::max(c.native.wizards->controllers[0].maximumMana, 4000u * 256u);
          c.native.wizards->admission.resource[0] =
              c.native.wizards->controllers[0].maximumMana;
        }
      }, false);
    }
    try {
      if (t < 8u) {
        sc.cast(status->wizard, 1u + (t * 3u) % 23u);
      } else {
        const unsigned sid = terrainChaosSpells[t % terrainChaosSpells.size()];
        const auto &c = sc.committed();
        const auto p0 = c.world.creatures[0].ai.position;
        const auto d = c.world.dimensions;
        const game::Point aim{
            std::clamp(p0.x + rng.signedRange(-4, 4), 1, std::max(1, d.x - 2)),
            std::clamp(p0.y + rng.signedRange(-4, 4), 1, std::max(1, d.y - 2)),
            p0.z,
        };
        sc.castAtCell(status->wizard, sid, aim);
      }
    } catch (const std::exception &) {
      // Rejected casts (e.g. out-of-range/mana) must leave scene intact.
    }

    // Churn every cache key: FOW on/off, roof cut, camera rotation, pan, centerCameraOnCell.
    sc.setInWorldFogOfWar((t % 2u) == 0u);
    sc.setManualRoofRemoval((t % 3u) == 0u);
    sc.rotateCamera((t % 2u) == 0u, false);
    if (t % 3u == 0u) {
      const auto p0 = sc.committed().world.creatures[0].ai.position;
      sc.centerCameraOnCell({p0.x + rng.signedRange(-3, 3), p0.y + rng.signedRange(-3, 3), p0.z}, false);
    } else {
      sc.pan(rng.signedRange(-60, 60), rng.signedRange(-40, 40), false);
    }

    sc.stepSimulationOnly();
    sc.renderInterpolated(0.5);
    totalFrames += 1u;

    QImage frame = sc.present();
    require(!frame.isNull() && frame.width() == 1120 && frame.height() == 640,
            "Arm2: invalid frame at tick " + std::to_string(t));
    require(nonBlackFraction(frame) > 0.05,
            "Arm2: blank frame during terrain/FOW cache churn at tick " + std::to_string(t));
    exercisePickingAndHud(sc, rng, t, statusOverlay, staleHandles, frame);

    if (const auto st = sc.battle())
      terrainEdits = st->terrainEdits;

    if (t == 25u) {
      const auto tmpSave =
          fs::temp_directory_path() /
          ("mnm_scene_audio_arm2_" + std::to_string(seed) + ".mnw");
      const auto saved = sc.save(tmpSave);
      require(saved.durable, "Arm2: cold save failed");
      auto reopened = scene::EncounterScene::open(install, tmpSave);
      fs::remove(tmpSave);
      reopened.setInWorldFogOfWar(true);
      for (int k = 0; k < 5; ++k) {
        reopened.step();
        reopened.rotateCamera(true);
        const QImage reImg = reopened.present();
        require(nonBlackFraction(reImg) > 0.05, "Arm2: blank frame after cold reopen");
      }
    }
  }

  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now() - t0)
                      .count();
  std::cout << "[PASS] Arm2_TerrainEdit_FireCollapse_Bury_FowCacheChurn seed=" << seed
            << " frames=" << totalFrames << " terrainEdits=" << terrainEdits
            << " cacheHits(post=" << sc.postDrawCacheHits()
            << ",water=" << sc.waterDrawCacheHits() << ")"
            << " ms=" << ms << '\n';
}

void arm3CampaignMissionDoorsTrapsHermesSceneRender(const fs::path &install, std::uint32_t seed) {
  const auto t0 = std::chrono::steady_clock::now();
  SplitMix32 rng(seed ^ 0x33333333u);

  struct MissionCase {
    const char *realm;
    std::int32_t regionId;
  };
  const std::array<MissionCase, 2> missions{{{"Celtic", 1}, {"Medieval", 15}}};

  unsigned totalFrames = 0u;
  unsigned totalDialogues = 0u;
  unsigned totalDoorsInteracted = 0u;

  for (const auto &mc : missions) {
    enc::InstalledMissionLoadOptions opts;
    opts.realm = mc.realm;
    opts.regionId = mc.regionId;
    opts.difficulty = 1;
    opts.seed = seed + unsigned(mc.regionId);
    opts.regionSeed = seed + unsigned(mc.regionId);
    opts.autoCompleteDialogue = false;
    opts.startEnemyWizardDormant = false;
    opts.stitchFullRegion = true;
    opts.loadCampaignWizardProfiles = true;
    opts.poolCapacity = 24u;
    opts.startingMana = 400u;

    auto sc = scene::EncounterScene::createMission(install, opts);
    require(sc.isCampaignMission(), "Arm3: EncounterScene not in campaign mission mode");

    shell::PureNativeBattleAudio battleAudio;
    require(battleAudio.start(install, true), "Arm3: PureNativeBattleAudio failed to start");

    // Exercise Hermes opening dialogue + visual-only stepper.
    sc.showOpeningHermesDialogue();
    for (int h = 0; h < 6; ++h) {
      sc.stepDialogueVisualsOnly();
      const QImage img = sc.present();
      require(nonBlackFraction(img) > 0.05, "Arm3: blank frame during Hermes dialogue");
      ++totalFrames;
    }
    sc.clearDialogueFocus(true);

    // Spawn an extra door near player to guarantee door interaction & picking coverage.
    if (const auto st0 = sc.battle()) {
      const auto p0 = sc.committed().world.creatures[0].ai.position;
      game::DoorInstance door;
      door.id = 8800u + unsigned(mc.regionId);
      door.doorTypeId = 1u;
      door.state = game::DoorState::closed;
      door.minCorner = {std::max(1, p0.x + 2), std::max(1, p0.y), p0.z};
      door.maxCorner = door.minCorner;
      const auto did = sc.spawnDoor(door);
      if (sc.interactDoor(did, st0->wizard))
        ++totalDoorsInteracted;
      if (sc.interactDoor(did, st0->wizard))
        ++totalDoorsInteracted;
    }

    scene::NativeStatusOverlayState statusOverlay{};
    std::vector<scene::SceneIdentity> staleHandles;
    auto prevSnap = shell::captureBattleAudioSnapshot(
        sc.committed(), sc.battle(), &sc.minimapVisibility());

    constexpr unsigned kTicks = 30u;
    for (unsigned t = 0; t < kTicks; ++t) {
      if (const auto ms = sc.missionStatus(); ms && ms->pausedForDialogue && ms->pendingDialogue) {
        sc.applyDialogueFocus(*ms->pendingDialogue);
        sc.stepDialogueVisualsOnly();
        if (sc.acknowledgeMissionDialogueAndChain(ms->pendingDialogue->eventId, false))
          ++totalDialogues;
        sc.clearDialogueFocus(true);
      }

      const auto p0 = sc.committed().world.creatures[0].ai.position;
      sc.setHoveredGroundTarget(game::Point{p0.x + int(t % 3u), p0.y + int((t + 1u) % 3u), p0.z});
      if (t % 5u == 0u)
        sc.rotateCamera(true);
      if (t % 7u == 0u)
        sc.setHoveredGroundTarget(std::nullopt);

      sc.step();
      ++totalFrames;
      QImage img = sc.present();
      require(nonBlackFraction(img) > 0.05,
              std::string("Arm3: blank mission frame in ") + mc.realm + " R" +
                  std::to_string(mc.regionId) + " at tick " + std::to_string(t));
      exercisePickingAndHud(sc, rng, t, statusOverlay, staleHandles, img);

      battleAudio.setListener({float(p0.x), float(p0.y),
                               std::uint8_t(sc.pe32IsoCamera().rotation & 3u), true, true});
      battleAudio.advanceClockForTests(50u);
      const auto curSnap = shell::captureBattleAudioSnapshot(
          sc.committed(), sc.battle(), &sc.minimapVisibility());
      battleAudio.observeTransition(prevSnap, curSnap);
      battleAudio.updateTerrainAmbient(shell::sampleTerrainAmbient(sc));
      prevSnap = curSnap;

      // Interact with any existing mission doors.
      if (t == 10u) {
        if (const auto ms = sc.missionStatus(); ms && sc.battle()) {
          for (const auto &d : ms->doors) {
            if (sc.interactDoor(d.id, sc.battle()->wizard))
              ++totalDoorsInteracted;
          }
        }
      }

      // Cold save & reopen mission checkpoint mid-run.
      if (t == 15u) {
        const auto tmpCkpt =
            fs::temp_directory_path() /
            ("mnm_scene_audio_arm3_" + std::string(mc.realm) + "_r" +
             std::to_string(mc.regionId) + "_" + std::to_string(seed) + ".mnm");
        const auto saved = sc.saveMissionCheckpoint(tmpCkpt);
        require(saved.durable, "Arm3: saveMissionCheckpoint failed");
        auto reopened = scene::EncounterScene::openMission(install, opts, tmpCkpt);
        fs::remove(tmpCkpt);
        require(reopened.isCampaignMission() && reopened.missionStatus().has_value(),
                "Arm3: reopened mission missing missionStatus");
        for (int k = 0; k < 4; ++k) {
          if (const auto rms = reopened.missionStatus();
              rms && rms->pausedForDialogue && rms->pendingDialogue) {
            (void)reopened.acknowledgeMissionDialogue(rms->pendingDialogue->eventId);
          }
          reopened.step();
          const QImage rImg = reopened.present();
          require(nonBlackFraction(rImg) > 0.05, "Arm3: blank frame after mission cold reopen");
        }
      }
    }
    battleAudio.stop();
  }

  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now() - t0)
                      .count();
  std::cout << "[PASS] Arm3_CampaignMission_DoorsTrapsHermes_SceneRender seed=" << seed
            << " frames=" << totalFrames << " dialogues=" << totalDialogues
            << " doorsInteracted=" << totalDoorsInteracted << " ms=" << ms << '\n';
}

void arm4AdversarialCameraAudioMixerSpatialEdgeFuzz(const fs::path &install, std::uint32_t seed) {
  const auto t0 = std::chrono::steady_clock::now();
  SplitMix32 rng(seed ^ 0x44444444u);

  // 4A. Adversarial camera, floating numbers, select tolerance, extreme overlay rects.
  {
    enc::RealmBattleRequest req;
    req.realm = "Medieval/Camelot";
    req.section = "MCsec00";
    req.summonRoster = {1u, 5u, 7u, 18u, 21u};
    req.poolCapacity = 12u;
    req.startingMana = 500u;
    req.humanPlayer = true;
    auto state = enc::newRealmBattle(install, req, seed);
    scene::EncounterScene sc(install, std::move(state));

    const auto d = sc.committed().world.dimensions;
    const std::array<int, 5> tolerances{0, 1, 24, 250, 10000};
    for (int tol : tolerances) {
      sc.setPe32SelectTolerance(tol);
      (void)sc.pickActorPe32(560, 320);
      (void)sc.pickActorPe32(-100, -100);
      (void)sc.pickActorPe32(50000, 50000);
    }
    sc.setPe32SelectTolerance(16);

    // Extreme floating number values including INT_MIN / INT_MAX / 0.
    sc.spawnFloatingNumber({0, 0, 0}, 0);
    sc.spawnFloatingNumber({d.x / 2, d.y / 2, 1}, -999999);
    sc.spawnFloatingNumber({d.x / 2, d.y / 2, 1}, 999999);
    sc.spawnFloatingNumber({d.x - 1, d.y - 1, 0}, std::numeric_limits<int>::max());
    sc.spawnFloatingNumber({-5, -5, -5}, std::numeric_limits<int>::min());

    // Extreme camera pan & wrap tests across all 4 views.
    for (int v = 0; v < 4; ++v) {
      sc.rotateCamera(true);
      sc.pan(5000, -5000);
      sc.pan(-10000, 10000);
      sc.centerCameraOnCell({-50, -50, 0});
      sc.centerCameraOnCell({d.x + 50, d.y + 50, d.z + 5});
      sc.centerCameraOnCell({d.x / 2, d.y / 2, 1});
      sc.step();
      QImage img = sc.present();
      require(!img.isNull(), "Arm4A: null image after extreme camera pan");

      // Paint overlays into tiny, giant, negative-origin, and zero-area rects.
      const std::array<QRectF, 6> rects{{
          QRectF(0.0, 0.0, 1.0, 1.0),
          QRectF(0.0, 0.0, 64.0, 64.0),
          QRectF(0.0, 0.0, 2560.0, 320.0),
          QRectF(-50.0, -50.0, 120.0, 120.0),
          QRectF(0.0, 0.0, 0.0, 0.0),
          QRectF(),
      }};
      std::vector<scene::SceneIdentity> bogus{
          {game::Family::creature, 0u, 0u},
          {game::Family::creature, 999u, 42u},
          {game::Family::missileEffect, 0u, 99u},
      };
      scene::NativeStatusOverlayState st{};
      for (const auto &r : rects) {
        QImage scratch(128, 128, QImage::Format_ARGB32_Premultiplied);
        scratch.fill(Qt::black);
        QPainter p(&scratch);
        scene::paintEncounterOverlays(p, sc, bogus, enc::BattleMode::roster, r, true, &st);
      }
    }
  }

  // 4B. Adversarial spatial math fuzz (NaN, +/-Inf, FLT_MAX, orientations 0..255, FOW -128..127).
  const auto catalog = audio::SoundCatalog::load(install);
  const float qnan = std::numeric_limits<float>::quiet_NaN();
  const float inf = std::numeric_limits<float>::infinity();
  const float fmax = std::numeric_limits<float>::max();
  const std::array<float, 10> nastyFloats{0.0f, -0.0f, 1.0f, -1.0f, 1e-6f, 50.0f, -5000.0f, qnan, inf, -fmax};

  unsigned spatialChecks = 0u;
  for (unsigned i = 0; i < 600u; ++i) {
    audio::SoundTuning tuning = catalog.tuning();
    if (i % 13u == 0u)
      tuning.maxSoundDistance = 0u;
    if (i % 17u == 0u)
      tuning.maxPanDistance = 0u;
    if (i % 19u == 0u)
      tuning.soundsInDarkness = rng.signedRange(-10000, 1000);

    audio::SpatialListener2D L;
    L.x = (i % 5u == 0u) ? nastyFloats[rng.range(unsigned(nastyFloats.size()))]
                         : float(rng.signedRange(-200, 200));
    L.y = (i % 7u == 0u) ? nastyFloats[rng.range(unsigned(nastyFloats.size()))]
                         : float(rng.signedRange(-200, 200));
    L.orientation = static_cast<std::uint8_t>(rng.next() & 0xffu);
    L.isometric = (i % 2u == 0u);
    L.pe32SpatialModel = (i % 3u == 0u);

    audio::SpatialEmitter2D E;
    E.x = (i % 6u == 0u) ? nastyFloats[rng.range(unsigned(nastyFloats.size()))]
                         : float(rng.signedRange(-200, 200));
    E.y = (i % 8u == 0u) ? nastyFloats[rng.range(unsigned(nastyFloats.size()))]
                         : float(rng.signedRange(-200, 200));
    E.inDarkness = (i % 4u == 0u);
    E.baseAttenuation = rng.signedRange(-20000, 5000);
    if (i % 3u != 0u)
      E.fowVisibility = static_cast<std::int8_t>(rng.signedRange(-128, 127));

    const auto r1 = audio::computePe32SpatialMix(tuning, L, E);
    require(r1.volumeAttenuation >= -10000 && r1.volumeAttenuation <= 0,
            "Arm4B: PE32 volumeAttenuation out of [-10000, 0]");
    require(r1.pan >= -3333 && r1.pan <= 3333,
            "Arm4B: PE32 pan out of [-3333, 3333]");
    if (r1.audible)
      require(std::isfinite(r1.distance) && r1.distance >= 0.0f,
              "Arm4B: audible PE32 mix with non-finite/negative distance");

    const auto r2 = audio::computeSpatialMix(tuning, L, E);
    require(r2.volumeAttenuation >= -10000 && r2.volumeAttenuation <= 0,
            "Arm4B: spatial volumeAttenuation out of [-10000, 0]");
    require(r2.pan >= -10000 && r2.pan <= 10000,
            "Arm4B: spatial pan out of [-10000, 10000]");
    if (r2.audible)
      require(std::isfinite(r2.distance) && r2.distance >= 0.0f,
              "Arm4B: audible spatial mix with non-finite/negative distance");
    ++spatialChecks;
  }

  // 4C. Exhaustive SoundCatalogPlayer + loop eviction + channel mute/volume + PCM mix fuzz.
  auto storeRes4 = mnm::assets::AssetStore::create(install);
  require(std::holds_alternative<mnm::assets::AssetStore>(storeRes4),
          "Arm4C: AssetStore::create failed");
  audio::SoundCatalogPlayer player(
      catalog, std::get<mnm::assets::AssetStore>(std::move(storeRes4)),
      48000u, 16u * 1024u * 1024u);
  const auto audit = catalog.auditCoverage();
  require(audit.playableIniEntries >= 100u && audit.playerSpellsCovered >= 60u,
          "Arm4C: installed SoundCatalog audit unexpectedly sparse");

  std::uint64_t nowMs = 1000u;
  // Sweep every spell x every phase.
  const std::array<audio::SpellSoundPhase, 6> phases{
      audio::SpellSoundPhase::cast,      audio::SpellSoundPhase::impact,
      audio::SpellSoundPhase::loop,      audio::SpellSoundPhase::expire,
      audio::SpellSoundPhase::interrupt, audio::SpellSoundPhase::pe32Cast,
  };
  for (unsigned sid = 0; sid <= 104u; ++sid) {
    for (auto ph : phases)
      (void)player.playSpell(sid, ph, nowMs, -400, rng.signedRange(-3000, 3000), 0u);
    nowMs += 10u;
  }

  // Sweep every species x every action + footfall surfaces + special orders + wizard stages.
  const std::array<audio::SpeciesSoundAction, 8> actions{
      audio::SpeciesSoundAction::meleeAttack, audio::SpeciesSoundAction::rangedAttack,
      audio::SpeciesSoundAction::death,       audio::SpeciesSoundAction::flinch,
      audio::SpeciesSoundAction::summonAck,   audio::SpeciesSoundAction::idle,
      audio::SpeciesSoundAction::movement,    audio::SpeciesSoundAction::eat,
  };
  const std::array<audio::FootfallSurface, 6> surfaces{
      audio::FootfallSurface::grass,  audio::FootfallSurface::hard,
      audio::FootfallSurface::wood,   audio::FootfallSurface::marshy,
      audio::FootfallSurface::wet,    audio::FootfallSurface::undergrowth,
  };
  for (unsigned sp = 0; sp <= 27u; ++sp) {
    for (auto act : actions)
      (void)player.playSpecies(sp, act, nowMs, -500, 0, (sp % 2u == 1u), 0u);
    for (auto surf : surfaces)
      (void)player.playSpeciesMovement(sp, surf, nowMs, -600, 0, 0u);
    (void)player.playSpecialOrder(sp, 0, 0, nowMs, -450, 0, 0u);
    (void)audio::pe32SpeciesTauntSoundIds(sp);
    nowMs += 10u;
  }
  for (unsigned st = 0; st < 5u; ++st) {
    for (auto act : actions)
      (void)player.playWizard(static_cast<audio::WizardVoiceStage>(st), act, nowMs, -450, 0, 0u);
  }
  for (unsigned oid = 0; oid <= audio::kWorldObjectCount + 2u; ++oid) {
    (void)player.playObject(oid, audio::ObjectSoundAction::pickup, nowMs, -400, 0, 0u);
    (void)player.playObject(oid, audio::ObjectSoundAction::activate, nowMs, -400, 0, 0u);
  }
  for (std::size_t scIdx = 0; scIdx < audio::kSystemSoundCueCount; ++scIdx) {
    (void)player.playSystem(static_cast<audio::SystemSoundCue>(scIdx), nowMs, -400, 0, 0u);
  }
  // Adversarial sound IDs (including RBF-04 1024, RBF-13 1016, negative, INT_MIN, INT_MAX).
  const std::array<std::int32_t, 8> badIds{
      -1, 0, 1016, 1024, 9999, 65535, std::numeric_limits<std::int32_t>::min(),
      std::numeric_limits<std::int32_t>::max()};
  for (auto bid : badIds) {
    (void)player.playSoundId(bid, nowMs, -400, 0, 0u);
    (void)player.playPe32SoundId(bid, nowMs, -400, 0, 0u);
  }

  // Loop storm: start 36 loops (> MaxSimultaneousSounds=12) to force eviction/suspension churn!
  std::vector<audio::SoundCatalogPlayer::LoopHandle> loops;
  const std::array<unsigned, 6> loopSpells{33u, 58u, 65u, 69u, 75u, 77u};
  for (unsigned k = 0; k < 36u; ++k) {
    audio::SpatialEmitter2D em{float(int(k % 6u) * 8 - 20), float(int(k / 6u) * 8 - 20), false, -300};
    auto h = player.startSpellLoop(loopSpells[k % loopSpells.size()], em);
    if (h != 0u)
      loops.push_back(h);
  }
  require(!loops.empty(), "Arm4C: expected active spell loops");

  std::vector<std::int16_t> pcm;
  const std::array<std::size_t, 6> frameCounts{0u, 1u, 17u, 256u, 1024u, 4096u};
  for (unsigned step = 0; step < 18u; ++step) {
    // Move listener across valid & NaN coordinates, toggle channel mutes & volumes.
    if (step == 6u) {
      player.setListener({qnan, inf, 0u, true, true});
    } else {
      player.setListener({float(rng.signedRange(-80, 80)), float(rng.signedRange(-80, 80)),
                          static_cast<std::uint8_t>(step & 3u), true, (step % 2u == 0u)});
    }
    const auto ch = static_cast<audio::AudioChannel>(step % 4u);
    player.setChannelMuted(ch, (step % 3u == 0u));
    player.setChannelVolume(ch, (step % 2u == 0u) ? -5000 : -200);
    player.setMasterVolume((step % 5u == 0u) ? -10000 : -150);
    player.setMuted(step == 9u);

    for (auto h : loops) {
      if (rng.range(4u) == 0u) {
        (void)player.updateLoop(h, {float(rng.signedRange(-50, 50)),
                                    float(rng.signedRange(-50, 50)),
                                    (step % 4u == 0u), -300});
      }
      (void)player.isLoopActive(h);
      (void)player.loopVoiceInfo(h);
    }

    const std::size_t nFrames = frameCounts[step % frameCounts.size()];
    const auto err = player.mixStereo(nFrames, pcm);
    require(err == audio::Error::ok && pcm.size() == nFrames * 2u,
            "Arm4C: SoundCatalogPlayer::mixStereo failed for frames=" + std::to_string(nFrames));
    player.reapCompleted();
  }
  (void)player.stopLoop(999999u);
  player.stopAllLoops();
  require(player.activeLoopCount() == 0u, "Arm4C: loops remained after stopAllLoops()");
  player.stopAll();

  // 4D. Direct audio::Device edge-format & resampling stress.
  {
    audio::Device dev(4u * 1024u * 1024u, 64u, 48000u);
    audio::BufferId primary = 0u;
    require(dev.createPrimary(0x81u, primary) == audio::Error::ok, "Arm4D: createPrimary failed");
    require(dev.playPrimary(1u) == audio::Error::ok, "Arm4D: playPrimary failed");

    const std::array<std::pair<std::uint16_t, std::uint16_t>, 4> chBits{
        {{1u, 8u}, {2u, 8u}, {1u, 16u}, {2u, 16u}}};
    const std::array<std::uint32_t, 5> rates{8000u, 11025u, 22050u, 44100u, 96000u};

    std::vector<audio::BufferId> bufs;
    for (auto [ch, bits] : chBits) {
      for (auto rate : rates) {
        audio::PcmFormat fmt;
        fmt.tag = 1u;
        fmt.channels = ch;
        fmt.rate = rate;
        fmt.bits = bits;
        fmt.alignment = std::uint16_t(ch * (bits / 8u));
        fmt.bytesPerSecond = rate * fmt.alignment;
        const std::size_t bytes = std::size_t(fmt.alignment) * 513u; // odd frame count
        audio::BufferId id = 0u;
        require(dev.createStatic(0xeau, fmt, bytes, id) == audio::Error::ok,
                "Arm4D: createStatic failed");
        audio::WriteLock wl;
        require(dev.lock(id, fmt.alignment * 200u, fmt.alignment * 400u, 0u, wl) == audio::Error::ok,
                "Arm4D: wrap-around lock failed");
        for (std::size_t i = 0; i < wl.first.size; ++i)
          wl.first.data[i] = static_cast<std::uint8_t>((i * 37u) & 0xffu);
        for (std::size_t i = 0; i < wl.second.size; ++i)
          wl.second.data[i] = static_cast<std::uint8_t>((i * 53u) & 0xffu);
        require(dev.unlock(wl, wl.first.size, wl.second.size) == audio::Error::ok,
                "Arm4D: unlock failed");
        require(dev.setVolume(id, rng.signedRange(-9000, 0)) == audio::Error::ok,
                "Arm4D: setVolume failed");
        require(dev.setPan(id, rng.signedRange(-10000, 10000)) == audio::Error::ok,
                "Arm4D: setPan failed");
        require(dev.play(id, (bufs.size() % 2u == 0u) ? 1u : 0u) == audio::Error::ok,
                "Arm4D: play failed");
        bufs.push_back(id);

        if (bufs.size() < 40u) {
          audio::BufferId dup = 0u;
          require(dev.duplicate(id, dup) == audio::Error::ok, "Arm4D: duplicate failed");
          (void)dev.setFrequency(dup, (rate == 96000u) ? 100000u : 100u);
          (void)dev.setPosition(dup, fmt.alignment * 512u);
          require(dev.play(dup, 0u) == audio::Error::ok, "Arm4D: play dup failed");
          bufs.push_back(dup);
        }
      }
    }

    std::vector<std::int16_t> out;
    require(dev.mixStereo(audio::Device::maxMixFrames + 1u, out) != audio::Error::ok,
            "Arm4D: expected mixStereo > maxMixFrames to reject");
    require(dev.mixStereo(4096u, out) == audio::Error::ok && out.size() == 8192u,
            "Arm4D: mixStereo(4096) failed");
    // Release half of playing buffers mid-playback and re-mix.
    for (std::size_t i = 0; i < bufs.size(); i += 2u)
      require(dev.release(bufs[i]) == audio::Error::ok, "Arm4D: release while playing failed");
    require(dev.mixStereo(2048u, out) == audio::Error::ok && out.size() == 4096u,
            "Arm4D: mixStereo after mid-play release failed");

    // 4E. Adversarial RIFF/WAVE parser fuzzing (truncated, huge chunk lengths, bad PCM headers).
    const std::array<std::uint8_t, 44> wavHeader{{
        'R', 'I', 'F', 'F', 0x34, 0x00, 0x00, 0x00,
        'W', 'A', 'V', 'E', 'f', 'm', 't', ' ',
        0x10, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00,
        0x22, 0x56, 0x00, 0x00, 0x44, 0xac, 0x00, 0x00,
        0x02, 0x00, 0x10, 0x00, 'd', 'a', 't', 'a',
        0x10, 0x00, 0x00, 0x00,
    }};
    std::vector<std::uint8_t> baseWav(60u, 0u);
    std::copy(wavHeader.begin(), wavHeader.end(), baseWav.begin());
    for (unsigned i = 0; i < 200u; ++i) {
      std::vector<std::uint8_t> mutated = baseWav;
      const unsigned ops = 1u + rng.range(4u);
      for (unsigned o = 0; o < ops; ++o) {
        const unsigned action = rng.range(3u);
        if (action == 0u && !mutated.empty()) {
          mutated.resize(rng.range(unsigned(mutated.size() + 1u)));
        } else if (action == 1u && !mutated.empty()) {
          mutated[rng.range(unsigned(mutated.size()))] = static_cast<std::uint8_t>(rng.next() & 0xffu);
        } else if (mutated.size() < 256u) {
          mutated.push_back(static_cast<std::uint8_t>(rng.next() & 0xffu));
        }
      }
      try {
        const auto w = audio::readWave(mutated);
        require(audio::validPcm(w.format) && !w.samples.empty() &&
                    (w.samples.size() % w.format.alignment) == 0u,
                "Arm4E: readWave returned invalid Wave");
      } catch (const std::runtime_error &) {
        // Expected rejection on malformed WAV bytes.
      }
    }
  }

  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now() - t0)
                      .count();
  std::cout << "[PASS] Arm4_AdversarialCamera_AudioMixer_SpatialEdgeFuzz seed=" << seed
            << " spatialChecks=" << spatialChecks
            << " cachedWaves=" << player.cachedBufferCount()
            << " played=" << player.playedCount()
            << " culled=" << player.culledDistanceCount()
            << " ms=" << ms << '\n';
}

} // namespace

int main(int argc, char **argv) try {
  std::cout << std::unitbuf;
  std::cerr << std::unitbuf;
  QApplication app(argc, argv);
  if (argc < 2) {
    std::cerr << "Usage: native-scene-audio-chaos-fuzz-test INSTALL_ROOT [--seed N] [--arm 1..4]\n";
    return 2;
  }
  const fs::path install(argv[1]);
  std::uint32_t seed = 2026u;
  unsigned onlyArm = 0u;
  for (int i = 2; i < argc; ++i) {
    const std::string arg(argv[i]);
    if (arg == "--seed" && i + 1 < argc)
      seed = static_cast<std::uint32_t>(std::stoul(argv[++i]));
    else if (arg == "--arm" && i + 1 < argc)
      onlyArm = static_cast<unsigned>(std::stoul(argv[++i]));
  }

  const auto tStart = std::chrono::steady_clock::now();
  if (onlyArm == 0u || onlyArm == 1u)
    arm1All75SpellsAll23SpeciesSceneRenderAudio(install, seed);
  if (onlyArm == 0u || onlyArm == 2u)
    arm2TerrainEditFireCollapseBuryFowCacheChurn(install, seed);
  if (onlyArm == 0u || onlyArm == 3u)
    arm3CampaignMissionDoorsTrapsHermesSceneRender(install, seed);
  if (onlyArm == 0u || onlyArm == 4u)
    arm4AdversarialCameraAudioMixerSpatialEdgeFuzz(install, seed);

  const auto totalMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::steady_clock::now() - tStart)
                           .count();
  std::cout << "native-scene-audio-chaos-fuzz-test: ALL ARMS PASSED (seed=" << seed
            << ", total_ms=" << totalMs << ")\n";
  return 0;
} catch (const std::exception &e) {
  std::cerr << "native-scene-audio-chaos-fuzz-test FAILED: " << e.what() << '\n';
  return 1;
}
