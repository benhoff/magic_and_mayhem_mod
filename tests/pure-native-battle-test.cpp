#include "../apps/qt-shell/pure_native_battle.hpp"
#include <QApplication>
#include <QComboBox>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QRubberBand>
#include <QTemporaryDir>
#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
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
  check(audio.playPe32SoundId(1024, 0, 0) && audio.lastSoundId() == 1023,
        "RBF-04: PE32 missing ID 1024 ('Creature shatter') must alias to 1023 ('Creature explode')");
  check(audio.playPe32SoundId(9998, 0, 0) && audio.lastSoundId() == 410,
        "Unaliased missing PE32 sound ID 9998 must fall back to 410 ('Generic impact')");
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

void testAudioParityPerSpellObjectAndCreatureActions(const fs::path &install) {
  mnm::shell::PureNativeBattleAudio audio;
  check(audio.start(install, true), "audio parity test: silent start failed");
  audio.setListener({10.0f, 10.0f, 0u, true, true});

  const mnm::shell::BattleAudioSnapshot::ActiveEventAnchor nearVisible{
      10.0f, 10.0f, false, true, std::int8_t(0)};
  auto hasPlayedSound = [&](std::int32_t expectedId) {
    const auto ids = audio.recentPlayedSoundIds();
    return std::find(ids.begin(), ids.end(), expectedId) != ids.end();
  };

  // 1. Per-spell authentic audio via activeExtendedEffects (no collapsing to 5 hardcoded IDs).
  struct SpellAudioExpectation {
    std::uint32_t spellId;
    mnm::command_session::NativeExtendedEffectKind kind;
    std::int32_t expectedSoundId;
    const char *label;
  };
  const std::vector<SpellAudioExpectation> kSpellChecks = {
      {58u, mnm::command_session::NativeExtendedEffectKind::persistentZone, 721, "Fire"},
      {35u, mnm::command_session::NativeExtendedEffectKind::persistentZone, 704, "Tangle Vine"},
      {65u, mnm::command_session::NativeExtendedEffectKind::persistentZone, 713, "Pestilence"},
      {68u, mnm::command_session::NativeExtendedEffectKind::persistentZone, 729, "Sloth"},
      {75u, mnm::command_session::NativeExtendedEffectKind::persistentZone, 729, "Tornado"},
      {76u, mnm::command_session::NativeExtendedEffectKind::persistentZone, 724, "Terror"},
      {77u, mnm::command_session::NativeExtendedEffectKind::persistentZone, 739, "Magic Mist"},
      {81u, mnm::command_session::NativeExtendedEffectKind::persistentZone, 715, "Judgement"},
      {70u, mnm::command_session::NativeExtendedEffectKind::totem, 743, "Guardian"},
      {91u, mnm::command_session::NativeExtendedEffectKind::totem, 727, "Totem of Fear"},
      {92u, mnm::command_session::NativeExtendedEffectKind::totem, 717, "Lorelei"},
      {88u, mnm::command_session::NativeExtendedEffectKind::bombardment, 903, "Storm Lightning"},
      {62u, mnm::command_session::NativeExtendedEffectKind::areaProjectile, 1026, "Super Fireball"},
      // AI-cast targeted buffs/debuffs & non-extended classic spells
      {44u, mnm::command_session::NativeExtendedEffectKind::targetedDebuff, 734, "Earthbind"},
      {46u, mnm::command_session::NativeExtendedEffectKind::targetedDebuff, 735, "Gorgon Stare"},
      {50u, mnm::command_session::NativeExtendedEffectKind::targetedDebuff, 730, "Lure"},
      {74u, mnm::command_session::NativeExtendedEffectKind::targetedBuff, 714, "Iron Skin"},
      {78u, mnm::command_session::NativeExtendedEffectKind::targetedBuff, 1031, "Scythian Bow"},
      {79u, mnm::command_session::NativeExtendedEffectKind::targetedDebuff, 719, "Lucifer Farewell"},
      {80u, mnm::command_session::NativeExtendedEffectKind::targetedDebuff, 716, "Levitate"},
      {82u, mnm::command_session::NativeExtendedEffectKind::targetedBuff, 718, "Haste"},
      {83u, mnm::command_session::NativeExtendedEffectKind::targetedBuff, 748, "Excalibur"},
      {84u, mnm::command_session::NativeExtendedEffectKind::targetedBuff, 750, "Ornithopter"},
      {85u, mnm::command_session::NativeExtendedEffectKind::targetedBuff, 712, "Invisibility"},
      {41u, mnm::command_session::NativeExtendedEffectKind::none, 732, "Cure (AI classic)"},
      {42u, mnm::command_session::NativeExtendedEffectKind::none, 705, "Blood Lust (AI classic)"},
      {73u, mnm::command_session::NativeExtendedEffectKind::none, 710, "Magic Sphere (AI classic)"},
  };
  for (std::size_t i = 0; i < kSpellChecks.size(); ++i) {
    const auto &sc = kSpellChecks[i];
    audio.advanceClockForTests(120u);
    audio.clearPlayedHistory();
    mnm::shell::BattleAudioSnapshot b, a;
    a.activeExtendedEffects.push_back(
        {std::uint32_t(i), 1u, sc.spellId, sc.kind, nearVisible});
    audio.observeTransition(b, a);
    check(hasPlayedSound(sc.expectedSoundId),
          std::string("Spell ") + sc.label + " (" + std::to_string(sc.spellId) +
              ") must play authentic sound ID " + std::to_string(sc.expectedSoundId));
    check(!audio.recentPlayedEvents().empty() &&
              audio.recentPlayedEvents().back().spellId == sc.spellId,
          std::string("Played event history must record spellId for ") + sc.label);
  }

  // Exact Chaos.exe 0x00495e5e (ET 0x2a Totem of Life bolt -> 754) & 0x00495e09 (ET 0x2e Guardian
  // Totem bolt -> 910); plus ET 0x0b (Holy Water) & ET 0x28 (Tangle Seed) burst de-duplication.
  {
    audio.advanceClockForTests(120u);
    audio.clearPlayedHistory();
    mnm::shell::BattleAudioSnapshot b, a;
    a.activeExtendedEffects.push_back(
        {20u, 1u, 69u, mnm::command_session::NativeExtendedEffectKind::castDelivery, nearVisible,
         0x2au});
    audio.observeTransition(b, a);
    check(hasPlayedSound(754),
          "ET 0x2a Totem of Life bolt (0x00495e5e) must play exact sound ID 754");
  }
  {
    audio.advanceClockForTests(120u);
    audio.clearPlayedHistory();
    mnm::shell::BattleAudioSnapshot b, a;
    a.activeExtendedEffects.push_back(
        {21u, 1u, 70u, mnm::command_session::NativeExtendedEffectKind::castDelivery, nearVisible,
         0x2eu});
    audio.observeTransition(b, a);
    check(hasPlayedSound(910),
          "ET 0x2e Guardian Totem bolt (0x00495e09) must play exact sound ID 910");
  }
  for (std::uint32_t burstType : {0x0bu, 0x28u}) {
    audio.advanceClockForTests(120u);
    audio.clearPlayedHistory();
    mnm::shell::BattleAudioSnapshot b, a;
    a.activeExtendedEffects.push_back(
        {22u, 1u, burstType == 0x0bu ? 18u : 35u,
         mnm::command_session::NativeExtendedEffectKind::terrainEdit, nearVisible, burstType});
    audio.observeTransition(b, a);
    check(audio.recentPlayedEvents().empty(),
          "ET 0x0b / ET 0x28 burst effects must not emit duplicate generic terrainEdit sounds");
  }

  // Exploding projectile impacts: Fireball (71), Super Fireball straight (89), and creature Fire Attack (99) -> 1026.
  for (std::uint32_t projSpell : {71u, 89u}) {
    audio.advanceClockForTests(120u);
    audio.clearPlayedHistory();
    mnm::shell::BattleAudioSnapshot b, a;
    b.activeExtendedEffects.push_back(
        {0u, 1u, projSpell, mnm::command_session::NativeExtendedEffectKind::areaProjectile,
         nearVisible});
    audio.observeTransition(b, a);
    check(hasPlayedSound(1026),
          "Exploding projectile spell " + std::to_string(projSpell) +
              " disappearance must play 1026 explosion sound");
  }
  {
    audio.advanceClockForTests(120u);
    audio.clearPlayedHistory();
    mnm::shell::BattleAudioSnapshot b, a;
    b.creatureProjectilesActive = 1u;
    b.activeCreatureProjectiles.push_back({0u, 1u, 99u, nearVisible, 8u, 0, true});
    audio.observeTransition(b, a);
    check(hasPlayedSound(1026),
          "Creature Fire Attack (99) disappearance must play 1026 explosion sound");
  }

  // 2. Per-object authentic audio for world objects (OBJECT_0..122).
  struct ObjectAudioExpectation {
    std::uint32_t objectType;
    mnm::command_session::NativeWorldObjectKind category;
    std::int32_t expectedSoundId;
    const char *label;
  };
  const std::vector<ObjectAudioExpectation> kObjectChecks = {
      {19u, mnm::command_session::NativeWorldObjectKind::manaArtifact, 1025, "Mana Sprite"},
      {50u, mnm::command_session::NativeWorldObjectKind::chest, 1046, "Treasure Chest"},
      {53u, mnm::command_session::NativeWorldObjectKind::manaArtifact, 808, "Spell Scroll"},
      {7u, mnm::command_session::NativeWorldObjectKind::manaArtifact, 747, "Gauntlet of Might"},
      {8u, mnm::command_session::NativeWorldObjectKind::manaArtifact, 712, "Cloak of Invisibility"},
      {9u, mnm::command_session::NativeWorldObjectKind::manaArtifact, 731, "Shifting Sands"},
      {10u, mnm::command_session::NativeWorldObjectKind::manaArtifact, 903, "Thor's Hammer"},
      {11u, mnm::command_session::NativeWorldObjectKind::manaArtifact, 745, "Campaniform Bell"},
      {12u, mnm::command_session::NativeWorldObjectKind::manaArtifact, 726, "Dragon's Teeth"},
      {13u, mnm::command_session::NativeWorldObjectKind::manaArtifact, 746, "Drum of Convocation"},
      {15u, mnm::command_session::NativeWorldObjectKind::manaArtifact, 749, "Glasses of Vision"},
      {17u, mnm::command_session::NativeWorldObjectKind::manaArtifact, 714, "Hex Pendant"},
      {18u, mnm::command_session::NativeWorldObjectKind::manaArtifact, 732, "Holy Water"},
      {21u, mnm::command_session::NativeWorldObjectKind::manaArtifact, 714, "Amulet of Protection"},
      {22u, mnm::command_session::NativeWorldObjectKind::manaArtifact, 705, "Talisman of Spite"},
      {24u, mnm::command_session::NativeWorldObjectKind::manaArtifact, 721, "Salamander Skin"},
      {26u, mnm::command_session::NativeWorldObjectKind::manaArtifact, 718, "Seven League Boots"},
      {27u, mnm::command_session::NativeWorldObjectKind::manaArtifact, 744, "Syrinx Pipes"},
      {58u, mnm::command_session::NativeWorldObjectKind::manaArtifact, 726, "Summon Champion of Chaos"},
      {60u, mnm::command_session::NativeWorldObjectKind::manaArtifact, 704, "Tangle Seed"},
      {0u, mnm::command_session::NativeWorldObjectKind::food, 1027, "Meat Eat"},
      {3u, mnm::command_session::NativeWorldObjectKind::food, 1027, "Fish Eat"},
      {4u, mnm::command_session::NativeWorldObjectKind::food, 1028, "Wine Drink"},
      {120u, mnm::command_session::NativeWorldObjectKind::manaArtifact, 745, "Quest Relic (Grail)"},
  };
  for (std::size_t i = 0; i < kObjectChecks.size(); ++i) {
    const auto &oc = kObjectChecks[i];
    audio.advanceClockForTests(120u);
    audio.clearPlayedHistory();
    mnm::shell::BattleAudioSnapshot b, a;
    b.worldObjectsActive = 1u;
    b.activeWorldObjects.push_back({std::uint32_t(i + 1u), oc.objectType, oc.category, nearVisible});
    a.itemsCollected = 1u; // combat.cpp also increments itemsCollected on worldObject consume
    audio.observeTransition(b, a);
    check(hasPlayedSound(oc.expectedSoundId),
          std::string("World object ") + oc.label + " (type " + std::to_string(oc.objectType) +
              ") must play authentic sound ID " + std::to_string(oc.expectedSoundId));
    check(!hasPlayedSound(1022),
          std::string("World object ") + oc.label +
              " must not redundantly play generic itemPickup 1022");
  }
  // Strategic item fallback (itemsCollected without a disappearing worldObject) still plays 1022.
  {
    audio.advanceClockForTests(120u);
    audio.clearPlayedHistory();
    mnm::shell::BattleAudioSnapshot b, a;
    a.itemsCollected = 1u;
    audio.observeTransition(b, a);
    check(hasPlayedSound(1022), "Strategic map item pickup must still play 1022 fallback");
  }

  // 3. Hellhound (8) & Phoenix (6) death explosion sound (1026).
  for (const auto [sp, expectedDeath] : std::array<std::pair<std::uint32_t, std::int32_t>, 2>{{
           {8u, 5}, {6u, 333},
       }}) {
    audio.advanceClockForTests(120u);
    audio.clearPlayedHistory();
    mnm::shell::BattleAudioSnapshot b, a;
    b.aliveBySpecies[sp] = 1u;
    b.lastSpeciesPos[sp] = nearVisible;
    b.activeCreatureHealth.push_back({2u, 20u, nearVisible, sp, 1});
    a.deaths = 1u;
    audio.observeTransition(b, a);
    check(hasPlayedSound(expectedDeath),
          "Species " + std::to_string(sp) + " death must play species death sound " +
              std::to_string(expectedDeath));
    check(hasPlayedSound(1026),
          "Species " + std::to_string(sp) + " death must also play 1026 explosion sound");
  }

  // 4. Faun (19) ranged attack (SPELL_97 -> 266 Faun pipes).
  {
    audio.advanceClockForTests(120u);
    audio.clearPlayedHistory();
    mnm::shell::BattleAudioSnapshot b, a;
    a.creatureProjectilesActive = 1u;
    a.activeCreatureProjectiles.push_back({0u, 1u, 97u, nearVisible, 19u, 0, true});
    audio.observeTransition(b, a);
    check(hasPlayedSound(266), "Faun (19) SPELL_97 Hypnotic Gaze must play Faun rangedAttack 266");
  }

  // 5. Melee attack swing (Hero 5 -> 279) alongside victim flinch (Redcap 10 -> 52).
  {
    audio.advanceClockForTests(120u);
    audio.clearPlayedHistory();
    mnm::shell::BattleAudioSnapshot b, a;
    mnm::shell::BattleAudioSnapshot::ActiveCreatureHealth hero;
    hero.slot = 2u;
    hero.health = 200u;
    hero.emitter = nearVisible;
    hero.speciesId = 5u;
    hero.owner = 0;
    hero.targetSlot = 3;
    mnm::shell::BattleAudioSnapshot::ActiveCreatureHealth redcap;
    redcap.slot = 3u;
    redcap.health = 100u;
    redcap.emitter = {11.0f, 10.0f, false, true, std::int8_t(0)};
    redcap.speciesId = 10u;
    redcap.owner = 1;
    b.activeCreatureHealth = {hero, redcap};
    redcap.health = 70u;
    a.activeCreatureHealth = {hero, redcap};
    a.hits = 1u;
    audio.observeTransition(b, a);
    check(hasPlayedSound(279), "Melee hit must play Hero attacker meleeAttack 279");
    check(hasPlayedSound(52), "Melee hit must play Redcap victim flinch 52");
  }

  // 5b. Creature ranged spells 101 (Paralysis Ray -> 384) and 102 (COC ranged -> 394)
  // must not be clamped down to 93 (Elf bow 415).
  {
    audio.advanceClockForTests(120u);
    audio.clearPlayedHistory();
    mnm::shell::BattleAudioSnapshot b, a;
    a.creatureProjectilesActive = 1u;
    a.activeCreatureProjectiles.push_back({1u, 1u, 102u, nearVisible, 23u, 0, true});
    audio.observeTransition(b, a);
    check(hasPlayedSound(394), "Champion of Chaos (23) SPELL_102 must play 394 (COC ranged combat)");
    check(!hasPlayedSound(415) && !hasPlayedSound(440) && !hasPlayedSound(441),
          "SPELL_102 must not fall back to Elf bow 415");
  }
  {
    audio.advanceClockForTests(120u);
    audio.clearPlayedHistory();
    mnm::shell::BattleAudioSnapshot b, a;
    a.creatureProjectilesActive = 1u;
    a.activeCreatureProjectiles.push_back({2u, 1u, 101u, nearVisible, 20u, 0, true});
    audio.observeTransition(b, a);
    check(hasPlayedSound(384), "Champion of Law (20) SPELL_101 must play 384 (COL ranged combat)");
  }

  // 5c. Wizard flinch must honor PE32 0x005708e0 voice stages (0..4) across all slots (>=2).
  for (const auto &[slot, sp, owner, expectedFlinch] :
       std::array<std::tuple<std::uint32_t, std::uint32_t, std::int32_t, std::int32_t>, 4>{{
           {0u, 24u, 0, 466},  // Mwiz flinch
           {0u, 25u, 0, 481},  // Owiz flinch
           {1u, 26u, 1, 1201}, // Fwiz flinch
           {3u, 0u, 2, 1101},  // Multi-wizard slot>=2 Ewiz flinch
       }}) {
    audio.advanceClockForTests(120u);
    audio.clearPlayedHistory();
    mnm::shell::BattleAudioSnapshot b, a;
    mnm::shell::BattleAudioSnapshot::ActiveCreatureHealth wiz;
    wiz.slot = slot;
    wiz.health = 200u;
    wiz.emitter = nearVisible;
    wiz.speciesId = sp;
    wiz.owner = owner;
    b.activeCreatureHealth = {wiz};
    wiz.health = 170u;
    a.activeCreatureHealth = {wiz};
    a.hits = 1u;
    audio.observeTransition(b, a);
    check(hasPlayedSound(expectedFlinch),
          "Wizard flinch must play PE32 voice-stage sound " + std::to_string(expectedFlinch));
  }

  // 6. Creature eat sound on food consumption (Centaur 2 -> 73, Dragon 18 -> 37).
  for (const auto [sp, expectedEat] : std::array<std::pair<std::uint32_t, std::int32_t>, 2>{{
           {2u, 73}, {18u, 37},
       }}) {
    audio.advanceClockForTests(120u);
    audio.clearPlayedHistory();
    mnm::shell::BattleAudioSnapshot b, a;
    b.worldObjectsActive = 1u;
    b.activeWorldObjects.push_back(
        {99u, 0u, mnm::command_session::NativeWorldObjectKind::food, nearVisible});
    mnm::shell::BattleAudioSnapshot::ActiveCreatureHealth eater;
    eater.slot = 4u;
    eater.health = 150u;
    eater.emitter = nearVisible;
    eater.speciesId = sp;
    eater.owner = 0;
    b.activeCreatureHealth.push_back(eater);
    a.activeCreatureHealth.push_back(eater);
    a.itemsCollected = 1u;
    audio.observeTransition(b, a);
    check(hasPlayedSound(expectedEat),
          "Species " + std::to_string(sp) + " consuming food must play species eat sound " +
              std::to_string(expectedEat));
  }

  // 7. Movement footfalls & wingbeats (Griffin 4 -> 515, Crocodile 17 wet -> 529, Biped grass -> 501).
  struct FootfallCheck {
    std::uint32_t speciesId;
    bool flying;
    mnm::audio::FootfallSurface surface;
    std::int32_t expectedSoundId;
    const char *label;
  };
  const std::vector<FootfallCheck> kFootfallChecks = {
      {4u, true, mnm::audio::FootfallSurface::grass, 515, "Griffin wingbeats"},
      {18u, true, mnm::audio::FootfallSurface::grass, 519, "Dragon wingbeats"},
      {17u, false, mnm::audio::FootfallSurface::wet, 529, "Crocodile water splash"},
      {5u, false, mnm::audio::FootfallSurface::grass, 501, "Hero grass footfall"},
  };
  for (const auto &fc : kFootfallChecks) {
    audio.advanceClockForTests(500u);
    audio.clearPlayedHistory();
    mnm::shell::BattleAudioSnapshot b, a;
    mnm::shell::BattleAudioSnapshot::ActiveCreatureHealth mover;
    mover.slot = 5u;
    mover.health = 120u;
    mover.emitter = nearVisible;
    mover.speciesId = fc.speciesId;
    mover.owner = 0;
    mover.motion = true;
    mover.flying = fc.flying;
    mover.surface = fc.surface;
    a.activeCreatureHealth.push_back(mover);
    audio.observeTransition(b, a);
    check(hasPlayedSound(fc.expectedSoundId),
          std::string(fc.label) + " must play sound ID " + std::to_string(fc.expectedSoundId));
  }

  // 8. Periodic idle bark after ~7.5s for visible living creature (Hero 5 -> 286).
  {
    audio.advanceClockForTests(8000u);
    audio.clearPlayedHistory();
    mnm::shell::BattleAudioSnapshot b, a;
    mnm::shell::BattleAudioSnapshot::ActiveCreatureHealth idleHero;
    idleHero.slot = 6u;
    idleHero.health = 200u;
    idleHero.emitter = nearVisible;
    idleHero.speciesId = 5u;
    idleHero.owner = 0;
    idleHero.motion = false;
    a.activeCreatureHealth.push_back(idleHero);
    audio.observeTransition(b, a);
    check(hasPlayedSound(286), "Idle visible Hero must emit idle bark 286 after ~7.5s");
  }

  // 8b. Simulation-tick gating: when simulationTick is present, large wall-clock advances
  // (e.g. slow software-GL/headless renders) must NOT fire spurious idle barks before 150 ticks,
  // and footfalls must follow the 6-tick simulation cadence (ignoring teleport relocations).
  {
    audio.clearPlayedHistory();
    mnm::shell::BattleAudioSnapshot base;
    base.simulationTick = 0u;
    mnm::shell::BattleAudioSnapshot::ActiveCreatureHealth idleHero;
    idleHero.slot = 6u;
    idleHero.health = 200u;
    idleHero.emitter = nearVisible;
    idleHero.speciesId = 5u;
    idleHero.owner = 0;
    idleHero.motion = false;
    base.activeCreatureHealth.push_back(idleHero);

    auto t25 = base;
    t25.simulationTick = 25u;
    audio.advanceClockForTests(20000u);
    audio.observeTransition(base, t25);
    check(!hasPlayedSound(286),
          "Large wall-clock advance with simulationTick=25 (<150) must NOT emit idle bark 286");

    auto t150 = t25;
    t150.simulationTick = 150u;
    audio.observeTransition(t25, t150);
    check(hasPlayedSound(286),
          "Advancing simulationTick to 150 must emit idle bark 286");

    // Teleport position jump (without motion flag) must NOT emit a spurious footfall.
    audio.clearPlayedHistory();
    auto tpBefore = t150;
    tpBefore.simulationTick = 151u;
    auto tpAfter = tpBefore;
    tpAfter.simulationTick = 152u;
    tpAfter.teleports = 1u;
    tpAfter.activeCreatureHealth[0].emitter.x += 8.0f;
    audio.observeTransition(tpBefore, tpAfter);
    check(!hasPlayedSound(501),
          "Teleport relocation must NOT emit a spurious grass footfall 501");

    // Simulation-tick footfall cadence: first step plays 502 (hard), next tick throttled, +6 plays.
    audio.clearPlayedHistory();
    auto walk1 = tpAfter;
    walk1.simulationTick = 160u;
    walk1.activeCreatureHealth[0].motion = true;
    walk1.activeCreatureHealth[0].surface = mnm::audio::FootfallSurface::hard;
    audio.observeTransition(tpAfter, walk1);
    check(hasPlayedSound(502),
          "First sim-tick walking step on hard ground must emit 502");

    audio.clearPlayedHistory();
    auto walk2 = walk1;
    walk2.simulationTick = 162u;
    audio.advanceClockForTests(5000u);
    audio.observeTransition(walk1, walk2);
    check(!hasPlayedSound(502),
          "Walking step only 2 sim ticks later must stay throttled despite wall-clock advance");

    auto walk3 = walk2;
    walk3.simulationTick = 166u;
    audio.observeTransition(walk2, walk3);
    check(hasPlayedSound(502),
          "Walking step 6 sim ticks later must emit 502 again");
  }

  // 9. End-to-end captureBattleAudioSnapshot -> observeTransition round-trip on Continuation state.
  {
    mnm::command_session::Continuation cBefore;
    cBefore.world.dimensions = {32, 32, 4};
    cBefore.native.wizards.emplace();

    // Add a living Faun (species 19) at (10,10,1) and a Chest (objectType 50) + Mana Sprite (19).
    mnm::reconstruction::combat::AutonomousCreature faun;
    faun.ai.slot = 0u;
    faun.ai.active = true;
    faun.ai.type = 19u;
    faun.ai.health = 100u;
    faun.ai.maximumHealth = 100u;
    faun.ai.owner = 0;
    faun.ai.position = {10, 10, 1};
    faun.ai.motion = false;
    cBefore.world.creatures.push_back(faun);
    cBefore.backend.assign(8u + cBefore.world.creatures.size() * 31u * 4u + 24u, 0u);
    std::copy_n("MNMECB01", 8, cBefore.backend.begin());

    mnm::command_session::NativeWorldObject chest;
    chest.active = true;
    chest.id = 1u;
    chest.objectType = 50u;
    chest.category = mnm::command_session::NativeWorldObjectKind::chest;
    chest.position = {10, 10, 1};
    cBefore.native.worldObjects.push_back(chest);

    const std::vector<std::uint8_t> allVisible(32u * 32u, 2u);
    const auto snapBefore =
        mnm::shell::captureBattleAudioSnapshot(cBefore, std::nullopt, &allVisible);
    check(snapBefore.activeWorldObjects.size() == 1u &&
              snapBefore.activeWorldObjects[0].objectType == 50u,
          "captureBattleAudioSnapshot must capture activeWorldObjects with exact objectType");

    auto cAfter = cBefore;
    // Consume chest, spawn Fire (58) extended effect, spawn Blood Lust (42) non-extended effect,
    // and launch Faun Hypnotic Gaze (97) projectile.
    cAfter.native.worldObjects[0].active = false;
    cAfter.native.wizards->strategic.itemsCollected = 1u;

    mnm::command_session::NativeWizardEffect fireEff;
    fireEff.active = true;
    fireEff.generation = 1u;
    fireEff.spell = 58u;
    mnm::command_session::NativeExtendedEffect fireEx;
    fireEx.kind = mnm::command_session::NativeExtendedEffectKind::persistentZone;
    fireEx.aim = {11, 10, 1};
    fireEff.extended = fireEx;
    cAfter.native.wizards->effects.push_back(fireEff);

    mnm::command_session::NativeWizardEffect bloodLustEff;
    bloodLustEff.active = true;
    bloodLustEff.generation = 2u;
    bloodLustEff.spell = 42u;
    bloodLustEff.cure.target = 0u;
    cAfter.native.wizards->effects.push_back(bloodLustEff);

    mnm::command_session::NativeCreatureProjectile gaze;
    gaze.active = true;
    gaze.generation = 1u;
    gaze.spell = 97u;
    gaze.attacker = 0u;
    cAfter.native.projectiles.push_back(gaze);

    const auto snapAfter =
        mnm::shell::captureBattleAudioSnapshot(cAfter, std::nullopt, &allVisible);
    check(snapAfter.activeExtendedEffects.size() == 2u,
          "captureBattleAudioSnapshot must capture both extended and non-extended wizard effects");
    check(snapAfter.activeCreatureProjectiles.size() == 1u &&
              snapAfter.activeCreatureProjectiles[0].hasAttacker &&
              snapAfter.activeCreatureProjectiles[0].attackerSpeciesId == 19u,
          "captureBattleAudioSnapshot must capture projectile attackerSpeciesId");

    audio.advanceClockForTests(120u);
    audio.clearPlayedHistory();
    audio.observeTransition(snapBefore, snapAfter);
    check(hasPlayedSound(1046), "Captured Chest consumption must play 1046");
    check(hasPlayedSound(721), "Captured Fire (58) effect must play 721");
    check(hasPlayedSound(705), "Captured non-extended Blood Lust (42) effect must play 705");
    check(hasPlayedSound(266), "Captured Faun (19) SPELL_97 projectile must play 266");

    // 10. Direct simulation-emitted cues (admitCast / applyCureEffect / updateProjectile)
    // captured via captureBattleAudioSnapshot and dispatched via observeTransition.
    cAfter.auxSessionId = 424242ull;
    const auto snapSimBefore =
        mnm::shell::captureBattleAudioSnapshot(cAfter, std::nullopt, &allVisible);
    mnm::encounter::recordSimulationCue(
        cAfter, {0u, 1u, mnm::encounter::SimulationCueKind::cast, 55u, 0u, 0u, {10, 10, 1}});
    mnm::encounter::recordSimulationCue(
        cAfter, {0u, 1u, mnm::encounter::SimulationCueKind::effectCue, 0x3f3u, 0u, 73u, {10, 10, 1}});
    mnm::encounter::recordSimulationCue(
        cAfter, {0u, 1u, mnm::encounter::SimulationCueKind::visibleDamage, 73u, 0u, 0u, {10, 10, 1}});
    const auto snapSimAfter =
        mnm::shell::captureBattleAudioSnapshot(cAfter, std::nullopt, &allVisible);
    check(snapSimAfter.simulationCueCursor > snapSimBefore.simulationCueCursor &&
              snapSimAfter.simulationCues.size() >= 3u,
          "captureBattleAudioSnapshot must capture simulation-emitted audio cues with monotonic cursor");
    audio.advanceClockForTests(200u);
    audio.clearPlayedHistory();
    audio.observeTransition(snapSimBefore, snapSimAfter);
    bool sawTeleportCue = false, sawCastFailCue = false, sawSphereImpactCue = false;
    for (const auto &ev : audio.recentPlayedEvents()) {
      if (ev.spellId == 55u)
        sawTeleportCue = true;
      if (ev.soundId == 1011 || ev.soundId == 1012 || ev.spellId == 0u)
        sawCastFailCue = true;
      if (ev.spellId == 73u)
        sawSphereImpactCue = true;
    }
    check(sawTeleportCue,
          "SimulationCueKind::cast for Teleport (55) must trigger spell cast sound");
    check(sawCastFailCue,
          "SimulationCueKind::effectCue(0x3f3) must trigger castFail sound");
    check(sawSphereImpactCue,
          "SimulationCueKind::visibleDamage for Magic Sphere (73) must trigger impact sound");
    (void)mnm::encounter::drainSimulationCues(cAfter);

    // 10b. Stage-1 live actionAudio cues (0x0050e7a0/0x0050f090/0x00570a90) and
    // 0x00570bd0 wizard voice-stage death SFX (496 Mwiz / 1202 Fwiz).
    {
      const auto snapActBefore =
          mnm::shell::captureBattleAudioSnapshot(cAfter, std::nullopt, &allVisible);
      mnm::encounter::recordSimulationCue(
          cAfter, {0u, 2u, mnm::encounter::SimulationCueKind::actionAudio, 54u, 0u, 0u, {10, 10, 1}});
      mnm::encounter::recordSimulationCue(
          cAfter, {0u, 2u, mnm::encounter::SimulationCueKind::actionAudio, 192u, 0u, 0u, {10, 10, 1}});
      mnm::encounter::recordSimulationCue(
          cAfter, {0u, 2u, mnm::encounter::SimulationCueKind::actionAudio, 419u, 0u, 0u, {10, 10, 1}});
      mnm::encounter::recordSimulationCue(
          cAfter, {0u, 2u, mnm::encounter::SimulationCueKind::actionAudio, 13u, 0u, 1u, {10, 10, 1}});
      mnm::encounter::recordSimulationCue(
          cAfter, {0u, 2u, mnm::encounter::SimulationCueKind::actionAudio, 23u, 0u, 1u, {10, 10, 1}});
      const auto snapActAfter =
          mnm::shell::captureBattleAudioSnapshot(cAfter, std::nullopt, &allVisible);
      audio.advanceClockForTests(200u);
      audio.clearPlayedHistory();
      audio.observeTransition(snapActBefore, snapActAfter);
      check(hasPlayedSound(54), "actionAudio direct cue must play Redcap cap-dip (54)");
      check(hasPlayedSound(192), "actionAudio direct cue must play Troll eat (192)");
      check(hasPlayedSound(419), "actionAudio direct cue must play Elf event-4 melee (419)");
      check(hasPlayedSound(350), "actionAudio species taunt must play Wraith taunt (350)");
      check(hasPlayedSound(391) && hasPlayedSound(398),
            "actionAudio species taunt must play Champion of Chaos dual sounds (391 + 398)");
      (void)mnm::encounter::drainSimulationCues(cAfter);

      // Wizard voice-stage death SFX (0x00570bd0): Mwiz (species 24, voice 1 -> 496) & Fwiz (26, voice 4 -> 1202).
      for (const auto [wizSp, wizVoice, expectedId] : std::array<std::tuple<std::uint32_t, std::uint8_t, std::int32_t>, 2>{{
               {24u, 1u, 496},
               {26u, 4u, 1202},
           }}) {
        mnm::shell::BattleAudioSnapshot wb, wa;
        wb.playerWizardAlive = true;
        wb.playerWizardPos = nearVisible;
        wb.playerWizardSpecies = wizSp;
        wb.playerWizardVoice = wizVoice;
        wa.playerWizardAlive = false;
        wa.deaths = 1u;
        audio.advanceClockForTests(200u);
        audio.clearPlayedHistory();
        audio.observeTransition(wb, wa);
        check(hasPlayedSound(expectedId),
              "0x00570bd0 wizard death must play voice-stage sound " + std::to_string(expectedId));
      }
    }

    // 11. Exact PE32 0x005107e7..0x00510860 footfall surface lookup (TTD offset 0xf0 + waterLevel).
    mnm::command_session::Continuation cFoot;
    cFoot.world.dimensions = {8, 8, 8};
    cFoot.native.cells.resize(8u * 8u * 8u);
    auto cellAt = [&](int x, int y, int z) -> auto & {
      return cFoot.native.cells[(std::size_t(z) * 8u + std::size_t(y)) * 8u + std::size_t(x)];
    };
    std::vector<mnm::reconstruction::TerrainValidityRecord> terrain(6u);
    auto setSurfaceCode = [&](std::size_t kind, std::uint32_t code) {
      constexpr std::size_t kOff = 0xf0u - 0xb1u;
      terrain[kind].unknown_b1[kOff + 0u] = std::byte(code & 0xffu);
      terrain[kind].unknown_b1[kOff + 1u] = std::byte((code >> 8) & 0xffu);
      terrain[kind].unknown_b1[kOff + 2u] = std::byte((code >> 16) & 0xffu);
      terrain[kind].unknown_b1[kOff + 3u] = std::byte((code >> 24) & 0xffu);
    };
    setSurfaceCode(1u, 1u); // grass
    setSurfaceCode(2u, 2u); // hard
    setSurfaceCode(3u, 3u); // marshy
    setSurfaceCode(4u, 4u); // wood
    setSurfaceCode(5u, 0u); // non-ground decoration (must fall back to z-1)

    // Dry grass at z=4 above waterLevel=3 with flags=0x2000 (roof/vis flag, NOT water) -> grass.
    cellAt(2, 2, 3).kind = 1u;
    cellAt(2, 2, 3).flags = 0x2000u;
    cellAt(2, 2, 4).kind = 5u;
    check(mnm::shell::inferFootfallSurface(cFoot, {2, 2, 4}, &terrain, 3u) ==
              mnm::audio::FootfallSurface::grass,
          "Dry grass at z=4 above waterLevel=3 with 0x2000 flag must resolve to grass, not wet/hard");
    // Tile below waterLevel=3 -> wet regardless of tile TTD surface code.
    cellAt(3, 3, 2).kind = 1u;
    check(mnm::shell::inferFootfallSurface(cFoot, {3, 3, 2}, &terrain, 3u) ==
              mnm::audio::FootfallSurface::wet,
          "Standing at z=2 below waterLevel=3 must resolve to wet");
    // Hard, marshy, and wood TTD codes at z=4.
    cellAt(4, 4, 3).kind = 2u;
    check(mnm::shell::inferFootfallSurface(cFoot, {4, 4, 4}, &terrain, 3u) ==
              mnm::audio::FootfallSurface::hard,
          "TTD[0xf0]==2 must resolve to hard");
    cellAt(5, 5, 3).kind = 3u;
    check(mnm::shell::inferFootfallSurface(cFoot, {5, 5, 4}, &terrain, 3u) ==
              mnm::audio::FootfallSurface::marshy,
          "TTD[0xf0]==3 must resolve to marshy");
    cellAt(6, 6, 3).kind = 4u;
    check(mnm::shell::inferFootfallSurface(cFoot, {6, 6, 4}, &terrain, 3u) ==
              mnm::audio::FootfallSurface::wood,
          "TTD[0xf0]==4 must resolve to wood");
  }

  // 9. PE32 TimerHUD::StartAlarmLoop (0x004de610): looping 1048 ('Timer') latch and teardown.
  audio.clearPlayedHistory();
  check(!audio.countdownAlarmActive(), "countdown alarm must start inactive");
  audio.setCountdownAlarmActive(true);
  check(audio.countdownAlarmActive(), "setCountdownAlarmActive(true) must latch alarm loop");
  const auto timerEventsFirst = audio.recentPlayedSoundIds();
  check(std::count(timerEventsFirst.begin(), timerEventsFirst.end(), 1048) == 1,
        "setCountdownAlarmActive(true) must emit sound 1048 ('Timer') once");
  audio.setCountdownAlarmActive(true);
  const auto timerEventsRepeat = audio.recentPlayedSoundIds();
  check(std::count(timerEventsRepeat.begin(), timerEventsRepeat.end(), 1048) == 1,
        "repeated setCountdownAlarmActive(true) while latched must be idempotent");
  audio.setCountdownAlarmActive(false);
  check(!audio.countdownAlarmActive(), "setCountdownAlarmActive(false) must stop alarm loop");
  audio.setCountdownAlarmActive(true);
  check(audio.countdownAlarmActive(), "countdown alarm must restart cleanly after stop");
  audio.clearLoops();
  check(!audio.countdownAlarmActive(), "clearLoops() must clear countdown alarm latch");

  audio.stop();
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

  // Verify a Brownie throwing a Stone (SPELL_94) in a real realm battle uses
  // authentic PE32 INDIRECTTHROW (type 5) parabolic ballistics, emits a visible
  // effectani.cfg sprite draw shaded by scene light (FXA_5 LightSourceAffected=TRUE),
  // and does NOT emit dynamic terrain illumination (FXA_5 LightSourceDiameter=0).
  {
    PureNativeBattleOptions stoneOpts;
    stoneOpts.assetsRoot = install;
    stoneOpts.mode = encounter::BattleMode::standard;
    stoneOpts.realmScenario = "Celtic/Plains/CPsec01";
    stoneOpts.summonRoster = {1u, 10u};
    stoneOpts.seed = 17;
    stoneOpts.enableAudio = true;
    stoneOpts.silentAudio = true;
    PureNativeBattleWindow stoneWin(stoneOpts);
    stoneWin.resize(1280, 760);
    stoneWin.show();
    stoneWin.initializeForTests();
    QApplication::processEvents();

    const auto &fxaCatalog = stoneWin.session()->effectTypeCatalog();
    check(!fxaCatalog.effects.empty(), "CPsec01 session must load effects.cfg catalog");
    const auto stoneFxa = render::resolveEffectRenderMetadata(5u, fxaCatalog, 16);
    check(stoneFxa.lightRadiusPixels == 0,
          "FXA_5 (INDIRECTTHROW / Stone) must have LightSourceDiameter == 0");
    check(stoneFxa.lightSourceAffected,
          "FXA_5 (INDIRECTTHROW / Stone) must have LightSourceAffected == TRUE");
    const auto arrowFxa = render::resolveEffectRenderMetadata(4u, fxaCatalog, 16);
    check(arrowFxa.lightRadiusPixels == 0 && arrowFxa.lightSourceAffected,
          "FXA_4 (DIRECTTHROW / Arrow) must have LightSourceDiameter == 0 and LightSourceAffected == TRUE");

    // Order the player-owned Brownie (owner 0, species 1) to a clear ranged-firing
    // vantage cell near the enemy Redcap (owner 1, species 10) via the HUD order
    // channel so it steps out from CFsec01 forest cover into clear ballistic LOS
    // and throws an authentic Brownie Stone (SPELL_94).
    std::optional<scene::SceneIdentity> brownieSid;
    std::optional<scene::SceneIdentity> redcapSid;
    {
      const auto &cInit = stoneWin.session()->committed();
      const auto profInit = stoneWin.session()->encounterProfile();
      std::optional<mnm::hud::UnitId> brownieHudId;
      std::optional<mnm::hud::CellCoord> redcapPos;
      for (unsigned i = 0; i < cInit.world.creatures.size(); ++i) {
        const auto &a = cInit.world.creatures[i].ai;
        if (!a.active || a.health == 0u || i >= cInit.generations.size() ||
            cInit.generations[i] == 0u) {
          continue;
        }
        if (a.owner == 0 && a.type == 1u && !brownieSid) {
          brownieSid = scene::SceneIdentity{game::Family::creature, i, cInit.generations[i]};
          brownieHudId = scene::toHudUnitId(*brownieSid);
        }
        if (a.owner != 0 && a.type == 10u && !redcapSid) {
          redcapSid = scene::SceneIdentity{game::Family::creature, i, cInit.generations[i]};
          redcapPos = mnm::hud::CellCoord{a.position.x, a.position.y, a.position.z};
        }
      }
      auto *stoneHud = stoneWin.findChild<mnm::hud::GameplayHudWidget *>();
      check(stoneHud != nullptr && brownieHudId.has_value() && redcapPos.has_value() &&
                profInit != nullptr,
            "CFsec01 Brownie vs Redcap battle must spawn both Brownie and Redcap with HUD");
      Q_EMIT stoneHud->rosterUnitClicked(*brownieHudId, false);
      QApplication::processEvents();
      bool orderedTowardRedcap = false;
      const auto dims = cInit.world.dimensions;
      const auto &brownieInit = cInit.world.creatures[brownieSid->slot];
      auto cellAtInit = [&](int x, int y, int z) -> const auto & {
        return cInit.native.cells.at(
            (std::size_t(z) * std::size_t(dims.y) + std::size_t(y)) * std::size_t(dims.x) +
            std::size_t(x));
      };
      // Collect open stand cells at ranged distance 4..7 with verified clear ballistic LOS
      // for SPELL_94 using each column's actual ground elevation (first air cell above ground),
      // sorted closest to Brownie so it reaches a >=4-tile firing lane cleanly.
      std::vector<mnm::hud::CellCoord> vantageCells;
      for (int radius = 4; radius <= 7; ++radius) {
        for (int dy = -radius; dy <= radius; ++dy) {
          for (int dx = -radius; dx <= radius; ++dx) {
            if (std::max(std::abs(dx), std::abs(dy)) != radius)
              continue;
            const int tx = redcapPos->x + dx;
            const int ty = redcapPos->y + dy;
            if (tx < 1 || tx >= dims.x - 1 || ty < 1 || ty >= dims.y - 1)
              continue;
            int standZ = -1;
            for (int z = 1; z < dims.z; ++z) {
              const auto &cell = cellAtInit(tx, ty, z);
              const auto &below = cellAtInit(tx, ty, z - 1);
              if (cell.kind == 0u && (cell.flags & 0x4000u) == 0u &&
                  cell.occupant == 0xffffu && below.kind != 0u &&
                  (below.flags & 0x4000u) == 0u) {
                standZ = z;
                break;
              }
            }
            if (standZ < 1)
              continue;
            const std::array<std::int32_t, 3> originSub{
                tx * 32 + brownieInit.aimXY,
                ty * 32 + brownieInit.aimXY,
                standZ * 16 + brownieInit.aimZ};
            if (!mnm::encounter::hasClearProjectileShotFrom(
                    cInit, *profInit, brownieSid->slot, redcapSid->slot, 94u, originSub, true)) {
              continue;
            }
            vantageCells.push_back(mnm::hud::CellCoord{tx, ty, standZ});
          }
        }
      }
      std::sort(vantageCells.begin(), vantageCells.end(),
                [&](const auto &a, const auto &b) {
                  const int da = std::abs(a.x - brownieInit.ai.position.x) +
                                 std::abs(a.y - brownieInit.ai.position.y);
                  const int db = std::abs(b.x - brownieInit.ai.position.x) +
                                 std::abs(b.y - brownieInit.ai.position.y);
                  return da < db;
                });
      for (const auto &vc : vantageCells) {
        Q_EMIT stoneHud->minimapOrderRequested(vc, false);
        QApplication::processEvents();
        if (stoneWin.lastHudSnapshot().feedbackMessage.contains(
                QStringLiteral("Ordered Move"))) {
          orderedTowardRedcap = true;
          break;
        }
      }
      check(orderedTowardRedcap,
            "Ordering Brownie toward a clear-LOS plateau cell near Redcap must succeed");
    }

    bool issuedAttackOnSight = false;
    bool sawStoneProjectile = false;
    bool sawStoneSpriteDraw = false;
    bool sawStoneBallisticArc = false;
    for (int t = 0; t < 360 && !(sawStoneSpriteDraw && sawStoneBallisticArc); ++t) {
      stoneWin.stepSimulationTicksForTests(1);
      const auto &c = stoneWin.session()->committed();
      if (!issuedAttackOnSight && brownieSid && redcapSid &&
          brownieSid->slot < c.world.creatures.size() &&
          redcapSid->slot < c.world.creatures.size() &&
          c.world.creatures[redcapSid->slot].ai.active &&
          c.world.creatures[redcapSid->slot].ai.health > 0u &&
          c.world.creatures[redcapSid->slot].ai.visible[0] != 0u) {
        const auto &bp = c.world.creatures[brownieSid->slot].ai.position;
        const auto &rp = c.world.creatures[redcapSid->slot].ai.position;
        const int chebDist = std::max(std::abs(bp.x - rp.x), std::abs(bp.y - rp.y));
        const auto profNow = stoneWin.session()->encounterProfile();
        if (chebDist >= 4 && profNow &&
            mnm::encounter::hasClearProjectileShot(
                c, *profNow, brownieSid->slot, redcapSid->slot, 94u)) {
          issuedAttackOnSight =
              const_cast<mnm::scene::EncounterScene *>(stoneWin.session())
                  ->requestGroupTarget({*brownieSid}, *redcapSid, false, false);
        }
      }
      const unsigned slotBase =
          c.native.wizards ? unsigned(c.native.wizards->effects.size()) : 0u;
      for (unsigned pi = 0; pi < c.native.projectiles.size(); ++pi) {
        const auto &pr = c.native.projectiles[pi];
        if (!pr.active || pr.spell != 94u)
          continue;
        sawStoneProjectile = true;
        check(pr.placement.type == 5u,
              "Stone (SPELL_94) projectile must use authentic PE32 EffectType 5 (INDIRECTTHROW)");
        float vz = 0.0f;
        std::memcpy(&vz, &pr.placement.parameters[18], sizeof(vz));
        const int originZ = int(pr.placement.parameters[15]);
        const int curZ = int(pr.placement.units[2]);
        if (vz > 0.0f && curZ > originZ)
          sawStoneBallisticArc = true;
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
      }
    }
    check(sawStoneProjectile,
          "Brownie vs Redcap battle did not fire a Brownie Stone (SPELL_94) within 360 ticks");
    check(sawStoneSpriteDraw,
          "Brownie Stone (SPELL_94) projectile must emit a visible effectani.cfg sprite draw");
    check(sawStoneBallisticArc,
          "Brownie Stone (SPELL_94) projectile must follow a parabolic arc rising above launch Z");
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

  // Click Summon Griffin -> enters targeted summon placement mode, then click nearby ground
  // to begin 4-tick cast windup & display hudCastWindup.
  // CFsec01 spawns the wizard beneath a z=10..11 canopy/roof; enable roof removal while
  // clicking the adjacent floor cell so pickGround hits the interior ground tile (clear
  // PE32 LOF_THROWCAST arc) instead of the overhead canopy.
  window.toggleRoofRemoval();
  QApplication::processEvents();
  griffinBtn->click();
  QApplication::processEvents();
  {
    const auto &c = window.session()->committed();
    const auto wp = c.world.creatures.at(0).ai.position;
    const auto dims = c.world.dimensions;
    bool placed = false;
    for (int r = 1; r <= 4 && !placed; ++r) {
      for (int dy = -r; dy <= r && !placed; ++dy) {
        for (int dx = -r; dx <= r && !placed; ++dx) {
          if (std::max(std::abs(dx), std::abs(dy)) != r)
            continue;
          const int cx = wp.x + dx;
          const int cy = wp.y + dy;
          if (cx < 1 || cx >= dims.x - 1 || cy < 1 || cy >= dims.y - 1)
            continue;
          if (const auto sp = window.session()->projectCellToScreen({cx, cy, wp.z})) {
            if (const auto wpt = window.toWidgetPoint(*sp)) {
              const auto roundTripScene = window.toScenePoint(*wpt);
              if (!roundTripScene)
                continue;
              const auto picked =
                  window.session()->pickGround(roundTripScene->x(), roundTripScene->y());
              if (!picked || std::abs(picked->z - wp.z) > 1)
                continue;
              QMouseEvent press(QEvent::MouseButtonPress, QPointF(*wpt), QPointF(*wpt),
                                Qt::RightButton, Qt::RightButton, Qt::NoModifier);
              QApplication::sendEvent(&window.viewport(), &press);
              QApplication::processEvents();
              if (window.session()->battle()->pendingCast.has_value())
                placed = true;
            }
          }
        }
      }
    }
    check(placed, "clicking ground after selecting Summon Griffin must begin S6 cast windup");
  }
  auto *windupWidget = window.findChild<QWidget *>("hudCastWindup");
  check(windupWidget != nullptr && windupWidget->isVisible(),
        "hudCastWindup did not appear during S6 cast windup");
  check(window.session()->battle()->pendingCast.has_value(),
        "pendingCast missing after placing Summon Griffin");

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

  // Step until the arcing THROWCAST summon orb lands and materializes the Griffin,
  // then verify its summon shimmer (PRINTFX_5 / PRT_SHIMMER_8) uses destination-pixel
  // CompositeMode::displace rather than re-blitting a second opaque creature copy.
  int griffinSlot = -1;
  auto findLiveGriffin = [&]() -> int {
    const auto &creatures = window.session()->committed().world.creatures;
    for (unsigned s = 0; s < creatures.size(); ++s) {
      if (creatures[s].ai.active && creatures[s].ai.health > 0 && creatures[s].ai.type == 4u)
        return int(s);
    }
    return -1;
  };
  for (int t = 0; t < 36; ++t) {
    griffinSlot = findLiveGriffin();
    if (griffinSlot >= 0 && window.session()->activePrintFxCount() > 0u)
      break;
    stepBtn->click();
    QApplication::processEvents();
  }
  griffinSlot = findLiveGriffin();
  check(griffinSlot >= 0, "Summoned Griffin must exist in live creatures");
  check(window.session()->activePrintFxCount() > 0u,
        "Newly summoned Griffin must activate PrintFX summon playback");
  const mnm::scene::SceneFrameEntry *summonedEntry = nullptr;
  for (const auto &entry : window.session()->frame().queue) {
    if (entry.actor && entry.actor->slot == unsigned(griffinSlot) && entry.draw.visible &&
        entry.draw.composite.mode != mnm::render::CompositeMode::projectedShadow) {
      summonedEntry = &entry;
      break;
    }
  }
  check(summonedEntry != nullptr,
        "Newly summoned Griffin body draw must be present in SceneFramePlan queue");
  check(summonedEntry->draw.composite.mode == mnm::render::CompositeMode::quarterSource &&
            !summonedEntry->draw.rowEffect.has_value(),
        "Summoned Griffin Pass 1 must fade in as translucent trans25 without rowEffect");
  bool sawDisplaceShimmer = false;
  for (const auto &cont : summonedEntry->continuations) {
    check(!cont.rowEffect.has_value(),
          "Summoned Griffin shimmer pass must not re-blit a duplicate creature via rowEffect/placeSource");
    if (cont.composite.mode == mnm::render::CompositeMode::displace) {
      check(cont.wholeOpaqueRunClipping && cont.composite.retainOutsideDisplacement &&
                cont.composite.rowPeriod > 0u && cont.composite.rowPeriod <= 16u,
            "Summoned Griffin displace shimmer pass must have valid wave parameters");
      sawDisplaceShimmer = true;
    }
  }
  check(sawDisplaceShimmer,
        "Summoned Griffin shimmer continuation must use CompositeMode::displace");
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

  // Step until Hermes's authentic parchment dialogue scroll appears in NativeDialogueCardWidget.
  auto *stepBtn = window.findChild<QPushButton *>("Step");
  auto *nativeDlg = window.dialogueCardWidget();
  auto *nativeDlgSkip = nativeDlg ? nativeDlg->findChild<QPushButton *>("nativeDialogueSkip") : nullptr;
  check(stepBtn != nullptr && nativeDlg != nullptr && nativeDlgSkip != nullptr,
        "NativeDialogueCardWidget controls missing");
  for (int t = 0; t < 130 && !nativeDlg->isVisible(); ++t) {
    stepBtn->click();
    QApplication::processEvents();
  }
  const auto dlgStatus = window.session()->missionStatus();
  check(nativeDlg->isVisible() && nativeDlg->activeEventId() != 0u && dlgStatus &&
            dlgStatus->pendingDialogue &&
            dlgStatus->pendingDialogue->action.speakerName == "Hermes" &&
            !dlgStatus->pendingDialogue->action.speech.empty(),
        "Hermes mission dialogue card did not appear in PureNativeBattleWindow");

  // Verify authentic animated Hermes sprite & all installed battlefield SPR sets loaded.
  {
    auto *mutSession = const_cast<scene::EncounterScene *>(window.session());
    check(mutSession->hasAuthenticHermesSprite(),
          "EncounterScene must load authentic Creatures/Hermes.spr + Hermes.ani");
    check(mutSession->hasAuthenticLordKingSprite(),
          "EncounterScene must load authentic Sprites/LordKing.spr + LordKing.ani");
    check(mutSession->hasAuthenticFlysSprite(),
          "EncounterScene must load authentic Sprites/flys.spr");
    check(mutSession->hasAuthenticSelcurSprite(),
          "EncounterScene must load authentic Sprites/selcur.spr");
    check(mutSession->loadedBodyPartSpeciesCount() == 26u,
          "EncounterScene must register all 26 Creatures/BodyParts/*.spr files");
    check(mutSession->activeBodyPartGibCount() > 0u,
          "Fireballed Redcap1_1 must spawn authentic BodyParts gibs");
    check(mutSession->artAtlas().markerFrames.size() >= 38u,
          "EncounterArtAtlas must load all 38 Sprites/markers.spr frames");
    check(mutSession->artAtlas().manaBlackSlices.size() == 128u &&
              mutSession->artAtlas().manaDullSlices.size() == 128u &&
              mutSession->artAtlas().manaYellowSlices.size() == 128u &&
              !mutSession->artAtlas().manaOrbIcon(60, 100, 15).isNull(),
          "EncounterArtAtlas must load 128-slice manablack/manadullyellow/manayellow SPRs");
    check(!mutSession->artAtlas().magicItemFrames.empty(),
          "EncounterArtAtlas must load Sprites/magico80.spr magic item frames");
    check(mutSession->hasActiveHermesVisual(),
          "Hermes dialogue must activate in-world animated Hermes sprite");
    const auto hermesTickBefore = mutSession->tick();
    const int hermesZ0 = mutSession->hermesFineZ();
    const QImage hermesFrame0 = mutSession->present();
    for (int k = 0; k < 16; ++k)
      mutSession->stepDialogueVisualsOnly();
    const QImage hermesFrame16 = mutSession->present();
    check(mutSession->tick() == hermesTickBefore,
          "Hermes dialogue animation must not advance simulation ticks");
    check(mutSession->hermesAnimTicks() >= 16u && mutSession->hermesFineZ() < hermesZ0,
          "Hermes must swoop down and cycle wingbeat frames while dialogue is paused");
    check(hermesFrame0 != hermesFrame16,
          "Hermes animation must visibly update rendered battlefield pixels");
    check(mutSession->isHermesPerched() && !mutSession->isHermesInFlight(),
          "Hermes must settle onto the ground and stop flapping once perched");
    const QImage hermesPerchedA = mutSession->present();
    for (int k = 0; k < 8; ++k)
      mutSession->stepDialogueVisualsOnly();
    const QImage hermesPerchedB = mutSession->present();
    check(hermesPerchedA == hermesPerchedB,
          "Hermes must remain still while perched during dialogue (no continual flapping)");
  }

  // Save mid-dialogue MNMMIS01 checkpoint and reload cleanly inside PureNativeBattleWindow.
  const auto cpPath = fs::temp_directory_path() / "mnm_battle_window_mission_cp.mnw";
  check(window.saveMissionCheckpointTo(cpPath), "saveMissionCheckpointTo failed");
  check(window.loadMissionCheckpointFrom(cpPath), "loadMissionCheckpointFrom failed");
  fs::remove(cpPath);
  QApplication::processEvents();
  check(nativeDlg->isVisible() && nativeDlg->activeEventId() != 0u &&
            window.session()->missionStatus() &&
            window.session()->missionStatus()->pendingDialogue &&
            window.session()->missionStatus()->pendingDialogue->action.speakerName == "Hermes",
        "Hermes dialogue card did not restore after MNMMIS01 reload");

  // Click Skip on NativeDialogueCardWidget -> acknowledges dialogue & unpauses mission.
  nativeDlgSkip->click();
  QApplication::processEvents();
  check(!nativeDlg->isVisible() && !window.session()->missionStatus()->pausedForDialogue,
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
    check(mutSession->hasActiveGroundOrderBeacon(),
          "Ordering ground movement must activate authentic Sprites/selcur.spr ground beacon");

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
      const auto &cam = mutSession->scene().camera();
      const unsigned view = cam.view;
      for (double alpha : {0.25, 0.5, 0.75, 1.0}) {
        mutSession->renderInterpolated(alpha);
        const auto sample = extractWizardDraw();
        if (!sample)
          continue;
        if (walking && !c.actions.motion.at(0).vertical &&
            c.actions.segments.at(0).cursor < c.actions.segments.at(0).count) {
          const auto &cur = wiz.ai.position;
          const auto &dst = c.actions.segments.at(0).route[c.actions.segments.at(0).cursor].position;
          const int expectedDepthX =
              ((view == 1u || view == 2u) ? std::min(cur.x, dst.x) : std::max(cur.x, dst.x)) * 32 + 16;
          const int expectedDepthY =
              (view < 2u ? std::max(cur.y, dst.y) : std::min(cur.y, dst.y)) * 32 + 16;
          const int expectedDepthZ = std::max(cur.z, dst.z) * 16;
          const int baseKey = reconstruction::spriteDepthKey(
              {expectedDepthX, expectedDepthY, expectedDepthZ, 6}, view);
          // Account for toroidal wrap-seam priority added by SceneSession::recompose()
          // when the viewport spans a map wrap boundary (0, wrapCol, wrapRow, or both).
          const int wrapCandidates[4] = {
              0,
              cam.wrapColumnPriority,
              cam.wrapRowPriority,
              cam.wrapColumnPriority + cam.wrapRowPriority,
          };
          int matchedWrap = 0;
          bool matchedKey = false;
          for (int wp : wrapCandidates) {
            if (sample->key == baseKey + wp) {
              matchedWrap = wp;
              matchedKey = true;
              break;
            }
          }
          const int curTerrainKey = reconstruction::spriteDepthKey(
              {cur.x * 32 + 16, cur.y * 32 + 16, cur.z * 16, matchedWrap}, view);
          const int dstTerrainKey = reconstruction::spriteDepthKey(
              {dst.x * 32 + 16, dst.y * 32 + 16, dst.z * 16, matchedWrap}, view);
          check(matchedKey,
                "Cornelius depth key drifted from PE32 depthCell while walking: got " +
                    std::to_string(sample->key) + " expected " + std::to_string(baseKey) +
                    " (+wrap " + std::to_string(cam.wrapColumnPriority) + "/" +
                    std::to_string(cam.wrapRowPriority) + ")");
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

  // Verify Summon Crocodile via HUD button enters targeting mode without shifting the viewport,
  // then placing it on a nearby ground cell deducts mana and spawns the creature near the click.
  const unsigned manaBefore = window.session()->battle()->mana;
  const QRect viewportBefore = window.viewport().geometry();
  auto *summonBtn = window.findChild<QPushButton *>("Summon Crocodile");
  check(summonBtn != nullptr && !summonBtn->icon().isNull(),
        "Summon Crocodile button missing or lacks installed SplIcons icon");
  summonBtn->click();
  QApplication::processEvents();
  check(window.lastHudSnapshot().aimingSpellId == std::optional<unsigned>(17u),
        "Clicking Summon Crocodile must enter ground targeting mode");
  check(window.session()->battle()->mana == manaBefore,
        "Clicking Summon Crocodile must wait for target placement before deducting mana");
  check(window.viewport().geometry() == viewportBefore,
        "Clicking Summon Crocodile must not shift or resize the game viewport");

  auto placeSummonNearWizard = [&](unsigned spellId, int preferDx, int preferDy) {
    const auto st = window.session()->battle();
    const auto wizPos = window.session()->committed().world.creatures.at(st->wizard.slot).ai.position;
    bool placed = false;
    mnm::game::Point clickedCell{};
    for (int r = 1; r <= 6 && !placed; ++r) {
      for (int dy = -r; dy <= r && !placed; ++dy) {
        for (int dx = -r; dx <= r && !placed; ++dx) {
          if (std::max(std::abs(dx), std::abs(dy)) != r)
            continue;
          const mnm::game::Point cell{wizPos.x + dx + preferDx, wizPos.y + dy + preferDy, wizPos.z};
          const auto sp = window.session()->projectCellToScreen(cell);
          if (!sp)
            continue;
          const auto wp = window.toWidgetPoint(*sp);
          if (!wp)
            continue;
          const auto picked = window.session()->pickGround(sp->x(), sp->y());
          if (!picked)
            continue;
          const unsigned beforeM = window.session()->battle()->mana;
          Q_EMIT const_cast<mnm::hud::NativeInputRouter &>(window.inputRouter())
              .aimClickRequested(spellId, *wp);
          QApplication::processEvents();
          if (window.session()->battle()->mana < beforeM ||
              window.session()->battle()->pendingCast.has_value()) {
            clickedCell = *picked;
            placed = true;
          }
        }
      }
    }
    check(placed, "Failed to place targeted summon on a valid ground cell near wizard");
    return clickedCell;
  };
  const auto placedCell = placeSummonNearWizard(17u, 2, 0);
  check(window.session()->battle()->mana < manaBefore, "Summon Crocodile did not deduct mana");
  check(window.viewport().geometry() == viewportBefore,
        "Completing Summon Crocodile must not shift or resize the game viewport");
  {
    // Verify Summon Crocodile launches an arcing THROWCAST projectile first, then lands and activates slot 6.
    const auto hasThrowInFlight = [&]() {
      const auto &st = window.session()->committed();
      if (!st.native.wizards)
        return false;
      for (const auto &ef : st.native.wizards->effects) {
        if (ef.active && ef.extended &&
            ef.extended->kind == mnm::command_session::NativeExtendedEffectKind::summonThrow &&
            ef.spell == 17u)
          return true;
      }
      return false;
    };
    check(hasThrowInFlight(),
          "Targeted Summon Crocodile must launch an arcing THROWCAST projectile before landing");
    int maxArcZ = 0;
    for (int t = 0; t < 24 && !window.session()->committed().world.creatures.at(6).ai.active; ++t) {
      if (const auto &ws = window.session()->committed().native.wizards) {
        for (const auto &ef : ws->effects) {
          if (ef.active && ef.extended &&
              ef.extended->kind == mnm::command_session::NativeExtendedEffectKind::summonThrow &&
              ef.placement.active)
            maxArcZ = std::max(maxArcZ, int(ef.placement.units[2]));
        }
      }
      window.stepSimulationTicksForTests(1);
    }
    check(maxArcZ > window.session()->committed().world.creatures.at(0).finePosition.z + 32,
          "Summon THROWCAST projectile must visibly arc overhead before landing");
    const auto &summoned = window.session()->committed().world.creatures.at(6);
    check(summoned.ai.active && summoned.ai.type == 17,
          "Targeted Summon Crocodile must activate dormant Crocodile slot 6 on landing");
    const int dClick = std::max(std::abs(summoned.ai.position.x - placedCell.x),
                                std::abs(summoned.ai.position.y - placedCell.y));
    check(dClick <= 3, "Targeted Summon Crocodile must spawn at or near the clicked ground cell");
  }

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
  check(window.session()->isHermesPerched() &&
            window.session()->hermesFineZ() == window.session()->hermesGroundFineZ(),
        "Opening Hermes dialogue card must perch Hermes landed on the ground");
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
  check(window.session()->isHermesDeparting(),
        "Clicking OK on Hermes dialogue card must trigger Hermes takeoff and fly-off");
  check(window.battleMusic() != nullptr && !window.battleMusic()->ducked(),
        "Dismissing dialogue card must restore unducked battle music");

  // Verify pure-Qt NativeConfirmModal opens on Restart in progress ("No" cancels, "Yes" restarts).
  const auto tickBeforeRestart = window.session()->tick();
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
  check(!window.confirmModalWidget()->modalActive() && window.session()->tick() == tickBeforeRestart,
        "Answering No on Restart modal must preserve battle tick");
  // Start battle loop before testing Restart "No" and Menu/Preferences round-trip resume.
  window.resumeBattle();
  check(window.isBattleRunning(), "resumeBattle must start standalone battle loop");
  restartBtn->click();
  QApplication::processEvents();
  check(window.confirmModalWidget()->modalActive() && !window.isBattleRunning(),
        "Restart modal must pause running battle");
  auto *noBtnRunning = window.confirmModalWidget()->findChild<QPushButton *>("nativeModalButton1");
  check(noBtnRunning != nullptr, "nativeModalButton1 missing on running Restart modal");
  noBtnRunning->click();
  QApplication::processEvents();
  check(!window.confirmModalWidget()->modalActive() && window.isBattleRunning(),
        "Answering No on Restart modal must resume running battle");

  restartBtn->click();
  QApplication::processEvents();
  yesBtn->click();
  QApplication::processEvents();
  check(!window.confirmModalWidget()->modalActive() && window.session()->tick() == 0,
        "Answering Yes on Restart modal must restart battle to tick 0");

  // Verify standalone in-battle MiniMenuWidget + PreferencesWidget live preview, apply/cancel,
  // and automatic resume of a running battle (plus preservation of manual pause).
  window.resumeBattle();
  check(window.isBattleRunning(), "battle must be running before opening standalone MiniMenu");
  auto *menuBtn = window.findChild<QPushButton *>("battleMenuButton");
  check(menuBtn != nullptr, "battleMenuButton missing from PureNativeBattleWindow");
  menuBtn->click();
  QApplication::processEvents();
  check(window.miniMenuWidget() != nullptr && !window.miniMenuWidget()->isHidden() &&
            !window.isBattleRunning(),
        "Clicking Menu must pause battle and open standalone MiniMenuWidget");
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
  check(window.miniMenuWidget()->isHidden() && window.isBattleRunning(),
        "MiniMenu Cancel must resume standalone battle loop after Preferences changes");

  // Manual pause must remain paused after opening and closing MiniMenu.
  window.pauseBattle();
  check(!window.isBattleRunning(), "pauseBattle must stop standalone battle loop");
  menuBtn->click();
  QApplication::processEvents();
  Q_EMIT window.miniMenuWidget()->actionRequested(MiniMenuWidget::Action::Cancel);
  QApplication::processEvents();
  check(window.miniMenuWidget()->isHidden() && !window.isBattleRunning(),
        "MiniMenu Cancel must preserve manual pause in standalone battle");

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

  auto *summonCrocBtn = window.findChild<QPushButton *>("Summon Crocodile");
  auto *summonFaunBtn = window.findChild<QPushButton *>("Summon Faun");
  check(summonCrocBtn != nullptr, "Summon Crocodile button missing");
  check(summonFaunBtn != nullptr, "Summon Faun button missing");
  const QRect cgViewportBefore = window.viewport().geometry();
  auto summonAtNearbyGround = [&](QPushButton *btn, unsigned spellId, int biasDx, int biasDy) {
    btn->click();
    QApplication::processEvents();
    const auto st = window.session()->battle();
    const auto wizPos = window.session()->committed().world.creatures.at(st->wizard.slot).ai.position;
    bool placed = false;
    for (int r = 1; r <= 6 && !placed; ++r) {
      for (int dy = -r; dy <= r && !placed; ++dy) {
        for (int dx = -r; dx <= r && !placed; ++dx) {
          if (std::max(std::abs(dx), std::abs(dy)) != r)
            continue;
          const auto sp = window.session()->projectCellToScreen(
              {wizPos.x + dx + biasDx, wizPos.y + dy + biasDy, wizPos.z});
          if (!sp)
            continue;
          const auto wp = window.toWidgetPoint(*sp);
          if (!wp)
            continue;
          const unsigned beforeM = window.session()->battle()->mana;
          Q_EMIT const_cast<mnm::hud::NativeInputRouter &>(window.inputRouter())
              .aimClickRequested(spellId, *wp);
          QApplication::processEvents();
          if (window.session()->battle()->mana < beforeM)
            placed = true;
        }
      }
    }
    check(placed, "Failed to place targeted summon in control-group test");
  };
  summonAtNearbyGround(summonCrocBtn, 17u, 2, 0);
  summonAtNearbyGround(summonFaunBtn, 19u, -2, 0);
  // Step simulation ticks so both arcing THROWCAST summon orbs land cleanly.
  for (int t = 0; t < 24 && window.lastHudSnapshot().idleCreatureCount < 2u; ++t) {
    window.stepSimulationTicksForTests(1);
    QApplication::processEvents();
  }
  check(window.viewport().geometry() == cgViewportBefore,
        "Spawning first idle creatures must not shift or resize the game viewport");

  const auto idleInitial = window.lastHudSnapshot().idleCreatureCount;
  check(idleInitial >= 2u, "expected at least 2 idle friendly creatures after summoning");

  auto *idleBtn = window.findChild<QPushButton *>("hudIdleCreaturesButton");
  auto *idleOverlayBtn = window.findChild<QPushButton *>("findIdleCreature");
  auto *idleFeedbackLbl = window.findChild<QLabel *>("idleCreatureFeedback");
  auto *group1Btn = window.findChild<QPushButton *>("hudControlGroup_1");
  auto *group2Btn = window.findChild<QPushButton *>("hudControlGroup_2");
  auto *wizardFocusBtn = window.findChild<QPushButton *>("hudFocusWizard");
  auto *hudWidget = window.findChild<mnm::hud::GameplayHudWidget *>();
  check(idleBtn != nullptr && idleOverlayBtn != nullptr && idleFeedbackLbl != nullptr &&
            group1Btn != nullptr && group2Btn != nullptr &&
            wizardFocusBtn != nullptr && hudWidget != nullptr,
        "expected HUD control-group and idle-creature widgets");
  check(idleBtn->isVisible() &&
            idleBtn->text() == QStringLiteral("Idle (%1)").arg(idleInitial),
        "hudIdleCreaturesButton must display live idle creature count");
  check(idleOverlayBtn->isVisible() && idleOverlayBtn->isEnabled() &&
            idleOverlayBtn->text() == QStringLiteral("Idle: %1  (F2)").arg(idleInitial),
        "findIdleCreature top-right overlay button must display live idle count");
  check(group1Btn->isHidden(), "unassigned control group chip must stay hidden");

  // Click top-right Idle overlay button -> selects first idle creature and shows feedback pill.
  idleOverlayBtn->click();
  QApplication::processEvents();
  check(window.members().size() == 1, "idle overlay button must select one idle creature");
  check(idleFeedbackLbl->isVisible() && idleFeedbackLbl->text().endsWith(QStringLiteral(" selected")),
        "idle overlay button click must reveal transient '<Creature> selected' feedback");
  const auto firstCreature = window.members().front();

  // Ctrl+1 via NativeInputRouter assigns firstCreature to Group 1.
  QKeyEvent ctrl1(QEvent::KeyPress, Qt::Key_1, Qt::ControlModifier);
  QApplication::sendEvent(&window, &ctrl1);
  QApplication::processEvents();
  check(window.lastHudSnapshot().controlGroupCounts[0] == 1u &&
            window.lastHudSnapshot().activeControlGroup == 1 &&
            group1Btn->isVisible() && group1Btn->text() == QStringLiteral("[1] 1"),
        "Ctrl+1 must assign selection to group 1 and reveal [1] 1 HUD chip");

  // F2 via NativeInputRouter cycles to a second distinct idle creature.
  QKeyEvent f2Key(QEvent::KeyPress, Qt::Key_F2, Qt::NoModifier);
  QApplication::sendEvent(&window, &f2Key);
  QApplication::processEvents();
  check(window.members().size() == 1 && !(window.members().front() == firstCreature),
        "F2 must cycle to the next distinct idle friendly creature");
  const auto secondCreature = window.members().front();

  // Tab via NativeInputRouter wraps back to firstCreature.
  QKeyEvent tabKey(QEvent::KeyPress, Qt::Key_Tab, Qt::NoModifier);
  QApplication::sendEvent(&window, &tabKey);
  QApplication::processEvents();
  check(window.members().size() == 1 && window.members().front() == firstCreature,
        "Tab must continue cycling idle friendly creatures");
  // Restore secondCreature selection for the Ctrl+Shift+1 append check below.
  QApplication::sendEvent(&window, &f2Key);
  QApplication::processEvents();
  check(window.members().size() == 1 && window.members().front() == secondCreature,
        "F2 must return to secondCreature");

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
  check(window.viewport().geometry() == cgViewportBefore,
        "Selecting 2 creatures must not resize or shift the game viewport");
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
  check(window.viewport().geometry() == cgViewportBefore,
        "Switching from 2 selected creatures to 1 wizard must not resize or shift the game viewport");
  group1Btn->click();
  QApplication::processEvents();
  check(window.members().size() == 2 && window.lastHudSnapshot().activeControlGroup == 1,
        "clicking hudControlGroup_1 chip must recall group 1");
  check(window.viewport().geometry() == cgViewportBefore,
        "Recalling 2-creature control group must not resize or shift the game viewport");

  // Enemy units cannot be assigned to player control groups.
  // Disable FOW temporarily so an enemy unit is visible in the HUD snapshot for the rejection test.
  auto *cgSess = const_cast<mnm::scene::EncounterScene *>(window.session());
  const bool prevFow = cgSess->inWorldFogOfWar();
  cgSess->setInWorldFogOfWar(false);
  wizardFocusBtn->click();
  QApplication::processEvents();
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
  cgSess->setInWorldFogOfWar(prevFow);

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
          // Ensure the stand's projected hover point is not occluded by an existing actor sprite
          // (e.g., directly north behind the wizard's head in isometric projection).
          if (const auto sp = window.session()->projectCellToScreen({q.x, q.y, q.z})) {
            if (window.session()->pickActor(int(std::lround(sp->x())),
                                            int(std::lround(sp->y() - 6.0))).has_value())
              continue;
          }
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

void testConsecutiveSummonKeepsArmed(const fs::path &install) {
  PureNativeBattleOptions opts;
  opts.assetsRoot = install;
  opts.realmScenario = "spellbook:CFsec01";
  opts.mode = encounter::BattleMode::roster;
  opts.commander = true;
  opts.enableAudio = false;
  opts.seed = 29;
  opts.spellbox.enabled = true;
  opts.spellbox.startingMana = 350;
  opts.spellbox.controlLimit = 12;
  opts.spellbox.defaultCastWindup = 3;
  opts.spellbox.talismans = {2u, 2u, 2u};
  opts.spellbox.extraSpells = {14u, 38u, 71u}; // Summon Zombie (14) + Bury (38) + Fireball (71)

  PureNativeBattleWindow window(opts);
  window.resize(1280, 760);
  window.show();
  window.initializeForTests();
  QApplication::processEvents();
  check(window.isSessionReady(), "consecutive summon test battle failed to initialize");

  auto *zombieBtn = window.findChild<QPushButton *>("Summon Zombie");
  check(zombieBtn != nullptr && zombieBtn->isEnabled(),
        "Summon Zombie button missing or disabled");

  // Verify authentic 128-slice mana orb covers all 4 quadrants without clipping and matches
  // Chaos.exe 0x4c5ab0 3-band color differentiation (idle vs affordable vs exact vs unaffordable).
  {
    const auto &atlas = window.session()->artAtlas();
    const QImage orbIdle = atlas.manaOrbIcon(60, 100, 0);
    const QImage orbPreview = atlas.manaOrbIcon(60, 100, 16);
    const QImage orbExact = atlas.manaOrbIcon(16, 100, 16);
    const QImage orbShort = atlas.manaOrbIcon(12, 100, 16);
    check(!orbIdle.isNull() && orbIdle.width() >= 120 && orbIdle.height() >= 120,
          "authentic 128-slice mana orb must cover full ring extents");
    auto hasOpaqueIn = [](const QImage &img, QRect r) {
      for (int y = r.top(); y <= r.bottom(); ++y)
        for (int x = r.left(); x <= r.right(); ++x)
          if (qAlpha(img.pixel(x, y)) > 16)
            return true;
      return false;
    };
    const int w = orbIdle.width(), h = orbIdle.height();
    check(hasOpaqueIn(orbIdle, QRect(w / 2 - 12, 0, 24, 30)) &&
              hasOpaqueIn(orbIdle, QRect(w - 30, h / 2 - 12, 30, 24)) &&
              hasOpaqueIn(orbIdle, QRect(w / 2 - 12, h - 30, 24, 30)) &&
              hasOpaqueIn(orbIdle, QRect(0, h / 2 - 12, 30, 24)),
          "128-slice mana orb must render all 4 quadrants without clipping");
    check(orbIdle != orbPreview,
          "selecting a spell must visibly darken cost slices in the 128-slice mana orb");
    check(orbExact != orbShort,
          "exact-mana preview (1 bright slice) must visually differ from insufficient mana (all dull)");
  }

  auto *manaOrbWidget = window.hud().manaOrb();
  auto *manaLbl = window.findChild<QLabel *>("hudWizardMana");
  auto *manaBar = window.findChild<mnm::hud::ManaPreviewBar *>("hudWizardManaBar");
  check(manaOrbWidget != nullptr && manaOrbWidget->isVisible() && manaOrbWidget->usingAuthenticOrb(),
        "hudWizardManaOrb must be visible and backed by authentic 128-slice mana SPRs");
  check(manaLbl != nullptr && manaBar != nullptr, "hudWizardMana label/bar missing");
  check(manaOrbWidget->previewCost() == 0u && manaBar->previewCost() == 0u,
        "mana preview cost must be 0 before selecting a spell");
  const QRect viewportBeforeArm = window.viewport().geometry();

  // CFsec01 spawns the wizard beneath a z=10..11 canopy/roof; enable roof removal so
  // consecutive summon right-clicks target open interior floor tiles with clear PE32
  // LOF_THROWCAST arcs instead of throwing across the overhead canopy.
  window.toggleRoofRemoval();
  QApplication::processEvents();

  // Select Summon Zombie ONCE.
  zombieBtn->click();
  QApplication::processEvents();
  check(window.lastHudSnapshot().aimingSpellId == std::optional<unsigned>(14u),
        "Selecting Summon Zombie must arm spell 14");
  check(window.viewport().geometry() == viewportBeforeArm,
        "Arming Summon Zombie with mana preview must not shift viewport geometry");
  const unsigned zombieCost = manaOrbWidget->previewCost();
  const unsigned manaAtArm = window.session()->battle()->mana;
  check(zombieCost > 0u && manaOrbWidget->remainingAfterCast() == manaAtArm - zombieCost &&
            manaOrbWidget->hasEnoughMana() && manaBar->previewCost() == zombieCost &&
            manaLbl->text().contains(QStringLiteral("%1 left").arg(manaAtArm - zombieCost)),
        "Selecting Summon Zombie must show authentic mana cost & remaining-mana feedback in HUD");

  std::vector<mnm::game::Point> usedSummonCells;
  auto findGroundWidgetPoint = [&](int preferDx, int preferDy) -> QPoint {
    const auto &committed = window.session()->committed();
    const auto st = window.session()->battle();
    const auto wp = committed.world.creatures.at(st->wizard.slot).ai.position;
    const auto dims = committed.world.dimensions;
    auto isOpenSummonGround = [&](const mnm::game::Point &pt) -> bool {
      if (pt.x < 1 || pt.x >= dims.x - 1 || pt.y < 1 || pt.y >= dims.y - 1 ||
          pt.z < 1 || pt.z + 1 >= dims.z)
        return false;
      const auto cellAt = [&](int z) -> const auto & {
        return committed.native.cells[
            (static_cast<std::size_t>(z) * static_cast<std::size_t>(dims.y) +
             static_cast<std::size_t>(pt.y)) *
                static_cast<std::size_t>(dims.x) +
            static_cast<std::size_t>(pt.x)];
      };
      const auto &cur = cellAt(pt.z);
      const auto &above = cellAt(pt.z + 1);
      // Require an unoccupied ground tile with open air above (avoid clicking
      // solid cliff/tree wall faces that RBF-07 wall-summon guard rejects).
      return cur.occupant == 0xffffu && (cur.flags & 0x4003u) == 0u &&
             above.kind == 0u && above.occupant == 0xffffu &&
             (above.flags & 0x4003u) == 0u;
    };
    for (int r = 1; r <= 5; ++r) {
      for (int dy = -r; dy <= r; ++dy) {
        for (int dx = -r; dx <= r; ++dx) {
          if (std::max(std::abs(dx), std::abs(dy)) != r)
            continue;
          const int cx = wp.x + dx + preferDx;
          const int cy = wp.y + dy + preferDy;
          if (cx < 1 || cx >= dims.x - 1 || cy < 1 || cy >= dims.y - 1)
            continue;
          if (const auto sp = window.session()->projectCellToScreen({cx, cy, wp.z})) {
            if (const auto picked = window.session()->pickGround(sp->x(), sp->y());
                picked && picked->x == cx && picked->y == cy &&
                std::abs(picked->z - wp.z) <= 1 && isOpenSummonGround(*picked) &&
                std::find(usedSummonCells.begin(), usedSummonCells.end(), *picked) ==
                    usedSummonCells.end()) {
              if (const auto wpt = window.toWidgetPoint(*sp)) {
                usedSummonCells.push_back(*picked);
                return *wpt;
              }
            }
          }
        }
      }
    }
    throw std::runtime_error("No valid ground cell near wizard for consecutive summon test");
  };

  auto countPlayerZombies = [&]() {
    unsigned count = 0u;
    for (const auto &cr : window.session()->committed().world.creatures) {
      if (cr.ai.active && cr.ai.health > 0 && cr.ai.owner == 0 && cr.ai.type == 14u)
        ++count;
    }
    return count;
  };
  check(countPlayerZombies() == 0u, "expected 0 player zombies initially");

  // Summon 3 Zombies in a row via right-click without reselecting Summon Zombie (Chaos.exe 0x004fdad0).
  const std::array<std::pair<int, int>, 3> offsets = {{{1, 0}, {-1, 0}, {0, 1}}};
  for (std::size_t i = 0; i < offsets.size(); ++i) {
    const QPoint pt = findGroundWidgetPoint(offsets[i].first, offsets[i].second);
    QMouseEvent press(QEvent::MouseButtonPress, QPointF(pt), QPointF(pt), Qt::RightButton,
                      Qt::RightButton, Qt::NoModifier);
    QApplication::sendEvent(&window.viewport(), &press);
    QApplication::processEvents();
    check(window.session()->battle()->pendingCast.has_value() &&
              window.session()->battle()->pendingCast->spellId == 14u,
          "Summon Zombie right-click #" + std::to_string(i + 1) + " must start cast windup");
    check(window.lastHudSnapshot().aimingSpellId == std::optional<unsigned>(14u),
          "Summon Zombie must stay armed immediately after right-click #" + std::to_string(i + 1));

    // Right-clicking again while still channeling windup must be rejected cleanly without cancelling aim.
    if (i == 0u) {
      QMouseEvent overlapPress(QEvent::MouseButtonPress, QPointF(pt), QPointF(pt), Qt::RightButton,
                               Qt::RightButton, Qt::NoModifier);
      QApplication::sendEvent(&window.viewport(), &overlapPress);
      QApplication::processEvents();
      check(window.lastHudSnapshot().aimingSpellId == std::optional<unsigned>(14u),
            "Overlapping right-click during summon windup must not cancel summon aiming");
      check(window.lastHudSnapshot().feedbackMessage.contains(QStringLiteral("Already casting")),
            "Overlapping right-click during summon windup must report Already casting");
    }

    const auto pcBefore = window.session()->committed().native.wizards->controllers.at(0).pendingCast;
    const unsigned castsBefore = window.session()->committed().native.wizards->casts;
    const unsigned refusedBefore = window.session()->committed().native.wizards->refusedCasts;
    const unsigned interruptedBefore = window.session()->committed().native.wizards->interruptions;
    // Complete 3-tick windup to launch the arcing summon projectile.
    window.stepSimulationTicksForTests(4);
    QApplication::processEvents();
    check(!window.session()->battle()->pendingCast.has_value(),
          "Summon Zombie windup #" + std::to_string(i + 1) + " did not complete");
    const auto &stAfter = window.session()->committed();
    const auto &wsAfter = *stAfter.native.wizards;
    const auto &wiz0 = stAfter.world.creatures.at(0);
    unsigned freeSlots = 0u, inFlight = 0u;
    for (const auto &cr : stAfter.world.creatures)
      if (!cr.ai.active && cr.ai.health == 0 && cr.ai.type >= 1u && cr.ai.type <= 23u)
        ++freeSlots;
    for (const auto &ef : wsAfter.effects)
      if (ef.active && ef.extended &&
          ef.extended->kind == mnm::command_session::NativeExtendedEffectKind::summonThrow)
        ++inFlight;
    check(wsAfter.casts > castsBefore,
          "Summon Zombie windup #" + std::to_string(i + 1) + " did not commit cast (casts=" +
              std::to_string(wsAfter.casts) + " refusedDelta=" +
              std::to_string(wsAfter.refusedCasts - refusedBefore) + " interruptedDelta=" +
              std::to_string(wsAfter.interruptions - interruptedBefore) +
              " wizPos=(" + std::to_string(wiz0.ai.position.x) + "," +
              std::to_string(wiz0.ai.position.y) + "," + std::to_string(wiz0.ai.position.z) +
              ") aim=(" + std::to_string(pcBefore ? pcBefore->aim.x : -1) + "," +
              std::to_string(pcBefore ? pcBefore->aim.y : -1) + "," +
              std::to_string(pcBefore ? pcBefore->aim.z : -1) +
              ") freeSlots=" + std::to_string(freeSlots) +
              " inFlight=" + std::to_string(inFlight) +
              " mana=" + std::to_string(window.session()->battle()->mana) + ")");
    check(window.lastHudSnapshot().aimingSpellId == std::optional<unsigned>(14u),
          "Summon Zombie must stay armed after windup #" + std::to_string(i + 1) + " completes");
  }

  // Step until all three arcing summon throws land and spawn 3 Zombies.
  for (int t = 0; t < 64 && countPlayerZombies() < 3u; ++t) {
    window.stepSimulationTicksForTests(1);
    QApplication::processEvents();
  }
  {
    const auto &st = window.session()->committed();
    const auto &ws = *st.native.wizards;
    unsigned inFlight = 0u;
    for (const auto &ef : ws.effects) {
      if (ef.active && ef.extended &&
          ef.extended->kind == mnm::command_session::NativeExtendedEffectKind::summonThrow)
        ++inFlight;
    }
    check(countPlayerZombies() == 3u,
          "Summoning 3 Zombies in a row without reselecting must spawn 3 living Zombies (got " +
              std::to_string(countPlayerZombies()) + " casts=" + std::to_string(ws.casts) +
              " summons=" + std::to_string(ws.summons) +
              " refused=" + std::to_string(ws.refusedCasts) +
              " interrupted=" + std::to_string(ws.interruptions) +
              " inFlight=" + std::to_string(inFlight) +
              " mana=" + std::to_string(window.session()->battle()->mana) + ")");
  }
  check(window.lastHudSnapshot().aimingSpellId == std::optional<unsigned>(14u),
        "Summon Zombie must still be armed after all 3 zombies land");

  // Esc cleanly cancels persistent summon aiming and clears mana cost preview.
  QKeyEvent esc(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
  QApplication::sendEvent(&window.viewport(), &esc);
  QApplication::processEvents();
  check(!window.lastHudSnapshot().aimingSpellId.has_value(),
        "Escape must cancel persistent summon aiming");
  check(manaOrbWidget->previewCost() == 0u && manaBar->previewCost() == 0u &&
            !manaLbl->text().contains(QStringLiteral("left")),
        "Cancelling spell aiming must clear mana cost preview in HUD");

  // Re-arming Summon Zombie and clicking its button again toggles it off.
  zombieBtn->click();
  QApplication::processEvents();
  check(window.lastHudSnapshot().aimingSpellId == std::optional<unsigned>(14u),
        "Re-clicking Summon Zombie must arm spell 14");
  zombieBtn->click();
  QApplication::processEvents();
  check(!window.lastHudSnapshot().aimingSpellId.has_value(),
        "Clicking armed Summon Zombie button again must cancel aiming");

  // Non-summon targeted spells (e.g. Bury) also stay armed for consecutive right-click casting
  // and cancel cleanly on left-click (matching Chaos.exe 0x004fdad0 mode 2).
  auto *buryBtn = window.findChild<QPushButton *>("Bury");
  check(buryBtn != nullptr && buryBtn->isEnabled(),
        "Bury button missing or disabled (mana=" +
            std::to_string(window.session()->battle()->mana) +
            " pending=" + std::to_string(window.session()->battle()->pendingCast.has_value()) +
            " outcome=" + std::to_string(int(window.lastHudSnapshot().outcome)) +
            " inv=" + std::to_string(window.session()->committed().world.creatures.at(0).inventoryCount) +
            ")");
  buryBtn->click();
  QApplication::processEvents();
  check(window.lastHudSnapshot().aimingSpellId == std::optional<unsigned>(38u),
        "Clicking Bury must arm spell 38");
  const unsigned buryCastsBefore = window.session()->committed().native.wizards->casts;
  const unsigned buryRefusedBefore = window.session()->committed().native.wizards->refusedCasts;
  const unsigned buryInterruptedBefore = window.session()->committed().native.wizards->interruptions;
  std::string buryDiag;
  for (int k = 0; k < 2; ++k) {
    const QPoint buryPt = findGroundWidgetPoint(2 + k, 0);
    const unsigned castsKBefore = window.session()->committed().native.wizards->casts;
    const unsigned refusedKBefore = window.session()->committed().native.wizards->refusedCasts;
    QMouseEvent buryRight(QEvent::MouseButtonPress, QPointF(buryPt), QPointF(buryPt),
                          Qt::RightButton, Qt::RightButton, Qt::NoModifier);
    QApplication::sendEvent(&window.viewport(), &buryRight);
    QApplication::processEvents();
    const auto pcAfterClick = window.session()->committed().native.wizards->controllers.at(0).pendingCast;
    const QString fbAfterClick = window.lastHudSnapshot().feedbackMessage;
    check(window.lastHudSnapshot().aimingSpellId == std::optional<unsigned>(38u),
          "Bury must stay armed immediately after right-click cast #" + std::to_string(k + 1));
    window.stepSimulationTicksForTests(4);
    QApplication::processEvents();
    const auto &stBeforeK = window.session()->committed();
    const auto wizPosK = stBeforeK.world.creatures.at(0).ai.position;
    std::string zombiesStr;
    for (const auto &cr : stBeforeK.world.creatures) {
      if (cr.ai.active && cr.ai.health > 0 && cr.ai.owner == 0 && cr.ai.type == 14u)
        zombiesStr += "(" + std::to_string(cr.ai.position.x) + "," +
                      std::to_string(cr.ai.position.y) + "," +
                      std::to_string(cr.ai.position.z) + ")";
    }
    const auto &wsK = *window.session()->committed().native.wizards;
    buryDiag += " [k=" + std::to_string(k) +
                " wiz=(" + std::to_string(wizPosK.x) + "," + std::to_string(wizPosK.y) + "," + std::to_string(wizPosK.z) + ")" +
                " zombies=" + zombiesStr +
                " fb=\"" + fbAfterClick.toStdString() + "\"" +
                " pc=" + std::to_string(pcAfterClick.has_value()) +
                " pcTgt=" + std::to_string(pcAfterClick ? int(pcAfterClick->target) : -1) +
                " pcAim=(" + std::to_string(pcAfterClick ? pcAfterClick->aim.x : -1) + "," +
                std::to_string(pcAfterClick ? pcAfterClick->aim.y : -1) + "," +
                std::to_string(pcAfterClick ? pcAfterClick->aim.z : -1) + ")" +
                " castsDelta=" + std::to_string(wsK.casts - castsKBefore) +
                " refusedDelta=" + std::to_string(wsK.refusedCasts - refusedKBefore) +
                " mana=" + std::to_string(window.session()->battle()->mana) + "]";
    check(window.lastHudSnapshot().aimingSpellId == std::optional<unsigned>(38u),
          "Bury must stay armed after windup #" + std::to_string(k + 1) + " completes");
  }
  const auto &wsBuryEnd = *window.session()->committed().native.wizards;
  check(wsBuryEnd.casts >= buryCastsBefore + 2u,
        "Right-clicking Bury twice in a row without reselecting must commit 2 casts (castsDelta=" +
            std::to_string(wsBuryEnd.casts - buryCastsBefore) +
            " refusedDelta=" + std::to_string(wsBuryEnd.refusedCasts - buryRefusedBefore) +
            " interruptedDelta=" + std::to_string(wsBuryEnd.interruptions - buryInterruptedBefore) +
            buryDiag + ")");
  {
    const unsigned castsBeforeCancel = window.session()->committed().native.wizards->casts;
    const QPoint groundPt = findGroundWidgetPoint(2, 1);
    QMouseEvent leftCancel(QEvent::MouseButtonPress, QPointF(groundPt), QPointF(groundPt),
                           Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&window.viewport(), &leftCancel);
    QApplication::processEvents();
    check(!window.lastHudSnapshot().aimingSpellId.has_value(),
          "Left-clicking ground while Bury is armed must cancel aiming");
    check(window.session()->committed().native.wizards->casts == castsBeforeCancel &&
              !window.session()->battle()->pendingCast.has_value(),
          "Left-click cancel must not start a spell cast");
  }

  // Actor-targeted projectile spell (Fireball, spell 71): right-click casts multiple times in a row
  // without deselecting; left-click cancels aiming (and selects a friendly unit if clicked).
  {
    PureNativeBattleOptions fbOpts;
    fbOpts.assetsRoot = install;
    fbOpts.realmScenario = "Celtic/Plains/CPsec01";
    fbOpts.mode = encounter::BattleMode::roster;
    fbOpts.commander = true;
    fbOpts.enableAudio = false;
    fbOpts.seed = 29;
    fbOpts.spellbox.enabled = true;
    fbOpts.spellbox.startingMana = 350;
    fbOpts.spellbox.controlLimit = 12;
    fbOpts.spellbox.defaultCastWindup = 3;
    fbOpts.spellbox.talismans = {2u, 2u, 2u};
    fbOpts.spellbox.extraSpells = {14u, 71u};

    PureNativeBattleWindow fbWin(fbOpts);
    fbWin.resize(1280, 760);
    fbWin.show();
    fbWin.initializeForTests();
    QApplication::processEvents();
    check(fbWin.isSessionReady(), "Fireball control parity battle failed to initialize");
    auto *fbSess = const_cast<scene::EncounterScene *>(fbWin.session());
    fbSess->setInWorldFogOfWar(false);
    fbWin.stepSimulationTicksForTests(1);
    QApplication::processEvents();

    auto *fireballBtn = fbWin.findChild<QPushButton *>("Fireball");
    check(fireballBtn != nullptr && fireballBtn->isEnabled(), "Fireball button missing or disabled");

    const auto findClosestEnemy = [&]() -> std::optional<unsigned> {
      const auto &creatures = fbWin.session()->committed().world.creatures;
      const auto wp = creatures.at(0).ai.position;
      std::optional<unsigned> best;
      int bestDist = 1000000;
      for (unsigned s = 1u; s < creatures.size(); ++s) {
        if (!creatures[s].ai.active || creatures[s].ai.health <= 0 || creatures[s].ai.owner == 0)
          continue;
        const int d = std::max(std::abs(creatures[s].ai.position.x - wp.x),
                               std::abs(creatures[s].ai.position.y - wp.y));
        if (d < bestDist) {
          bestDist = d;
          best = s;
        }
      }
      return best;
    };
    auto enemySlot = findClosestEnemy();
    check(enemySlot.has_value(), "Expected a live enemy unit for consecutive Fireball test");
    // Ensure wizard is comfortably inside Fireball range (15 tiles).
    for (int stepTry = 0; stepTry < 40; ++stepTry) {
      const auto &cr = fbWin.session()->committed().world.creatures;
      const auto wp = cr.at(0).ai.position;
      const auto ep = cr.at(*enemySlot).ai.position;
      if (std::max(std::abs(ep.x - wp.x), std::abs(ep.y - wp.y)) <= 10)
        break;
      const auto wizId = fbWin.session()->battle()->wizard;
      fbSess->requestGroupAtCell({wizId}, {ep.x, ep.y, ep.z},
                                 encounter::Formation::line,
                                 encounter::Directive::automatic, false);
      fbWin.stepSimulationTicksForTests(2);
      QApplication::processEvents();
      if (const auto nextEnemy = findClosestEnemy())
        enemySlot = nextEnemy;
    }
    const auto tpos = fbWin.session()->committed().world.creatures.at(*enemySlot).ai.position;
    fbWin.centerCameraOnCell({tpos.x, tpos.y, tpos.z});
    QApplication::processEvents();

    fireballBtn->click();
    QApplication::processEvents();
    check(fbWin.lastHudSnapshot().aimingSpellId == std::optional<unsigned>(71u),
          "Clicking Fireball must arm spell 71");

    auto findUnitWidgetPoint = [&](unsigned slot) -> std::optional<QPoint> {
      const auto pos = fbWin.session()->committed().world.creatures.at(slot).ai.position;
      const auto sp = fbWin.session()->projectCellToScreen({pos.x, pos.y, pos.z});
      if (!sp)
        return std::nullopt;
      for (int dy = -28; dy <= 16; dy += 2) {
        for (int dx = -16; dx <= 16; dx += 2) {
          const int sx = int(sp->x()) + dx;
          const int sy = int(sp->y()) + dy;
          auto hit = fbWin.session()->pickActor(sx, sy);
          if (!hit)
            hit = fbWin.session()->pickActorPe32(sx, sy);
          if (hit && hit->slot == slot) {
            if (const auto wp = fbWin.toWidgetPoint(QPointF(sx, sy)))
              return *wp;
          }
        }
      }
      return fbWin.toWidgetPoint(*sp);
    };

    const unsigned fbCastsBefore = fbWin.session()->committed().native.wizards->casts;
    for (int k = 0; k < 2; ++k) {
      const auto fbPt = findUnitWidgetPoint(*enemySlot);
      check(fbPt.has_value(), "Could not project Fireball enemy target to viewport");
      QMouseEvent fbRight(QEvent::MouseButtonPress, QPointF(*fbPt), QPointF(*fbPt),
                          Qt::RightButton, Qt::RightButton, Qt::NoModifier);
      QApplication::sendEvent(&fbWin.viewport(), &fbRight);
      QApplication::processEvents();
      check(fbWin.lastHudSnapshot().aimingSpellId == std::optional<unsigned>(71u),
            "Fireball must remain armed after right-click cast #" + std::to_string(k + 1) +
                " (feedback=" + fbWin.lastHudSnapshot().feedbackMessage.toStdString() + ")");
      fbWin.stepSimulationTicksForTests(4);
      QApplication::processEvents();
      check(fbWin.lastHudSnapshot().aimingSpellId == std::optional<unsigned>(71u),
            "Fireball must remain armed after windup #" + std::to_string(k + 1));
    }
    check(fbWin.session()->committed().native.wizards->casts >= fbCastsBefore + 2u,
          "Right-clicking Fireball twice in a row without reselecting must commit 2 casts "
          "(enemySlot=" + std::to_string(*enemySlot) + " pos=(" + std::to_string(tpos.x) + "," +
              std::to_string(tpos.y) + ") castsBefore=" + std::to_string(fbCastsBefore) +
              " castsAfter=" + std::to_string(fbWin.session()->committed().native.wizards->casts) +
              " feedback=" + fbWin.lastHudSnapshot().feedbackMessage.toStdString() + ")");

    // Left-clicking the enemy while Fireball is armed cancels aiming without casting.
    {
      const unsigned castsBeforeEnemyCancel = fbWin.session()->committed().native.wizards->casts;
      const auto fbPt = findUnitWidgetPoint(*enemySlot);
      check(fbPt.has_value(), "Could not project enemy for left-click cancel test");
      QMouseEvent leftEnemyCancel(QEvent::MouseButtonPress, QPointF(*fbPt), QPointF(*fbPt),
                                  Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
      QApplication::sendEvent(&fbWin.viewport(), &leftEnemyCancel);
      QApplication::processEvents();
      check(!fbWin.lastHudSnapshot().aimingSpellId.has_value(),
            "Left-clicking enemy while Fireball is armed must cancel aiming");
      check(fbWin.session()->committed().native.wizards->casts == castsBeforeEnemyCancel &&
                !fbWin.session()->battle()->pendingCast.has_value(),
            "Left-clicking enemy while Fireball is armed must not cast Fireball");
    }

    // Re-arm Fireball and left-click a living friendly unit -> cancels Fireball AND selects it.
    fireballBtn->click();
    QApplication::processEvents();
    check(fbWin.lastHudSnapshot().aimingSpellId == std::optional<unsigned>(71u),
          "Re-clicking Fireball must arm spell 71");
    std::optional<unsigned> friendlySlot;
    for (unsigned s = 0u; s < fbWin.session()->committed().world.creatures.size(); ++s) {
      const auto &cr = fbWin.session()->committed().world.creatures[s];
      if (cr.ai.active && cr.ai.health > 0 && cr.ai.owner == 0) {
        friendlySlot = s;
        if (s > 0u)
          break; // Prefer a non-wizard friendly creature if present
      }
    }
    check(friendlySlot.has_value(), "Expected a living friendly unit for left-click cancel+select");
    const auto fpos = fbWin.session()->committed().world.creatures[*friendlySlot].ai.position;
    fbWin.centerCameraOnCell({fpos.x, fpos.y, fpos.z});
    QApplication::processEvents();
    const auto fPt = findUnitWidgetPoint(*friendlySlot);
    check(fPt.has_value(), "Could not locate friendly unit pixel for left-click cancel+select");
    QMouseEvent leftSelect(QEvent::MouseButtonPress, QPointF(*fPt), QPointF(*fPt),
                           Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&fbWin.viewport(), &leftSelect);
    QApplication::processEvents();
    check(!fbWin.lastHudSnapshot().aimingSpellId.has_value(),
          "Left-clicking friendly unit while Fireball is armed must cancel aiming");
    bool selectedFriendly = false;
    for (const auto &u : fbWin.lastHudSnapshot().units) {
      if (u.id.slot == *friendlySlot && u.selected)
        selectedFriendly = true;
    }
    check(selectedFriendly,
          "Left-clicking friendly unit while Fireball is armed must select that unit");
  }
}

void testPe32CastOrbDeliveryAndWizardCastAnimation(const fs::path &install) {
  encounter::RealmBattleRequest req;
  req.realm = "Celtic/Plains";
  req.section = "CPsec01";
  req.playerWizardPath = "Wizards/_startGREEK.wzd";
  req.summonRoster = {1, 5, 21};
  req.initialGuards = {{5, 0}, {21, 1}}; // slot 2 = friendly Hero, slot 3 = enemy Troll
  req.poolCapacity = 8;
  req.startingMana = 1000;
  req.humanPlayer = true;
  req.powerPointsOnly = true;
  req.enableFullSpellbook = true;
  req.extraSpells = {33, 38, 54, 85};
  auto inputs = encounter::loadRealmBattleInputs(install, req);
  auto prof = encounter::decodeInputs(std::move(inputs));
  auto seedLive = encounter::createLive(prof, 77u);
  scene::EncounterScene scene(install, seedLive.exportState());
  scene.setInWorldFogOfWar(false);

  const auto wizPos = scene.committed().world.creatures.at(0).ai.position;
  const scene::SceneIdentity wizId{game::Family::creature, 0u,
                                   scene.committed().generations.at(0u)};
  const game::Point buryAim{
      std::min(scene.committed().world.dimensions.x - 3, wizPos.x + 5),
      wizPos.y, wizPos.z};
  const QImage beforeCast = scene.present();

  // 1. THROWCAST (6): Bury (38) must launch parabolic cast orb & preserve PE32 idle/walk action under originalRules.
  const auto epochBefore = scene.committed().native.cellEpoch;
  scene.castAtCell(wizId, 38u, buryAim);
  {
    const auto &c = scene.committed();
    if (c.native.wizards->economy.originalRules) {
      check(c.world.creatures.at(0).ai.action != 25u,
            "Under originalRules, player wizard cast must preserve PE32 idle/walk action rather than action 25");
    } else {
      check(c.world.creatures.at(0).ai.action == 25u &&
                c.execution.at(0).animationOffset == 0x100u,
            "Player wizard cast must trigger PE32 cast-release animation (action 25, seq 0x100)");
    }
    bool foundThrowOrb = false;
    for (const auto &ef : c.native.wizards->effects) {
      if (ef.active && ef.spell == 38u && ef.extended &&
          ef.extended->kind == command_session::NativeExtendedEffectKind::castDelivery &&
          ef.extended->hopsRemaining == 6u) {
        foundThrowOrb = true;
        break;
      }
    }
    check(foundThrowOrb, "Bury (38) must launch PE32 THROWCAST (6) traveling cast orb");
    check(c.native.cellEpoch == epochBefore,
          "Bury (38) must not mutate terrain before the THROWCAST orb lands");
  }
  // Step mid-flight and confirm rendered arc elevation & pixel change, then step to landing.
  scene.step();
  scene.step();
  const QImage midFlight = scene.present();
  check(midFlight != beforeCast, "THROWCAST cast orb must visibly render on battlefield");
  for (int t = 0; t < 20 && scene.committed().native.cellEpoch == epochBefore; ++t)
    scene.step();
  check(scene.committed().native.cellEpoch > epochBefore,
        "Bury (38) must collapse terrain upon THROWCAST orb arrival");

  // 2. AGENT3 / LOF_PARTICLE (30): Invisibility (85) on ally Hero (slot 2).
  const auto heroPos = scene.committed().world.creatures.at(2).ai.position;
  const scene::SceneIdentity heroId{game::Family::creature, 2u,
                                    scene.committed().generations.at(2u)};
  scene.cast(wizId, 85u, heroId);
  {
    bool foundAgent3 = false;
    for (const auto &ef : scene.committed().native.wizards->effects) {
      if (ef.active && ef.spell == 85u && ef.extended &&
          ef.extended->kind == command_session::NativeExtendedEffectKind::castDelivery &&
          ef.extended->hopsRemaining == 30u) {
        foundAgent3 = true;
        break;
      }
    }
    if (std::abs(heroPos.x - wizPos.x) + std::abs(heroPos.y - wizPos.y) >= 1)
      check(foundAgent3, "Invisibility (85) must launch PE32 AGENT3 (30) particle delivery");
  }
  // Allow AGENT3 delivery flight plus authentic PE32 10-tick Invisibility (EffectType 0x22) warmup.
  for (int t = 0; t < 40 && scene.committed().world.creatures.at(2).specialVision == 0u; ++t)
    scene.step();
  check(scene.committed().world.creatures.at(2).specialVision > 0u,
        "Invisibility (85) must apply on AGENT3 arrival");
}

void testArtifactPickupVisualsAndHudActivation(const fs::path &install) {
  PureNativeBattleOptions opts;
  opts.assetsRoot = install;
  opts.mode = encounter::BattleMode::roster;
  opts.realmScenario = "Celtic/Forest/CFsec01";
  opts.commander = true;
  opts.enableAudio = true;
  opts.silentAudio = true;
  opts.seed = 29;

  PureNativeBattleWindow window(opts);
  window.resize(1280, 760);
  window.show();
  window.initializeForTests();
  QApplication::processEvents();
  check(window.isSessionReady(), "PureNativeBattleWindow failed to initialize for artifact HUD test");

  auto *session = const_cast<mnm::scene::EncounterScene *>(window.session());
  const auto wizId = session->battle()->wizard;
  const auto wizPos = session->committed().world.creatures.at(wizId.slot).ai.position;

  // Spawn Gauntlet of Might (7) and Meat (0) on the wizard's tile.
  command_session::NativeWorldObject gauntlet{};
  gauntlet.active = true;
  gauntlet.objectType = 7u;
  gauntlet.category = command_session::NativeWorldObjectKind::manaArtifact;
  gauntlet.position = wizPos;
  (void)session->spawnWorldObject(gauntlet);

  command_session::NativeWorldObject meat{};
  meat.active = true;
  meat.objectType = 0u;
  meat.category = command_session::NativeWorldObjectKind::food;
  meat.position = wizPos;
  (void)session->spawnWorldObject(meat);

  // Step 1 tick via HUD Step button: wizard picks up both into inventory + spawns floating pickup visuals.
  auto *stepBtn = window.findChild<QPushButton *>("Step");
  check(stepBtn != nullptr, "Step button missing in artifact HUD test");
  stepBtn->click();
  QApplication::processEvents();

  check(encounter::activeArtifactPickups(session->committed()).size() >= 2u,
        "Wizard artifact pickup did not spawn floating overhead visuals");
  auto *gauntletBtn = window.findChild<QPushButton *>("Gauntlet of Might");
  auto *meatBtn = window.findChild<QPushButton *>("Meat");
  check(gauntletBtn != nullptr && gauntletBtn->isEnabled() && !gauntletBtn->icon().isNull(),
        "Gauntlet of Might button missing/disabled/iconless in native battle HUD");
  check(meatBtn != nullptr && meatBtn->isEnabled() && !meatBtn->icon().isNull(),
        "Meat button missing/disabled/iconless in native battle HUD");
  check(gauntletBtn->text().contains(QStringLiteral("×3")),
        "Gauntlet of Might HUD button must display full Data4 charge count (×3)");

  // Click Gauntlet of Might button in the HUD -> activates status81d & decrements charges 3 -> 2.
  gauntletBtn->click();
  QApplication::processEvents();
  check(session->committed().maintenance.at(wizId.slot).status81d >= 998u,
        "Clicking Gauntlet of Might in native battle HUD did not activate buff");
  gauntletBtn = window.findChild<QPushButton *>("Gauntlet of Might");
  check(gauntletBtn != nullptr && gauntletBtn->text().contains(QStringLiteral("×2")),
        "Gauntlet of Might HUD button did not update charge count 3 -> 2 after click");

  // Wound wizard and click Meat in the HUD -> starts Effect 38 EAT_FOOD floating + 4-bite healing.
  unsigned wizHpBefore = 0u;
  session->mutateSandboxState(
      [&](command_session::Continuation &c) {
        auto &w = c.world.creatures.at(wizId.slot);
        w.ai.health = w.ai.maximumHealth > 120u ? (w.ai.maximumHealth - 120u) : 10u;
        wizHpBefore = w.ai.health;
      },
      false);
  meatBtn = window.findChild<QPushButton *>("Meat");
  check(meatBtn != nullptr && meatBtn->isEnabled(), "Meat button missing before click");
  meatBtn->click();
  QApplication::processEvents();
  bool sawEatPickup = false;
  for (const auto &pk : encounter::activeArtifactPickups(session->committed())) {
    if (pk.kind == encounter::ArtifactPickupKind::eatFood && pk.carrierSlot == wizId.slot)
      sawEatPickup = true;
  }
  check(sawEatPickup, "Clicking Meat in native battle HUD did not spawn Effect 38 EAT_FOOD");
  // Exact Chaos.exe Effects6.ani bite cadence for Meat (objectType 0): bites at ticks 20, 32, 44, 56 (endTick=62).
  for (int t = 0; t < 64; ++t)
    session->stepSimulationOnly();
  check(session->committed().world.creatures.at(wizId.slot).ai.health == wizHpBefore + 100u,
        "Clicking Meat in native battle HUD did not heal wizard by +100 HP across 4 bites");
}

void testDoubleClickSelectsVisibleSameType(const fs::path &install) {
  PureNativeBattleOptions opts;
  opts.assetsRoot = install;
  opts.realmScenario = "spellbook:CFsec01";
  opts.mode = encounter::BattleMode::roster;
  opts.seed = 29;
  opts.commander = true;
  opts.enableAudio = false;
  opts.silentAudio = true;
  opts.spellbox.enabled = true;
  opts.spellbox.startingMana = 500;
  opts.spellbox.controlLimit = 12;
  opts.spellbox.defaultCastWindup = 1;
  opts.spellbox.talismans = {2u, 2u, 2u};
  opts.spellbox.extraSpells = {14u, 19u}; // Summon Zombie (14) + Summon Faun (19)

  PureNativeBattleWindow window(opts);
  window.resize(1280, 760);
  window.show();
  window.initializeForTests();
  QApplication::processEvents();
  check(window.isSessionReady(), "double-click test window failed to initialize");

  auto *session = const_cast<mnm::scene::EncounterScene *>(window.session());
  check(session != nullptr, "double-click test session missing");

  // CFsec01 spawns the wizard beneath a z=10..11 canopy/roof; enable roof removal so
  // summon clicks target open interior floor tiles with clear PE32 LOF_THROWCAST arcs.
  window.toggleRoofRemoval();
  QApplication::processEvents();

  auto *summonZombieBtn = window.findChild<QPushButton *>("Summon Zombie");
  auto *summonFaunBtn = window.findChild<QPushButton *>("Summon Faun");
  check(summonZombieBtn != nullptr && summonFaunBtn != nullptr,
        "expected Summon Zombie and Summon Faun buttons");

  auto summonNear = [&](QPushButton *btn, unsigned spellId, int biasDx, int biasDy,
                        bool clickButtonFirst) {
    if (clickButtonFirst) {
      btn->click();
      QApplication::processEvents();
    }
    auto countFriendly = [&](unsigned typeId) {
      unsigned n = 0u;
      for (const auto &cr : session->committed().world.creatures) {
        if (cr.ai.active && cr.ai.health > 0 && cr.ai.owner == 0 && cr.ai.type == typeId)
          ++n;
      }
      return n;
    };
    const unsigned beforeCount = countFriendly(spellId);
    const auto st = session->battle();
    const auto wizPos = session->committed().world.creatures.at(st->wizard.slot).ai.position;
    const auto dims = session->committed().world.dimensions;
    bool spawned = false;
    for (int r = 1; r <= 6 && !spawned; ++r) {
      for (int dy = -r; dy <= r && !spawned; ++dy) {
        for (int dx = -r; dx <= r && !spawned; ++dx) {
          if (std::max(std::abs(dx), std::abs(dy)) != r)
            continue;
          const int cx = wizPos.x + dx + biasDx;
          const int cy = wizPos.y + dy + biasDy;
          if (cx < 1 || cx >= dims.x - 1 || cy < 1 || cy >= dims.y - 1)
            continue;
          const auto sp = session->projectCellToScreen({cx, cy, wizPos.z});
          if (!sp)
            continue;
          const auto wp = window.toWidgetPoint(*sp);
          if (!wp)
            continue;
          const auto rtScene = window.toScenePoint(*wp);
          if (!rtScene)
            continue;
          const auto picked = session->pickGround(rtScene->x(), rtScene->y());
          if (!picked || std::abs(picked->z - wizPos.z) > 1)
            continue;
          const unsigned beforeM = session->battle()->mana;
          Q_EMIT const_cast<mnm::hud::NativeInputRouter &>(window.inputRouter())
              .aimClickRequested(spellId, *wp);
          QApplication::processEvents();
          if (session->battle()->mana >= beforeM && !session->battle()->pendingCast.has_value())
            continue;
          for (int t = 0; t < 20 && countFriendly(spellId) <= beforeCount; ++t) {
            window.stepSimulationTicksForTests(1);
            QApplication::processEvents();
          }
          if (countFriendly(spellId) > beforeCount)
            spawned = true;
        }
      }
    }
    check(spawned, "failed to summon test creature near wizard (spell " + std::to_string(spellId) +
                       ", mana=" + std::to_string(session->battle()->mana) + ")");
  };

  summonNear(summonZombieBtn, 14u, 2, 0, true);
  summonNear(summonZombieBtn, 14u, -2, 0, false);
  summonNear(summonZombieBtn, 14u, 0, -2, false);
  summonNear(summonFaunBtn, 19u, 0, 2, true);
  // Cancel armed spell so double-click is tested in normal selection mode.
  Q_EMIT const_cast<mnm::hud::NativeInputRouter &>(window.inputRouter()).cancelRequested();
  QApplication::processEvents();

  std::vector<mnm::scene::SceneIdentity> friendlyZombies;
  std::optional<mnm::scene::SceneIdentity> friendlyFaun;
  std::optional<mnm::scene::SceneIdentity> enemyUnit;
  {
    const auto &state = session->committed();
    for (unsigned slot = 0; slot < state.world.creatures.size(); ++slot) {
      const mnm::scene::SceneIdentity id{mnm::game::Family::creature, slot,
                                         state.generations.at(slot)};
      if (!session->selectable(id))
        continue;
      const auto &c = state.world.creatures[slot];
      if (c.ai.owner == 0 && c.ai.type == 14u)
        friendlyZombies.push_back(id);
      else if (c.ai.owner == 0 && c.ai.type == 19u && !friendlyFaun)
        friendlyFaun = id;
      else if (c.ai.owner != 0 && encounter::isCombatCreature(c.ai.type) && !enemyUnit)
        enemyUnit = id;
    }
    if (!enemyUnit) {
      for (unsigned slot = 0; slot < state.world.creatures.size(); ++slot) {
        const mnm::scene::SceneIdentity id{mnm::game::Family::creature, slot,
                                           state.generations.at(slot)};
        if (session->selectable(id) && state.world.creatures[slot].ai.owner != 0) {
          enemyUnit = id;
          break;
        }
      }
    }
  }
  check(friendlyZombies.size() >= 3u && friendlyFaun.has_value() && enemyUnit.has_value(),
        "expected >=3 friendly zombies, 1 friendly faun, and 1 enemy unit");

  // Place two friendly Zombies and an enemy unit on-screen near the wizard,
  // and move the third friendly Zombie to an off-screen cell on the opposite side of the map.
  const auto st0 = session->battle();
  check(st0.has_value(), "missing battle status");
  const auto wizId = st0->wizard;
  const auto zombie1 = friendlyZombies[0];
  const auto zombie2 = friendlyZombies[1];
  const auto offscreenZombie = friendlyZombies[2];
  const auto onscreenEnemyZombie = *enemyUnit;
  const auto dims = session->committed().world.dimensions;
  const auto wizPos = session->committed().world.creatures.at(wizId.slot).ai.position;
  const auto &vp = session->viewport();

  // Opposite corner of the toroidal map stays off-screen across all four camera rotations.
  const mnm::game::Point offCell{(wizPos.x + dims.x / 2) % dims.x,
                                 (wizPos.y + dims.y / 2) % dims.y, wizPos.z};

  // Pause live timer so mutated positions and camera rotation redraw synchronously.
  window.pauseBattle();
  QApplication::processEvents();

  // Keep zombie1, zombie2, and friendlyFaun at their real summoned cells on screen.
  // Move only offscreenZombie to the opposite corner of the map and onscreenEnemyZombie
  // to an exposed ground cell near the wizard.
  mnm::game::Point enemyNearCell{wizPos.x, wizPos.y, wizPos.z};
  for (int r = 2; r <= 5; ++r) {
    bool found = false;
    for (int dy = -r; dy <= r && !found; ++dy) {
      for (int dx = -r; dx <= r && !found; ++dx) {
        if (std::max(std::abs(dx), std::abs(dy)) != r)
          continue;
        const int cx = (wizPos.x + dx + dims.x) % dims.x;
        const int cy = (wizPos.y + dy + dims.y) % dims.y;
        const auto sp = session->projectCellToScreen({cx, cy, wizPos.z});
        if (!sp)
          continue;
        if (const auto picked = session->pickGround(sp->x(), sp->y());
            picked && picked->x == cx && picked->y == cy && !session->pickActor(sp->x(), sp->y())) {
          enemyNearCell = *picked;
          found = true;
        }
      }
    }
    if (found)
      break;
  }

  session->mutateSandboxState(
      [&](command_session::Continuation &c) {
        auto placeAt = [&](mnm::scene::SceneIdentity id, mnm::game::Point cell) {
          auto &a = c.world.creatures.at(id.slot);
          a.ai.position = {cell.x, cell.y, cell.z};
          a.finePosition = {cell.x * 32, cell.y * 32, cell.z * 16};
          a.ai.behavior = 1u;
          a.ai.pending = 0u;
          a.ai.health = std::max(a.ai.health, 40u);
          if (a.ai.owner != 0)
            a.ai.visible[0] = 30u; // Exposed adjacent to player wizard for visibility/picking
        };
        placeAt(offscreenZombie, offCell);
        placeAt(onscreenEnemyZombie, enemyNearCell);
      },
      true);
  // Render the mutated positions without advancing AI combat so every actor stays in place.
  session->renderInterpolated(1.0);
  QApplication::processEvents();

  auto widgetPointForActor = [&](mnm::scene::SceneIdentity id) -> QPoint {
    // Prefer an exact opaque pixel in the rendered frame queue; fall back to projected center.
    for (const auto &entry : session->frame().queue) {
      if (entry.actor == id && entry.draw.visible) {
        const auto &art = session->scene().resources().resident(entry.draw.resource);
        const auto &f = std::get<mnm::assets::Sprite>(art.image).frames.at(entry.draw.frame);
        const int left = entry.draw.anchorX - f.originX;
        for (const auto &run : f.opaqueRuns) {
          const int y = entry.draw.anchorY - f.originY + int(run.row);
          const int x = left + int((run.left + run.right) / 2u);
          if (session->pickActor(x, y) == id) {
            if (const auto wp = window.toWidgetPoint(QPointF(x, y))) {
              const auto sp = window.toScenePoint(*wp);
              if (sp && session->pickActor(sp->x(), sp->y()) == id)
                return *wp;
            }
          }
        }
      }
    }
    const auto fine = session->interpolatedActorFineCenter(id);
    check(fine.has_value(), "actor fine center missing");
    const auto p = mnm::render::pe32ProjectSubTile(session->pe32IsoCamera(), fine->x, fine->y,
                                                   fine->z, dims.x, dims.y);
    const auto wp = window.toWidgetPoint(QPointF(p.x, p.y));
    check(wp.has_value(), "actor projected point outside widget");
    return *wp;
  };

  auto sendDoubleClickAt = [&](QPoint pos, Qt::KeyboardModifiers mods = Qt::NoModifier) {
    QWidget *vpWidget = &window.viewport();
    QMouseEvent p1(QEvent::MouseButtonPress, QPointF(pos), QPointF(vpWidget->mapToGlobal(pos)),
                   Qt::LeftButton, Qt::LeftButton, mods);
    QMouseEvent r1(QEvent::MouseButtonRelease, QPointF(pos), QPointF(vpWidget->mapToGlobal(pos)),
                   Qt::LeftButton, Qt::NoButton, mods);
    QMouseEvent dbl(QEvent::MouseButtonDblClick, QPointF(pos), QPointF(vpWidget->mapToGlobal(pos)),
                    Qt::LeftButton, Qt::LeftButton, mods);
    QMouseEvent r2(QEvent::MouseButtonRelease, QPointF(pos), QPointF(vpWidget->mapToGlobal(pos)),
                   Qt::LeftButton, Qt::NoButton, mods);
    QApplication::sendEvent(vpWidget, &p1);
    QApplication::sendEvent(vpWidget, &r1);
    QApplication::sendEvent(vpWidget, &dbl);
    QApplication::sendEvent(vpWidget, &r2);
    QApplication::processEvents();
  };

  auto containsMember = [&](mnm::scene::SceneIdentity id) {
    return std::find(window.members().begin(), window.members().end(), id) !=
           window.members().end();
  };

  // Verify off-screen Zombie is genuinely outside the viewport.
  {
    const auto offFine = session->interpolatedActorFineCenter(offscreenZombie);
    check(offFine.has_value(), "off-screen zombie fine center missing");
    const auto offProj = mnm::render::pe32ProjectSubTile(
        session->pe32IsoCamera(), offFine->x, offFine->y, offFine->z, dims.x, dims.y);
    check(offProj.x < vp.left || offProj.x >= vp.right ||
              offProj.y < vp.top || offProj.y >= vp.bottom,
          "expected off-screen zombie to project outside viewport");
  }

  // 1. Unmodified double-click on Zombie #1 selects all on-screen friendly Zombies only.
  sendDoubleClickAt(widgetPointForActor(zombie1));
  check(window.members().size() == 2u,
        "double-clicking on-screen zombie must select both on-screen friendly zombies");
  check(window.members().front() == zombie1 && containsMember(zombie2),
        "double-click must anchor clicked zombie first and include on-screen sibling");
  check(!containsMember(offscreenZombie),
        "double-click must exclude off-screen same-type friendly zombie");
  check(!containsMember(*friendlyFaun),
        "double-click must exclude on-screen friendly creature of a different type");
  check(!containsMember(onscreenEnemyZombie),
        "double-click must exclude on-screen enemy creature of the same type");
  check(!containsMember(wizId),
        "double-click on creature must exclude player wizard");

  // 2. Works across rotated camera views as well.
  window.rotateCamera(true);
  QApplication::processEvents();
  const QPoint z2RotPt = widgetPointForActor(zombie2);
  sendDoubleClickAt(z2RotPt);
  check(window.members().size() == 2u && window.members().front() == zombie2 &&
            containsMember(zombie1) && !containsMember(offscreenZombie) &&
            !containsMember(*friendlyFaun) && !containsMember(onscreenEnemyZombie),
        "double-click same-type selection must hold after camera rotation (got " +
            std::to_string(window.members().size()) + " members, front=" +
            (window.members().empty() ? std::string("none")
                                      : std::to_string(window.members().front().slot)) +
            ", z1=" + std::to_string(zombie1.slot) + ", z2=" + std::to_string(zombie2.slot) +
            ", visibleCount=" +
            std::to_string(session->visibleSameTypeFriendlyActors(zombie2).size()) + ")");

  // 3. Double-clicking an enemy selects only that enemy (never multi-selects enemies).
  sendDoubleClickAt(widgetPointForActor(onscreenEnemyZombie));
  check(window.members().size() == 1u && window.members().front() == onscreenEnemyZombie,
        "double-clicking enemy must select only that single enemy");

  // 4. Works even when commander mode is disabled.
  window.setCommander(false);
  QApplication::processEvents();
  sendDoubleClickAt(widgetPointForActor(zombie1));
  check(window.members().size() == 2u && containsMember(zombie1) && containsMember(zombie2),
        "double-click same-type selection must work even with commander bar hidden");
}

void testLevel1SpeechBoxPlacementAndSkipSequence(const fs::path &install) {
  auto maybeGrab = [](QWidget &w, const char *name) {
    if (const char *dir = std::getenv("MNM_SPEECHBOX_SCREENSHOT_DIR"); dir && dir[0]) {
      const fs::path outDir(dir);
      fs::create_directories(outDir);
      w.grab().save(QString::fromStdString((outDir / name).string()));
    }
  };
  auto stepUntilMissionDialogue = [](PureNativeBattleWindow &win, int maxTicks) {
    auto *session = const_cast<scene::EncounterScene *>(win.session());
    check(session != nullptr, "session missing");
    for (int i = 0; i < maxTicks; ++i) {
      if (const auto m = session->missionStatus(); m && m->pausedForDialogue)
        break;
      session->stepSimulationOnly();
      if (const auto m = session->missionStatus(); m && m->pausedForDialogue) {
        if (m->pendingDialogue)
          session->applyDialogueFocus(*m->pendingDialogue);
        break;
      }
    }
    win.stepSimulationTicksForTests(1);
    QApplication::processEvents();
  };

  // 1. Difficulty 1 (Normal): EVENT_3 ("Follow the path...") -> EVENT_4 ("Yet have a care...")
  //    Both are non-disembodied in-world Hermes dialogues; neither may use fixed SPEECHBOX_4
  //    (the Zombie spell tutorial graphic) or cover Hermes, Continue must chain EVENT_4
  //    immediately, and Skip must skip the entire EVENT_3 -> EVENT_4 sequence in one click.
  {
    PureNativeBattleOptions opts;
    opts.assetsRoot = install;
    opts.mission.enabled = true;
    opts.mission.realm = "Celtic";
    opts.mission.regionId = 1;
    opts.mission.difficulty = 1;
    opts.seed = 17;
    opts.enableAudio = false;
    opts.smokeTest = true;

    PureNativeBattleWindow win(opts);
    win.resize(1280, 800);
    win.show();
    win.initializeForTests();
    QApplication::processEvents();

    auto *session = win.session();
    check(session != nullptr && session->isCampaignMission(),
          "Level 1 Normal must initialize as campaign mission");

    stepUntilMissionDialogue(win, 140);

    const auto m3 = session->missionStatus();
    check(m3 && m3->pausedForDialogue && m3->pendingDialogue &&
              m3->pendingDialogue->eventId == 3u,
          "Level 1 Normal must pause on Hermes EVENT_3");
    auto *card = win.dialogueCardWidget();
    check(card != nullptr && !card->isHidden() && card->activeEventId() == 3u,
          "NativeDialogueCardWidget must be visible for EVENT_3");
    check(card->matchedStyleId() >= 10 && card->matchedStyleId() <= 33,
          "In-world EVENT_3 must select dynamic HotSpot scroll 10..33 (never fixed SPEECHBOX_4), got " +
              std::to_string(card->matchedStyleId()));

    // Verify speech box does not cover the projected speaker position on viewport.
    const auto &focus = session->dialogueFocus();
    const auto projSpeaker = session->projectCellToScreen(focus.speakerCell);
    check(projSpeaker.has_value(), "EVENT_3 speaker cell must project to screen");
    const QRectF imgRect =
        win.viewport().imageRect().isEmpty() ? QRectF(win.viewport().rect()) : win.viewport().imageRect();
    const QSize frameSz =
        win.viewport().frameSize().isEmpty() ? QSize(800, 600) : win.viewport().frameSize();
    const QPoint speakerVp(
        qRound(imgRect.x() + projSpeaker->x() * (imgRect.width() / double(frameSz.width()))),
        qRound(imgRect.y() + projSpeaker->y() * (imgRect.height() / double(frameSz.height()))));
    check(!card->geometry().contains(speakerVp),
          "Dynamic speech box for EVENT_3 must sit beside/above speaker rather than covering speakerVp");

    // Verify transparent tail margins are masked out (click-through) while buttons stay inside mask.
    const QRegion mask = card->mask();
    check(!mask.isEmpty(), "Parchment speech box must install non-empty alpha hit mask");
    auto *contBtn = card->findChild<QPushButton *>(QStringLiteral("nativeDialogueContinue"));
    auto *skipBtn = card->findChild<QPushButton *>(QStringLiteral("nativeDialogueSkip"));
    check(contBtn != nullptr && skipBtn != nullptr, "Continue and Skip buttons must exist");
    check(mask.contains(contBtn->geometry().center()) && mask.contains(skipBtn->geometry().center()),
          "Continue and Skip buttons must remain inside the hit mask");
    check(!mask.contains(QPoint(2, card->height() - 2)) || !mask.contains(QPoint(card->width() - 3, card->height() - 2)),
          "Transparent corners around bottom speech tail must be click-through");
    maybeGrab(win, "01-event3-hermes.png");

    // Clicking Continue on EVENT_3 must immediately chain EVENT_4 seamlessly.
    contBtn->click();
    QApplication::processEvents();
    const auto m4 = session->missionStatus();
    check(m4 && m4->pausedForDialogue && m4->pendingDialogue &&
              m4->pendingDialogue->eventId == 4u,
          "Clicking Continue on EVENT_3 must immediately chain EVENT_4");
    check(!card->isHidden() && card->activeEventId() == 4u &&
              card->matchedStyleId() >= 10 && card->matchedStyleId() <= 33,
          "Chained in-world EVENT_4 must stay visible with dynamic scroll 10..33");
  }

  // 2. Clicking Skip on EVENT_3 must skip BOTH EVENT_3 and EVENT_4 in one click.
  {
    PureNativeBattleOptions opts;
    opts.assetsRoot = install;
    opts.mission.enabled = true;
    opts.mission.realm = "Celtic";
    opts.mission.regionId = 1;
    opts.mission.difficulty = 1;
    opts.seed = 17;
    opts.enableAudio = false;
    opts.smokeTest = true;

    PureNativeBattleWindow win(opts);
    win.resize(1280, 800);
    win.show();
    win.initializeForTests();
    QApplication::processEvents();

    auto *session = win.session();
    stepUntilMissionDialogue(win, 140);

    auto *card = win.dialogueCardWidget();
    check(card && card->activeEventId() == 3u, "Expected EVENT_3 before Skip test");
    auto *skipBtn = card->findChild<QPushButton *>(QStringLiteral("nativeDialogueSkip"));
    check(skipBtn != nullptr, "Skip button missing");
    skipBtn->click();
    QApplication::processEvents();

    const auto mAfter = session->missionStatus();
    check(mAfter && !mAfter->pausedForDialogue && !mAfter->pendingDialogue.has_value(),
          "Clicking Skip on EVENT_3 must clear paused dialogue state without showing EVENT_4");
    check(card->isHidden(), "Dialogue card must hide after skipping EVENT_3 -> EVENT_4 sequence");
    const auto *ms = session->missionSession();
    check(ms && ms->runner().isCompleted(3u) && ms->runner().isCompleted(4u),
          "Skipping EVENT_3 must complete both EVENT_3 and chained EVENT_4");
  }

  // 3. Difficulty 0 (Easy tutorial):
  //    - EVENT_28 (Disembodied, ScrollType=2) uses fixed SPEECHBOX_2
  //    - Continue chains EVENT_29 (Disembodied, ScrollType=4, TutorialSpell=14) using SPEECHBOX_4
  //      aligned near bottom of viewport above the spell bar
  //    - EVENT_30 (In-world Summon Zombie at CF50 Tutorial 1) uses dynamic scroll 10..33
  //      and does NOT cover the target tile
  //    - Pressing F12 on EVENT_28 skips BOTH EVENT_28 and EVENT_29 in one keypress
  {
    PureNativeBattleOptions opts;
    opts.assetsRoot = install;
    opts.mission.enabled = true;
    opts.mission.realm = "Celtic";
    opts.mission.regionId = 1;
    opts.mission.difficulty = 0;
    opts.seed = 17;
    opts.enableAudio = false;
    opts.smokeTest = true;

    PureNativeBattleWindow win(opts);
    win.resize(1280, 800);
    win.show();
    win.initializeForTests();
    QApplication::processEvents();

    auto *session = win.session();
    stepUntilMissionDialogue(win, 100);

    auto *card = win.dialogueCardWidget();
    check(card && !card->isHidden() && card->activeEventId() == 28u,
          "Level 1 Easy must pause on tutorial EVENT_28");
    check(card->matchedStyleId() == 2,
          "Disembodied EVENT_28 must preserve fixed ScrollType=2");
    maybeGrab(win, "02-event28-intro.png");

    auto *contBtn = card->findChild<QPushButton *>(QStringLiteral("nativeDialogueContinue"));
    contBtn->click();
    QApplication::processEvents();
    check(!card->isHidden() && card->activeEventId() == 29u && card->matchedStyleId() == 4,
          "Continue on EVENT_28 must chain Disembodied EVENT_29 with fixed ScrollType=4");
    check(card->geometry().bottom() >= win.viewport().height() - 40,
          "SPEECHBOX_4 Zombie spell tutorial card must anchor near bottom of viewport above spell bar");
    maybeGrab(win, "03-event29-zombie-spell.png");

    // Complete EVENT_29 and step to EVENT_30 ("Now summon the Zombie over here...").
    contBtn->click();
    QApplication::processEvents();
    auto *mutSession = const_cast<scene::EncounterScene *>(session);
    for (int i = 0; i < 80; ++i) {
      mutSession->stepSimulationOnly();
      const auto m = mutSession->missionStatus();
      if (m && m->pausedForDialogue && m->pendingDialogue) {
        if (m->pendingDialogue->eventId == 30u) {
          mutSession->applyDialogueFocus(*m->pendingDialogue);
          break;
        }
        // Skip EVENT_3->4 if tick 100 intervenes before EVENT_30.
        (void)win.acknowledgeActiveMissionDialogue(true);
      }
    }
    win.stepSimulationTicksForTests(1);
    QApplication::processEvents();

    const auto m30 = session->missionStatus();
    check(m30 && m30->pausedForDialogue && m30->pendingDialogue &&
              m30->pendingDialogue->eventId == 30u,
          "Level 1 Easy must reach tutorial EVENT_30");
    check(card && !card->isHidden() && card->matchedStyleId() >= 10 && card->matchedStyleId() <= 33,
          "In-world tutorial EVENT_30 must use dynamic scroll 10..33 (not centered SPEECHBOX_2), got " +
              std::to_string(card ? card->matchedStyleId() : -1));
    const auto projTut1 = session->projectCellToScreen(session->dialogueFocus().speakerCell);
    check(projTut1.has_value(), "EVENT_30 target cell must project to screen");
    const QRectF imgRect =
        win.viewport().imageRect().isEmpty() ? QRectF(win.viewport().rect()) : win.viewport().imageRect();
    const QSize frameSz =
        win.viewport().frameSize().isEmpty() ? QSize(800, 600) : win.viewport().frameSize();
    const QPoint tut1Vp(
        qRound(imgRect.x() + projTut1->x() * (imgRect.width() / double(frameSz.width()))),
        qRound(imgRect.y() + projTut1->y() * (imgRect.height() / double(frameSz.height()))));
    check(!card->geometry().contains(tut1Vp),
          "EVENT_30 Summon Zombie speech box must NOT draw over the target ground tile");
    maybeGrab(win, "04-event30-summon-zombie.png");
  }

  // 4. Pressing F12 on EVENT_28 skips the entire EVENT_28 -> EVENT_29 sequence.
  {
    PureNativeBattleOptions opts;
    opts.assetsRoot = install;
    opts.mission.enabled = true;
    opts.mission.realm = "Celtic";
    opts.mission.regionId = 1;
    opts.mission.difficulty = 0;
    opts.seed = 17;
    opts.enableAudio = false;
    opts.smokeTest = true;

    PureNativeBattleWindow win(opts);
    win.resize(1280, 800);
    win.show();
    win.initializeForTests();
    QApplication::processEvents();

    auto *session = win.session();
    stepUntilMissionDialogue(win, 100);

    auto *card = win.dialogueCardWidget();
    check(card && card->activeEventId() == 28u, "Expected EVENT_28 before F12 skip test");
    QKeyEvent f12Press(QEvent::KeyPress, Qt::Key_F12, Qt::NoModifier);
    QApplication::sendEvent(&win.viewport(), &f12Press);
    QApplication::processEvents();

    const auto mAfter = session->missionStatus();
    check(mAfter && !mAfter->pausedForDialogue && card->isHidden(),
          "Pressing F12 on EVENT_28 must skip the EVENT_28 -> EVENT_29 sequence");
    const auto *ms = session->missionSession();
    check(ms && ms->runner().isCompleted(28u) && ms->runner().isCompleted(29u),
          "F12 skip on EVENT_28 must mark both EVENT_28 and EVENT_29 completed");
  }
}

void testCeltic1CamulosWalkContinuityAndFireballFixes(const fs::path &install) {
  // 1. Bug 1: Rival wizard using overridden ANI (celticwizard.ani over wizard1.ani)
  //    must preserve walk continuation across >1 full 12-tick Event-2 cycle without
  //    jumping backwards in screen space or flashing idle, and pickActorPe32 must
  //    project its interpolated fine position mid-step.
  {
    encounter::RealmBattleRequest req;
    req.realm = "Celtic/Plains";
    req.section = "CPsec01";
    req.summonRoster = {1, 10, 11};
    req.poolCapacity = 8;
    req.startingMana = 200;
    req.humanPlayer = true;
    req.enableFullSpellbook = true;
    req.playerWizardPath = "Wizards/_start.wzd";
    req.enemyWizardPath = "Wizards/Celtic11.wzd"; // Camulos -> celticwizard.ani over wizard1.ani
    req.useAuthenticEnemySpellbook = true;
    auto inputs = encounter::loadRealmBattleInputs(install, req);
    auto prof = encounter::decodeInputs(std::move(inputs));
    // Zero enemy mana so Camulos cleanly executes our walk order without casting.
    prof.initial.native.wizards->admission.resource[1] = 0;
    auto seedLive = encounter::createLive(prof, 91u);

    // Find a straight walkable >=5-tile runway for Camulos (slot 1), allowing +-1 terrain slope.
    game::Point walkGoal{};
    seedLive.mutate([&](command_session::Continuation &c) {
      command_session::NativeCreatureGeometry geom(c, prof.native);
      const auto start = c.world.creatures.at(1u).ai.position;
      const std::array<std::pair<int, int>, 8> dirs{
          {{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {1, -1}, {-1, 1}, {-1, -1}}};
      int bestLen = -1;
      for (const auto &[dx, dy] : dirs) {
        int len = 0;
        int curZ = start.z;
        game::Point last{start.x, start.y, start.z};
        for (int step = 1; step <= 10; ++step) {
          const int nx = start.x + dx * step;
          const int ny = start.y + dy * step;
          if (nx < 2 || nx >= c.world.dimensions.x - 2 ||
              ny < 2 || ny >= c.world.dimensions.y - 2)
            break;
          bool stepped = false;
          for (int dz : {0, 1, -1}) {
            const int nz = curZ + dz;
            if (nz < 0 || nz >= c.world.dimensions.z)
              continue;
            const command_session::model::Cell p{nx, ny, nz};
            if (geom.legal(c.world.creatures.at(1u), p) &&
                geom.ground(c.world.creatures.at(1u), p)) {
              curZ = nz;
              last = {p.x, p.y, p.z};
              stepped = true;
              break;
            }
          }
          if (!stepped)
            break;
          len = step;
        }
        if (len > bestLen) {
          bestLen = len;
          walkGoal = last;
        }
      }
      check(bestLen >= 5, "Expected >=5 tile straight runway for Camulos walk continuity test");
      c.world.creatures.at(1u).ai.visible[0] = 30u;
    });
    // Issue a direct move order to Camulos (slot 1) via mutateWithCommands (owner 1 is AI).
    seedLive.mutateWithCommands([&](command_session::Continuation &c,
                                    command_session::model::OwnedCreatureCommands &commands) {
      commands.move(c.world.creatures.at(1u), {walkGoal.x, walkGoal.y, walkGoal.z});
    });
    scene::EncounterScene scene(install, seedLive.exportState());
    scene.setInWorldFogOfWar(false);
    const auto startPos = scene.committed().world.creatures.at(1u).ai.position;
    scene.centerCameraOnCell({startPos.x, startPos.y, startPos.z});

    const auto findCamulosEntry = [&](const scene::SceneFramePlan &plan)
        -> const scene::SceneFrameEntry * {
      for (const auto &entry : plan.queue) {
        if (entry.actor && entry.actor->slot == 1u)
          return &entry;
      }
      return nullptr;
    };

    std::vector<QPoint> anchors;
    std::set<std::uint32_t> motionFrames;
    bool pickedMidStep = false;
    int backwardJumps = 0;
    const auto camulosId = scene::SceneIdentity{
        game::Family::creature, 1u, scene.committed().generations.at(1u)};
    const auto startAnchorOpt = [&]() -> std::optional<QPoint> {
      if (const auto *e = findCamulosEntry(scene.frame()))
        return QPoint(e->draw.anchorX, e->draw.anchorY);
      return std::nullopt;
    }();
    check(startAnchorOpt.has_value(), "Camulos must be visible in initial scene frame");
    anchors.push_back(*startAnchorOpt);

    for (int t = 0; t < 24; ++t) {
      scene.step();
      const auto &cam = scene.committed().world.creatures.at(1u);
      const auto *entry = findCamulosEntry(scene.frame());
      check(entry != nullptr, "Camulos disappeared from rendered frame while walking");
      const QPoint cur(entry->draw.anchorX, entry->draw.anchorY);
      if (cam.ai.motion) {
        motionFrames.insert(entry->draw.frame);
        // Check pickActorPe32 at the interpolated fine center while Camulos is mid-step.
        if (!pickedMidStep) {
          const auto interpFine = scene.interpolatedActorFineCenter(camulosId);
          check(interpFine.has_value(), "Expected interpolated fine center for walking Camulos");
          const auto dims = scene.committed().world.dimensions;
          const auto proj = render::pe32ProjectSubTile(
              scene.pe32IsoCamera(), interpFine->x, interpFine->y, interpFine->z, dims.x, dims.y);
          const auto hit = scene.pickActorPe32(proj.x, proj.y);
          if (hit && hit->slot == 1u)
            pickedMidStep = true;
        }
      }
      anchors.push_back(cur);
      if (!cam.ai.motion && t > 8)
        break;
    }
    const QPoint netDelta = anchors.back() - anchors.front();
    const int netMagSq = netDelta.x() * netDelta.x() + netDelta.y() * netDelta.y();
    check(netMagSq >= 100,
          "Camulos must move meaningfully across screen during walk continuity test");
    for (std::size_t i = 1; i < anchors.size(); ++i) {
      const QPoint stepDelta = anchors[i] - anchors[i - 1];
      const int dot = stepDelta.x() * netDelta.x() + stepDelta.y() * netDelta.y();
      // Reject any noticeable backward screen jump along the travel axis.
      if (dot < -netMagSq / 8)
        ++backwardJumps;
    }
    check(backwardJumps == 0,
          "Walking Camulos (celticwizard.ani) jumped backwards in screen space (" +
              std::to_string(backwardJumps) + " jumps)");
    check(motionFrames.size() >= 3u,
          "Walking Camulos must cycle walk sprite frames instead of resetting to frame 0");
    check(pickedMidStep,
          "pickActorPe32 failed to hit walking Camulos at interpolated fine center");
  }

  // 2. Bug 4: Fireball VFX flight height (liftZ == 0) & exact impact explosion
  //    coordinates for both point-blank (1-tile) and ranged (5-tile) casts.
  {
    auto runFireballExplosionCheck = [&](int tileDist, const char *label) {
      encounter::RealmBattleRequest req;
      req.realm = "Celtic/Plains";
      req.section = "CPsec01";
      req.summonRoster = {1, 5, 21};
      req.initialGuards = {{21, 1}}; // slot 2 = enemy Troll
      req.poolCapacity = 8;
      req.startingMana = 400;
      req.humanPlayer = true;
      req.powerPointsOnly = true;
      req.enableFullSpellbook = true;
      req.extraSpells = {71};
      auto inputs = encounter::loadRealmBattleInputs(install, req);
      auto prof = encounter::decodeInputs(std::move(inputs));
      prof.initial.native.wizards->admission.resource[1] = 0;
      auto seedLive = encounter::createLive(prof, 88u + unsigned(tileDist));

      game::Point targetTorsoFine{};
      game::Point casterFine{};
      seedLive.mutate([&](command_session::Continuation &c) {
        command_session::NativeCreatureGeometry geom(c, prof.native);
        const auto w0 = c.world.creatures.at(0u);
        casterFine = {w0.finePosition.x + w0.aimXY, w0.finePosition.y + w0.aimXY,
                      w0.finePosition.z + w0.aimZ};
        auto &enemy = c.world.creatures.at(2u);
        const command_session::model::Cell ePos{
            std::min(c.world.dimensions.x - 3, w0.ai.position.x + tileDist),
            w0.ai.position.y, w0.ai.position.z};
        geom.reserve(enemy, enemy.ai.position, false);
        enemy.ai.position = ePos;
        enemy.destination = ePos;
        enemy.ai.home = ePos;
        enemy.ai.motion = false;
        enemy.ai.health = enemy.ai.maximumHealth;
        enemy.ai.visible[0] = 30u;
        enemy.finePosition = {ePos.x * 32, ePos.y * 32, ePos.z * 16};
        geom.reserve(enemy, ePos, true);
        targetTorsoFine = {enemy.finePosition.x + enemy.aimXY,
                           enemy.finePosition.y + enemy.aimXY,
                           enemy.finePosition.z + enemy.aimZ};
      });

      scene::EncounterScene scene(install, seedLive.exportState());
      scene.setInWorldFogOfWar(false);
      const auto w0Pos = scene.committed().world.creatures.at(0u).ai.position;
      scene.centerCameraOnCell({w0Pos.x, w0Pos.y, w0Pos.z});

      const scene::SceneIdentity wizId{
          game::Family::creature, 0u, scene.committed().generations.at(0u)};
      const scene::SceneIdentity enemyId{
          game::Family::creature, 2u, scene.committed().generations.at(2u)};
      const auto explosionsBefore = scene.totalExplosionVisualsSpawned();
      scene.cast(wizId, 71u, enemyId);

      for (int t = 0; t < 20 && scene.totalExplosionVisualsSpawned() == explosionsBefore; ++t)
        scene.step();
      check(scene.totalExplosionVisualsSpawned() > explosionsBefore,
            std::string("Fireball (") + label + ") did not spawn explosion visual on impact");
      const auto expFine = scene.lastExplosionFine();
      check(expFine.has_value(),
            std::string("Fireball (") + label + ") missing lastExplosionFine telemetry");
      const int dxT = std::abs(expFine->x - targetTorsoFine.x);
      const int dyT = std::abs(expFine->y - targetTorsoFine.y);
      const int dzT = std::abs(expFine->z - targetTorsoFine.z);
      check(dxT <= 48 && dyT <= 48 && dzT <= 24,
            std::string("Fireball (") + label + ") explosion spawned away from target torso: exp=(" +
                std::to_string(expFine->x) + "," + std::to_string(expFine->y) + "," +
                std::to_string(expFine->z) + ") target=(" + std::to_string(targetTorsoFine.x) +
                "," + std::to_string(targetTorsoFine.y) + "," +
                std::to_string(targetTorsoFine.z) + ") caster=(" + std::to_string(casterFine.x) +
                "," + std::to_string(casterFine.y) + "," + std::to_string(casterFine.z) + ")");
      if (tileDist == 1) {
        const int distToTarget = dxT + dyT;
        const int distToCaster =
            std::abs(expFine->x - casterFine.x) + std::abs(expFine->y - casterFine.y);
        check(distToTarget < distToCaster,
              "Point-blank Fireball explosion must spawn on the hit enemy, not back on Cornelius");
      }
    };

    runFireballExplosionCheck(1, "point-blank 1-tile");
    runFireballExplosionCheck(5, "ranged 5-tile");
  }

  // 3. Bug 3 (UI input layer): With Fireball (71) armed, right-clicking empty ground
  //    at distance 10 tiles (creatureDistance ~20, > range=15 but <= range*2=30) while
  //    wizard 0 is walking must fall back to ground-aimed cast and NOT fail with
  //    "Target out of range" or "Wizard busy".
  {
    PureNativeBattleOptions opts;
    opts.assetsRoot = install;
    opts.realmScenario = "Celtic/Plains/CPsec01";
    opts.mode = encounter::BattleMode::roster;
    opts.commander = true;
    opts.seed = 47;
    opts.enableAudio = false;
    opts.spellbox.enabled = true;
    opts.spellbox.startingMana = 250;
    opts.spellbox.controlLimit = 12;
    opts.spellbox.defaultCastWindup = 3;
    opts.spellbox.talismans = {2u, 2u, 2u};
    opts.spellbox.extraSpells = {71u};

    PureNativeBattleWindow win(opts);
    win.resize(1280, 800);
    win.show();
    win.initializeForTests();
    QApplication::processEvents();
    check(win.isSessionReady(), "PureNativeBattleWindow failed to init for Fireball ground-aim test");

    auto *fireballBtn = win.findChild<QPushButton *>(QStringLiteral("Fireball"));
    check(fireballBtn != nullptr && fireballBtn->isEnabled(),
          "Fireball spell button missing or disabled");

    // Pick an empty walkable ground cell 9-11 tiles away from wizard 0 (dist 18..22 oct).
    const auto &state0 = win.session()->committed();
    const auto w0Pos = state0.world.creatures.at(0u).ai.position;
    const auto dims = state0.world.dimensions;
    std::optional<game::Point> groundAimCell;
    for (int dist = 10; dist >= 8 && !groundAimCell; --dist) {
      const std::array<game::Point, 4> probes{{
          {w0Pos.x + dist, w0Pos.y, w0Pos.z},
          {w0Pos.x - dist, w0Pos.y, w0Pos.z},
          {w0Pos.x, w0Pos.y + dist, w0Pos.z},
          {w0Pos.x, w0Pos.y - dist, w0Pos.z},
      }};
      for (const auto &p : probes) {
        if (p.x < 2 || p.x >= dims.x - 2 || p.y < 2 || p.y >= dims.y - 2)
          continue;
        bool occupied = false;
        for (const auto &cr : state0.world.creatures) {
          if (cr.ai.active && cr.ai.health > 0 &&
              std::abs(cr.ai.position.x - p.x) <= 1 &&
              std::abs(cr.ai.position.y - p.y) <= 1) {
            occupied = true;
            break;
          }
        }
        if (occupied)
          continue;
        win.centerCameraOnCell(p);
        QApplication::processEvents();
        if (const auto sp = win.session()->projectCellToScreen(p)) {
          if (!win.session()->pickActor(int(sp->x()), int(sp->y())) &&
              win.session()->pickGround(int(sp->x()), int(sp->y())).has_value()) {
            groundAimCell = p;
            break;
          }
        }
      }
    }
    check(groundAimCell.has_value(),
          "Could not find empty pickable ground tile 8-10 tiles away for Fireball range test");

    // Start wizard 0 walking first so ai.motion is true.
    const auto wizId = win.session()->battle()->wizard;
    auto *mutSession = const_cast<scene::EncounterScene *>(win.session());
    (void)mutSession->requestGroupAtCell(
        {wizId}, *groundAimCell, encounter::Formation::line, encounter::Directive::automatic);
    for (int t = 0; t < 6 && !win.session()->committed().world.creatures.at(0u).ai.motion; ++t)
      win.stepSimulationTicksForTests(1);
    check(win.session()->committed().world.creatures.at(0u).ai.motion,
          "Wizard 0 did not start walking before Fireball UI click test");

    // Arm Fireball and right-click the empty ground cell at distance 8-10 tiles.
    fireballBtn->click();
    QApplication::processEvents();
    check(win.lastHudSnapshot().aimingSpellId == std::optional<unsigned>(71u),
          "Clicking Fireball must arm spell 71");

    win.centerCameraOnCell(*groundAimCell);
    QApplication::processEvents();
    const auto sp = win.session()->projectCellToScreen(*groundAimCell);
    check(sp.has_value(), "Ground aim cell failed to project to screen");
    const auto wp = win.toWidgetPoint(*sp);
    check(wp.has_value(), "Ground aim cell failed to map to widget point");

    const unsigned castsBefore = win.session()->committed().native.wizards->casts;
    const unsigned refusedBefore = win.session()->committed().native.wizards->refusedCasts;
    const unsigned interruptedBefore = win.session()->committed().native.wizards->interruptions;
    QMouseEvent rightClick(QEvent::MouseButtonPress, QPointF(*wp), QPointF(*wp),
                           Qt::RightButton, Qt::RightButton, Qt::NoModifier);
    QApplication::sendEvent(&win.viewport(), &rightClick);
    QApplication::processEvents();
    for (int t = 0;
         t < 12 &&
         win.session()->committed().native.wizards->controllers.at(0u).pendingCast.has_value();
         ++t) {
      win.stepSimulationTicksForTests(1);
      QApplication::processEvents();
    }
    const auto &wsFb = *win.session()->committed().native.wizards;
    const auto &w0Fb = win.session()->committed().world.creatures.at(0u);
    const auto &pcFb = wsFb.controllers.at(0u).pendingCast;
    check(wsFb.casts > castsBefore,
          "Right-clicking empty ground at 8-10 tiles with Fireball armed while walking must cast "
          "(feedback=" + win.lastHudSnapshot().feedbackMessage.toStdString() +
          " castsDelta=" + std::to_string(wsFb.casts - castsBefore) +
          " refusedDelta=" + std::to_string(wsFb.refusedCasts - refusedBefore) +
          " intDelta=" + std::to_string(wsFb.interruptions - interruptedBefore) +
          " pc=" + std::to_string(pcFb.has_value()) +
          " pcRem=" + std::to_string(pcFb ? pcFb->remainingTicks : 0u) +
          " motion=" + std::to_string(w0Fb.ai.motion) +
          " beh=" + std::to_string(w0Fb.ai.behavior) +
          " pend=" + std::to_string(w0Fb.ai.pending) + ")");
  }
}

} // namespace

void testScrollViewerModalAndVisibilityHudAlerts(const fs::path &install) {
  // 1. LiveHudAssets loads retail Text/scrolls.txt and Bitmaps/Scroll.BMP (520x364).
  LiveHudAssets assets;
  QString err;
  check(assets.load(QString::fromStdString(install.string()), &err),
        "LiveHudAssets::load failed for scroll parity test");
  check(assets.hasScrollText() && assets.scrollCount() >= 20u,
        "#01 G03: retail Text/scrolls.txt must load >= 20 scrolls");
  const auto s1 = assets.resolveScroll(1u);
  check(s1.found && s1.heading == "Sacrificial altar" &&
            s1.body.find("offer a sacrifice") != std::string::npos,
        "#01 G04..G07: Scroll1 must resolve exact ~HS/~HE heading and ~BS/~BE body");
  const auto sOob = assets.resolveScroll(999u);
  check(!sOob.found && sOob.heading == mnm::assets::kPe32DefaultScrollHeading &&
            sOob.body == mnm::assets::kPe32DefaultScrollBody,
        "#01 G03: out-of-range scrollId must fall back to PE32 defaults");
  check(!assets.scrollBackdrop().isNull(),
        "#01 G01: retail Bitmaps/Scroll.BMP must decode into scrollBackdrop()");

  // 2. NativeScrollViewerWidget G01 lazy 520x364 surface reuse, G02 animation guard, & pan formula.
  check(NativeScrollViewerWidget::computePe32OpenSoundPan(800, 140, 520) ==
            ((0x1a0a / (800 + 520)) * (140 + 260) - 0xd05),
        "#01 0x004db20d: PE32 3D scroll sound pan formula mismatch");
  NativeScrollViewerWidget viewer;
  viewer.resize(800, 600);
  check(!viewer.hasBackdropSurface() && viewer.backdropAllocationCount() == 0u,
        "#01 G01: backdrop surface must be lazily allocated on first openScroll");
  viewer.openScroll(1u, QString::fromStdString(s1.heading), QString::fromStdString(s1.body),
                    assets.scrollBackdrop(), true);
  check(viewer.modalActive() && viewer.activeScrollId() == 1u &&
            viewer.hasBackdropSurface() &&
            viewer.backdropSurfaceSize() == QSize(520, 364) &&
            viewer.backdropAllocationCount() == 1u &&
            viewer.animationState() != nullptr &&
            viewer.animationState()->mode == 2 &&
            viewer.animationState()->msPerFrame == 58,
        "#01 G01/G02: first openScroll must allocate 520x364 surface and start unroll animation");
  // Second open reuses cached backdrop surface (G01 taken arm) and supports animation-disabled guard (G02).
  viewer.openScroll(2u, QStringLiteral("Trapped"), QStringLiteral("Body"),
                    assets.scrollBackdrop(), false);
  check(viewer.backdropAllocationCount() == 1u && viewer.animationState() == nullptr,
        "#01 G01/G02: second openScroll must reuse backdrop surface and handle null animation safely");
  viewer.clearScroll();
  check(!viewer.modalActive(), "clearScroll must close scroll modal");

  // 3. PureNativeBattleWindow live integration: openScrollModal plays sound 813 (0x32d), pauses,
  //    blocks input router, and closes cleanly.
  PureNativeBattleOptions opts;
  opts.assetsRoot = install;
  opts.mode = encounter::BattleMode::standard;
  opts.seed = 23;
  opts.enableAudio = true;
  opts.silentAudio = true;
  PureNativeBattleWindow window(opts);
  window.resize(1024, 720);
  window.show();
  window.initializeForTests();
  QApplication::processEvents();
  check(window.isSessionReady() && window.scrollViewerWidget() != nullptr,
        "battle window must initialize scrollViewerWidget");
  window.openScrollModal(1u);
  QApplication::processEvents();
  check(window.scrollViewerWidget()->modalActive() &&
            window.scrollViewerWidget()->activeScrollId() == 1u &&
            window.scrollViewerWidget()->headingText() == QStringLiteral("Sacrificial altar") &&
            !window.isBattleRunning(),
        "#01 G07: openScrollModal must pause world and show resolved Scroll1");
  bool played813 = false;
  if (window.battleAudio()) {
    for (const auto &ev : window.battleAudio()->recentPlayedEvents()) {
      if (ev.soundId == 813) {
        played813 = true;
        break;
      }
    }
  }
  check(played813, "#01 0x004db266: openScrollModal must play PE32 sound 0x32d (813)");
  window.closeScrollModal();
  QApplication::processEvents();
  check(!window.scrollViewerWidget()->modalActive(),
        "closeScrollModal must dismiss the modal scroll viewer");
}

void testUnhappyPathModalStackingFocusAndTutorial(const fs::path &install) {
  // 1. Celtic R9 Tutorial end-to-end UX:
  //    - Non-tutorial EVENT_1 suspends input router (no world-click leakage)
  //    - Right-clicking the dialogue card advances EVENT_1 -> EVENT_2 (SPELL_SELECTED 14)
  //    - Tutorial prompt EVENT_2 keeps router unsuspended so player can cast/select
  //    - Selecting & casting Zombie (14) walks EVENT_2 -> EVENT_3 -> EVENT_4
  //    - Space / viewport click advances non-tutorial EVENT_4 without leaking orders
  {
    PureNativeBattleOptions opts;
    opts.assetsRoot = install;
    opts.realmScenario = "Celtic/Forest/CFsec01";
    opts.mission.enabled = true;
    opts.mission.realm = "Celtic";
    opts.mission.regionId = 9;
    opts.mission.difficulty = 0;
    opts.powerPointsOnlyOverride = true;
    opts.summonRoster = {1u, 14u};
    opts.spellbox.enabled = true;
    opts.spellbox.startingMana = 50u;
    opts.spellbox.maxHealth = 200u;
    opts.spellbox.controlLimit = 15u;
    opts.spellbox.defaultCastWindup = 3u;
    opts.spellbox.talismans = {1u, 1u, 1u};
    opts.spellbox.grantIngredients = {1u, 3u, 4u};
    opts.spellbox.extraSpells = {71u};
    std::array<int, 63> tutorialSlots{};
    tutorialSlots.fill(-1);
    tutorialSlots[0] = 3;
    tutorialSlots[21] = 1;
    tutorialSlots[42] = 4;
    opts.spellbox.talismanAssignments = tutorialSlots;
    opts.seed = 909u;
    opts.commander = true;
    opts.enableAudio = false;
    opts.smokeTest = false;

    PureNativeBattleWindow win(opts);
    win.resize(1280, 800);
    win.show();
    win.initializeForTests();
    QApplication::processEvents();

    auto *session = win.session();
    check(session != nullptr && session->isCampaignMission(),
          "Celtic R9 tutorial must initialize as a campaign mission");

    for (int i = 0; i < 40; ++i) {
      const auto m = session->missionStatus();
      if (m && m->pausedForDialogue && m->pendingDialogue)
        break;
      win.stepSimulationTicksForTests(1);
    }
    QApplication::processEvents();

    auto *card = win.dialogueCardWidget();
    check(card != nullptr && !card->isHidden() && card->activeEventId() == 1u,
          "Celtic R9 tutorial must display EVENT_1 Hermes greeting");
    check(win.inputRouter().isSuspended(),
          "Non-tutorial mission dialogue EVENT_1 must suspend NativeInputRouter");

    // Modal stacking: F1 Controls over active dialogue must block F4/F3/R/Space/Enter/F12
    // from leaking to the dialogue or opening Grimoire underneath.
    {
      QKeyEvent f1Open(QEvent::KeyPress, Qt::Key_F1, Qt::NoModifier);
      QApplication::sendEvent(&win.viewport(), &f1Open);
      QApplication::processEvents();
      check(win.isControlsOverlayVisible(), "F1 must open Controls overlay");

      QKeyEvent f4Leak(QEvent::KeyPress, Qt::Key_F4, Qt::NoModifier);
      QApplication::sendEvent(&win.viewport(), &f4Leak);
      QKeyEvent f3Leak(QEvent::KeyPress, Qt::Key_F3, Qt::NoModifier);
      QApplication::sendEvent(&win.viewport(), &f3Leak);
      QKeyEvent rLeak(QEvent::KeyPress, Qt::Key_R, Qt::NoModifier);
      QApplication::sendEvent(&win.viewport(), &rLeak);
      QKeyEvent enterLeak(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
      QApplication::sendEvent(&win.viewport(), &enterLeak);
      QKeyEvent f12Leak(QEvent::KeyPress, Qt::Key_F12, Qt::NoModifier);
      QApplication::sendEvent(&win.viewport(), &f12Leak);
      QApplication::processEvents();

      check(!win.isGrimoireOverlayVisible(), "F4 must not stack Grimoire over F1 Controls overlay");
      check(!win.isPerformanceHudVisible(), "F3 must not fire behind F1 Controls overlay");
      check(!win.isRoofRemovalActive(), "R must not toggle roofs behind F1 Controls overlay");
      check(card->activeEventId() == 1u && !card->isHidden(),
            "Enter/F12 must not dismiss dialogue underneath F1 Controls overlay");

      // Scaling switch & resize while overlays are open must keep overlays valid & visible.
      win.setViewportScaling(GlViewport::Scaling::Smooth);
      win.setViewportScaling(GlViewport::Scaling::Integer);
      win.resize(1024, 700);
      QApplication::processEvents();
      check(win.isControlsOverlayVisible() && !card->isHidden(),
            "Scaling switch and resize must preserve active overlays cleanly");
      win.setViewportScaling(GlViewport::Scaling::Sharp);
      win.resize(1280, 800);
      QApplication::processEvents();

      // Opening confirm modal while F1 is open must hide F1 rather than stacking.
      win.requestConfirm(QStringLiteral("Stacking check?"), QStringLiteral("Yes"),
                         QStringLiteral("No"), {});
      QApplication::processEvents();
      check(!win.isControlsOverlayVisible(),
            "requestConfirm must hide F1 Controls overlay instead of stacking");
      check(win.confirmModalWidget() != nullptr && win.confirmModalWidget()->modalActive(),
            "confirmModal must be active");
      QKeyEvent escConfirm(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
      QApplication::sendEvent(win.confirmModalWidget(), &escConfirm);
      QApplication::processEvents();
      check(!win.confirmModalWidget()->modalActive(), "Esc must dismiss confirmModal");
      check(card->activeEventId() == 1u && !card->isHidden(),
            "Dismissing confirmModal must preserve underlying EVENT_1 dialogue");
    }

    // F4 Grimoire over active dialogue must block Space/Enter/F12 and never auto-resume behind dialogue.
    {
      QKeyEvent f4Open(QEvent::KeyPress, Qt::Key_F4, Qt::NoModifier);
      QApplication::sendEvent(&win.viewport(), &f4Open);
      QApplication::processEvents();
      check(win.isGrimoireOverlayVisible(), "F4 must open Grimoire overlay");

      QKeyEvent spaceLeak(QEvent::KeyPress, Qt::Key_Space, Qt::NoModifier);
      QApplication::sendEvent(&win.viewport(), &spaceLeak);
      QKeyEvent f12Leak(QEvent::KeyPress, Qt::Key_F12, Qt::NoModifier);
      QApplication::sendEvent(&win.viewport(), &f12Leak);
      QApplication::processEvents();
      check(card->activeEventId() == 1u && !card->isHidden(),
            "Space/F12 must not dismiss dialogue underneath Grimoire");

      QKeyEvent f4Close(QEvent::KeyPress, Qt::Key_F4, Qt::NoModifier);
      QApplication::sendEvent(&win.viewport(), &f4Close);
      QApplication::processEvents();
      check(!win.isGrimoireOverlayVisible(), "F4 must close Grimoire overlay");
      check(!win.isBattleRunning(),
            "Closing Grimoire while EVENT_1 dialogue is paused must NOT auto-resume battle");
      check(win.inputRouter().isSuspended(),
            "Input router must remain suspended while non-tutorial EVENT_1 is still active");
    }

    // Right-clicking the dialogue card advances EVENT_1 ("Click any mouse button to clear a speech scroll")
    // straight into EVENT_2 (TutorialCommand = SPELL_SELECTED, TutorialSpell = 14).
    {
      const QPoint clickPos = card->rect().center();
      QMouseEvent rClick(QEvent::MouseButtonPress, QPointF(clickPos),
                         QPointF(card->mapToGlobal(clickPos)),
                         Qt::RightButton, Qt::RightButton, Qt::NoModifier);
      QApplication::sendEvent(card, &rClick);
      QApplication::processEvents();
    }
    check(!card->isHidden() && card->activeEventId() == 2u,
          "Right-clicking EVENT_1 speech scroll must advance to tutorial EVENT_2 (SPELL_SELECTED 14)");
    check(!win.inputRouter().isSuspended(),
          "Active tutorial prompt EVENT_2 must keep NativeInputRouter unsuspended for player actions");

    // Authentic player tutorial flow:
    // On EVENT_2 ("select your zombie spell by clicking on the zombie icon with the LEFT mouse button"),
    // click the Zombie spell button (14) -> satisfies SPELL_SELECTED 14 and arms Zombie.
    auto *zombieBtn = win.hud().wizardSpellBar()->spellButton(14u);
    check(zombieBtn != nullptr && zombieBtn->isVisible(),
          "Tutorial HUD must expose visible Zombie spell button (14)");
    zombieBtn->click();
    QApplication::processEvents();

    // Advance past EVENT_3's 5-tick PrePause -> EVENT_3 ("Now cast the zombie spell by clicking
    // with the RIGHT mouse") appears with Zombie still armed.
    for (int i = 0; i < 20; ++i) {
      const auto m = session->missionStatus();
      if (m && m->pausedForDialogue && m->pendingDialogue &&
          m->pendingDialogue->eventId == 3u) {
        break;
      }
      win.stepSimulationTicksForTests(1);
    }
    QApplication::processEvents();
    check(card->activeEventId() == 3u && !win.inputRouter().isSuspended(),
          "Tutorial EVENT_3 (SPELL_CAST 14) must appear and keep input router active");

    // Right-click a valid ground cell near Cornelius to cast the armed Zombie spell ->
    // satisfies SPELL_CAST 14 and immediately advances to non-tutorial EVENT_4.
    {
      const auto wp = session->committed().world.creatures.at(0).ai.position;
      const auto dims = session->committed().world.dimensions;
      bool rightClickedCast = false;
      for (int r = 1; r <= 4 && !rightClickedCast; ++r) {
        for (int dy = -r; dy <= r && !rightClickedCast; ++dy) {
          for (int dx = -r; dx <= r && !rightClickedCast; ++dx) {
            if (std::max(std::abs(dx), std::abs(dy)) != r)
              continue;
            const int cx = ((wp.x + dx) % dims.x + dims.x) % dims.x;
            const int cy = ((wp.y + dy) % dims.y + dims.y) % dims.y;
            if (const auto sp = session->projectCellToScreen({cx, cy, wp.z})) {
              if (const auto wpt = win.toWidgetPoint(*sp)) {
                QMouseEvent castClick(QEvent::MouseButtonPress, QPointF(*wpt),
                                      QPointF(win.viewport().mapToGlobal(*wpt)),
                                      Qt::RightButton, Qt::RightButton, Qt::NoModifier);
                QApplication::sendEvent(&win.viewport(), &castClick);
                QApplication::processEvents();
                const auto m = session->missionStatus();
                if (!m || !m->pausedForDialogue || !m->pendingDialogue ||
                    m->pendingDialogue->eventId != 3u) {
                  rightClickedCast = true;
                }
              }
            }
          }
        }
      }
      check(rightClickedCast, "Right-clicking ground on EVENT_3 must cast Zombie and advance tutorial");
    }
    for (int i = 0; i < 20; ++i) {
      const auto m = session->missionStatus();
      if (m && m->pausedForDialogue && m->pendingDialogue &&
          m->pendingDialogue->eventId == 4u) {
        break;
      }
      win.stepSimulationTicksForTests(1);
    }
    QApplication::processEvents();
    check(card->activeEventId() == 4u && win.inputRouter().isSuspended(),
          "Non-tutorial EVENT_4 (mana explanation) must suspend input router");

    // Pressing Space on viewport advances non-tutorial EVENT_4 cleanly.
    {
      QKeyEvent spaceAck(QEvent::KeyPress, Qt::Key_Space, Qt::NoModifier);
      QApplication::sendEvent(&win.viewport(), &spaceAck);
      QApplication::processEvents();
    }
    check(card->activeEventId() != 4u,
          "Pressing Space must advance non-tutorial mission dialogue EVENT_4");

    // Standalone F9 fullscreen toggle via direct key event (no QShortcut).
    const bool fsBefore = win.isFullscreenActive();
    QKeyEvent f9Press(QEvent::KeyPress, Qt::Key_F9, Qt::NoModifier);
    QApplication::sendEvent(&win.viewport(), &f9Press);
    QApplication::processEvents();
    check(win.isFullscreenActive() != fsBefore,
          "Direct F9 key event on viewport must toggle standalone fullscreen");
    QKeyEvent f9Restore(QEvent::KeyPress, Qt::Key_F9, Qt::NoModifier);
    QApplication::sendEvent(&win.viewport(), &f9Restore);
    QApplication::processEvents();
    check(win.isFullscreenActive() == fsBefore, "Second F9 key event must restore fullscreen state");
  }

  // 2. Focus-loss mid-box-drag & mid-middle-pan cleanup (standalone & embedded-equivalent).
  {
    PureNativeBattleOptions opts;
    opts.assetsRoot = install;
    opts.mode = encounter::BattleMode::roster;
    opts.seed = 17;
    opts.commander = true;
    opts.enableAudio = false;
    opts.smokeTest = true;

    PureNativeBattleWindow win(opts);
    win.resize(960, 640);
    win.show();
    win.initializeForTests();
    QApplication::processEvents();
    check(!win.inputRouter().isSuspended(), "Router must be active in fresh skirmish");

    auto *rb = win.viewport().findChild<QRubberBand *>();
    check(rb != nullptr, "NativeInputRouter must own a QRubberBand on viewport");

    int boxSelectEmits = 0;
    QObject::connect(&win.inputRouter(), &hud::NativeInputRouter::boxSelectionRequested,
                     [&](const std::vector<hud::UnitId> &) { ++boxSelectEmits; });

    const QPoint p0(120, 120);
    const QPoint p1(280, 240);
    QMouseEvent press(QEvent::MouseButtonPress, QPointF(p0), QPointF(win.viewport().mapToGlobal(p0)),
                      Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent move(QEvent::MouseMove, QPointF(p1), QPointF(win.viewport().mapToGlobal(p1)),
                     Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&win.viewport(), &press);
    QApplication::sendEvent(&win.viewport(), &move);
    QApplication::processEvents();
    check(rb->isVisible(), "Dragging past startDragDistance must show selection QRubberBand");

    // Simulate focus loss (e.g. Alt-Tab in campaign-embedded mode where WindowDeactivate
    // never reaches child widgets).
    QFocusEvent focusOut(QEvent::FocusOut, Qt::ActiveWindowFocusReason);
    QApplication::sendEvent(&win.viewport(), &focusOut);
    QApplication::processEvents();
    check(!rb->isVisible(), "FocusOut mid-drag must cancel and hide QRubberBand immediately");

    // Releasing left button after FocusOut must NOT fire a stale boxSelectionRequested.
    QMouseEvent release(QEvent::MouseButtonRelease, QPointF(p1),
                        QPointF(win.viewport().mapToGlobal(p1)),
                        Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(&win.viewport(), &release);
    QApplication::processEvents();
    check(boxSelectEmits == 0,
          "FocusOut mid-drag must prevent stale boxSelectionRequested on subsequent release");

    // Verify middle-mouse pan is also cancelled on FocusOut.
    int panEmits = 0;
    QObject::connect(&win.inputRouter(), &hud::NativeInputRouter::cameraPanRequested,
                     [&](int, int) { ++panEmits; });
    QMouseEvent midPress(QEvent::MouseButtonPress, QPointF(p0),
                         QPointF(win.viewport().mapToGlobal(p0)),
                         Qt::MiddleButton, Qt::MiddleButton, Qt::NoModifier);
    QApplication::sendEvent(&win.viewport(), &midPress);
    QFocusEvent focusOut2(QEvent::FocusOut, Qt::ActiveWindowFocusReason);
    QApplication::sendEvent(&win.viewport(), &focusOut2);
    QMouseEvent midMove(QEvent::MouseMove, QPointF(p1), QPointF(win.viewport().mapToGlobal(p1)),
                        Qt::NoButton, Qt::MiddleButton, Qt::NoModifier);
    QApplication::sendEvent(&win.viewport(), &midMove);
    QApplication::processEvents();
    check(panEmits == 0, "FocusOut mid-middle-pan must cancel active camera pan");
  }
}

int main(int argc, char **argv) try {
  QApplication app(argc, argv);
  testModeParsing();
  if (argc == 3 && std::string_view(argv[2]) == "--ux-tutorial-only") {
    testUnhappyPathModalStackingFocusAndTutorial(fs::path(argv[1]));
    std::cout << "pure-native-battle-test (--ux-tutorial-only): all UX & tutorial checks passed\n";
    return 0;
  }
  if (argc == 3 && std::string_view(argv[2]) == "--audio-only") {
    testScenarioCatalogAndNativeAudio(fs::path(argv[1]));
    testAudioParityPerSpellObjectAndCreatureActions(fs::path(argv[1]));
    std::cout << "pure-native-battle-test (--audio-only): all audio parity checks passed\n";
    return 0;
  }
  if (argc == 3 && std::string_view(argv[2]) == "--artifact-hud-only") {
    testArtifactPickupVisualsAndHudActivation(fs::path(argv[1]));
    std::cout << "pure-native-battle-test (--artifact-hud-only): all artifact pickup & HUD checks passed\n";
    return 0;
  }
  if (argc == 3 && std::string_view(argv[2]) == "--control-groups-only") {
    testControlGroupsAndIdleCycling(fs::path(argv[1]));
    std::cout << "pure-native-battle-test (--control-groups-only): all control-group & HUD checks passed\n";
    return 0;
  }
  if (argc == 3 && std::string_view(argv[2]) == "--double-click-only") {
    testDoubleClickSelectsVisibleSameType(fs::path(argv[1]));
    std::cout << "pure-native-battle-test (--double-click-only): all double-click checks passed\n";
    return 0;
  }
  if (argc == 3 && std::string_view(argv[2]) == "--speech-box-only") {
    testLevel1SpeechBoxPlacementAndSkipSequence(fs::path(argv[1]));
    std::cout << "pure-native-battle-test (--speech-box-only): all Level 1 speech-box & skip checks passed\n";
    return 0;
  }
  if (argc == 3 && std::string_view(argv[2]) == "--camulos-fireball-only") {
    testPe32CastOrbDeliveryAndWizardCastAnimation(fs::path(argv[1]));
    testCeltic1CamulosWalkContinuityAndFireballFixes(fs::path(argv[1]));
    std::cout << "pure-native-battle-test (--camulos-fireball-only): all Camulos & Fireball checks passed\n";
    return 0;
  }
  if (argc == 3 && std::string_view(argv[2]) == "--scroll-hud-parity-only") {
    testScrollViewerModalAndVisibilityHudAlerts(fs::path(argv[1]));
    std::cout << "pure-native-battle-test (--scroll-hud-parity-only): all ScrollViewer & HUD checks passed\n";
    return 0;
  }
  if (argc == 3 && std::string_view(argv[2]) == "--consecutive-summon-only") {
    testConsecutiveSummonKeepsArmed(fs::path(argv[1]));
    std::cout << "pure-native-battle-test (--consecutive-summon-only): all consecutive cast checks passed\n";
    return 0;
  }
  if (argc == 2) {
    testScenarioCatalogAndNativeAudio(fs::path(argv[1]));
    testAudioParityPerSpellObjectAndCreatureActions(fs::path(argv[1]));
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
    testConsecutiveSummonKeepsArmed(fs::path(argv[1]));
    testPe32CastOrbDeliveryAndWizardCastAnimation(fs::path(argv[1]));
    testArtifactPickupVisualsAndHudActivation(fs::path(argv[1]));
    testDoubleClickSelectsVisibleSameType(fs::path(argv[1]));
    testLevel1SpeechBoxPlacementAndSkipSequence(fs::path(argv[1]));
    testCeltic1CamulosWalkContinuityAndFireballFixes(fs::path(argv[1]));
    testScrollViewerModalAndVisibilityHudAlerts(fs::path(argv[1]));
    testUnhappyPathModalStackingFocusAndTutorial(fs::path(argv[1]));
  } else if (argc > 2) {
    std::cerr << "Usage: pure-native-battle-test [INSTALLED_GAME_ROOT [--audio-only]]\n";
    return 2;
  }
  std::cout << "pure-native-battle-test: all checks passed\n";
  return 0;
} catch (const std::exception &error) {
  std::cerr << "pure-native-battle-test failed: " << error.what() << '\n';
  return 1;
}
