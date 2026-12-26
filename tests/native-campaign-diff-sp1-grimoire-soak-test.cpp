// End-to-end integration soak covering:
//   Sub-arm 1: 4-tier Campaign Difficulty matrix (0=Initiate, 1=Apprentice,
//              2=Adept/Sorcerer, 3=Wizard) — enemy wizard 6-stat scaling (0x005929ae),
//              enemyDamagePct & AI randomness, difficulty-gated EVT events across
//              Celtic/Greek/Medieval, and XP / rating replay-delta progression.
//   Sub-arm 2: Official UK SP1 (v1.100) vs retail v1.000 live parity — Greek R3
//              (Dionysus/Ariadne) & Greek R5 (Philoctetes/Mobus) wizards, creature
//              HP/rank XP patches (Elf/Vampire/Eye), spell mana/duration/range/damage
//              patches, live spell casting & summon HP delta, and PureNativeGrimoireAdapter
//              + GrimoireWidget live stat/recipe toggle parity.
//   Sub-arm 3: Full 21-ingredient Grimoire & Talisman crafting (Law/Neutral/Chaos,
//              nativeXpResearch + pe32FreePortmanteau), live CampaignMissionSession
//              spellbook handoff, live battle observations -> monotonic Grimoire growth,
//              and lossless JSON + .mnmc + MNMCAMP save/reload persistence.
//   Sub-arm 4: Permanent vs temporary ally deaths (RBF-10), persistent campaign script
//              flags (FlagSet 1..3), MNMMIS01 v9 mid-mission checkpoint round-trip,
//              and both Dinas Emrys (Medieval/16) endings — Normal (difficulty=1) vs
//              Wizard secret Mythos Games ending (difficulty=3, RBF-09 UndeadLucan with
//              Lucan permanently dead from Carbonek) + strictPe32V1000Data negative control.

#include "grimoire_widget.hpp"
#include "pure_native_campaign_state.hpp"
#include "pure_native_grimoire_adapter.hpp"
#pragma push_macro("slots")
#undef slots
#include "../apps/native-encounter/campaign_mission.hpp"
#include "../apps/native-encounter/encounter.hpp"
#include "../game/persistence/save_library.hpp"
#include "../game/simulation/difficulty_artifacts.hpp"
#include "../game/simulation/pe32_progression_rules.hpp"
#pragma pop_macro("slots")
#include <QApplication>
#include <QTemporaryDir>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;
namespace game = mnm::game;
namespace enc = mnm::encounter;
namespace shell = mnm::shell;

namespace {

void require(bool cond, const std::string &msg) {
  if (!cond)
    throw std::runtime_error(msg);
}

std::string toLowerAscii(std::string_view sv) {
  std::string out(sv);
  for (char &c : out) {
    if (c >= 'A' && c <= 'Z')
      c = static_cast<char>(c - 'A' + 'a');
  }
  return out;
}

bool hasSpellInBook(const mnm::command_session::NativeWizardController &ctrl, unsigned spellId) {
  return spellId < ctrl.learned.size() &&
         (ctrl.learned[spellId] || ctrl.spellbook.innateSpells[spellId]);
}

const mnm::command_session::NativeWizardController *findControllerByName(
    const enc::CampaignMissionSession &session, std::string_view name) {
  const auto &c = session.continuation();
  if (!c.native.wizards)
    return nullptr;
  const std::string want = toLowerAscii(name);
  const auto &names = session.profile().allWizardNames;
  for (const auto &ctrl : c.native.wizards->controllers) {
    if (ctrl.actor < names.size() && toLowerAscii(names[ctrl.actor]) == want)
      return &ctrl;
  }
  return nullptr;
}

std::optional<std::size_t> findWizardProfileIndex(const enc::Profile &p, std::string_view name) {
  const std::string want = toLowerAscii(name);
  for (std::size_t i = 0; i < p.allWizardNames.size(); ++i) {
    if (toLowerAscii(p.allWizardNames[i]) == want)
      return i;
  }
  return std::nullopt;
}

void stepMissionTicks(enc::CampaignMissionSession &session, unsigned ticks) {
  for (unsigned t = 0; t < ticks; ++t) {
    if (session.pausedForDialogue()) {
      if (const auto dlg = session.pendingDialogue())
        (void)session.acknowledgeDialogue(dlg->eventId);
    }
    (void)session.step();
    if (session.outcome() != enc::MissionOutcome::inProgress)
      break;
  }
}

void stepUntilEventCompleted(enc::CampaignMissionSession &session, std::uint32_t eventId,
                             unsigned maxTicks, const std::string &ctx) {
  for (unsigned t = 0; t < maxTicks; ++t) {
    if (session.runner().isCompleted(eventId))
      return;
    if (session.pausedForDialogue()) {
      if (const auto dlg = session.pendingDialogue())
        (void)session.acknowledgeDialogue(dlg->eventId);
    }
    (void)session.step();
  }
  require(session.runner().isCompleted(eventId),
          ctx + ": event " + std::to_string(eventId) + " did not complete within " +
              std::to_string(maxTicks) + " ticks");
}

void walkPlayerThroughFirstOpenPortal(enc::CampaignMissionSession &session, const std::string &ctx) {
  require(!session.portals().empty(), ctx + ": expected at least one open exit portal");
  const enc::MissionPortal *openPortal = nullptr;
  for (const auto &p : session.portals()) {
    if (p.open && p.exitCharacter.empty()) {
      openPortal = &p;
      break;
    }
  }
  if (!openPortal)
    openPortal = &session.portals().front();
  const auto stand = session.resolvePortalEntryStand(*openPortal);
  const game::Point targetScript =
      stand ? session.config().coordTransform.toScript(*stand) : openPortal->scriptPosition;
  require(session.relocateActor("Cornelius", targetScript),
          ctx + ": failed to relocate Cornelius onto exit portal");
  for (unsigned t = 0; t < 80u; ++t) {
    if (session.pausedForDialogue()) {
      if (const auto dlg = session.pendingDialogue())
        (void)session.acknowledgeDialogue(dlg->eventId);
    }
    (void)session.step();
    if (session.outcome() == enc::MissionOutcome::victory)
      break;
  }
  require(session.outcome() == enc::MissionOutcome::victory,
          ctx + ": expected MissionOutcome::victory after portal exit");
  require(session.playerExitedViaPortal(),
          ctx + ": expected playerExitedViaPortal() == true");
}

// ============================================================================
// Sub-arm 1: 4-Tier Campaign Difficulty Matrix (0=Initiate .. 3=Wizard)
// ============================================================================
void subArm1DifficultyMatrix(const fs::path &install, std::uint64_t seed) {
  const auto t0 = std::chrono::steady_clock::now();

  // 1A. Verify PE32 difficulty table & modifiers across all 4 tiers.
  std::array<int, 4> prevDmgPct{};
  std::array<int, 4> prevAiRand{};
  for (std::uint32_t d = 0; d <= 3u; ++d) {
    const auto mods = game::difficultyModifiers(d);
    require(static_cast<std::uint32_t>(mods.level) == d, "difficultyModifiers clamp mismatch");
    prevDmgPct[d] = mods.enemyDamagePct;
    prevAiRand[d] = game::pe32DifficultyAiRandomnessPct(mods.level);
    if (d > 0u) {
      require(prevDmgPct[d] > prevDmgPct[d - 1u], "enemyDamagePct must increase monotonically");
      require(prevAiRand[d] <= prevAiRand[d - 1u],
              "PE32 AI randomness pct must be non-increasing on higher difficulty");
    }
  }
  require(prevDmgPct == std::array<int, 4>{85, 100, 115, 130},
          "unexpected enemyDamagePct table across 0..3");
  require(prevAiRand == std::array<int, 4>{60, 15, 0, 0},
          "unexpected PE32 AI randomness table across 0..3");

  // 1B. Live enemy wizard 6-stat scaling on Greek R3 (DifficultyModifier=100) and
  //     Medieval R16 (Chaos/Neutral/LawOverlord DiffMod=100 vs UndeadLucan DiffMod=0).
  std::array<game::Pe32WizardStats, 4> dionysusStats{};
  std::array<game::Pe32WizardStats, 4> ariadneStats{};
  std::array<game::Pe32WizardStats, 4> lawOverlordStats{};
  std::array<game::Pe32WizardStats, 4> undeadLucanStats{};
  for (int d = 0; d <= 3; ++d) {
    enc::InstalledMissionLoadOptions g3Opts;
    g3Opts.realm = "Greek";
    g3Opts.regionId = 3;
    g3Opts.difficulty = d;
    g3Opts.seed = static_cast<unsigned>(seed + static_cast<std::uint64_t>(d));
    g3Opts.regionSeed = g3Opts.seed;
    g3Opts.autoCompleteDialogue = true;
    const auto loadedG3 = enc::loadInstalledCampaignMission(install, g3Opts);
    const auto dioIdx = findWizardProfileIndex(loadedG3.profile, "Dionysus");
    const auto ariIdx = findWizardProfileIndex(loadedG3.profile, "Ariadne");
    require(dioIdx.has_value() && ariIdx.has_value(),
            "Greek R3 missing Dionysus or Ariadne wizard profile");
    dionysusStats[static_cast<std::size_t>(d)] = loadedG3.profile.wizardPe32ScaledStats[*dioIdx];
    ariadneStats[static_cast<std::size_t>(d)] = loadedG3.profile.wizardPe32ScaledStats[*ariIdx];
    require(loadedG3.profile.wizardDifficultyModifiers[*dioIdx] == 100,
            "Greek R3 Dionysus expected DifficultyModifier=100");
    const game::Pe32WizardStats dioBase{650, 140, 12, 50, 50, 100};
    const auto expectedDio = game::applyPe32DifficultyStats(
        dioBase, static_cast<std::uint32_t>(d), 100, 0, loadedG3.profile.pe32DifficultyTable);
    require(dionysusStats[static_cast<std::size_t>(d)].health == expectedDio.health &&
                dionysusStats[static_cast<std::size_t>(d)].mana == expectedDio.mana &&
                dionysusStats[static_cast<std::size_t>(d)].controlLimit == expectedDio.controlLimit &&
                dionysusStats[static_cast<std::size_t>(d)].magicResist == expectedDio.magicResist &&
                dionysusStats[static_cast<std::size_t>(d)].intelligence == expectedDio.intelligence &&
                dionysusStats[static_cast<std::size_t>(d)].combatRating == expectedDio.combatRating,
            "Greek R3 Dionysus 6-stat difficulty scaling diverged from 0x005929ae at d=" +
                std::to_string(d));
    auto sessG3 = loadedG3.start(g3Opts.seed);
    const auto *dioCtrl = findControllerByName(sessG3, "Dionysus");
    require(dioCtrl != nullptr &&
                dioCtrl->maximumMana == static_cast<unsigned>(expectedDio.mana) &&
                dioCtrl->spellbook.controlLimit == static_cast<unsigned>(expectedDio.controlLimit),
            "Greek R3 live Dionysus controller stats mismatch at d=" + std::to_string(d));
    require(sessG3.continuation().world.creatures[dioCtrl->actor].ai.maximumHealth ==
                static_cast<unsigned>(expectedDio.health),
            "Greek R3 live Dionysus maxHealth mismatch at d=" + std::to_string(d));

    enc::InstalledMissionLoadOptions m16Opts;
    m16Opts.realm = "Medieval";
    m16Opts.regionId = 16;
    m16Opts.difficulty = d;
    m16Opts.seed = static_cast<unsigned>(seed + 100u + static_cast<std::uint64_t>(d));
    m16Opts.regionSeed = m16Opts.seed;
    m16Opts.autoCompleteDialogue = true;
    const auto loadedM16 = enc::loadInstalledCampaignMission(install, m16Opts);
    const auto lawIdx = findWizardProfileIndex(loadedM16.profile, "LawOverlord");
    const auto lucIdx = findWizardProfileIndex(loadedM16.profile, "UndeadLucan");
    require(lawIdx.has_value() && lucIdx.has_value(),
            "Medieval R16 missing LawOverlord or UndeadLucan (RBF-09)");
    lawOverlordStats[static_cast<std::size_t>(d)] = loadedM16.profile.wizardPe32ScaledStats[*lawIdx];
    undeadLucanStats[static_cast<std::size_t>(d)] = loadedM16.profile.wizardPe32ScaledStats[*lucIdx];
    require(loadedM16.profile.wizardDifficultyModifiers[*lucIdx] == 0,
            "Medieval R16 UndeadLucan expected DifficultyModifier=0");
  }
  for (std::size_t d = 1; d <= 3; ++d) {
    require(dionysusStats[d].health > dionysusStats[d - 1].health &&
                dionysusStats[d].mana > dionysusStats[d - 1].mana,
            "Dionysus HP/Mana must scale strictly across 0 < 1 < 2 < 3");
    require(lawOverlordStats[d].health > lawOverlordStats[d - 1].health &&
                lawOverlordStats[d].combatRating > lawOverlordStats[d - 1].combatRating,
            "LawOverlord HP/CombatRating must scale strictly across 0 < 1 < 2 < 3");
    require(undeadLucanStats[d].health == undeadLucanStats[0].health &&
                undeadLucanStats[d].mana == undeadLucanStats[0].mana,
            "DifficultyModifier=0 wizard (UndeadLucan) must stay unscaled across 0..3");
  }

  // 1C. Difficulty-gated EVT events across all 4 tiers on Celtic R3:
  //     verify zero out-of-tier events ever complete, AND tier-specific Zombie/Brownie
  //     deployments (E46/48/50 MinDiff 1/2/3 vs E52/54/56 MaxDiff 0/1/2) differentiate all 4 tiers!
  std::array<std::set<std::uint32_t>, 4> celtic3Completed{};
  for (int d = 0; d <= 3; ++d) {
    enc::InstalledMissionLoadOptions opts;
    opts.realm = "Celtic";
    opts.regionId = 3;
    opts.difficulty = d;
    opts.seed = static_cast<unsigned>(seed + 200u);
    opts.regionSeed = 17u;
    opts.autoCompleteDialogue = true;
    const auto loaded = enc::loadInstalledCampaignMission(install, opts);
    auto sess = loaded.start(opts.seed);
    stepMissionTicks(sess, 15u);
    for (const auto &ev : loaded.script.events) {
      if (!ev.valid || !sess.runner().isCompleted(ev.id))
        continue;
      if (ev.minimumDifficulty) {
        require(d >= *ev.minimumDifficulty,
                "Celtic R3 completed event " + std::to_string(ev.id) + " below minDifficulty");
      }
      if (ev.maximumDifficulty) {
        require(d <= *ev.maximumDifficulty,
                "Celtic R3 completed event " + std::to_string(ev.id) + " above maxDifficulty");
      }
      celtic3Completed[static_cast<std::size_t>(d)].insert(ev.id);
    }
    const auto &done = celtic3Completed[static_cast<std::size_t>(d)];
    require(done.count(52u) == (d <= 0 ? 1u : 0u), "Celtic R3 E52 (MaxDiff=0) gate mismatch");
    require(done.count(54u) == (d <= 1 ? 1u : 0u), "Celtic R3 E54 (MaxDiff=1) gate mismatch");
    require(done.count(56u) == (d <= 2 ? 1u : 0u), "Celtic R3 E56 (MaxDiff=2) gate mismatch");
    require(done.count(46u) == (d >= 1 ? 1u : 0u), "Celtic R3 E46 (MinDiff=1) gate mismatch");
    require(done.count(48u) == (d >= 2 ? 1u : 0u), "Celtic R3 E48 (MinDiff=2) gate mismatch");
    require(done.count(50u) == (d >= 3 ? 1u : 0u), "Celtic R3 E50 (MinDiff=3) gate mismatch");
  }
  for (std::size_t a = 0; a < 4; ++a) {
    for (std::size_t b = a + 1; b < 4; ++b) {
      require(celtic3Completed[a] != celtic3Completed[b],
              "Celtic R3 difficulty-gated event sets must differ between tier " +
                  std::to_string(a) + " and tier " + std::to_string(b));
    }
  }

  // 1D. PureNativeCampaignState XP & PE32 Campaign Rating progression across 0 -> 0 -> 1 -> 2 -> 3
  //     replays, plus JSON + .mnmc persistence round-trip.
  const auto regions = shell::discoverCampaignRegions(install);
  auto st = shell::createNewPureNativeCampaign(regions, shell::loadPe32ManaSystemRulesFromAssets(install));
  const std::array<int, 3> counts{int(game::kCelticPlayableRegions), int(game::kGreekPlayableRegions),
                                  int(game::kMedievalPlayableRegions)};
  shell::CampaignMissionLoot loot;
  loot.exitedViaPortal = true;
  loot.scriptedExperience = 60u;
  loot.maxScriptedExperience = 100u;

  const auto s0First = st.recordBattleOutcome(QStringLiteral("celtic-region-1"),
                                              QStringLiteral("The Forest of Pain"), 0, 1, 0, true,
                                              120u, counts, loot);
  require(s0First.firstClear && s0First.totalAwarded == 130u,
          "Initiate first clear expected 40+0+30+60=130 XP");
  const auto rating0 = st.progression.campaignRating();
  require(rating0.ratingEarned == 130 && rating0.ratingMax == 4 * 230,
          "Initiate rating formula mismatch");

  const auto s0Replay = st.recordBattleOutcome(QStringLiteral("celtic-region-1"),
                                               QStringLiteral("The Forest of Pain"), 0, 1, 0, true,
                                               120u, counts, loot);
  require(!s0Replay.firstClear && s0Replay.totalAwarded == 0u,
          "Same-difficulty replay with identical score must award 0 delta XP");
  require(st.progression.campaignRating().ratingEarned == rating0.ratingEarned,
          "Same-difficulty replay must not inflate ratingEarned");

  std::int32_t prevRatingEarned = rating0.ratingEarned;
  for (int d = 1; d <= 3; ++d) {
    const auto rep = st.recordBattleOutcome(QStringLiteral("celtic-region-1"),
                                            QStringLiteral("The Forest of Pain"), 0, 1, d, true,
                                            120u, counts, loot);
    require(rep.totalAwarded == 20u,
            "Stepping difficulty up by 1 tier must award exact +20 delta XP");
    const auto nextRating = st.progression.campaignRating();
    require(nextRating.ratingEarned > prevRatingEarned,
            "Higher-difficulty replay must increase PE32 ratingEarned");
    require(st.regionProgress.at(QStringLiteral("celtic-region-1")).highestDifficulty == d,
            "highestDifficulty must track highest conquered tier");
    prevRatingEarned = nextRating.ratingEarned;
  }

  QTemporaryDir tmpDir;
  require(tmpDir.isValid(), "failed to create temp dir for Sub-arm 1");
  QString savedId, saveErr;
  require(shell::savePureNativeCampaign(tmpDir.path().toStdString(), QStringLiteral("diff-matrix"),
                                        st, &savedId, &saveErr),
          "savePureNativeCampaign failed in Sub-arm 1");
  const auto reloaded = shell::loadPureNativeCampaign(tmpDir.path().toStdString(), savedId, &saveErr);
  require(reloaded.has_value(), "loadPureNativeCampaign failed in Sub-arm 1");
  require(reloaded->experiencePoints == st.experiencePoints &&
              reloaded->regionProgress.at(QStringLiteral("celtic-region-1")).highestDifficulty == 3 &&
              reloaded->progression.campaignRating().ratingEarned == prevRatingEarned,
          "Sub-arm 1 campaign reload lost difficulty/rating state");

  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now() - t0)
                      .count();
  std::cout << "[Sub-arm 1] 4-tier difficulty matrix PASSED (Dionysus HP=" << dionysusStats[0].health
            << "/" << dionysusStats[1].health << "/" << dionysusStats[2].health << "/"
            << dionysusStats[3].health << ", LawOverlord HP=" << lawOverlordStats[0].health << "/"
            << lawOverlordStats[3].health << ", rating=" << st.wizardRating().toStdString()
            << ", ms=" << ms << ")\n";
}

// ============================================================================
// Sub-arm 2: Official UK SP1 (v1.100) vs Retail v1.000 Live Battle & Grimoire
// ============================================================================
void subArm2Sp1BalanceParity(const fs::path &install, std::uint64_t seed) {
  const auto t0 = std::chrono::steady_clock::now();

  // 2A. Paired Greek R3 (Dionysus & Ariadne) and Greek R5 (Philoctetes & Mobus) live missions.
  auto loadPaired = [&](const std::string &realm, int regionId, bool sp1) {
    enc::InstalledMissionLoadOptions opts;
    opts.realm = realm;
    opts.regionId = regionId;
    opts.difficulty = 1; // Apprentice = 100% baseline
    opts.seed = static_cast<unsigned>(seed + 300u);
    opts.regionSeed = 17u;
    opts.autoCompleteDialogue = true;
    opts.sp1Balance = sp1;
    opts.grantIngredients = {1u, 4u}; // Brimstone (Fireball 71), Holly (Summon Elf 3)
    opts.extraSpells = {3u, 71u};
    opts.startingMana = 200u;
    return enc::loadInstalledCampaignMission(install, opts);
  };

  const auto g3V100 = loadPaired("Greek", 3, false);
  const auto g3Sp1 = loadPaired("Greek", 3, true);
  auto sG3V100 = g3V100.start(static_cast<unsigned>(seed + 300u));
  auto sG3Sp1 = g3Sp1.start(static_cast<unsigned>(seed + 300u));

  const auto *dio100 = findControllerByName(sG3V100, "Dionysus");
  const auto *dioSp1 = findControllerByName(sG3Sp1, "Dionysus");
  const auto *ari100 = findControllerByName(sG3V100, "Ariadne");
  const auto *ariSp1 = findControllerByName(sG3Sp1, "Ariadne");
  require(dio100 && dioSp1 && ari100 && ariSp1, "Greek R3 missing Dionysus/Ariadne controllers");
  require(dio100->maximumMana == 140u && dioSp1->maximumMana == 120u,
          "SP1 Greek31 Dionysus MaxMana expected 140 -> 120");
  require(dio100->spellbook.controlLimit == 12u && dioSp1->spellbook.controlLimit == 8u,
          "SP1 Greek31 Dionysus ControlLimit expected 12 -> 8");
  require(ari100->maximumMana == 250u && ariSp1->maximumMana == 200u,
          "SP1 Greek32 Ariadne MaxMana expected 250 -> 200");
  require(ari100->spellbook.controlLimit == 5u && ariSp1->spellbook.controlLimit == 5u,
          "SP1 Greek32 Ariadne ControlLimit expected unchanged 5");

  const auto g5V100 = loadPaired("Greek", 5, false);
  const auto g5Sp1 = loadPaired("Greek", 5, true);
  auto sG5V100 = g5V100.start(static_cast<unsigned>(seed + 301u));
  auto sG5Sp1 = g5Sp1.start(static_cast<unsigned>(seed + 301u));

  const auto *phi100 = findControllerByName(sG5V100, "Philoctetes");
  const auto *phiSp1 = findControllerByName(sG5Sp1, "Philoctetes");
  const auto *mob100 = findControllerByName(sG5V100, "Mobus");
  const auto *mobSp1 = findControllerByName(sG5Sp1, "Mobus");
  require(phi100 && phiSp1 && mob100 && mobSp1, "Greek R5 missing Philoctetes/Mobus controllers");
  require(phi100->maximumMana == 120u && phiSp1->maximumMana == 100u &&
              phi100->spellbook.controlLimit == 15u && phiSp1->spellbook.controlLimit == 12u,
          "SP1 Greek51 Philoctetes expected MaxMana 120->100, ControlLimit 15->12");
  require(mob100->maximumMana == 120u && mobSp1->maximumMana == 100u &&
              mob100->spellbook.controlLimit == 14u && mobSp1->spellbook.controlLimit == 12u,
          "SP1 Greek52 Mobus expected MaxMana 120->100, ControlLimit 14->12");

  // 2B. Creature HP & rank XP patches + Spell mana/duration/damage/range patches in live profile.
  require(g3V100.profile.dynamicSpecies.at(3u).maximumHealth == 70u &&
              g3Sp1.profile.dynamicSpecies.at(3u).maximumHealth == 75u,
          "SP1 Creature 3 (Elf) health expected 70 -> 75");
  require(g3V100.profile.dynamicSpecies.at(12u).maximumHealth == 130u &&
              g3Sp1.profile.dynamicSpecies.at(12u).maximumHealth == 120u,
          "SP1 Creature 12 (Vampire) health expected 130 -> 120");
  require(g3V100.profile.dynamicSpecies.at(22u).maximumHealth == 125u &&
              g3Sp1.profile.dynamicSpecies.at(22u).maximumHealth == 170u,
          "SP1 Creature 22 (Spying Eye) health expected 125 -> 170");
  require(g3Sp1.profile.pe32SpeciesRankThresholds[12].lordXp == 400 &&
              g3Sp1.profile.pe32SpeciesRankThresholds[12].kingXp == 1000,
          "SP1 Creature 12 (Vampire) Lord/King XP thresholds expected 400/1000");

  const auto &ws100 = *sG3V100.continuation().native.wizards;
  const auto &wsSp1 = *sG3Sp1.continuation().native.wizards;
  const auto &metaSp1 = wsSp1.spellMeta;
  require(wsSp1.admission.spells[1].cost == 6u, "SP1 Brownie manaCost expected 6");
  require(wsSp1.admission.spells[18].cost == 186u, "SP1 Dragon manaCost expected 186");
  require(wsSp1.admission.spells[20].cost == 197u && wsSp1.admission.spells[23].cost == 194u,
          "SP1 Champions manaCost expected 197/194");
  require(wsSp1.spells[34].duration == 220 && wsSp1.spells[35].duration == 2000,
          "SP1 Meteor Shower / Tangle Vine duration expected 220/2000");
  require(wsSp1.admission.spells[69].cost == 45u && metaSp1[69].damage == 10,
          "SP1 Totem of Life expected mana 45 / damage 10");
  require(wsSp1.admission.spells[70].cost == 65u && metaSp1[70].damage == 20,
          "SP1 Guardian expected mana 65 / damage 20");
  require(ws100.admission.spells[71].cost != wsSp1.admission.spells[71].cost &&
              wsSp1.admission.spells[71].cost == 7u,
          "SP1 Fireball manaCost expected delta -> 7");
  require(ws100.admission.spells[72].cost != wsSp1.admission.spells[72].cost &&
              wsSp1.admission.spells[72].cost == 35u,
          "SP1 Lightning manaCost expected delta -> 35");
  require(wsSp1.spells[74].duration == 1000 && wsSp1.spells[77].duration == 800,
          "SP1 Iron Skin / Magic Mist duration expected 1000/800");
  require(wsSp1.admission.spells[82].cost == 20u && wsSp1.spells[82].duration == 550,
          "SP1 Haste expected mana 20 / duration 550");
  require(wsSp1.admission.spells[85].cost == 50u && wsSp1.spells[85].duration == 500,
          "SP1 Invisibility expected mana 50 / duration 500");
  require(wsSp1.admission.spells[91].cost == 50u && metaSp1[91].strength == 10 &&
              wsSp1.spells[91].duration == 7,
          "SP1 Totem of Fear expected 50/10/7");
  require(wsSp1.admission.spells[92].cost == 40u && metaSp1[92].strength == 10 &&
              wsSp1.spells[92].duration == 7,
          "SP1 Lorelei expected 40/10/7");
  require(wsSp1.spells[99].range == 12 && wsSp1.spells[101].range == 12 &&
              wsSp1.spells[102].range == 12,
          "SP1 Fire Attack ranges expected 12");

  // 2C. Live cast & summon verification: cast Fireball (71) and Summon Elf (3) in both
  //     v1.000 and SP1 missions, asserting real mana deducted and spawned Elf maxHealth!
  auto verifyLiveCastAndElf = [&](enc::CampaignMissionSession &sess, unsigned expectedFbCost,
                                  unsigned expectedElfHp, const std::string &tag) {
    stepMissionTicks(sess, 2u);
    const auto &c0 = sess.continuation();
    const auto p0 = c0.world.creatures[0].ai.position;
    const unsigned manaBeforeFb = c0.native.wizards->admission.resource[0] / 256u;
    game::CreatureIntent fb;
    fb.actor = game::Handle{0u, c0.generations[0]};
    fb.kind = game::CreatureOrderKind::cast;
    fb.spell = 71u;
    fb.position = {p0.x + 2, p0.y, p0.z};
    sess.command(fb);
    stepMissionTicks(sess, 10u);
    const unsigned manaAfterFb = sess.continuation().native.wizards->admission.resource[0] / 256u;
    require(manaBeforeFb >= manaAfterFb && (manaBeforeFb - manaAfterFb) == expectedFbCost,
            tag + ": live Fireball mana delta expected " + std::to_string(expectedFbCost) +
                ", got " + std::to_string(manaBeforeFb - manaAfterFb));

    game::CreatureIntent elf;
    elf.actor = game::Handle{0u, sess.continuation().generations[0]};
    elf.kind = game::CreatureOrderKind::cast;
    elf.spell = 3u;
    elf.position = {p0.x + 1, p0.y, p0.z};
    sess.command(elf);
    stepMissionTicks(sess, 20u);
    bool foundElf = false;
    for (const auto &cr : sess.continuation().world.creatures) {
      if (cr.ai.active && cr.ai.owner == 0 && cr.ai.type == 3u) {
        require(cr.ai.maximumHealth == expectedElfHp,
                tag + ": live summoned Elf maxHealth expected " + std::to_string(expectedElfHp) +
                    ", got " + std::to_string(cr.ai.maximumHealth));
        foundElf = true;
        break;
      }
    }
    require(foundElf, tag + ": failed to summon live Elf (spell 3)");
  };
  verifyLiveCastAndElf(sG3V100, ws100.admission.spells[71].cost, 70u, "v1.000");
  verifyLiveCastAndElf(sG3Sp1, 7u, 75u, "SP1");

  // 2D. PureNativeGrimoireAdapter & GrimoireWidget live toggle (v1.000 -> SP1 -> v1.000).
  shell::PureNativeGrimoireAdapter adapter;
  QString err;
  require(adapter.load(install, &err, /*sp1Balance=*/false), "adapter v1.000 load failed");
  const auto dynV100 = adapter.dynamicStatValues();
  const auto fbV100 = adapter.recipeCatalog().findSpell(71u);
  const auto ltV100 = adapter.recipeCatalog().findSpell(72u);
  const auto drV100 = adapter.recipeCatalog().findSpell(18u);
  require(fbV100 && ltV100 && drV100, "missing Fireball/Lightning/Dragon in v1.000 recipes");

  GrimoireWidget widget;
  require(widget.loadAssets(QString::fromStdString(install.string()), &err),
          "GrimoireWidget loadAssets failed");
  widget.setDynamicStatValues(dynV100);
  require(widget.setLocation({4, 3, 0, 0}, &err), "failed navigating to Elf Grimoire entry");
  const QString elfPageV100 = widget.currentText();
  require(widget.setLocation({5, 71, 0, 0}, &err), "failed navigating to Fireball Grimoire entry");
  const QString fbPageV100 = widget.currentText();

  require(adapter.load(install, &err, /*sp1Balance=*/true), "adapter SP1 load failed");
  require(adapter.sp1Balance(), "adapter.sp1Balance() must be true after SP1 load");
  const auto dynSp1 = adapter.dynamicStatValues();
  require(dynSp1 != dynV100, "Grimoire dynamicStatValues must change when toggling SP1 balance");
  require(adapter.recipeCatalog().findSpell(71u)->manaCost == 7u &&
              adapter.recipeCatalog().findSpell(72u)->manaCost == 35u &&
              adapter.recipeCatalog().findSpell(18u)->manaCost == 186u,
          "PureNativeGrimoireAdapter SP1 spell recipes did not apply mana deltas");
  require(adapter.recipeCatalog().findSpell(71u)->manaCost != fbV100->manaCost &&
              adapter.recipeCatalog().findSpell(72u)->manaCost != ltV100->manaCost,
          "SP1 recipe manaCost must differ from v1.000");

  widget.setDynamicStatValues(dynSp1);
  require(widget.setLocation({4, 3, 0, 0}, &err), "failed navigating to Elf entry (SP1)");
  const QString elfPageSp1 = widget.currentText();
  require(widget.setLocation({5, 71, 0, 0}, &err), "failed navigating to Fireball entry (SP1)");
  const QString fbPageSp1 = widget.currentText();
  require(elfPageSp1 != elfPageV100 && elfPageSp1.contains(QStringLiteral("75")),
          "GrimoireWidget Elf page must display SP1 Health 75");
  require(fbPageSp1 != fbPageV100 && fbPageSp1.contains(QStringLiteral("7 mana")),
          "GrimoireWidget Fireball page must display SP1 7 mana");

  // SpellResearchWidget catalog must also display updated SP1 mana cost text.
  auto prog = game::CampaignProgression::startNew();
  const auto resCat = adapter.buildSpellResearchCatalog(prog, QStringLiteral("cornelius"));
  bool sawSp1Lightning = false;
  for (const auto &sp : resCat.spells) {
    if (sp.id == QStringLiteral("spell-72")) {
      require(sp.description.contains(QStringLiteral("Mana Cost: 35")),
              "SpellResearch catalog must show SP1 Lightning Mana Cost: 35");
      sawSp1Lightning = true;
    }
  }
  require(sawSp1Lightning, "Lightning (spell-72) missing from SpellResearch catalog");

  // Toggle back to v1.000 and verify bit-identical restoration.
  require(adapter.load(install, &err, /*sp1Balance=*/false), "adapter reload v1.000 failed");
  require(adapter.dynamicStatValues() == dynV100,
          "Toggling SP1 back off must restore exact v1.000 Grimoire dynamic stats");

  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now() - t0)
                      .count();
  std::cout << "[Sub-arm 2] SP1 vs v1.000 live battle & Grimoire parity PASSED "
               "(Dionysus 140->120, Ariadne 250->200, Philoctetes/Mobus 120->100, "
               "Elf 70->75, Fireball ->7, ms="
            << ms << ")\n";
}

// ============================================================================
// Sub-arm 3: Full 21-Ingredient Grimoire, Talisman Crafting & Live Handoff
// ============================================================================
void subArm3GrimoireTalismanCraftingSoak(const fs::path &install, std::uint64_t seed) {
  const auto t0 = std::chrono::steady_clock::now();
  const auto regions = shell::discoverCampaignRegions(install);
  auto st = shell::createNewPureNativeCampaign(regions, shell::loadPe32ManaSystemRulesFromAssets(install));

  shell::PureNativeGrimoireAdapter adapter;
  QString err;
  require(adapter.load(install, &err, /*sp1Balance=*/true), "Sub-arm 3 adapter load failed");

  // 3A. Grant all 21 ingredients (0..20) and upgrade talismans to (7, 7, 7).
  const auto &catalog = shell::campaignSpellboxCatalog();
  require(catalog.size() == 21u, "expected exactly 21 canonical Spellbox ingredients");
  st.experiencePoints = 100000;
  st.stats = {300, 500, 30, 7, 7, 7};
  for (std::uint32_t ing = 0; ing < 21u; ++ing)
    st.importedOwnedIngredients.push_back(ing);
  st.syncProgressionFromUiState();
  require(st.progression.spellbook().ownedIngredients.size() == 21u,
          "expected all 21 ingredients owned in CampaignProgression");

  // 3B. Verify insufficient-XP refusal in nativeXpResearch mode on a fresh state,
  //     and 0-XP discovery in pe32FreePortmanteau mode!
  {
    auto probe = st.progression;
    // Drain XP via upgrades or construct a zero-XP clone with all ingredients & talismans.
    auto cs = probe.toCampaignState();
    cs.wizards[0].experience = 0;
    auto zeroXpProg = game::CampaignProgression::fromCampaignState(cs);
    const auto refused = adapter.performResearch(zeroXpProg, QStringLiteral("spell-18"),
                                                 game::SpellDiscoveryMode::nativeXpResearch);
    require(!refused.researched, "nativeXpResearch must refuse Dragon (18) when XP == 0");
    const auto freeOk = adapter.performResearch(zeroXpProg, QStringLiteral("spell-18"),
                                                game::SpellDiscoveryMode::pe32FreePortmanteau);
    require(freeOk.researched && freeOk.xpSpent == 0u,
            "pe32FreePortmanteau must unlock Dragon (18) with 0 XP spent");
  }

  // 3C. Research ALL 63 ingredient x alignment recipes (21 ingredients x 3 alignments) via
  //     PureNativeGrimoireAdapter::performResearch in nativeXpResearch mode!
  std::set<std::uint32_t> expectedCraftedSpells;
  std::size_t researchedCount = 0;
  for (const auto &spec : catalog) {
    for (unsigned align = 0; align < 3u; ++align) {
      const unsigned spId = spec.spellIds[align];
      expectedCraftedSpells.insert(spId);
      const QString widgetId = QStringLiteral("spell-%1").arg(spId);
      const auto receipt = adapter.performResearch(st.progression, widgetId,
                                                   game::SpellDiscoveryMode::nativeXpResearch);
      if (receipt.researched)
        ++researchedCount;
    }
  }
  require(researchedCount >= 55u,
          "expected >= 55 newly researched spells across all 21 ingredients x 3 alignments, got " +
              std::to_string(researchedCount));
  for (std::uint32_t spId : expectedCraftedSpells) {
    const auto &unlocked = st.progression.spellbook().unlockedSpells;
    require(std::find(unlocked.begin(), unlocked.end(), spId) != unlocked.end(),
            "crafted spell " + std::to_string(spId) + " missing from unlockedSpells");
  }

  // 3D. Equip ALL 21 ingredients simultaneously across 7 Law + 7 Neutral + 7 Chaos talismans!
  st.talismanLoadout.clear();
  for (std::size_t i = 0; i < 21u; ++i) {
    const unsigned align = static_cast<unsigned>(i / 7u);
    const unsigned slot = static_cast<unsigned>(i % 7u);
    shell::CampaignTalismanAssignment assign;
    assign.talismanId = QStringLiteral("talisman-%1-%2").arg(align).arg(slot);
    assign.itemId = QLatin1String(catalog[i].id);
    assign.spellId = QStringLiteral("%1-a%2").arg(assign.itemId).arg(align);
    assign.alignment = static_cast<int>(align);
    st.talismanLoadout.push_back(std::move(assign));
  }
  st.syncProgressionFromUiState();
  require(st.progression.spellbook().equippedTalismans.size() == 21u,
          "expected 21 equipped talismans (7 Law + 7 Neutral + 7 Chaos)");
  require(st.progression.spellbook().shelfIngredients.empty(),
          "expected 0 shelf ingredients when all 21 are equipped");

  // 3E. Resolve battle loadout and launch a LIVE CampaignMissionSession, verifying
  //     crafted spells & ingredients arrive usable in Cornelius's live spellbook!
  const auto loadout = st.resolveBattleLoadout();
  require(loadout.grantIngredients.size() == 21u,
          "resolveBattleLoadout expected all 21 grantIngredients");

  enc::InstalledMissionLoadOptions mopts;
  mopts.realm = "Greek";
  mopts.regionId = 6; // Styx
  mopts.difficulty = 2;
  mopts.seed = static_cast<unsigned>(seed + 400u);
  mopts.regionSeed = 17u;
  mopts.autoCompleteDialogue = true;
  mopts.sp1Balance = true;
  mopts.startingMana = loadout.startingMana;
  mopts.playerMaxHealth = loadout.maxHealth;
  mopts.playerControlLimit = loadout.controlLimit;
  mopts.talismans = loadout.talismans;
  mopts.grantIngredients = loadout.grantIngredients;
  mopts.extraSpells = loadout.extraSpells;
  mopts.playerTalismanAssignments = loadout.talismanAssignments;
  const auto loaded = enc::loadInstalledCampaignMission(install, mopts);
  auto sess = loaded.start(mopts.seed);
  stepMissionTicks(sess, 25u);

  const auto &c = sess.continuation();
  require(c.native.wizards && !c.native.wizards->controllers.empty(),
          "Sub-arm 3 live battle missing player wizard controller");
  const auto &playerCtrl = c.native.wizards->controllers[0];
  require(playerCtrl.maximumMana == loadout.startingMana &&
              playerCtrl.spellbook.controlLimit == loadout.controlLimit,
          "Sub-arm 3 live Cornelius stats did not reflect campaign upgrades");
  // Spot-check Law (6=Phoenix), Neutral (72=Lightning), Chaos (23=Champ of Chaos) spells!
  require(hasSpellInBook(playerCtrl, 6u) && hasSpellInBook(playerCtrl, 72u) &&
              hasSpellInBook(playerCtrl, 23u),
          "Sub-arm 3 live spellbook missing Law/Neutral/Chaos crafted spells");

  // 3F. Live battle observations -> monotonic Grimoire growth -> recordBattleOutcome ->
  //     GrimoireWidget unlocked map -> JSON + .mnmc + MNMCAMP round-trip!
  std::vector<std::uint32_t> obsSpecies, obsSpells, obsArtifacts;
  sess.collectBattleObservations(obsSpecies, obsSpells, obsArtifacts);
  require(!obsSpecies.empty(), "collectBattleObservations must record encountered battle species");
  // Also ensure a spell + artifact observation is exercised end-to-end.
  obsSpells.push_back(72u);
  obsArtifacts.push_back(27u);

  const std::size_t grimoireBefore = st.progression.spellbook().grimoire.size();
  shell::CampaignMissionLoot loot;
  loot.exitedViaPortal = true;
  loot.scriptedExperience = 50u;
  loot.maxScriptedExperience = 50u;
  loot.observedSpecies = obsSpecies;
  loot.observedSpells = obsSpells;
  loot.observedArtifacts = obsArtifacts;
  const std::array<int, 3> counts{int(game::kCelticPlayableRegions), int(game::kGreekPlayableRegions),
                                  int(game::kMedievalPlayableRegions)};
  const auto summary = st.recordBattleOutcome(QStringLiteral("greek-region-6"),
                                              QStringLiteral("Styx"), 1, 6, 2, true, 25u, counts,
                                              loot);
  const std::size_t grimoireAfter = st.progression.spellbook().grimoire.size();
  require(grimoireAfter >= grimoireBefore && grimoireAfter > 0u,
          "Grimoire knowledge must grow monotonically from live battle observations");
  (void)summary;

  GrimoireWidget widget;
  require(widget.loadAssets(QString::fromStdString(install.string()), &err),
          "Sub-arm 3 GrimoireWidget load failed");
  const auto unlockedUi = adapter.buildUnlockedEntries(st.progression, widget.book());
  require(unlockedUi.size() >= 60,
          "expected >= 60 unlocked Grimoire UI entries after 63 crafted spells + battle observations");

  // JSON + .mnmc + raw MNMCAMP round-trip check.
  QTemporaryDir tmpDir;
  require(tmpDir.isValid(), "failed to create temp dir for Sub-arm 3");
  QString savedId, saveErr;
  require(shell::savePureNativeCampaign(tmpDir.path().toStdString(), QStringLiteral("grimoire-21"),
                                        st, &savedId, &saveErr),
          "Sub-arm 3 savePureNativeCampaign failed");
  const auto loadedSt = shell::loadPureNativeCampaign(tmpDir.path().toStdString(), savedId, &saveErr);
  require(loadedSt.has_value(), "Sub-arm 3 loadPureNativeCampaign failed");
  require(loadedSt->progression.spellbook().ownedIngredients.size() == 21u &&
              loadedSt->progression.spellbook().equippedTalismans.size() == 21u &&
              loadedSt->progression.spellbook().unlockedSpells.size() ==
                  st.progression.spellbook().unlockedSpells.size() &&
              loadedSt->progression.spellbook().grimoire.size() == grimoireAfter,
          "Sub-arm 3 JSON+.mnmc reload lost crafting/Grimoire state");
  const auto mnmcampBytes = st.progression.exportBytes();
  const auto reimported = game::CampaignProgression::importBytes(mnmcampBytes);
  require(reimported.exportBytes() == mnmcampBytes,
          "MNMCAMP export -> import -> re-export must be byte-identical");

  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now() - t0)
                      .count();
  std::cout << "[Sub-arm 3] 21-ingredient Grimoire & Talisman crafting PASSED "
               "(researched="
            << researchedCount << ", unlockedSpells=" << st.progression.spellbook().unlockedSpells.size()
            << ", grimoireEntries=" << grimoireAfter << ", uiEntries=" << unlockedUi.size()
            << ", obsSpecies=" << obsSpecies.size() << ", ms=" << ms << ")\n";
}

// ============================================================================
// Sub-arm 4: Permanent vs Temporary Ally Deaths (RBF-10), Campaign Flags,
//            MNMMIS01 v9, & Dinas Emrys Normal vs Wizard Secret Ending (RBF-09)
// ============================================================================
void subArm4AllyDeathsAndDinasEmrysEndings(const fs::path &install, std::uint64_t seed) {
  const auto t0 = std::chrono::steady_clock::now();
  const auto regions = shell::discoverCampaignRegions(install);
  auto campaign = shell::createNewPureNativeCampaign(
      regions, shell::loadPe32ManaSystemRulesFromAssets(install));
  const std::array<int, 3> counts{int(game::kCelticPlayableRegions), int(game::kGreekPlayableRegions),
                                  int(game::kMedievalPlayableRegions)};

  // 4A. Temporary ally death (RBF-10): Greek R11 (Sparta) deploys Lucan & Ariadne with
  //     Temporary=True (RBF-10 fix over v1.000 Temporary=False). Killing them must NOT
  //     add them to permanentlyDeadCharacters()!
  {
    enc::InstalledMissionLoadOptions g11Opts;
    g11Opts.realm = "Greek";
    g11Opts.regionId = 11;
    g11Opts.difficulty = 1;
    g11Opts.seed = static_cast<unsigned>(seed + 500u);
    g11Opts.regionSeed = 17u;
    g11Opts.autoCompleteDialogue = true;
    const auto g11Loaded = enc::loadInstalledCampaignMission(install, g11Opts);
    auto g11Sess = g11Loaded.start(g11Opts.seed);
    stepUntilEventCompleted(g11Sess, 1u, 10u, "Greek R11 Lucan deploy");
    stepUntilEventCompleted(g11Sess, 2u, 10u, "Greek R11 Ariadne deploy");
    const auto *lucBind = g11Sess.findActor("Lucan");
    const auto *ariBind = g11Sess.findActor("Ariadne");
    require(lucBind && ariBind && lucBind->temporary && ariBind->temporary,
            "RBF-10: Greek R11 Lucan and Ariadne bindings must have temporary == true");
    require(g11Sess.defeatActor("Ariadne"), "failed to defeat temporary Ariadne in Greek R11");
    require(g11Sess.permanentlyDeadCharacters().count("ariadne") == 0u,
            "RBF-10: defeating temporary Ariadne in Greek R11 must NOT mark her permanently dead");

    // Negative control: strictPe32V1000Data=true preserves v1.000 Temporary=False bug!
    g11Opts.strictPe32V1000Data = true;
    const auto g11Strict = enc::loadInstalledCampaignMission(install, g11Opts);
    auto g11StrictSess = g11Strict.start(g11Opts.seed);
    stepUntilEventCompleted(g11StrictSess, 2u, 10u, "Greek R11 strict Ariadne deploy");
    const auto *ariStrict = g11StrictSess.findActor("Ariadne");
    require(ariStrict && !ariStrict->temporary,
            "strictPe32V1000Data must preserve v1.000 Temporary=False on Greek R11 Ariadne");
  }

  // 4B. Permanent ally death in Medieval R8 (Salisbury Plain / Carbonek Lucan EVENT_2,
  //     Temporary=False preserved by RBF-10) + defeat vs victory carryover + JSON persistence!
  {
    enc::InstalledMissionLoadOptions m8Opts;
    m8Opts.realm = "Medieval";
    m8Opts.regionId = 8;
    m8Opts.difficulty = 2;
    m8Opts.seed = static_cast<unsigned>(seed + 510u);
    m8Opts.regionSeed = 17u;
    m8Opts.autoCompleteDialogue = true;
    const auto m8Loaded = enc::loadInstalledCampaignMission(install, m8Opts);
    auto m8Sess = m8Loaded.start(m8Opts.seed);
    stepUntilEventCompleted(m8Sess, 1u, 10u, "Medieval R8 Ariadne deploy");
    stepUntilEventCompleted(m8Sess, 2u, 10u, "Medieval R8 Lucan deploy");
    const auto *ariBind = m8Sess.findActor("Ariadne");
    const auto *lucBind = m8Sess.findActor("Lucan");
    require(ariBind && ariBind->temporary, "RBF-10: Medieval R8 Ariadne EVENT_1 must be temporary");
    require(lucBind && !lucBind->temporary,
            "RBF-10: Medieval R8 Lucan EVENT_2 must remain permanent (temporary == false)");
    require(m8Sess.defeatActor("Lucan"), "failed to defeat Lucan in Medieval R8");
    const auto permDead = m8Sess.permanentlyDeadCharacters();
    require(permDead.count("lucan") == 1u && permDead.count("ariadne") == 0u,
            "Medieval R8 must record only Lucan as permanently dead");

    // Failed attempt must NOT pollute campaign deadCampaignCharacters or scriptFlags!
    shell::CampaignMissionLoot loot;
    loot.permanentlyDeadCharacters = permDead;
    loot.activeScriptFlags = {1, 2, 3}; // Kay, Pellinore, Galahad flags
    (void)campaign.recordBattleOutcome(QStringLiteral("medieval-region-8"),
                                       QStringLiteral("Salisbury Plain"), 2, 8, 2,
                                       /*victory=*/false, 50u, counts, loot);
    require(campaign.deadCampaignCharacters.empty() && campaign.campaignScriptFlags.empty(),
            "Defeat must NOT persist permanent ally deaths or script flags into campaign state");

    // Victory DOES persist Lucan's permanent death and script flags 1,2,3!
    (void)campaign.recordBattleOutcome(QStringLiteral("medieval-region-8"),
                                       QStringLiteral("Salisbury Plain"), 2, 8, 2,
                                       /*victory=*/true, 50u, counts, loot);
    require(campaign.deadCampaignCharacters.count("lucan") == 1u &&
                campaign.campaignScriptFlags == std::set<std::int32_t>{1, 2, 3},
            "Victory must persist Lucan permanent death and active script flags");

    // Verify JSON save/reload preserves deadCampaignCharacters and campaignScriptFlags!
    QTemporaryDir tmpDir;
    require(tmpDir.isValid(), "failed to create temp dir for Sub-arm 4B");
    QString savedId, saveErr;
    require(shell::savePureNativeCampaign(tmpDir.path().toStdString(), QStringLiteral("carbonek"),
                                          campaign, &savedId, &saveErr),
            "Sub-arm 4B savePureNativeCampaign failed");
    const auto reloaded =
        shell::loadPureNativeCampaign(tmpDir.path().toStdString(), savedId, &saveErr);
    require(reloaded.has_value() && reloaded->deadCampaignCharacters.count("lucan") == 1u &&
                reloaded->campaignScriptFlags == std::set<std::int32_t>{1, 2, 3},
            "Sub-arm 4B JSON reload lost deadCampaignCharacters or campaignScriptFlags");
    campaign = *reloaded;
  }

  // 4C. Cross-mission DEAD_IN_CAMPAIGN & FlagSet verification + MNMMIS01 v9 checkpoint round-trip:
  //     - Celtic R6 EVENT_14 (Twigkindle DEAD_IN_CAMPAIGN) fires ONLY when twigkindle is dead.
  //     - Medieval R9 EVENT_4/5/6 (Galahad/Pellinore/Kay ALIVE_IN_CAMPAIGN + FlagSet 3/2/1):
  //       with flags {1,2,3} and dead {"galahad"}, Kay (E6) & Pellinore (E5) deploy while
  //       Galahad (E4) is blocked!
  {
    enc::InstalledMissionLoadOptions c6Alive;
    c6Alive.realm = "Celtic";
    c6Alive.regionId = 6;
    c6Alive.difficulty = 1;
    c6Alive.seed = static_cast<unsigned>(seed + 520u);
    c6Alive.regionSeed = 17u;
    c6Alive.autoCompleteDialogue = true;
    auto c6AliveSess = enc::loadInstalledCampaignMission(install, c6Alive).start(c6Alive.seed);
    stepMissionTicks(c6AliveSess, 5u);
    require(!c6AliveSess.runner().isCompleted(14u),
            "Celtic R6 EVENT_14 (Twigkindle DEAD_IN_CAMPAIGN) must NOT fire when Twigkindle lives");

    enc::InstalledMissionLoadOptions c6Dead = c6Alive;
    c6Dead.deadCampaignCharacters = {"Twigkindle"};
    auto c6DeadSess = enc::loadInstalledCampaignMission(install, c6Dead).start(c6Dead.seed);
    stepUntilEventCompleted(c6DeadSess, 14u, 10u, "Celtic R6 Twigkindle DEAD_IN_CAMPAIGN");

    enc::InstalledMissionLoadOptions m9Opts;
    m9Opts.realm = "Medieval";
    m9Opts.regionId = 9;
    m9Opts.difficulty = 1;
    m9Opts.seed = static_cast<unsigned>(seed + 530u);
    m9Opts.regionSeed = 17u;
    m9Opts.autoCompleteDialogue = true;
    m9Opts.initialCampaignFlags = {1, 2, 3};
    m9Opts.deadCampaignCharacters = {"Galahad"};
    const auto m9Loaded = enc::loadInstalledCampaignMission(install, m9Opts);
    auto m9Sess = m9Loaded.start(m9Opts.seed);
    stepUntilEventCompleted(m9Sess, 5u, 10u, "Medieval R9 Pellinore deploy (Flag 2 + alive)");
    stepUntilEventCompleted(m9Sess, 6u, 10u, "Medieval R9 Kay deploy (Flag 1 + alive)");
    require(!m9Sess.runner().isCompleted(4u),
            "Medieval R9 EVENT_4 (Galahad) must NOT fire when Galahad is DEAD_IN_CAMPAIGN");

    // MNMMIS01 v10 cold checkpoint export -> save_library validation -> cold resume!
    const auto cpBytes = m9Sess.exportCheckpointBytes();
    const auto meta = game::inspectSaveBytes(cpBytes);
    require(meta.valid && meta.format == game::SaveFormatKind::missionCheckpoint &&
                meta.formatVersion == 10u,
            "MNMMIS01 v10 checkpoint must validate cleanly in save_library: " + meta.errorDetail);
    auto m9Resumed = m9Loaded.resume(cpBytes);
    require(m9Resumed.config().deadCampaignCharacters.count("galahad") == 1u &&
                m9Resumed.config().initialCampaignFlags == std::set<std::int32_t>{1, 2, 3},
            "MNMMIS01 v9 resume lost deadCampaignCharacters or initialCampaignFlags");
    stepMissionTicks(m9Resumed, 5u);
    require(!m9Resumed.runner().isCompleted(4u),
            "Post-resume Medieval R9 must keep Galahad blocked as DEAD_IN_CAMPAIGN");
  }

  // 4D. Uncured Ariadne in Medieval R14 (EVENT_88 Temporary=False, InitialHealth=0) ->
  //     permanent death if Cornelius exits before curing her!
  {
    enc::InstalledMissionLoadOptions m14Opts;
    m14Opts.realm = "Medieval";
    m14Opts.regionId = 14;
    m14Opts.difficulty = 1;
    m14Opts.seed = static_cast<unsigned>(seed + 540u);
    m14Opts.regionSeed = 17u;
    m14Opts.autoCompleteDialogue = true;
    auto m14Sess = enc::loadInstalledCampaignMission(install, m14Opts).start(m14Opts.seed);
    stepUntilEventCompleted(m14Sess, 1u, 10u, "Medieval R14 Ariadne initial deploy");
    const auto *ariInit = m14Sess.findActor("Ariadne");
    require(ariInit && ariInit->temporary,
            "RBF-10: Medieval R14 EVENT_1 Ariadne initial deploy must be temporary");
    require(m14Sess.exitActorThroughPortal("Cornelius"),
            "Medieval R14 failed to simulate Cornelius exiting before curing Ariadne");
    stepUntilEventCompleted(m14Sess, 88u, 15u, "Medieval R14 EVENT_88 uncured Ariadne death");
    const auto *ariAfter = m14Sess.findActor("Ariadne");
    require(ariAfter && !ariAfter->temporary,
            "RBF-10: Medieval R14 EVENT_88 must flip Ariadne to permanent (temporary == false)");
    require(m14Sess.permanentlyDeadCharacters().count("ariadne") == 1u,
            "Medieval R14 uncured Ariadne death must record 'ariadne' in permanentlyDeadCharacters()");
  }

  // 4E. Helper to drive Dinas Emrys (Medieval/16) through ChaosOverlord -> NeutralOverlord
  //     -> Twigkindle -> LawOverlord -> UndeadLucan -> Victory Portal!
  auto runDinasEmrys = [&](int difficulty, bool strictV1000) {
    enc::InstalledMissionLoadOptions m16Opts;
    m16Opts.realm = "Medieval";
    m16Opts.regionId = 16;
    m16Opts.difficulty = difficulty;
    m16Opts.seed = static_cast<unsigned>(seed + 600u + static_cast<std::uint64_t>(difficulty) +
                                         (strictV1000 ? 50u : 0u));
    m16Opts.regionSeed = 17u;
    m16Opts.autoCompleteDialogue = true;
    m16Opts.deadCampaignCharacters = campaign.deadCampaignCharacters; // includes "lucan"!
    m16Opts.initialCampaignFlags = campaign.campaignScriptFlags;
    m16Opts.strictPe32V1000Data = strictV1000;
    const auto loaded = enc::loadInstalledCampaignMission(install, m16Opts);
    auto sess = loaded.start(m16Opts.seed);

    // Phase 1: Ariadne (E1) + ChaosOverlord (E3) deploy.
    stepUntilEventCompleted(sess, 1u, 10u, "Dinas Emrys E1 Ariadne");
    stepUntilEventCompleted(sess, 3u, 10u, "Dinas Emrys E3 ChaosOverlord");
    require(sess.defeatActor("ChaosOverlord"), "Dinas Emrys failed to defeat ChaosOverlord");

    // Phase 2: ChaosOverlord death -> E49..50 -> E144..146 -> E51 NeutralOverlord -> E55 Twigkindle.
    stepUntilEventCompleted(sess, 51u, 120u, "Dinas Emrys E51 NeutralOverlord");
    stepUntilEventCompleted(sess, 55u, 120u, "Dinas Emrys E55 Twigkindle");
    require(sess.defeatActor("Twigkindle"), "Dinas Emrys failed to defeat Twigkindle");
    stepUntilEventCompleted(sess, 112u, 40u, "Dinas Emrys E112 Twigkindle death dialogue");
    require(sess.defeatActor("NeutralOverlord"), "Dinas Emrys failed to defeat NeutralOverlord");

    // Phase 3: NeutralOverlord death -> E67 -> E141..143 -> E68 LawOverlord -> E69..72 -> E73 Lucan/UndeadLucan.
    stepUntilEventCompleted(sess, 68u, 120u, "Dinas Emrys E68 LawOverlord");
    stepUntilEventCompleted(sess, 72u, 180u, "Dinas Emrys E72 Law Portcullis");

    if (strictV1000) {
      // Negative control: under unpatched v1.000 data, E73 targets "Lucan" which is BLOCKED
      // by "lucan" being DEAD_IN_CAMPAIGN from Carbonek!
      stepMissionTicks(sess, 40u);
      require(!sess.runner().isCompleted(73u),
              "strictPe32V1000Data negative control: unpatched E73 ('Lucan') MUST be blocked when "
              "Lucan died in Carbonek!");
      return sess;
    }

    // Native default (RBF-09): E73 deploys "UndeadLucan" cleanly despite "lucan" dead in Carbonek!
    stepUntilEventCompleted(sess, 73u, 40u, "Dinas Emrys E73 UndeadLucan deploy (RBF-09)");
    const auto *undeadLucan = sess.findActor("UndeadLucan");
    require(undeadLucan != nullptr && undeadLucan->temporary,
            "RBF-09: UndeadLucan must be deployed live as a temporary spirit ally");

    // Phase 4: Defeat LawOverlord -> E91 Victory Portal + E92..110 normal ending dialogues!
    require(sess.defeatActor("LawOverlord"), "Dinas Emrys failed to defeat LawOverlord");
    stepUntilEventCompleted(sess, 91u, 40u, "Dinas Emrys E91 Victory Portal");
    stepUntilEventCompleted(sess, 110u, 200u, "Dinas Emrys E110 final normal dialogue");

    if (difficulty < 3) {
      // Normal ending: Wizard-only secret events (E117..135) must NOT fire!
      stepMissionTicks(sess, 80u);
      require(!sess.runner().isCompleted(117u) && !sess.runner().isCompleted(124u) &&
                  !sess.runner().isCompleted(131u),
              "Normal difficulty Dinas Emrys must NOT trigger Wizard-only secret ending (E117..135)");
    } else {
      // Wizard secret ending (difficulty == 3): E117 Twigkindle2 -> E124 Percival ->
      // E130 UndeadLucan ("Don't forget me.") -> E131 Twigkindle2 ("I wish I worked at Mythos games.")
      // -> E132..135 hostility!
      stepUntilEventCompleted(sess, 117u, 80u, "Wizard Secret Ending E117 Twigkindle2 deploy");
      stepUntilEventCompleted(sess, 124u, 120u, "Wizard Secret Ending E124 Percival deploy");
      stepUntilEventCompleted(sess, 130u, 160u, "Wizard Secret Ending E130 UndeadLucan dialogue");
      stepUntilEventCompleted(sess, 131u, 40u, "Wizard Secret Ending E131 Mythos games dialogue");
      stepUntilEventCompleted(sess, 135u, 40u, "Wizard Secret Ending E135 Percival hostile");
      bool sawUndeadLucanLine = false;
      bool sawMythosGamesLine = false;
      for (const auto &d : sess.dialogueHistory()) {
        if (d.eventId == 130u && toLowerAscii(d.action.speakingCharacter) == "undeadlucan" &&
            d.action.speakerName == "Lucan") {
          sawUndeadLucanLine = true;
        }
        if (d.eventId == 131u && d.action.speech.find("Mythos games") != std::string::npos)
          sawMythosGamesLine = true;
      }
      require(sawUndeadLucanLine,
              "Wizard Secret Ending E130 must be spoken by UndeadLucan with SpeakerName='Lucan'");
      require(sawMythosGamesLine,
              "Wizard Secret Ending E131 must emit 'I wish I worked at Mythos games.'");
    }

    // Complete mission cleanly by walking Cornelius into the E91 victory portal!
    walkPlayerThroughFirstOpenPortal(sess, "Dinas Emrys d=" + std::to_string(difficulty));
    return sess;
  };

  // Run all three Dinas Emrys cases:
  (void)runDinasEmrys(/*difficulty=*/1, /*strictV1000=*/false); // Normal ending
  (void)runDinasEmrys(/*difficulty=*/3, /*strictV1000=*/false); // Wizard secret ending (RBF-09)
  (void)runDinasEmrys(/*difficulty=*/3, /*strictV1000=*/true);  // v1.000 negative control

  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now() - t0)
                      .count();
  std::cout << "[Sub-arm 4] Permanent vs temporary ally deaths (RBF-10) & Dinas Emrys Normal + "
               "Wizard Secret Ending (RBF-09) PASSED (ms="
            << ms << ")\n";
}

} // namespace

int main(int argc, char **argv) try {
  std::cout << std::unitbuf;
  std::cerr << std::unitbuf;
  QApplication app(argc, argv);

  if (argc < 2) {
    std::cerr << "Usage: native-campaign-diff-sp1-grimoire-soak-test INSTALL_ROOT [--seed N]\n";
    return 2;
  }
  const fs::path install(argv[1]);
  std::uint64_t seed = 20261226ull;
  for (int i = 2; i < argc; ++i) {
    if (std::string(argv[i]) == "--seed" && i + 1 < argc)
      seed = std::stoull(argv[++i]);
  }

  const auto tStart = std::chrono::steady_clock::now();
  subArm1DifficultyMatrix(install, seed);
  subArm2Sp1BalanceParity(install, seed);
  subArm3GrimoireTalismanCraftingSoak(install, seed);
  subArm4AllyDeathsAndDinasEmrysEndings(install, seed);

  const auto totalMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::steady_clock::now() - tStart)
                           .count();
  std::cout << "native-campaign-diff-sp1-grimoire-soak-test: ALL 4 SUB-ARMS PASSED (seed=" << seed
            << ", total_ms=" << totalMs << ")\n";
  return 0;
} catch (const std::exception &e) {
  std::cerr << "native-campaign-diff-sp1-grimoire-soak-test FAILED: " << e.what() << "\n";
  return 1;
}
