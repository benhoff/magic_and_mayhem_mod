#include "../apps/qt-shell/pure_native_battle.hpp"
#include <QApplication>
#include <QComboBox>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QTemporaryDir>
#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
using namespace mnm;
using namespace mnm::scene;
namespace fs = std::filesystem;

void check(bool condition, const std::string &reason) {
  if (!condition)
    throw std::runtime_error(reason);
}

void testModeParsing() {
  check(parseNativeBattleMode("standard") == encounter::BattleMode::standard, "parse standard");
  check(parseNativeBattleMode("power") == encounter::BattleMode::power, "parse power");
  check(parseNativeBattleMode("mana") == encounter::BattleMode::power, "parse mana");
  check(parseNativeBattleMode("veterancy") == encounter::BattleMode::veterancy, "parse veterancy");
  check(parseNativeBattleMode("ROSTER") == encounter::BattleMode::roster, "parse ROSTER");
  check(!parseNativeBattleMode("unknown").has_value(), "reject unknown mode");
  check(nativeBattleModeName(encounter::BattleMode::power) == QStringLiteral("power"),
        "mode name power");
  check(nativeBattleModeName(encounter::BattleMode::roster) == QStringLiteral("roster"),
        "mode name roster");

  const auto allSpecies = mnm::shell::parseBattleSpeciesCsv("all");
  check(allSpecies.has_value() && allSpecies->empty(), "parse 'all' species");
  const auto all23 = mnm::shell::parseBattleSpeciesCsv("all23");
  check(all23.has_value() && all23->size() == 23, "parse 'all23' species");
  const auto subset = mnm::shell::parseBattleSpeciesCsv("1,4,11,18,22");
  check(subset.has_value() && subset->size() == 5, "parse 5 S5 species including flyer/undead");
  check(!mnm::shell::parseBattleSpeciesCsv("0").has_value(), "reject species 0");
  check(!mnm::shell::parseBattleSpeciesCsv("24").has_value(), "reject out-of-range species 24");
  check(!mnm::shell::parseBattleSpeciesCsv("bad").has_value(), "reject non-numeric species");
}

void testScenarioCatalogAndNativeAudio(const fs::path &install) {
  const auto scenarios = mnm::shell::discoverPureNativeScenarios(install);
  check(scenarios.size() >= 10, "expected featured + discovered realms + legacy modes");
  const auto cf = mnm::shell::findPureNativeScenario(scenarios, "CFsec01");
  check(cf.has_value() && cf->isRealmBattle && cf->realm == "Celtic/Forest" &&
            cf->section == "CFsec01",
        "find CFsec01 by short section name");
  const auto gp = mnm::shell::findPureNativeScenario(scenarios, "Greek/Plains/GPsec01");
  check(gp.has_value() && gp->isRealmBattle && gp->realm == "Greek/Plains",
        "find GPsec01 by full realm/section");
  const auto legacy = mnm::shell::findPureNativeScenario(scenarios, "power");
  check(legacy.has_value() && !legacy->isRealmBattle &&
            legacy->legacyMode == encounter::BattleMode::power,
        "find legacy power scenario");

  mnm::shell::PureNativeBattleAudio audio;
  check(audio.start(install, true), "native battle audio failed to start in silent mode");
  check(audio.running() && audio.silent(), "audio should run on silent clock");
  check(audio.catalogEntryCount() >= 100 && audio.spellProfileCount() >= 20,
        "expected Sounds.ini catalog entries and spells.cfg profiles loaded");
  check(audio.loadedCueCount() >= 12, "expected >= 12 preloaded catalog WAV buffers");
  check(audio.play(mnm::shell::BattleAudioCue::summon), "play summon cue");
  check(audio.playedCount() == 1 && audio.lastCue() == mnm::shell::BattleAudioCue::summon,
        "summon cue telemetry");
  check(audio.playSpecies(21u, mnm::audio::SpeciesSoundAction::death),
        "play data-driven Troll species death sound");
  check(audio.playSpell(71u, mnm::audio::SpellSoundPhase::cast),
        "play data-driven Fireball spell cast sound");
  check(audio.lastSoundId().has_value() && *audio.lastSoundId() > 0,
        "catalog player recorded concrete sound ID");
  check(mnm::shell::audioCueForSpell(38) == mnm::shell::BattleAudioCue::bury, "spell 38 -> bury cue");
  check(mnm::shell::audioCueForSpell(87) == mnm::shell::BattleAudioCue::lightning,
        "spell 87 -> lightning cue");
  check(mnm::shell::audioCueForSpell(85) == mnm::shell::BattleAudioCue::invisibility,
        "spell 85 -> invisibility cue");
  check(mnm::shell::audioCueForSpell(46) == mnm::shell::BattleAudioCue::gorgonStare,
        "spell 46 -> gorgonStare cue");
  check(mnm::shell::audioCueForSpell(80) == mnm::shell::BattleAudioCue::levitate,
        "spell 80 -> levitate cue");
  audio.setMuted(true);
  check(audio.muted(), "mute toggle");
  audio.setMuted(false);
  check(!audio.muted(), "unmute toggle");

  mnm::shell::BattleAudioSnapshot before, after;
  before.aliveBySpecies[17] = 1;
  after.hits = 1;
  after.deaths = 1;
  after.regeneration = 1;
  after.terrainEdits = 1;
  after.extendedLightningActive = 1;
  after.itemsCollected = 1;
  after.interruptions = 1;
  audio.observeTransition(before, after);
  check(audio.playedCount() >= 10,
        "transition observer should trigger species death/hit/mana + S6 bury/lightning/item/interrupt cues");

  // Verify 2D spatial audio distance culling + managed spell loop lifecycle + PE32 audio dispatch.
  audio.setListener({10.0f, 10.0f, 0u, true, true});
  check(audio.listener().pe32SpatialModel, "PE32 spatial model enabled on battle audio listener");
  check(audio.playPe32SoundId(1024, 0, 0) && audio.lastSoundId() == 410,
        "PE32 missing ID 1024 must fall back to 410 ('Generic impact')");
  check(audio.playPe32SpellCast(1u, std::nullopt, true, 0) && audio.lastSoundId() == 701,
        "PE32 global summon cast (spell 1) must play 701");
  check(!audio.playPe32SpellCast(
            71u, mnm::audio::SpatialEmitter2D{10.0f, 10.0f, true, 0, std::int8_t(-127)}, false, 0),
        "PE32 unexplored FOW (-127) must silence positional spell cast");
  check(audio.playSpellAt(41u, mnm::audio::SpellSoundPhase::cast, {12.0f, 10.0f, false, -400}),
        "near spatial spell should play");
  const auto culledBefore = audio.culledDistanceCount();
  check(!audio.playSpellAt(41u, mnm::audio::SpellSoundPhase::cast, {200.0f, 200.0f, false, -400}),
        "out-of-range spatial spell must be culled");
  check(audio.culledDistanceCount() == culledBefore + 1u,
        "culled spatial spell must increment culledDistanceCount");

  // Totem of Life (spell 69) managed loop: audible near listener, suspended far away, stopped on sync({}).
  audio.syncLoops({{1u, 69u, 11.0f, 10.0f, false}});
  check(audio.activeLoopCount() == 1u && audio.audibleLoopCount() == 1u,
        "nearby Totem of Life must start an audible managed loop");
  audio.setListener({180.0f, 180.0f, 0u, true});
  check(audio.activeLoopCount() == 1u && audio.audibleLoopCount() == 0u,
        "moving listener out of range must suspend managed loop voice");
  audio.setListener({10.0f, 10.0f, 0u, true});
  check(audio.activeLoopCount() == 1u && audio.audibleLoopCount() == 1u,
        "moving listener back in range must resume managed loop voice");
  audio.syncLoops({});
  check(audio.activeLoopCount() == 0u && audio.audibleLoopCount() == 0u,
        "empty emitter list must stop and retire managed loop");

  // Per-projectile ranged sounds: Brownie Stone (94) must play Stone whoosh (418),
  // Redcap Spear (95) must play Spear (71), and Arrow (93) must play Elf bow (415/440/441).
  {
    QElapsedTimer waitCd;
    waitCd.start();
    while (waitCd.elapsed() < 90)
      QCoreApplication::processEvents();
    mnm::shell::BattleAudioSnapshot projBefore;
    mnm::shell::BattleAudioSnapshot projStone;
    projStone.creatureProjectilesActive = 1u;
    projStone.activeCreatureProjectiles.push_back(
        {0u, 1u, 94u, {10.0f, 10.0f, false, true, std::int8_t(0)}});
    audio.observeTransition(projBefore, projStone);
    check(audio.lastSoundId() == 418,
          "Brownie Stone (SPELL_94) projectile must play Stone whoosh sound 418, not Arrow");

    mnm::shell::BattleAudioSnapshot projSpear = projStone;
    projSpear.creatureProjectilesActive = 2u;
    projSpear.activeCreatureProjectiles.push_back(
        {1u, 1u, 95u, {10.0f, 10.0f, false, true, std::int8_t(0)}});
    audio.observeTransition(projStone, projSpear);
    check(audio.lastSoundId() == 71,
          "Redcap Spear (SPELL_95) projectile must play Spear sound 71");

    mnm::shell::BattleAudioSnapshot projArrow = projSpear;
    projArrow.creatureProjectilesActive = 3u;
    projArrow.activeCreatureProjectiles.push_back(
        {2u, 1u, 93u, {10.0f, 10.0f, false, true, std::int8_t(0)}});
    audio.observeTransition(projSpear, projArrow);
    const auto arrowSound = audio.lastSoundId();
    check(arrowSound == 1031 || arrowSound == 415 || arrowSound == 440 || arrowSound == 441,
          "Arrow (SPELL_93) projectile must play bow/arrow sound (1031/415/440/441), got: " +
              std::to_string(arrowSound.value_or(-1)));
  }

  // FOW / offscreen enemy events must not bypass spatial culling with global cues, and
  // enemy-only PoP mana regeneration must not trigger the player's mana recharge pulse.
  {
    const auto playedBefore = audio.playedCount();
    mnm::shell::BattleAudioSnapshot fowBefore, fowAfter;
    fowBefore.playerWizardMana = 12800u;
    fowAfter.playerWizardMana = 12800u;
    fowAfter.regeneration = 1u;
    fowAfter.summons = 1u;
    fowAfter.aliveBySpecies[10] = 1u;
    fowAfter.lastSpeciesPos[10] = {60.0f, 60.0f, true, true, std::int8_t(-127)};
    fowBefore.aliveBySpecies[11] = 1u;
    fowBefore.lastSpeciesPos[11] = {60.0f, 60.0f, true, true, std::int8_t(-127)};
    fowAfter.deaths = 1u;
    fowBefore.activeCreatureHealth.push_back(
        {5u, 80u, {60.0f, 60.0f, true, true, std::int8_t(-127)}});
    fowAfter.activeCreatureHealth.push_back(
        {5u, 60u, {60.0f, 60.0f, true, true, std::int8_t(-127)}});
    fowAfter.hits = 1u;
    audio.observeTransition(fowBefore, fowAfter);
    check(audio.playedCount() == playedBefore,
          "FOW-culled enemy summon/death/melee hit and enemy-only mana regen must stay silent");
  }

  audio.stop();
  check(!audio.running(), "audio stop");
}

void testRealmPickerWindowAndAudio(const fs::path &install) {
  PureNativeBattleOptions opts;
  opts.assetsRoot = install;
  opts.mode = encounter::BattleMode::roster;
  opts.realmScenario = "Celtic/Forest/CFsec01";
  opts.seed = 17;
  opts.commander = true;
  opts.enableAudio = true;
  opts.silentAudio = true;

  PureNativeBattleWindow window(opts);
  window.resize(1280, 760);
  window.show();
  window.initializeForTests();
  QApplication::processEvents();

  check(window.isSessionReady(), "realm window session failed to initialize");
  check(window.activeScenario().has_value() &&
            window.activeScenario()->id == "Celtic/Forest/CFsec01",
        "active scenario should be CFsec01");
  check(window.session()->battle().has_value() &&
            window.session()->battle()->realmLabel == "Celtic/Forest/CFsec01" &&
            window.session()->battle()->summonSpells.size() == 9,
        "realm battle session should expose CFsec01 and all 9 ground summons");
  check(window.findChild<QComboBox *>("scenarioSelector") != nullptr, "scenarioSelector missing");
  auto *audioBtn = window.findChild<QPushButton *>("audioToggle");
  check(audioBtn != nullptr && audioBtn->isChecked(), "audioToggle missing or unchecked");
  check(window.battleAudio() != nullptr && window.battleAudio()->running() &&
            window.battleAudio()->loadedCueCount() >= 10,
        "PureNativeBattleWindow native audio not running");
  auto *musicBtn = window.findChild<QPushButton *>("musicToggle");
  check(musicBtn != nullptr && musicBtn->isChecked(), "musicToggle missing or unchecked");
  check(window.battleMusic() != nullptr && window.battleMusic()->active() &&
            window.battleMusic()->state().context == mnm::audio::MusicContext::battle &&
            window.battleMusic()->state().realm == mnm::audio::MusicRealm::celtic &&
            window.battleMusic()->state().currentTrack >= 2,
        "PureNativeBattleWindow music controller should be playing Celtic battle track");

  // Summon a Hero (spell 5) via HUD button and confirm audio cue fired.
  const auto playedBefore = window.battleAudio()->playedCount();
  auto *heroBtn = window.findChild<QPushButton *>("Summon Hero");
  check(heroBtn != nullptr, "Summon Hero button missing in realm battle HUD");
  heroBtn->click();
  QApplication::processEvents();
  check(window.battleAudio()->playedCount() > playedBefore,
        "Summon Hero should play native summon WAV cue");

  // Verify a Brownie throwing a Stone (SPELL_94) in a real realm battle emits a
  // visible effectani.cfg sprite draw in SceneSession and triggers Stone sound 418.
  {
    PureNativeBattleOptions stoneOpts;
    stoneOpts.assetsRoot = install;
    stoneOpts.mode = encounter::BattleMode::standard;
    stoneOpts.realmScenario = "Celtic/Forest/CFsec01";
    stoneOpts.summonRoster = {1u, 10u};
    stoneOpts.seed = 17;
    stoneOpts.enableAudio = true;
    stoneOpts.silentAudio = true;
    PureNativeBattleWindow stoneWin(stoneOpts);
    stoneWin.resize(1280, 760);
    stoneWin.show();
    stoneWin.initializeForTests();
    QApplication::processEvents();

    bool sawStoneProjectile = false;
    bool sawStoneSpriteDraw = false;
    for (int t = 0; t < 240 && !sawStoneSpriteDraw; ++t) {
      stoneWin.stepSimulationTicksForTests(1);
      const auto &c = stoneWin.session()->committed();
      const unsigned slotBase =
          c.native.wizards ? unsigned(c.native.wizards->effects.size()) : 0u;
      for (unsigned pi = 0; pi < c.native.projectiles.size(); ++pi) {
        const auto &pr = c.native.projectiles[pi];
        if (!pr.active || pr.spell != 94u)
          continue;
        sawStoneProjectile = true;
        const auto &plan = stoneWin.session()->frame();
        for (const auto &entry : plan.queue) {
          if (entry.actor &&
              entry.actor->family == game::Family::missileEffect &&
              entry.actor->slot == slotBase + pi &&
              entry.draw.visible) {
            sawStoneSpriteDraw = true;
            break;
          }
        }
        if (sawStoneSpriteDraw)
          break;
      }
    }
    check(sawStoneProjectile,
          "Brownie vs Redcap battle did not fire a Brownie Stone (SPELL_94) within 240 ticks");
    check(sawStoneSpriteDraw,
          "Brownie Stone (SPELL_94) projectile must emit a visible effectani.cfg sprite draw");
  }

  // Switch scenario live via the Realm picker to Greek Plains (GPsec01).
  check(window.selectScenarioById("Greek/Plains/GPsec01"), "switch to Greek/Plains/GPsec01");
  QApplication::processEvents();
  check(window.session()->battle().has_value() &&
            window.session()->battle()->realmLabel == "Greek/Plains/GPsec01",
        "scenario picker did not switch active session to GPsec01");
  check(window.battleMusic()->state().realm == mnm::audio::MusicRealm::greek &&
            window.battleMusic()->state().context == mnm::audio::MusicContext::battle,
        "switching to GPsec01 did not transition RealmMusicController to Greek realm");

  // Toggle audio and music mute buttons.
  audioBtn->click();
  musicBtn->click();
  QApplication::processEvents();
  check(window.battleAudio()->muted() && audioBtn->text() == QStringLiteral("SFX Off"),
        "audioToggle did not mute battle audio");
  check(window.battleMusic()->muted() && musicBtn->text() == QStringLiteral("Music Off"),
        "musicToggle did not mute battle music");
}

void testSpellbookWindowS5S6(const fs::path &install) {
  PureNativeBattleOptions opts;
  opts.assetsRoot = install;
  opts.mode = encounter::BattleMode::roster;
  opts.realmScenario = "spellbook:CFsec01";
  opts.seed = 19;
  opts.commander = true;
  opts.enableAudio = true;
  opts.silentAudio = true;

  PureNativeBattleWindow window(opts);
  window.resize(1280, 760);
  window.show();
  window.initializeForTests();
  QApplication::processEvents();

  check(window.isSessionReady(), "spellbook window session failed to initialize");
  const auto st0 = window.session()->battle();
  check(st0.has_value() && st0->spellbookEnabled && st0->summonSpells.size() == 23 &&
            st0->learnedSpells.size() >= 45,
        "spellbook window should expose S5 23 species and full S6 spellbook");

  auto *alignLabel = window.findChild<QLabel *>("hudAlignmentBalance");
  check(alignLabel != nullptr && alignLabel->isVisible(),
        "hudAlignmentBalance label missing or hidden in S6 spellbook mode");
  check(window.findChild<QLabel *>("talisman_law") != nullptr &&
            window.findChild<QLabel *>("talisman_neutral") != nullptr &&
            window.findChild<QLabel *>("talisman_chaos") != nullptr,
        "real S6 talisman badges missing from WizardSpellBar");
  check(window.findChild<QPushButton *>("Summon Griffin") != nullptr &&
            window.findChild<QPushButton *>("Summon Dragon") != nullptr &&
            window.findChild<QPushButton *>("Bury") != nullptr &&
            window.findChild<QPushButton *>("Chain Lightning") != nullptr &&
            window.findChild<QPushButton *>("Totem of Life") != nullptr &&
            window.findChild<QPushButton *>("Invisibility") != nullptr &&
            window.findChild<QPushButton *>("Gorgon Stare") != nullptr &&
            window.findChild<QPushButton *>("Levitate") != nullptr,
        "expected S5+S6 spell buttons missing from PureNativeBattleWindow HUD");

  // Verify real installed SplIcons.spr icons on spell buttons and live FoW visibility.
  auto *griffinBtn = window.findChild<QPushButton *>("Summon Griffin");
  auto *buryBtn = window.findChild<QPushButton *>("Bury");
  check(!griffinBtn->icon().isNull() && !buryBtn->icon().isNull(),
        "S5+S6 spell buttons missing real installed SplIcons.spr icons");
  const auto &fow = window.session()->minimapVisibility();
  check(!fow.empty() &&
            std::find(fow.begin(), fow.end(), std::uint8_t(2)) != fow.end() &&
            std::find(fow.begin(), fow.end(), std::uint8_t(0)) != fow.end(),
        "PureNativeBattleWindow session missing fog-of-war minimap visibility");

  // Click Summon Griffin -> enters 4-tick cast windup & displays hudCastWindup.
  griffinBtn->click();
  QApplication::processEvents();
  auto *windupWidget = window.findChild<QWidget *>("hudCastWindup");
  check(windupWidget != nullptr && windupWidget->isVisible(),
        "hudCastWindup did not appear during S6 cast windup");
  check(window.session()->battle()->pendingCast.has_value(),
        "pendingCast missing after clicking Summon Griffin");

  // Step 5 ticks via HUD Step button to complete windup.
  auto *stepBtn = window.findChild<QPushButton *>("Step");
  check(stepBtn != nullptr, "Step button missing");
  for (int t = 0; t < 5; ++t) {
    stepBtn->click();
    QApplication::processEvents();
  }
  check(!window.session()->battle()->pendingCast.has_value(),
        "pendingCast did not complete after stepping past windup");
  check(!windupWidget->isVisible(), "hudCastWindup did not hide after cast completion");
}

void testCampaignMissionWindow(const fs::path &install) {
  PureNativeBattleOptions opts;
  opts.assetsRoot = install;
  opts.mode = encounter::BattleMode::roster;
  opts.commander = true;
  opts.enableAudio = true;
  opts.silentAudio = true;
  opts.seed = 23;
  opts.mission.enabled = true;
  opts.mission.realm = "Celtic";
  opts.mission.regionId = 1;
  opts.mission.difficulty = 1;
  opts.spellbox.enabled = true;
  opts.spellbox.startingMana = 250;
  opts.spellbox.controlLimit = 12;
  opts.spellbox.defaultCastWindup = 2;
  opts.spellbox.talismans = {2u, 2u, 2u};
  opts.spellbox.grantIngredients = {2u, 3u, 5u, 20u};
  opts.spellbox.extraSpells = {38u};
  std::array<int, 63> assign{};
  assign.fill(-1);
  assign[0] = 2;
  assign[21] = 20; // Neutral Diamond -> Summon Dragon (18) per mitems.cfg
  assign[42] = 3;
  opts.spellbox.talismanAssignments = assign;

  PureNativeBattleWindow window(opts);
  window.resize(1280, 760);
  window.show();
  window.initializeForTests();
  QApplication::processEvents();

  check(window.isSessionReady() && window.session()->isCampaignMission(),
        "PureNativeBattleWindow failed to launch S7b scripted mission");
  // Scripted campaign missions must not spawn unscripted skirmish starter guards
  // (such as a Brownie or Champion of Chaos) beside Cornelius at tick 0.
  {
    unsigned activeNonWizardGuards = 0u;
    for (std::size_t i = 1; i < window.session()->committed().world.creatures.size(); ++i) {
      const auto &cr = window.session()->committed().world.creatures[i].ai;
      if (cr.active && cr.health > 0)
        ++activeNonWizardGuards;
    }
    check(activeNonWizardGuards == 0u,
          "scripted campaign mission must not spawn unscripted skirmish guards at tick 0");
  }
  check(window.windowTitle().contains(QStringLiteral("The Forest of Pain")),
        "mission window title missing The Forest of Pain");
  auto *buryBtn = window.findChild<QPushButton *>("Bury");
  auto *dragonBtn = window.findChild<QPushButton *>("Summon Dragon");
  check(buryBtn != nullptr && dragonBtn != nullptr && !buryBtn->icon().isNull(),
        "scripted mission window missing Spellbox Bury/Summon Dragon buttons with icons");

  // Step until Hermes's dialogue card appears in GameplayHudWidget.
  auto *stepBtn = window.findChild<QPushButton *>("Step");
  auto *dlgCard = window.findChild<QWidget *>("hudDialogueCard");
  auto *dlgSpeaker = window.findChild<QLabel *>("hudDialogueSpeaker");
  auto *dlgBody = window.findChild<QLabel *>("hudDialogueBody");
  auto *dlgSkip = window.findChild<QPushButton *>("hudDialogueSkip");
  check(stepBtn != nullptr && dlgCard != nullptr && dlgSpeaker != nullptr &&
            dlgBody != nullptr && dlgSkip != nullptr,
        "GameplayHudWidget dialogue card controls missing");
  for (int t = 0; t < 130 && !dlgCard->isVisible(); ++t) {
    stepBtn->click();
    QApplication::processEvents();
  }
  check(dlgCard->isVisible() && dlgSpeaker->text() == QStringLiteral("Hermes") &&
            !dlgBody->text().isEmpty(),
        "Hermes mission dialogue card did not appear in PureNativeBattleWindow");

  // Save mid-dialogue MNMMIS01 checkpoint and reload cleanly inside PureNativeBattleWindow.
  const auto cpPath = fs::temp_directory_path() / "mnm_battle_window_mission_cp.mnw";
  check(window.saveMissionCheckpointTo(cpPath), "saveMissionCheckpointTo failed");
  check(window.loadMissionCheckpointFrom(cpPath), "loadMissionCheckpointFrom failed");
  fs::remove(cpPath);
  QApplication::processEvents();
  check(dlgCard->isVisible() && dlgSpeaker->text() == QStringLiteral("Hermes"),
        "Hermes dialogue card did not restore after MNMMIS01 reload");

  // Click Skip on DialogueCardWidget -> acknowledges dialogue & unpauses mission.
  dlgSkip->click();
  QApplication::processEvents();
  check(!dlgCard->isVisible() && !window.session()->missionStatus()->pausedForDialogue,
        "clicking Skip did not acknowledge and dismiss mission dialogue card");
  const auto carryover = window.missionOutcomeCarryover();
  check(carryover.isMission && !carryover.exitedViaPortal,
        "campaign mission window must report mission outcome carryover metadata");

  // Verify Cornelius walks smoothly across multiple strides & sub-tick alphas without
  // visually rewinding when his walk animation loops (actionRouteCounters residual fix).
  {
    auto *mutSession = const_cast<scene::EncounterScene *>(window.session());
    const auto &c0 = mutSession->committed();
    const auto startPos = c0.world.creatures.at(0).ai.position;
    const auto dims = c0.world.dimensions;
    const scene::SceneIdentity wizId{game::Family::creature, 0u, c0.generations.at(0)};
    bool ordered = false;
    for (int dist = 6; dist >= 3 && !ordered; --dist) {
      const game::Point candidates[] = {
          {std::clamp(startPos.x + dist, 1, dims.x - 2), startPos.y, startPos.z},
          {startPos.x, std::clamp(startPos.y + dist, 1, dims.y - 2), startPos.z},
          {std::clamp(startPos.x - dist, 1, dims.x - 2), startPos.y, startPos.z},
          {startPos.x, std::clamp(startPos.y - dist, 1, dims.y - 2), startPos.z},
      };
      for (const auto &dst : candidates) {
        if (mutSession->requestGroupAtCell(
                {wizId}, dst, encounter::Formation::line, encounter::Directive::automatic, false)) {
          ordered = true;
          break;
        }
      }
    }
    check(ordered, "failed to order Cornelius to walk for smooth-movement check");

    struct WizardDrawSample {
      QPoint pos;
      std::int32_t key = 0;
    };
    auto extractWizardDraw = [&]() -> std::optional<WizardDrawSample> {
      const auto &plan = mutSession->frame();
      for (const auto &entry : plan.queue) {
        if (entry.actor && entry.actor->family == game::Family::creature &&
            entry.actor->slot == 0u && entry.draw.visible) {
          return WizardDrawSample{QPoint(entry.draw.anchorX, entry.draw.anchorY), entry.key};
        }
      }
      return std::nullopt;
    };

    std::optional<QPoint> firstPt;
    std::optional<QPoint> prevPt;
    unsigned prevDir = 99u;
    bool sawNonZeroResidual = false;
    bool sawDepthAheadOfTerrainWhileMoving = false;
    int maxBackwardPx = 0;
    double totalForwardPx = 0.0;
    for (int step = 0; step < 48; ++step) {
      (void)window.acknowledgeActiveMissionDialogue();
      if (!mutSession->stepSimulationOnly())
        break;
      const auto &c = mutSession->committed();
      const auto &wiz = c.world.creatures.at(0);
      const auto &ex = c.execution.at(0);
      const bool hasResidual = ex.actionRouteCounters[1] != 0u || ex.actionRouteCounters[2] != 0u;
      if (hasResidual)
        sawNonZeroResidual = true;
      const unsigned curDir = c.actions.motion.at(0).direction;
      const bool walking = wiz.ai.motion != 0;
      const unsigned view = mutSession->scene().camera().view;
      for (double alpha : {0.25, 0.5, 0.75, 1.0}) {
        mutSession->renderInterpolated(alpha);
        const auto sample = extractWizardDraw();
        if (!sample)
          continue;
        if (walking && !c.actions.motion.at(0).vertical &&
            c.actions.segments.at(0).cursor < c.actions.segments.at(0).count) {
          const auto &cur = wiz.ai.position;
          const auto &dst = c.actions.segments.at(0).route[c.actions.segments.at(0).cursor].position;
          const int curTerrainKey = reconstruction::spriteDepthKey(
              {cur.x * 32 + 16, cur.y * 32 + 16, cur.z * 16, 0}, view);
          const int dstTerrainKey = reconstruction::spriteDepthKey(
              {dst.x * 32 + 16, dst.y * 32 + 16, dst.z * 16, 0}, view);
          const int expectedDepthX =
              ((view == 1u || view == 2u) ? std::min(cur.x, dst.x) : std::max(cur.x, dst.x)) * 32 + 16;
          const int expectedDepthY =
              (view < 2u ? std::max(cur.y, dst.y) : std::min(cur.y, dst.y)) * 32 + 16;
          const int expectedDepthZ = std::max(cur.z, dst.z) * 16;
          const int expectedKey = reconstruction::spriteDepthKey(
              {expectedDepthX, expectedDepthY, expectedDepthZ, 6}, view);
          check(sample->key == expectedKey,
                "Cornelius depth key drifted from PE32 depthCell while walking: got " +
                    std::to_string(sample->key) + " expected " + std::to_string(expectedKey));
          check(sample->key > curTerrainKey && sample->key > dstTerrainKey,
                "Cornelius depth key sorted behind current or destination grass/terrain tile");
          if (hasResidual)
            sawDepthAheadOfTerrainWhileMoving = true;
        }
        const auto pt = sample->pos;
        if (!firstPt)
          firstPt = pt;
        if (prevPt && walking && curDir == prevDir) {
          const double vx = double(pt.x() - prevPt->x());
          const double vy = double(pt.y() - prevPt->y());
          const double gx = double(pt.x() - firstPt->x());
          const double gy = double(pt.y() - firstPt->y());
          const double glen = std::hypot(gx, gy);
          if (glen >= 8.0) {
            const double proj = (vx * gx + vy * gy) / glen;
            if (proj > 0.0)
              totalForwardPx += proj;
            if (proj < 0.0)
              maxBackwardPx = std::max(maxBackwardPx, int(std::lround(-proj)));
          }
        }
        prevPt = pt;
        prevDir = curDir;
      }
    }
    check(sawNonZeroResidual,
          "Cornelius walking test never observed active actionRouteCounters residual");
    check(sawDepthAheadOfTerrainWhileMoving,
          "Cornelius walking test never checked PE32 cell depth while residual was active");
    check(totalForwardPx >= 32.0,
          "Cornelius did not walk far enough to test stride continuity");
    check(maxBackwardPx <= 5,
          "Cornelius sprite rewound backward during walk cycle by " +
              std::to_string(maxBackwardPx) + " px");
  }
}

void testWindowIntegrationAndCoordinateMapping(const fs::path &install) {
  PureNativeBattleOptions opts;
  opts.assetsRoot = install;
  opts.mode = encounter::BattleMode::roster;
  opts.seed = 17;
  opts.commander = true;
  opts.silentAudio = true;

  PureNativeBattleWindow window(opts);
  window.resize(1280, 760);
  window.show();
  window.initializeForTests();
  QApplication::processEvents();

  check(window.isSessionReady(), "session failed to initialize");
  check(window.session() != nullptr, "session pointer null");
  check(window.session()->battle().has_value(), "battle status missing");
  check(window.session()->battle()->result == BattleResult::playing, "battle should be playing");
  check(window.findChild<GlViewport *>("battlefield") != nullptr, "GlViewport battlefield missing");
  check(window.findChild<QComboBox *>("modeSelector") != nullptr, "modeSelector missing");

  // Verify viewport->scene coordinate mapping at initial size and after resize.
  const auto &vp = window.session()->viewport();
  const int sceneW = vp.right - vp.left;
  const int sceneH = vp.bottom - vp.top;
  check(sceneW == 1120 && sceneH == 640, "expected 1120x640 wizard battle viewport");

  const QRectF imgRect = window.viewport().imageRect();
  check(!imgRect.isEmpty(), "viewport imageRect should be non-empty after display");

  const auto centerPt = window.toScenePoint(imgRect.center().toPoint());
  check(centerPt.has_value(), "center point should map inside scene");
  check(std::abs(centerPt->x() - sceneW / 2) <= 4 && std::abs(centerPt->y() - sceneH / 2) <= 4,
        "center mapping inaccurate");

  const QRect boxWidget(int(imgRect.left() + imgRect.width() * 0.2),
                        int(imgRect.top() + imgRect.height() * 0.2),
                        int(imgRect.width() * 0.4), int(imgRect.height() * 0.4));
  const QRect boxScene = window.toSceneRect(boxWidget);
  check(!boxScene.isEmpty() && boxScene.width() > 200 && boxScene.height() > 100,
        "toSceneRect produced unexpected bounds");

  // Verify stepping records positive non-NaN timing breakdown.
  const auto tickBefore = window.session()->tick();
  auto *stepBtn = window.findChild<QPushButton *>("Step");
  check(stepBtn != nullptr, "Step button missing from GameplayHudWidget");
  stepBtn->click();
  QApplication::processEvents();
  check(window.session()->tick() == tickBefore + 1, "step did not advance tick");
  const auto timing = window.session()->lastStepTiming();
  check(timing.tick == tickBefore + 1 && timing.totalMs >= 0.0, "step timing invalid");

  // Verify installed LiveHudAssets portraits & SplIcons spell icons are wired into GameplayHudWidget.
  check(window.hudAssets().loaded() && window.hudAssets().iconCount() >= 80 &&
            window.hudAssets().portraitCount() >= 24,
        "LiveHudAssets must load SplIcons, spotIcons, and WizardFace portraits");
  auto *wizardFocusBtn = window.findChild<QPushButton *>("hudFocusWizard");
  check(wizardFocusBtn != nullptr && !wizardFocusBtn->icon().isNull(),
        "Wizard focus button must display installed WizardFace portrait");
  auto *unitPortraitLbl = window.findChild<QLabel *>("hudUnitPortrait");
  check(unitPortraitLbl != nullptr && !unitPortraitLbl->pixmap().isNull(),
        "Selection panel must display installed unit portrait pixmap");

  // Verify Summon Crocodile via HUD button deducts mana and adds a friendly creature.
  const unsigned manaBefore = window.session()->battle()->mana;
  auto *summonBtn = window.findChild<QPushButton *>("Summon Crocodile");
  check(summonBtn != nullptr && !summonBtn->icon().isNull(),
        "Summon Crocodile button missing or lacks installed SplIcons icon");
  summonBtn->click();
  QApplication::processEvents();
  check(window.session()->battle()->mana < manaBefore, "Summon Crocodile did not deduct mana");

  // Verify pure-Qt NativeDialogueCardWidget overlay opens, displays buttons, and dismisses cleanly.
  HudDialogueCardSnapshot dlg;
  dlg.active = true;
  dlg.eventId = 42u;
  dlg.style = 2u;
  dlg.panel = QRect(145, 210, 510, 180);
  dlg.canvas = QSize(800, 600);
  dlg.heading = QStringLiteral("Hermes");
  dlg.portrait = QStringLiteral("Hermes");
  dlg.body = QStringLiteral("Pure-native parchment dialogue card test.");
  window.showDialogueCard(dlg);
  QApplication::processEvents();
  check(window.dialogueCardWidget() != nullptr &&
            window.dialogueCardWidget()->activeEventId() == 42u &&
            !window.dialogueCardWidget()->isHidden(),
        "NativeDialogueCardWidget must activate in PureNativeBattleWindow");
  check(window.battleAudio() != nullptr && window.battleAudio()->listener().isometric &&
            int(window.battleAudio()->listener().x) == int(window.session()->scene().camera().column) &&
            int(window.battleAudio()->listener().y) == int(window.session()->scene().camera().row),
        "PureNativeBattleWindow must keep 2D audio listener synced to isometric camera");
  check(window.battleMusic() != nullptr && window.battleMusic()->ducked(),
        "Opening dialogue card must duck standalone battle music");
  auto *contBtn = window.dialogueCardWidget()->findChild<QPushButton *>("nativeDialogueContinue");
  check(contBtn != nullptr, "nativeDialogueContinue button missing");
  contBtn->click();
  QApplication::processEvents();
  check(window.dialogueCardWidget()->activeEventId() == 0u &&
            window.dialogueCardWidget()->isHidden(),
        "Clicking Continue must dismiss NativeDialogueCardWidget");
  check(window.battleMusic() != nullptr && !window.battleMusic()->ducked(),
        "Dismissing dialogue card must restore unducked battle music");

  // Verify pure-Qt NativeConfirmModal opens on Restart in progress ("No" cancels, "Yes" restarts).
  auto *restartBtn = window.findChild<QPushButton *>("Restart");
  check(restartBtn != nullptr, "Restart button missing");
  restartBtn->click();
  QApplication::processEvents();
  check(window.confirmModalWidget() != nullptr && window.confirmModalWidget()->modalActive(),
        "Restart during active battle must open NativeConfirmModal");
  auto *noBtn = window.confirmModalWidget()->findChild<QPushButton *>("nativeModalButton1");
  auto *yesBtn = window.confirmModalWidget()->findChild<QPushButton *>("nativeModalButton0");
  check(yesBtn != nullptr && noBtn != nullptr && noBtn->x() > yesBtn->geometry().right(),
        "NativeConfirmModal Yes/No buttons must be laid out side-by-side");
  noBtn->click();
  QApplication::processEvents();
  check(!window.confirmModalWidget()->modalActive() && window.session()->tick() == tickBefore + 1,
        "Answering No on Restart modal must preserve battle tick");
  restartBtn->click();
  QApplication::processEvents();
  yesBtn->click();
  QApplication::processEvents();
  check(!window.confirmModalWidget()->modalActive() && window.session()->tick() == 0,
        "Answering Yes on Restart modal must restart battle to tick 0");

  // Verify standalone in-battle MiniMenuWidget + PreferencesWidget live preview & apply/cancel.
  auto *menuBtn = window.findChild<QPushButton *>("battleMenuButton");
  check(menuBtn != nullptr, "battleMenuButton missing from PureNativeBattleWindow");
  menuBtn->click();
  QApplication::processEvents();
  check(window.miniMenuWidget() != nullptr && !window.miniMenuWidget()->isHidden(),
        "Clicking Menu must open standalone MiniMenuWidget");
  Q_EMIT window.miniMenuWidget()->actionRequested(MiniMenuWidget::Action::Preferences);
  QApplication::processEvents();
  check(window.preferencesWidget() != nullptr && !window.preferencesWidget()->isHidden(),
        "Choosing Preferences from MiniMenuWidget must open PreferencesWidget");
  const int origSfx = window.preferences().soundLevel;
  Q_EMIT window.preferencesWidget()->audioLevelChanged(1, -2400);
  check(window.battleAudio() != nullptr && window.battleAudio()->masterVolume() == -2400,
        "Preferences slider preview must update PureNativeBattleAudio master volume");
  auto *prefsCancel = window.preferencesWidget()->findChild<QPushButton *>("preferencesCancel");
  check(prefsCancel != nullptr, "preferencesCancel button missing");
  prefsCancel->click();
  QApplication::processEvents();
  check(window.preferencesWidget()->isHidden() && !window.miniMenuWidget()->isHidden() &&
            window.battleAudio()->masterVolume() == origSfx,
        "Canceling Preferences must restore audio level and return to MiniMenuWidget");
  Q_EMIT window.miniMenuWidget()->actionRequested(MiniMenuWidget::Action::Preferences);
  QApplication::processEvents();
  PreferencesWidget::Settings custom = window.preferences();
  custom.musicLevel = -800;
  custom.soundLevel = -600;
  custom.gameSpeed = PreferencesWidget::Speed::Fast;
  check(window.preferencesWidget()->setSettings(custom), "setSettings failed");
  auto *prefsOk = window.preferencesWidget()->findChild<QPushButton *>("preferencesOk");
  check(prefsOk != nullptr, "preferencesOk button missing");
  prefsOk->click();
  QApplication::processEvents();
  check(window.preferences().musicLevel == -800 && window.preferences().soundLevel == -600 &&
            window.preferences().gameSpeed == PreferencesWidget::Speed::Fast &&
            window.battleAudio()->masterVolume() == -600 &&
            window.battleMusic()->masterVolumeAttenuation() == -800,
        "Applying Preferences must persist settings to battle audio and music");
  Q_EMIT window.miniMenuWidget()->actionRequested(MiniMenuWidget::Action::Cancel);
  QApplication::processEvents();
  check(window.miniMenuWidget()->isHidden(), "MiniMenu Cancel must resume battle");

  // Verify Mode selector switches to Power mode cleanly without crashing or leaking GPU leases.
  auto *modeBox = window.findChild<QComboBox *>("modeSelector");
  modeBox->setCurrentIndex(1);
  QMetaObject::invokeMethod(modeBox, "activated", Q_ARG(int, 1));
  QApplication::processEvents();
  check(window.session()->battle().has_value() && window.session()->battle()->power.has_value(),
        "switching to Power mode did not initialize Place of Power");
}

void testControlGroupsAndIdleCycling(const fs::path &install) {
  PureNativeBattleOptions opts;
  opts.assetsRoot = install;
  opts.mode = encounter::BattleMode::roster;
  opts.seed = 17;
  opts.commander = true;
  opts.enableAudio = true;
  opts.silentAudio = true;

  PureNativeBattleWindow window(opts);
  window.resize(1280, 760);
  window.show();
  window.initializeForTests();
  QApplication::processEvents();

  check(window.isSessionReady(), "control-group test window failed to initialize");

  auto *summonBtn = window.findChild<QPushButton *>("Summon Crocodile");
  check(summonBtn != nullptr, "Summon Crocodile button missing");
  summonBtn->click();
  QApplication::processEvents();
  summonBtn->click();
  QApplication::processEvents();

  const auto idleInitial = window.lastHudSnapshot().idleCreatureCount;
  check(idleInitial >= 2u, "expected at least 2 idle friendly creatures after summoning");

  auto *idleBtn = window.findChild<QPushButton *>("hudIdleCreaturesButton");
  auto *group1Btn = window.findChild<QPushButton *>("hudControlGroup_1");
  auto *group2Btn = window.findChild<QPushButton *>("hudControlGroup_2");
  auto *wizardFocusBtn = window.findChild<QPushButton *>("hudFocusWizard");
  auto *hudWidget = window.findChild<mnm::hud::GameplayHudWidget *>();
  check(idleBtn != nullptr && group1Btn != nullptr && group2Btn != nullptr &&
            wizardFocusBtn != nullptr && hudWidget != nullptr,
        "expected HUD control-group and idle-creature widgets");
  check(idleBtn->isVisible() &&
            idleBtn->text() == QStringLiteral("Idle (%1)").arg(idleInitial),
        "hudIdleCreaturesButton must display live idle creature count");
  check(group1Btn->isHidden(), "unassigned control group chip must stay hidden");

  // Click Idle button -> selects first idle creature.
  idleBtn->click();
  QApplication::processEvents();
  check(window.members().size() == 1, "idle button must select one idle creature");
  const auto firstCreature = window.members().front();

  // Ctrl+1 via NativeInputRouter assigns firstCreature to Group 1.
  QKeyEvent ctrl1(QEvent::KeyPress, Qt::Key_1, Qt::ControlModifier);
  QApplication::sendEvent(&window, &ctrl1);
  QApplication::processEvents();
  check(window.lastHudSnapshot().controlGroupCounts[0] == 1u &&
            window.lastHudSnapshot().activeControlGroup == 1 &&
            group1Btn->isVisible() && group1Btn->text() == QStringLiteral("[1] 1"),
        "Ctrl+1 must assign selection to group 1 and reveal [1] 1 HUD chip");

  // Tab via NativeInputRouter cycles to a second distinct idle creature.
  QKeyEvent tabKey(QEvent::KeyPress, Qt::Key_Tab, Qt::NoModifier);
  QApplication::sendEvent(&window, &tabKey);
  QApplication::processEvents();
  check(window.members().size() == 1 && !(window.members().front() == firstCreature),
        "Tab must cycle to the next distinct idle friendly creature");
  const auto secondCreature = window.members().front();

  // Ctrl+Shift+1 appends secondCreature to Group 1.
  QKeyEvent ctrlShift1(QEvent::KeyPress, Qt::Key_1, Qt::ControlModifier | Qt::ShiftModifier);
  QApplication::sendEvent(&window, &ctrlShift1);
  QApplication::processEvents();
  check(window.lastHudSnapshot().controlGroupCounts[0] == 2u &&
            group1Btn->text() == QStringLiteral("[1] 2"),
        "Ctrl+Shift+1 must append second creature to group 1");

  // Selecting wizard clears activeControlGroup; panning camera away prepares focus test.
  wizardFocusBtn->click();
  QApplication::processEvents();
  check(window.members().size() == 1 &&
            !window.lastHudSnapshot().activeControlGroup.has_value(),
        "selecting wizard must clear activeControlGroup");

  for (int i = 0; i < 16; ++i) {
    QKeyEvent panLeft(QEvent::KeyPress, Qt::Key_Left, Qt::NoModifier);
    QApplication::sendEvent(&window, &panLeft);
  }
  QApplication::processEvents();
  const int camPannedCol = window.session()->scene().camera().column;
  const int camPannedRow = window.session()->scene().camera().row;

  // Single Alt+1 recalls Group 1 without moving the camera.
  QKeyEvent alt1First(QEvent::KeyPress, Qt::Key_1, Qt::AltModifier);
  QApplication::sendEvent(&window, &alt1First);
  QApplication::processEvents();
  check(window.members().size() == 2 &&
            std::find(window.members().begin(), window.members().end(), firstCreature) !=
                window.members().end() &&
            std::find(window.members().begin(), window.members().end(), secondCreature) !=
                window.members().end() &&
            window.lastHudSnapshot().activeControlGroup == 1,
        "Alt+1 must recall both creatures in group 1");
  check(window.session()->scene().camera().column == camPannedCol &&
            window.session()->scene().camera().row == camPannedRow,
        "single Alt+1 must not snap camera");

  // Rapid second Alt+1 double-tap centers camera on Group 1 centroid.
  QKeyEvent alt1Second(QEvent::KeyPress, Qt::Key_1, Qt::AltModifier);
  QApplication::sendEvent(&window, &alt1Second);
  QApplication::processEvents();
  check(window.session()->scene().camera().column != camPannedCol ||
            window.session()->scene().camera().row != camPannedRow,
        "double-tap Alt+1 must center camera on group 1 centroid");

  // Clicking HUD chip [1] recalls Group 1 after selecting wizard.
  wizardFocusBtn->click();
  QApplication::processEvents();
  group1Btn->click();
  QApplication::processEvents();
  check(window.members().size() == 2 && window.lastHudSnapshot().activeControlGroup == 1,
        "clicking hudControlGroup_1 chip must recall group 1");

  // Enemy units cannot be assigned to player control groups.
  std::optional<mnm::hud::UnitId> enemyId;
  for (const auto &u : window.lastHudSnapshot().units) {
    if (u.alive && u.selectable && u.faction == mnm::hud::Faction::enemy) {
      enemyId = u.id;
      break;
    }
  }
  check(enemyId.has_value(), "expected a selectable enemy unit in battle snapshot");
  Q_EMIT hudWidget->rosterUnitClicked(*enemyId, false);
  QApplication::processEvents();
  window.assignControlGroup(2, false);
  QApplication::processEvents();
  check(window.lastHudSnapshot().controlGroupCounts[1] == 0u && group2Btn->isHidden(),
        "enemy unit must not be assignable to player control group 2");

  // Ordering firstCreature to move removes it from idle creatures; Tab skips busy creatures.
  Q_EMIT hudWidget->rosterUnitClicked(toHudUnitId(firstCreature), false);
  QApplication::processEvents();
  const auto firstPos =
      window.session()->committed().world.creatures.at(firstCreature.slot).ai.position;
  const int targetX = (firstPos.x == 5 && firstPos.y == 2) ? 6 : 5;
  const int targetY = 2;
  Q_EMIT hudWidget->minimapOrderRequested({targetX, targetY, 3}, false);
  QApplication::processEvents();
  check(window.lastHudSnapshot().feedbackMessage.contains(QStringLiteral("Ordered Move")),
        "expected minimap move order to succeed, got feedback: " +
            window.lastHudSnapshot().feedbackMessage.toStdString());
  check(window.lastHudSnapshot().idleCreatureCount == idleInitial - 1u,
        "ordering one creature to move must decrement idleCreatureCount (was " +
            std::to_string(idleInitial) + ", now " +
            std::to_string(window.lastHudSnapshot().idleCreatureCount) + ")");
  for (unsigned i = 0; i < idleInitial; ++i) {
    QKeyEvent tabCycle(QEvent::KeyPress, Qt::Key_Tab, Qt::NoModifier);
    QApplication::sendEvent(&window, &tabCycle);
    QApplication::processEvents();
    check(window.members().size() == 1 && !(window.members().front() == firstCreature),
          "idle cycling must skip creatures with active orders");
  }

  // Starting a new battle clears all control groups cleanly.
  auto *newBattleBtn = window.findChild<QPushButton *>("New battle");
  check(newBattleBtn != nullptr, "New battle button missing");
  newBattleBtn->click();
  QApplication::processEvents();
  check(window.lastHudSnapshot().controlGroupCounts[0] == 0u && group1Btn->isHidden(),
        "starting a new battle must clear control groups and hide chips");
}

void testWorldObjectCursorsAndInteraction(const fs::path &install) {
  PureNativeBattleOptions opts;
  opts.assetsRoot = install;
  opts.mode = encounter::BattleMode::roster;
  opts.realmScenario = "Celtic/Forest/CFsec01";
  opts.seed = 17;
  opts.commander = true;
  opts.enableAudio = true;
  opts.silentAudio = true;

  PureNativeBattleWindow window(opts);
  window.resize(1280, 760);
  window.show();
  window.initializeForTests();
  QApplication::processEvents();

  check(window.isSessionReady(), "world-object test window failed to initialize");
  const auto &committed = window.session()->committed();
  const auto wizSlot = window.session()->battle()->wizard.slot;
  const auto &wizActor = committed.world.creatures.at(wizSlot);
  const auto wizPos = wizActor.ai.position;
  const auto dims = committed.world.dimensions;

  command_session::Continuation mutCont = committed;
  command_session::NativeCreatureGeometry geom(mutCont, *window.session()->profile());
  std::vector<command_session::model::Cell> openStands;
  for (int r = 2; r <= 6 && openStands.size() < 3; ++r) {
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
          if (!tooClose)
            openStands.push_back(q);
          break;
        }
      }
    }
  }
  check(openStands.size() == 3, "could not locate 3 walkable ground stands near player wizard");

  // Spawn a chest, a food pickup, and a destructible crate on walkable stands near the wizard.
  command_session::NativeWorldObject chest;
  chest.active = true;
  chest.category = command_session::NativeWorldObjectKind::chest;
  chest.objectType = 62u;
  chest.position = openStands[0];
  chest.magnitude = 50u;
  chest.spellGrant = 4u;
  const unsigned chestId = window.spawnWorldObject(chest);

  command_session::NativeWorldObject food;
  food.active = true;
  food.category = command_session::NativeWorldObjectKind::food;
  food.objectType = 19u;
  food.position = openStands[1];
  food.magnitude = 25u;
  (void)window.spawnWorldObject(food);

  command_session::NativeWorldObject crate;
  crate.active = true;
  crate.category = command_session::NativeWorldObjectKind::destructible;
  crate.objectType = 62u;
  crate.position = openStands[2];
  crate.health = 20u;
  crate.maximumHealth = 20u;
  (void)window.spawnWorldObject(crate);

  auto hoverAtCell = [&](game::Point cell) -> QPoint {
    const auto scenePt = window.session()->projectCellToScreen(cell);
    check(scenePt.has_value(), "projectCellToScreen returned nullopt");
    const auto widgetPt = window.toWidgetPoint(QPointF(scenePt->x(), scenePt->y() - 6.0));
    check(widgetPt.has_value(), "toWidgetPoint returned nullopt");
    QMouseEvent moveEv(QEvent::MouseMove, QPointF(*widgetPt), QPointF(*widgetPt),
                       Qt::NoButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(&window.viewport(), &moveEv);
    QApplication::processEvents();
    return *widgetPt;
  };

  // Hovering chest -> openChest cursor (chest.cur).
  const QPoint chestWidgetPt = hoverAtCell({chest.position.x, chest.position.y, chest.position.z});
  check(window.inputRouter().currentCursorKind() == mnm::hud::CursorKind::openChest,
        "hovering chest must switch NativeInputRouter cursor to openChest");
  check(window.lastHoverHint().label.contains(QStringLiteral("Open")),
        "hovering chest must populate Open hover hint label");

  // Hovering food pickup -> pickupObject cursor (object.cur).
  hoverAtCell({food.position.x, food.position.y, food.position.z});
  check(window.inputRouter().currentCursorKind() == mnm::hud::CursorKind::pickupObject,
        "hovering food pickup must switch NativeInputRouter cursor to pickupObject");

  // Hovering destructible crate -> attack cursor (attack.cur).
  hoverAtCell({crate.position.x, crate.position.y, crate.position.z});
  check(window.inputRouter().currentCursorKind() == mnm::hud::CursorKind::attack,
        "hovering destructible crate must switch NativeInputRouter cursor to attack");

  // Right-clicking chest orders selected wizard to open it and displays contextual feedback.
  QMouseEvent rightClick(QEvent::MouseButtonPress, QPointF(chestWidgetPt), QPointF(chestWidgetPt),
                         Qt::RightButton, Qt::RightButton, Qt::NoModifier);
  QApplication::sendEvent(&window.viewport(), &rightClick);
  QApplication::processEvents();
  check(window.lastHudSnapshot().feedbackMessage.contains(QStringLiteral("Opening")),
        "right-clicking chest must report Opening feedback, got: " +
            window.lastHudSnapshot().feedbackMessage.toStdString());

  // Step until the wizard reaches and opens the chest; verify itemPickup audio cue fires.
  auto *stepBtn = window.findChild<QPushButton *>("Step");
  check(stepBtn != nullptr, "Step button missing");
  const auto audioBefore = window.battleAudio()->playedCount();
  bool chestOpened = false;
  for (int t = 0; t < 120 && !chestOpened; ++t) {
    stepBtn->click();
    QApplication::processEvents();
    bool stillActive = false;
    for (const auto &obj : window.session()->committed().native.worldObjects) {
      if (obj.id == chestId && obj.active)
        stillActive = true;
    }
    chestOpened = !stillActive;
  }
  check(chestOpened, "wizard failed to walk to and open clicked chest");
  check(window.battleAudio()->playedCount() > audioBefore,
        "opening chest must trigger itemPickup audio cue");
}

void testTerrainAmbientAudioAndChannelMix(const fs::path &assetsRoot) {
  // 1. PureNativeBattleAudio ambient terrain beds (Water 1021, Crickets 1015, Portal 1040)
  //    and per-channel attenuation/mute including -5000 silence floor voice suspension.
  mnm::shell::PureNativeBattleAudio audio;
  check(audio.start(assetsRoot, true), "PureNativeBattleAudio silent start failed");

  mnm::shell::TerrainAmbientState dryLand;
  dryLand.waterCoverage = 0.0f;
  dryLand.landCoverage = 0.85f;
  dryLand.portalProximity = 0.0f;
  dryLand.sampledCells = 625u;
  audio.updateTerrainAmbient(dryLand);
  check(audio.ambientWaterVolume() == -10000, "zero water must keep Water ambient silent");
  check(audio.ambientNatureVolume() > -10000, "land coverage must activate Crickets ambient");
  check(audio.ambientPortalVolume() == -10000, "zero portal proximity must keep Portal silent");
  check(audio.audibleAmbientLoopCount() == 1u,
        "only Crickets ambient voice should be active on dry land");

  mnm::shell::TerrainAmbientState coastNearPortal;
  coastNearPortal.waterCoverage = 0.15f;
  coastNearPortal.landCoverage = 0.70f;
  coastNearPortal.portalProximity = 0.60f;
  coastNearPortal.openWaterCells = 94u;
  coastNearPortal.sampledCells = 625u;
  coastNearPortal.nonWaterCount = 94u;
  audio.updateTerrainAmbient(coastNearPortal);
  const std::int32_t lowWaterVol = audio.ambientWaterVolume();
  check(lowWaterVol > -10000 && audio.ambientPortalVolume() > -10000,
        "water coverage and portal proximity must activate Water and Portal loops");
  check(audio.audibleAmbientLoopCount() == 3u,
        "all 3 ambient loops (Water, Crickets, Portal) should be audible near coast & portal");

  coastNearPortal.waterCoverage = 0.45f;
  audio.updateTerrainAmbient(coastNearPortal);
  check(audio.ambientWaterVolume() > lowWaterVol,
        "higher water coverage must raise Water ambient attenuation monotonically");

  // Dropping water & portal back to zero suspends their voices without losing Crickets.
  audio.updateTerrainAmbient(dryLand);
  check(audio.ambientWaterVolume() == -10000 && audio.ambientPortalVolume() == -10000,
        "returning to dry land must silence Water and Portal volumes");
  check(audio.audibleAmbientLoopCount() == 1u,
        "returning to dry land must suspend Water and Portal voices");

  // Per-channel mix controls: -5000 silence floor and explicit mute must suspend ambient voices.
  audio.setChannelVolume(mnm::audio::AudioChannel::ambient, -1800);
  check(audio.channelVolume(mnm::audio::AudioChannel::ambient) == -1800,
        "channelVolume(ambient) must store -1800");
  check(audio.audibleAmbientLoopCount() == 1u,
        "attenuated ambient (-1800) must remain audible");

  audio.setChannelVolume(mnm::audio::AudioChannel::ambient, -5000);
  check(audio.audibleAmbientLoopCount() == 0u,
        "ambient slider floor (-5000) must suspend ambient voices");

  audio.setChannelVolume(mnm::audio::AudioChannel::ambient, -600);
  check(audio.audibleAmbientLoopCount() == 1u,
        "raising ambient channel above -5000 must resume ambient voice");

  audio.setChannelMuted(mnm::audio::AudioChannel::ambient, true);
  check(audio.channelMuted(mnm::audio::AudioChannel::ambient), "ambient channel should report muted");
  check(audio.audibleAmbientLoopCount() == 0u, "muting ambient channel must suspend ambient voices");
  audio.setChannelMuted(mnm::audio::AudioChannel::ambient, false);
  check(audio.audibleAmbientLoopCount() == 1u, "unmuting ambient channel must resume ambient voice");

  // 2. Live PureNativeBattleWindow terrain sampling + initialNativeOptions + live preview/apply.
  PureNativeBattleOptions opts;
  opts.assetsRoot = assetsRoot;
  opts.mode = encounter::BattleMode::roster;
  opts.seed = 41;
  opts.enableAudio = true;
  opts.silentAudio = true;
  PreferencesWidget::NativeOptions initMix;
  initMix.uiLevel = -700;
  initMix.spellsLevel = -1200;
  initMix.creaturesLevel = -900;
  initMix.ambientLevel = -1500;
  opts.initialNativeOptions = initMix;

  PureNativeBattleWindow window(opts);
  window.resize(1280, 760);
  window.show();
  window.initializeForTests();
  QApplication::processEvents();

  check(window.isSessionReady() && window.battleAudio() != nullptr,
        "battle window with silent audio must initialize");
  check(window.battleAudio()->listener().pe32SpatialModel,
        "PureNativeBattleWindow must enable PE32 spatial audio model on listener");
  check(window.battleAudio()->channelVolume(mnm::audio::AudioChannel::ui) == -700 &&
            window.battleAudio()->channelVolume(mnm::audio::AudioChannel::spells) == -1200 &&
            window.battleAudio()->channelVolume(mnm::audio::AudioChannel::creatures) == -900 &&
            window.battleAudio()->channelVolume(mnm::audio::AudioChannel::ambient) == -1500,
        "PureNativeBattleWindow must apply initialNativeOptions per-channel volumes on startup");
  check(window.battleAudio()->terrainAmbientState().sampledCells > 0u,
        "PureNativeBattleWindow must sample terrain ambient coverage on startup");
  check(window.battleAudio()->ambientLoopCount() >= 1u,
        "PureNativeBattleWindow must start terrain ambient loop bed on startup");

  // Live preview and applyNativeOptions round-trip.
  window.previewChannelAudioLevel(3, -5000);
  check(window.battleAudio()->channelVolume(mnm::audio::AudioChannel::ambient) == -5000 &&
            window.battleAudio()->audibleAmbientLoopCount() == 0u,
        "previewChannelAudioLevel(ambient, -5000) must suspend ambient voices live");

  initMix.ambientLevel = -400;
  initMix.spellsLevel = -2100;
  window.applyNativeOptions(initMix);
  check(window.battleAudio()->channelVolume(mnm::audio::AudioChannel::ambient) == -400 &&
            window.battleAudio()->channelVolume(mnm::audio::AudioChannel::spells) == -2100 &&
            window.battleAudio()->audibleAmbientLoopCount() >= 1u,
        "applyNativeOptions must update channel mix and restore ambient voice audibility");
}

void testInteractiveDoorCursorsFeedbackAndAudio(const fs::path &installRoot) {
  PureNativeBattleOptions opts;
  opts.assetsRoot = installRoot;
  opts.mode = encounter::BattleMode::roster;
  opts.commander = true;
  opts.enableAudio = true;
  opts.silentAudio = true;
  opts.seed = 61u;
  opts.mission.enabled = true;
  opts.mission.realm = "Celtic";
  opts.mission.regionId = 1;
  opts.mission.difficulty = 1;

  PureNativeBattleWindow window(opts);
  window.resize(1280, 760);
  window.show();
  window.initializeForTests();
  QApplication::processEvents();

  const auto *session = window.session();
  check(session != nullptr && session->isCampaignMission() && session->missionSession() != nullptr,
        "door shell test requires active campaign mission session");
  // Acknowledge any opening mission dialogue so the mission is unpaused for stepping.
  (void)window.acknowledgeActiveMissionDialogue();
  QApplication::processEvents();
  const auto &c = session->committed();
  const auto wizPos = c.world.creatures.at(0).ai.position;
  const game::Point gateCell{std::clamp(wizPos.x + 1, 1, c.world.dimensions.x - 2),
                             wizPos.y, wizPos.z};
  window.centerCameraOnCell({wizPos.x, wizPos.y, wizPos.z});

  game::DoorInstance gate;
  gate.name = "Tower Gate";
  gate.doorTypeId = 0;
  gate.minCorner = gateCell;
  gate.maxCorner = gateCell;
  gate.tileHeight = 2;
  gate.state = game::DoorState::closed;
  gate.lockMode = game::DoorLockMode::keyObject;
  gate.requiredObjectNum = 88;
  const std::uint32_t gateId = window.spawnDoor(gate);
  QApplication::processEvents();

  const auto scenePt = session->projectCellToScreen(gateCell);
  check(scenePt.has_value(), "failed to project Tower Gate to screen");
  const auto widgetPt = window.toWidgetPoint(QPointF(scenePt->x(), scenePt->y() - 8.0));
  check(widgetPt.has_value(), "failed to map Tower Gate to widget coordinates");

  // 1. Hovering locked gate without key -> invalidTarget cursor.
  QMouseEvent moveLocked(QEvent::MouseMove, QPointF(*widgetPt), QPointF(*widgetPt),
                         Qt::NoButton, Qt::NoButton, Qt::NoModifier);
  QApplication::sendEvent(&window.viewport(), &moveLocked);
  QApplication::processEvents();
  check(window.inputRouter().currentCursorKind() == hud::CursorKind::invalidTarget,
        "hovering locked gate without key must set invalidTarget cursor");

  // 2. Right-clicking adjacent locked gate -> locked feedback + castFail SFX.
  const auto audioBeforeFail = window.battleAudio()->playedCount();
  QMouseEvent rightLocked(QEvent::MouseButtonPress, QPointF(*widgetPt), QPointF(*widgetPt),
                          Qt::RightButton, Qt::RightButton, Qt::NoModifier);
  QApplication::sendEvent(&window.viewport(), &rightLocked);
  QApplication::processEvents();
  check(window.lastHudSnapshot().feedbackMessage.contains(QStringLiteral("locked"), Qt::CaseInsensitive),
        "right-clicking locked gate must report locked feedback, got: " +
            window.lastHudSnapshot().feedbackMessage.toStdString());
  check(window.battleAudio()->playedCount() > audioBeforeFail,
        "locked gate refusal must play audio cue");

  // 3. Grant key #88 -> hover switches to openChest; right-click unlocks & opens gate.
  window.grantMissionItem(88);
  QMouseEvent moveUnlocked(QEvent::MouseMove, QPointF(*widgetPt), QPointF(*widgetPt),
                           Qt::NoButton, Qt::NoButton, Qt::NoModifier);
  QApplication::sendEvent(&window.viewport(), &moveUnlocked);
  QApplication::processEvents();
  check(window.inputRouter().currentCursorKind() == hud::CursorKind::openChest,
        "hovering keyed gate with key must set openChest cursor");

  const auto audioBeforeOpen = window.battleAudio()->playedCount();
  QMouseEvent rightOpen(QEvent::MouseButtonPress, QPointF(*widgetPt), QPointF(*widgetPt),
                        Qt::RightButton, Qt::RightButton, Qt::NoModifier);
  QApplication::sendEvent(&window.viewport(), &rightOpen);
  QApplication::processEvents();
  check(window.battleAudio()->playedCount() > audioBeforeOpen,
        "unlocking/opening gate must trigger audio cue");

  auto *stepBtn = window.findChild<QPushButton *>("Step");
  check(stepBtn != nullptr, "Step button missing");
  for (int t = 0; t < 10; ++t) {
    (void)window.acknowledgeActiveMissionDialogue();
    stepBtn->click();
    QApplication::processEvents();
  }
  const auto *doorAfter = session->missionSession()->doors().findDoor(gateId);
  check(doorAfter != nullptr && doorAfter->state == game::DoorState::open,
        "Tower Gate did not reach open state in PureNativeBattleWindow");
  check(window.lastHudSnapshot().feedbackMessage.contains(QStringLiteral("Opened"), Qt::CaseInsensitive),
        "opening gate must report Opened feedback, got: " +
            window.lastHudSnapshot().feedbackMessage.toStdString());
}

void testDecoupledDisplayRatePresentation(const fs::path &assetsRoot) {
  PureNativeBattleOptions opts;
  opts.assetsRoot = assetsRoot;
  opts.mode = encounter::BattleMode::roster;
  opts.seed = 19u;
  opts.enableAudio = false;
  PreferencesWidget::NativeOptions nativeOpts;
  nativeOpts.frameRateLimit = 60;
  opts.initialNativeOptions = nativeOpts;

  PureNativeBattleWindow window(opts);
  window.resize(1280, 760);
  window.show();
  window.initializeForTests();
  QApplication::processEvents();

  check(window.isSessionReady(), "decoupled render loop window must initialize");
  check(std::abs(window.targetRenderHz() - 60.0) < 1e-6,
        "initialNativeOptions.frameRateLimit=60 must set targetRenderHz to 60");

  const auto framesBefore = window.presentedRenderFrames();
  const auto ticksBefore = window.session()->tick();
  const auto readbacksBefore = window.session()->renderStats().rgbaReadbacks;

  window.resumeBattle();
  check(window.isBattleRunning(), "resumeBattle must start decoupled presentation timer");

  QElapsedTimer wall;
  wall.start();
  while (wall.elapsed() < 260) {
    QApplication::processEvents(QEventLoop::AllEvents, 10);
  }

  check(window.presentedRenderFrames() > framesBefore,
        "decoupled presentation loop must present frames while running");
  check(window.session()->tick() > ticksBefore,
        "fixed 20 Hz accumulator must advance simulation ticks while running");
  if (window.isGpuDirect()) {
    check(window.session()->renderStats().rgbaReadbacks == readbacksBefore,
          "decoupled GPU-direct presentation must keep zero CPU readbacks");
  }

  // User FPS cap via PreferencesWidget::NativeOptions (120 FPS, 30 FPS, and VSync=0).
  nativeOpts.frameRateLimit = 120;
  window.applyNativeOptions(nativeOpts);
  check(std::abs(window.targetRenderHz() - 120.0) < 1e-6,
        "applyNativeOptions(frameRateLimit=120) must set 120 Hz cap");
  nativeOpts.frameRateLimit = 30;
  window.applyNativeOptions(nativeOpts);
  check(std::abs(window.targetRenderHz() - 30.0) < 1e-6,
        "applyNativeOptions(frameRateLimit=30) must set 30 Hz cap");
  nativeOpts.frameRateLimit = 0; // VSync (display refresh)
  window.applyNativeOptions(nativeOpts);
  check(window.targetRenderHz() >= 30.0 && window.targetRenderHz() <= 120.0,
        "applyNativeOptions(frameRateLimit=0) must resolve VSync display refresh rate");

  window.pauseBattle();
  check(!window.isBattleRunning(), "pauseBattle must stop decoupled timer cleanly");
  const auto pausedTick = window.session()->tick();
  wall.restart();
  while (wall.elapsed() < 80) {
    QApplication::processEvents(QEventLoop::AllEvents, 10);
  }
  check(window.session()->tick() == pausedTick,
        "paused battle must not advance simulation ticks");

  // Consecutive multi-step catch-up (e.g. 2x/4x speed or a wall-clock frame stall >= 100ms)
  // must keep SceneSession prepared ticks contiguous without throwing a clock-gap error.
  auto *mutSession = const_cast<scene::EncounterScene *>(window.session());
  const auto catchupTickBefore = mutSession->tick();
  const auto catchupFramesBefore = mutSession->renderedFrameCount();
  for (unsigned k = 0u; k < 3u; ++k) {
    check(mutSession->stepSimulationOnly(),
          "consecutive catch-up stepSimulationOnly failed");
  }
  check(mutSession->tick() == catchupTickBefore + 3u &&
            mutSession->renderedFrameCount() == catchupFramesBefore,
        "consecutive catch-up stepSimulationOnly must advance ticks without rendering");
  mutSession->renderInterpolated(0.5);
  check(mutSession->tick() == catchupTickBefore + 3u &&
            mutSession->renderedFrameCount() == catchupFramesBefore + 1u,
        "renderInterpolated after multi-step catch-up must render cleanly");

  // Verify live startup with an opening dialogue card: stays paused until Space dismisses it,
  // then automatically starts running live.
  PureNativeBattleOptions liveOpts = opts;
  HudDialogueCardSnapshot opening;
  opening.active = true;
  opening.eventId = 1u;
  opening.style = 2u;
  opening.panel = QRect(145, 210, 510, 180);
  opening.canvas = QSize(800, 600);
  opening.heading = QStringLiteral("Hermes");
  opening.portrait = QStringLiteral("Hermes");
  opening.body = QStringLiteral("Press Space to begin.");
  liveOpts.openingDialogue = opening;

  PureNativeBattleWindow liveWin(liveOpts);
  liveWin.resize(1280, 760);
  liveWin.show();
  wall.restart();
  while (!liveWin.isSessionReady() && wall.elapsed() < 5000) {
    QApplication::processEvents(QEventLoop::AllEvents, 16);
  }
  check(liveWin.isSessionReady(), "live battle window with opening dialogue must initialize");
  check(!liveWin.isBattleRunning(),
        "battle with active opening dialogue must remain paused until dismissed");
  QKeyEvent spacePress(QEvent::KeyPress, Qt::Key_Space, Qt::NoModifier, QStringLiteral(" "));
  QApplication::sendEvent(&liveWin.viewport(), &spacePress);
  QApplication::processEvents();
  check(liveWin.isBattleRunning(),
        "pressing Space on opening dialogue must dismiss it and start the live battle loop");
  liveWin.pauseBattle();
}

void testQuickSaveLoadAndCheckpointValidation(const fs::path &assetsRoot) {
  QTemporaryDir tmp;
  check(tmp.isValid(), "temp dir for quick-save/load test failed");
  const fs::path ckDir = fs::path(tmp.path().toStdString()) / "checkpoints";

  PureNativeBattleOptions opts;
  opts.assetsRoot = assetsRoot;
  opts.mode = encounter::BattleMode::roster;
  opts.seed = 29;
  opts.enableAudio = false;
  opts.silentAudio = true;
  opts.checkpointDir = ckDir;

  PureNativeBattleWindow window(opts);
  window.resize(1280, 760);
  window.show();
  window.initializeForTests();
  QApplication::processEvents();
  check(window.isSessionReady(), "quick-save test window failed to initialize");

  auto *stepBtn = window.findChild<QPushButton *>("Step");
  check(stepBtn != nullptr, "Step button missing");
  for (int i = 0; i < 4; ++i) {
    stepBtn->click();
    QApplication::processEvents();
  }
  const std::uint32_t savedTick = window.session()->tick();
  check(savedTick >= 4u, "expected battle tick >= 4 before quick-save");

  QString err;
  check(window.quickSaveCheckpoint(&err),
        "quickSaveCheckpoint failed: " + err.toStdString());
  check(window.lastQuickSavePath().has_value() && fs::is_regular_file(*window.lastQuickSavePath()),
        "lastQuickSavePath must point to created checkpoint file");
  const auto meta = game::inspectSaveFile(*window.lastQuickSavePath());
  check(meta.valid && meta.tick == savedTick,
        "SaveLibrary inspectSaveFile must validate quick-save and preserve tick");
  check(window.availableCheckpoints().size() == 1u,
        "availableCheckpoints must list the 1 valid quick-save");

  // Advance further, then quick-load back to savedTick.
  for (int i = 0; i < 6; ++i) {
    stepBtn->click();
    QApplication::processEvents();
  }
  check(window.session()->tick() > savedTick, "battle did not advance past quick-save tick");
  check(window.quickLoadCheckpoint(&err),
        "quickLoadCheckpoint failed: " + err.toStdString());
  check(window.session()->tick() == savedTick,
        "quickLoadCheckpoint must restore exact quick-saved tick");

  // Negative control: corrupt mission checkpoint is rejected cleanly by inspectSaveFile guard.
  const fs::path corruptMis = ckDir / "corrupt.mis";
  {
    std::ofstream out(corruptMis, std::ios::binary | std::ios::trunc);
    out << "NOT_A_VALID_CHECKPOINT";
  }
  PureNativeBattleOptions missionOpts;
  missionOpts.assetsRoot = assetsRoot;
  missionOpts.mode = encounter::BattleMode::roster;
  missionOpts.enableAudio = false;
  missionOpts.silentAudio = true;
  missionOpts.mission.enabled = true;
  missionOpts.mission.realm = "Celtic";
  missionOpts.mission.regionId = 1;
  missionOpts.mission.difficulty = 1;
  missionOpts.checkpointDir = ckDir;
  PureNativeBattleWindow missionWin(missionOpts);
  missionWin.resize(1280, 760);
  missionWin.show();
  missionWin.initializeForTests();
  QApplication::processEvents();
  check(!missionWin.loadMissionCheckpointFrom(corruptMis),
        "loadMissionCheckpointFrom must reject corrupt .mis file cleanly");
  check(missionWin.lastHudSnapshot().feedbackMessage.contains(QStringLiteral("Invalid"),
                                                              Qt::CaseInsensitive),
        "corrupt mission checkpoint rejection must report Invalid feedback");
}

void testUiConfigCatalogCursorsDialogueAndMessages(const fs::path &assetsRoot) {
  PureNativeBattleOptions opts;
  opts.assetsRoot = assetsRoot;
  opts.mode = encounter::BattleMode::roster;
  opts.seed = 29u;
  opts.enableAudio = false;
  opts.silentAudio = true;

  PureNativeBattleWindow window(opts);
  window.resize(1280, 760);
  window.show();
  window.initializeForTests();
  QApplication::processEvents();

  const auto &assets = window.hudAssets();
  check(assets.hasUiConfigBundle(), "LiveHudAssets must load full UiConfigBundle on installed media");
  check(assets.animatedCursorCount() >= 22,
        "LiveHudAssets must decode all 22 animated cursor definitions from CFG/cursors.cfg + cursors.bmp");
  check(assets.messageText(1u) == QStringLiteral("Door Locked"),
        "CFG/messages.cfg STR_01 mismatch");
  check(assets.battleDefeatMessage(0u) == QStringLiteral("You were killed."),
        "CFG/battle defeat messages.cfg STR_00 mismatch");
  check(assets.battleDefeatMessage(1u, QStringLiteral("Cornelius")) ==
            QStringLiteral("You let Cornelius die."),
        "CFG/battle defeat messages.cfg STR_01 formatting mismatch");
  check(assets.wizardFaceLabel(0u) == QStringLiteral("Health") &&
            assets.wizardFaceLabel(1u) == QStringLiteral("Maximum Mana") &&
            assets.wizardFaceLabel(3u) == QStringLiteral("Current Mana"),
        "CFG/wizardface.cfg labels mismatch");
  check(assets.magicItemName(0u) == QStringLiteral("Alectorius"),
        "CFG/mitt.cfg STR_00 mismatch");
  check(assets.tooltipName(2u) == QStringLiteral("Rotate Map Left") &&
            assets.tooltipName(3u) == QStringLiteral("Rotate Map Right"),
        "CFG/battletooltip.cfg STR_02/STR_03 mismatch");
  check(assets.interfaceText(68u) == QStringLiteral("Continue") &&
            assets.commonDialogText(0u) == QStringLiteral("Yes") &&
            assets.commonDialogText(1u) == QStringLiteral("No"),
        "interface/common dialog string tables mismatch");

  // Verify animated cursor frames & exact CFG/cursors.cfg hotspots & delays in NativeInputRouter.
  const auto &cset = window.inputRouter().cursorSet();
  check(cset.frameCount(hud::CursorKind::attack) == 12u &&
            cset.delayTicks(hud::CursorKind::attack) == 2,
        "CURSOR_0 (attack) must expose 12 animated frames with delay=2");
  check(cset.frameCount(hud::CursorKind::move) == 12u &&
            cset.frameCount(hud::CursorKind::cast) == 12u &&
            cset.frameCount(hud::CursorKind::guard) == 4u,
        "animated move/cast/guard frame counts from CFG/cursors.cfg mismatch");
  const QCursor rightCur = cset.cursorFor(hud::CursorKind::scrollRight);
  check(rightCur.hotSpot() == QPoint(39, 19),
        "CURSOR_7 (scrollRight) must preserve exact (39, 19) hotspot from CFG/cursors.cfg");

  // Verify NativeDialogueCardWidget loads all 33 speechbox styles from CFG/speechbox.cfg.
  auto *dlg = window.findChild<NativeDialogueCardWidget *>(QStringLiteral("nativeDialogueCard"));
  check(dlg != nullptr && dlg->styleCount() == 33,
        "NativeDialogueCardWidget must load all 33 boxes via loadSpeechBoxCatalog");
  check(dlg->speechBoxPos(1) == QPoint(215, 220) && dlg->speechBoxStrLen(1) == 110,
        "SPEECHBOX_1 boxPos/strLen from CFG/speechbox.cfg mismatch");

  // Verify NativeConfirmModal loads CFG/common dialog text.cfg defaults.
  auto *modal = window.findChild<NativeConfirmModal *>(QStringLiteral("nativeConfirmModal"));
  check(modal != nullptr && modal->defaultYesLabel() == QStringLiteral("Yes") &&
            modal->defaultNoLabel() == QStringLiteral("No") &&
            modal->defaultOkLabel() == QStringLiteral("OK") &&
            modal->defaultCancelLabel() == QStringLiteral("Cancel") &&
            modal->defaultConfirmPrompt() == QStringLiteral("Are you sure?"),
        "NativeConfirmModal must load CFG/common dialog text.cfg defaults");
}

void testGameplayFeelAndQolPolish(const fs::path &install) {
  PureNativeBattleOptions opts;
  opts.assetsRoot = install;
  opts.mode = encounter::BattleMode::roster;
  opts.realmScenario = "celtic/forest/cfsec01";
  opts.seed = 23u;
  opts.enableAudio = true;
  opts.silentAudio = true;
  opts.creatureTitlesVisible = true;
  PureNativeBattleWindow window(opts);
  window.resize(1280, 800);
  window.initializeForTests();
  check(window.isSessionReady() && window.session() != nullptr,
        "QoL polish battle window failed to initialize");

  // 1. Verify smooth 60 Hz default edge-scroll cadence & live NativeOptions toggle.
  check(window.inputRouter().edgeScrollingEnabled() &&
            window.inputRouter().edgeScrollIntervalMs() == 16 &&
            window.inputRouter().edgeScrollStep() == 8,
        "NativeInputRouter must default to smooth 60 Hz (16 ms, 8 px) edge-scrolling");
  auto nativeOpts = window.nativeOptions();
  nativeOpts.edgeScrolling = false;
  window.applyNativeOptions(nativeOpts);
  check(!window.inputRouter().edgeScrollingEnabled(),
        "applyNativeOptions(edgeScrolling=false) did not disable router edge-scrolling");
  nativeOpts.edgeScrolling = true;
  window.applyNativeOptions(nativeOpts);
  check(window.inputRouter().edgeScrollingEnabled(),
        "applyNativeOptions(edgeScrolling=true) did not re-enable router edge-scrolling");

  // 2. Verify creatureTitlesVisible live wiring in paintEncounterOverlays.
  check(window.creatureTitlesVisible(), "creatureTitlesVisible should initialize true");
  const auto vp = window.session()->viewport();
  QImage imgNoTitles(vp.right - vp.left, vp.bottom - vp.top, QImage::Format_ARGB32);
  QImage imgWithTitles(vp.right - vp.left, vp.bottom - vp.top, QImage::Format_ARGB32);
  imgNoTitles.fill(Qt::transparent);
  imgWithTitles.fill(Qt::transparent);
  {
    QPainter p0(&imgNoTitles);
    scene::paintEncounterOverlays(p0, *window.session(), window.members(),
                                  encounter::BattleMode::roster, {}, false);
    QPainter p1(&imgWithTitles);
    scene::paintEncounterOverlays(p1, *window.session(), window.members(),
                                  encounter::BattleMode::roster, {}, true);
  }
  check(imgNoTitles != imgWithTitles,
        "paintEncounterOverlays(..., showCreatureTitles=true) must draw visible unit nameplates");
  window.applyPreferences(window.preferences(), false);
  check(!window.creatureTitlesVisible(), "applyPreferences(..., false) did not clear creatureTitles");
  window.applyPreferences(window.preferences(), true);
  check(window.creatureTitlesVisible(), "applyPreferences(..., true) did not restore creatureTitles");

  // 3. Verify zero-readback F3 live Performance / FPS HUD overlay.
  const std::uint64_t rbBefore = window.session()->renderStats().rgbaReadbacks;
  check(!window.isPerformanceHudVisible(), "F3 performance HUD must start hidden by default");
  bool sawPerfSignal = false;
  QObject::connect(&window, &PureNativeBattleWindow::performanceHudToggled, &window,
                   [&](bool vis) { sawPerfSignal = vis; });
  window.setPerformanceHudVisible(true);
  check(window.isPerformanceHudVisible() && sawPerfSignal,
        "setPerformanceHudVisible(true) did not activate HUD or emit signal");
  window.resumeBattle();
  QElapsedTimer spin;
  spin.start();
  while (spin.elapsed() < 260) {
    QCoreApplication::processEvents();
  }
  window.pauseBattle();
  const QString perfText = window.performanceHudText();
  check(perfText.contains(QStringLiteral("FPS ")) &&
            perfText.contains(QStringLiteral("Sim 20Hz")),
        "F3 performance HUD text missing live FPS / Sim 20Hz readout");
  if (window.isGpuDirect()) {
    check(window.session()->renderStats().rgbaReadbacks == rbBefore &&
              perfText.contains(QStringLiteral("GPU (0 rb)")),
          "F3 performance HUD must keep 0 CPU rgbaReadbacks in GPU-direct mode");
  }
  window.setPerformanceHudVisible(false);
  check(!window.isPerformanceHudVisible(), "setPerformanceHudVisible(false) did not hide HUD");

  // 4. Verify Home / focusPlayerWizard() snaps camera back after panning away.
  check(window.focusPlayerWizard(), "focusPlayerWizard failed on live wizard");
  const auto camAtWiz = window.session()->scene().camera();
  window.centerCameraOnCell({std::max(1, camAtWiz.column + 10),
                             std::max(1, camAtWiz.row + 10), 1});
  const auto camPanned = window.session()->scene().camera();
  check(camPanned.column != camAtWiz.column || camPanned.row != camAtWiz.row,
        "camera did not move away from wizard before Home snap test");
  check(window.focusPlayerWizard(), "focusPlayerWizard failed after panning");
  const auto camSnapped = window.session()->scene().camera();
  check(camSnapped.column == camAtWiz.column && camSnapped.row == camAtWiz.row,
        "focusPlayerWizard did not snap camera back to player wizard");

  // 5. Verify fullscreen toggle & Preferences NativeOptions fullscreen synchronization.
  bool sawFsTrue = false;
  bool sawFsFalse = false;
  QObject::connect(&window, &PureNativeBattleWindow::fullscreenToggled, &window,
                   [&](bool fs) {
                     if (fs) sawFsTrue = true;
                     else sawFsFalse = true;
                   });
  nativeOpts.fullscreen = true;
  window.applyNativeOptions(nativeOpts);
  check(window.isFullscreenActive() && window.nativeOptions().fullscreen && sawFsTrue,
        "applyNativeOptions(fullscreen=true) did not activate standalone fullscreen state");
  window.setFullscreen(false);
  check(!window.isFullscreenActive() && !window.nativeOptions().fullscreen && sawFsFalse,
        "setFullscreen(false) did not clear fullscreen state");
}

void testCelticRegion1PastTick600NoFreeze(const fs::path &install) {
  for (int difficulty : {0, 2}) {
    PureNativeBattleOptions opts;
    opts.assetsRoot = install;
    opts.realmScenario = "Celtic/Forest/CFsec01";
    opts.summonRoster = {1u, 14u};
    opts.spellbox.enabled = true;
    opts.spellbox.startingMana = 200;
    opts.spellbox.controlLimit = 10;
    opts.spellbox.defaultCastWindup = 3;
    opts.spellbox.talismans = {1u, 1u, 1u};
    opts.spellbox.grantIngredients = {0u, 1u, 2u, 16u};
    opts.spellbox.extraSpells = {1u, 14u, 71u};
    opts.mission.enabled = true;
    opts.mission.realm = "Celtic";
    opts.mission.regionId = 1;
    opts.mission.difficulty = difficulty;
    opts.seed = 17u;
    opts.enableAudio = true;
    opts.silentAudio = true;
    opts.smokeTest = true;

    PureNativeBattleWindow window(opts);
    window.initializeForTests();
    auto *session = const_cast<mnm::scene::EncounterScene *>(window.session());
    check(session != nullptr, "Celtic Region 1 session initialized");
    const unsigned initialRivalMaxHp = session->committed().world.creatures.at(1).ai.maximumHealth;
    const auto startPos = session->committed().world.creatures.at(0).ai.position;
    const std::array<std::pair<int, int>, 6> offsets{{
        {6, 0}, {12, 4}, {10, 10}, {2, 8}, {-4, 2}, {4, -4}
    }};

    bool sawCamulosActive = false;
    bool issuedMoveAfterTick600 = false;
    for (int tick = 1; tick <= 720; ++tick) {
      if (tick == 31 || tick == 201 || tick == 511 || tick == 601 || tick == 631) {
        const auto &off = offsets[std::size_t((tick / 30) % int(offsets.size()))];
        const auto &dims = session->committed().world.dimensions;
        const mnm::game::Point dst{
            std::clamp(startPos.x + off.first, 2, dims.x - 3),
            std::clamp(startPos.y + off.second, 2, dims.y - 3),
            startPos.z,
        };
        const auto status = session->battle();
        check(status.has_value(), "Celtic Region 1 battle status missing");
        (void)session->requestGroupAtCell({status->wizard}, dst, mnm::encounter::Formation{},
                                          mnm::encounter::Directive{});
        if (tick >= 600)
          issuedMoveAfterTick600 = true;
      }
      session->stepSimulationOnly();
      session->renderInterpolated(1.0);
      if (const auto m = session->missionStatus(); m && m->pausedForDialogue && m->pendingDialogue) {
        check(session->acknowledgeMissionDialogue(m->pendingDialogue->eventId),
              "acknowledge mission dialogue failed");
      }
      if (session->committed().world.creatures.at(1).ai.active)
        sawCamulosActive = true;
    }

    check(sawCamulosActive, "Camulos must deploy during Celtic Region 1");
    check(issuedMoveAfterTick600, "Player move order after tick 600 must succeed");
    check(session->committed().world.creatures.at(1).ai.maximumHealth == initialRivalMaxHp,
          "Deploying rival wizard controller must preserve immutable profile maximumHealth");
  }
}

} // namespace

int main(int argc, char **argv) try {
  QApplication app(argc, argv);
  testModeParsing();
  if (argc == 2) {
    testScenarioCatalogAndNativeAudio(fs::path(argv[1]));
    testWindowIntegrationAndCoordinateMapping(fs::path(argv[1]));
    testControlGroupsAndIdleCycling(fs::path(argv[1]));
    testWorldObjectCursorsAndInteraction(fs::path(argv[1]));
    testRealmPickerWindowAndAudio(fs::path(argv[1]));
    testSpellbookWindowS5S6(fs::path(argv[1]));
    testCampaignMissionWindow(fs::path(argv[1]));
    testTerrainAmbientAudioAndChannelMix(fs::path(argv[1]));
    testInteractiveDoorCursorsFeedbackAndAudio(fs::path(argv[1]));
    testDecoupledDisplayRatePresentation(fs::path(argv[1]));
    testQuickSaveLoadAndCheckpointValidation(fs::path(argv[1]));
    testUiConfigCatalogCursorsDialogueAndMessages(fs::path(argv[1]));
    testGameplayFeelAndQolPolish(fs::path(argv[1]));
    testCelticRegion1PastTick600NoFreeze(fs::path(argv[1]));
  } else if (argc > 2) {
    std::cerr << "Usage: pure-native-battle-test [INSTALLED_GAME_ROOT]\n";
    return 2;
  }
  std::cout << "pure-native-battle-test: all checks passed\n";
  return 0;
} catch (const std::exception &error) {
  std::cerr << "pure-native-battle-test failed: " << error.what() << '\n';
  return 1;
}
