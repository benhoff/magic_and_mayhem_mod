#include "pure_native_campaign_state.hpp"
#include "pure_native_campaign_state_internal.hpp"
#include "pure_native_scenarios.hpp"
#include "realm_viewer_assets.hpp"
#include "../../assets/asset_file.hpp"
#include "../../assets/fp.hpp"
#include "../../assets/persistence.hpp"
#include "../../assets/scenario_script.hpp"
#include "../../game/simulation/grimoire_research.hpp"
#include <algorithm>
#include <map>
#include <set>

namespace mnm::shell {
namespace {

using campaign_detail::toLowerAscii;

std::string normalizeRealmSubpath(std::string raw) {
  for (char &c : raw) {
    if (c == '\\')
      c = '/';
  }
  while (!raw.empty() && raw.front() == '/')
    raw.erase(raw.begin());
  while (!raw.empty() && raw.back() == '/')
    raw.pop_back();
  const std::string low = toLowerAscii(raw);
  if (low.rfind("realms/", 0) == 0)
    raw = raw.substr(7);
  return raw;
}

std::string resolveScenarioForRegion(const std::vector<PureNativeScenario> &scenarios,
                                     const std::string &realmName,
                                     const std::string &preferredTheme,
                                     const std::string &preferredPrefix) {
  const std::string themeLow = toLowerAscii(preferredTheme);
  const std::string prefixLow = toLowerAscii(preferredPrefix);
  const std::string realmLow = toLowerAscii(realmName);

  // 1. Exact theme + section prefix match (preferring featured scenarios first).
  if (!themeLow.empty()) {
    for (int pass = 0; pass < 2; ++pass) {
      for (const auto &sc : scenarios) {
        if (!sc.isRealmBattle)
          continue;
        if (pass == 0 && !sc.featured)
          continue;
        if (toLowerAscii(sc.realm) == themeLow &&
            (prefixLow.empty() || toLowerAscii(sc.section).rfind(prefixLow, 0) == 0)) {
          return sc.id;
        }
      }
    }
  }
  // 2. Any playable scenario in the same top-level realm (Celtic / Greek / Medieval).
  for (int pass = 0; pass < 2; ++pass) {
    for (const auto &sc : scenarios) {
      if (!sc.isRealmBattle)
        continue;
      if (pass == 0 && !sc.featured)
        continue;
      if (toLowerAscii(sc.realm).rfind(realmLow + "/", 0) == 0)
        return sc.id;
    }
  }
  // 3. Fallback to first available realm scenario, or legacy roster.
  for (const auto &sc : scenarios) {
    if (sc.isRealmBattle)
      return sc.id;
  }
  return "legacy:roster";
}

} // namespace

bool PureNativeCampaignState::isRegionCompleted(const QString &regionId) const {
  const auto it = regionProgress.find(regionId);
  return it != regionProgress.end() && it->second.victories > 0;
}

bool PureNativeCampaignState::isRealmUnlocked(int realmIndex) const {
  if (realmIndex == 0)
    return true;
  auto hasAnyCompletedInRealm = [&](int targetRealm) {
    static const std::array<const char *, 3> kPrefixes{"celtic-region-", "greek-region-",
                                                       "medieval-region-"};
    const QString prefix = QLatin1String(kPrefixes[std::size_t(targetRealm)]);
    for (const auto &[id, rec] : regionProgress) {
      if (rec.victories > 0 && id.startsWith(prefix))
        return true;
    }
    return false;
  };
  if (realmIndex == 1) {
    return isRegionCompleted(QStringLiteral("celtic-region-8")) ||
           progression.isRealmConquered(0u) || activeRealm >= 1 ||
           hasAnyCompletedInRealm(1) || hasAnyCompletedInRealm(2);
  }
  if (realmIndex == 2) {
    return isRegionCompleted(QStringLiteral("greek-region-12")) ||
           progression.isRealmConquered(1u) || activeRealm >= 2 ||
           hasAnyCompletedInRealm(2);
  }
  return false;
}

bool PureNativeCampaignState::isRegionUnlocked(int realmIndex, int regionNumber) const {
  if (realmIndex < 0 || realmIndex > 2 || regionNumber < 1)
    return false;
  if (!isRealmUnlocked(realmIndex))
    return false;
  static const auto kTopology = game::canonicalInstalledCampaignTopology();
  static const std::array<const char *, 3> kRealmPrefix{"celtic", "greek", "medieval"};
  const auto &topo = kTopology[std::size_t(realmIndex)];
  const auto *node = topo.findRegion(std::uint32_t(regionNumber));
  if (!node)
    return false;
  if (node->isEntryNode)
    return true;
  if (node->isExitNode) {
    const QString finalId = QStringLiteral("%1-region-%2")
                                .arg(QLatin1String(kRealmPrefix[std::size_t(realmIndex)]))
                                .arg(topo.finalBattleRegion);
    return isRegionCompleted(finalId);
  }
  if (regionNumber == 1)
    return true;
  const QString selfId = QStringLiteral("%1-region-%2")
                             .arg(QLatin1String(kRealmPrefix[std::size_t(realmIndex)]))
                             .arg(regionNumber);
  if (isRegionCompleted(selfId))
    return true;
  // Authentic branching adjacency from canonical installed RealmView/Silhouette topology:
  // a region is unlocked if any adjacent region has been conquered (or is an entry ship).
  for (std::uint32_t nb : node->adjacentLocalIds) {
    const auto *nbNode = topo.findRegion(nb);
    if (nbNode && nbNode->isEntryNode)
      return true;
    const QString nbId = QStringLiteral("%1-region-%2")
                             .arg(QLatin1String(kRealmPrefix[std::size_t(realmIndex)]))
                             .arg(nb);
    if (isRegionCompleted(nbId))
      return true;
  }
  return false;
}

bool PureNativeCampaignState::isCampaignCompleted() const {
  return progression.completed() || isRegionCompleted(QStringLiteral("medieval-region-16")) ||
         completedRegionCount() >= game::kTotalCampaignRegions;
}

std::size_t PureNativeCampaignState::completedRegionCount() const {
  std::size_t count = 0;
  for (const auto &[_, rec] : regionProgress) {
    if (rec.victories > 0)
      ++count;
  }
  return count;
}

std::uint32_t PureNativeCampaignState::wizardLevel() const {
  return game::pe32WizardLevelForRegions(completedRegionCount(), pe32ManaRules);
}

game::Pe32CampaignRatingSummary PureNativeCampaignState::campaignRatingSummary() const {
  return progression.campaignRatingSummary();
}

QString PureNativeCampaignState::wizardRating() const {
  return QString::fromStdString(campaignRatingSummary().formattedLabel);
}

game::Pe32CharacterStat PureNativeCampaignState::pe32CharacterStatForIndex(std::size_t statIndex) {
  switch (statIndex) {
  case 0u: return game::Pe32CharacterStat::mana;
  case 1u: return game::Pe32CharacterStat::health;
  case 2u: return game::Pe32CharacterStat::controlLimit;
  case 3u: return game::Pe32CharacterStat::talismanLaw;
  case 4u: return game::Pe32CharacterStat::talismanNeutral;
  case 5u: return game::Pe32CharacterStat::talismanChaos;
  default: return game::Pe32CharacterStat::mana;
  }
}

QVector<int> PureNativeCampaignState::characterUpgradeCosts(std::size_t statIndex) const {
  QVector<int> costs;
  if (statIndex >= 6u)
    return costs;
  const auto spec = game::canonicalPe32CharacterUpgradeSpec(pe32CharacterStatForIndex(statIndex));
  const int current = std::clamp(stats[statIndex], spec.minimum, spec.maximum);
  for (int v = current; v <= spec.maximum - spec.increment; v += spec.increment) {
    costs.push_back(int(game::pe32CharacterUpgradePrice(v, spec, true)));
  }
  return costs;
}

const std::vector<CampaignSpellboxIngredientSpec> &campaignSpellboxCatalog() {
  // Exact 21 installed retail ingredients from CFG/Encrypted/mitems.cfg, CFG/mitt.cfg,
  // and CFG/Encrypted/spells.cfg.
  // Artwork indices match Chaos.exe SpellBox.CPP (live_spell_menu_controller.cpp):
  //   mitems.spr  (23 frames): frame = mitemId (0..20)
  //   Talisman.spr (95 frames): frames 0..2 = empty Law/Neutral/Chaos; spell frame = spellId + 2 (3..94)
  static const std::vector<CampaignSpellboxIngredientSpec> kCatalog{
      {"ingredient-alectorius", "Alectorius", 0u, 0,
       {6u, 17u, 8u}, {"Summon Phoenix", "Summon Crocodile", "Summon Black Dog"}, {8, 19, 10}},
      {"ingredient-brimstone", "Brimstone", 1u, 1,
       {41u, 71u, 52u}, {"Cure", "Fireball", "Raise Dead"}, {43, 73, 54}},
      {"ingredient-tincal", "Tincal", 2u, 2,
       {74u, 73u, 46u}, {"Iron Skin", "Magic Sphere", "Gorgon Stare"}, {76, 75, 48}},
      {"ingredient-mandrake", "Mandrake", 3u, 3,
       {1u, 15u, 10u}, {"Summon Brownie", "Summon Bat", "Summon Redcap"}, {3, 17, 12}},
      {"ingredient-holly", "Holly", 4u, 4,
       {3u, 19u, 14u}, {"Summon Elf", "Summon Faun", "Summon Zombie"}, {5, 21, 16}},
      {"ingredient-laurel", "Laurel", 5u, 5,
       {83u, 34u, 35u}, {"Excalibur", "Meteor Shower", "Tangle Vine"}, {85, 36, 37}},
      {"ingredient-phosphorus", "Phosphorus", 6u, 6,
       {54u, 82u, 79u}, {"Subversion", "Haste", "Lucifer's Farewell"}, {56, 84, 81}},
      {"ingredient-hemlock", "Hemlock", 7u, 7,
       {69u, 72u, 65u}, {"Totem of Life", "Lightning", "Pestilence"}, {71, 74, 67}},
      {"ingredient-belladonna", "Belladonna", 8u, 8,
       {68u, 80u, 75u}, {"Sloth", "Levitate", "Tornado"}, {70, 82, 77}},
      {"ingredient-clover", "Clover", 9u, 9,
       {7u, 16u, 11u}, {"Summon Unicorn", "Summon Basilisk", "Summon Skeleton"}, {9, 18, 13}},
      {"ingredient-galactides", "Galactides", 10u, 10,
       {2u, 22u, 13u}, {"Summon Centaur", "Summon Eye", "Summon Wraith"}, {4, 24, 15}},
      {"ingredient-bloodstone", "Bloodstone", 11u, 11,
       {4u, 21u, 9u}, {"Summon Griffin", "Summon Troll", "Summon Manticore"}, {6, 23, 11}},
      {"ingredient-blue-zircon", "Blue Zircon", 12u, 12,
       {43u, 85u, 86u}, {"Disenchant", "Invisibility", "Illusion"}, {45, 87, 88}},
      {"ingredient-valerian", "Valerian", 13u, 13,
       {50u, 44u, 42u}, {"Lure", "Earthbind", "Blood Lust"}, {52, 46, 44}},
      {"ingredient-salamanders-feather", "Salamanders Feather", 14u, 14,
       {84u, 88u, 58u}, {"Ornithopter", "Storm Lightning", "Fire"}, {86, 90, 60}},
      {"ingredient-calundronius", "Calundronius", 15u, 15,
       {92u, 70u, 91u}, {"Lorelei", "Guardian", "Totem of Fear"}, {94, 72, 93}},
      {"ingredient-silver", "Silver", 16u, 16,
       {81u, 55u, 62u}, {"Judgement", "Teleport", "Super Fireball"}, {83, 57, 64}},
      {"ingredient-mistletoe", "Mistletoe", 17u, 17,
       {78u, 87u, 33u}, {"Scythian Bow", "Chain Lightning", "Gooey Blob"}, {80, 89, 35}},
      {"ingredient-iron", "Iron", 18u, 18,
       {38u, 77u, 76u}, {"Bury", "Magic Mist", "Terror"}, {40, 79, 78}},
      {"ingredient-sardonyx", "Sardonyx", 19u, 19,
       {5u, 60u, 12u}, {"Summon Hero", "Unsummon", "Summon Vampire"}, {7, 62, 14}},
      {"ingredient-diamond", "Diamond", 20u, 20,
       {20u, 18u, 23u}, {"Summon Champion of Law", "Summon Dragon", "Summon Champion of Chaos"}, {22, 20, 25}},
  };
  return kCatalog;
}

const CampaignSpellboxIngredientSpec *findCampaignSpellboxIngredientByMitemId(unsigned mitemId) {
  const auto &catalog = campaignSpellboxCatalog();
  if (mitemId < catalog.size() && catalog[mitemId].mitemId == mitemId)
    return &catalog[mitemId];
  for (const auto &spec : catalog) {
    if (spec.mitemId == mitemId)
      return &spec;
  }
  return nullptr;
}

const CampaignSpellboxIngredientSpec *findCampaignSpellboxIngredient(const QString &itemId) {
  if (itemId.isEmpty())
    return nullptr;
  for (const auto &spec : campaignSpellboxCatalog()) {
    if (itemId == QLatin1String(spec.id))
      return &spec;
  }
  // Accept numeric mitem IDs ("0".."20") and MNMCAMP format ("ingredient-00".."ingredient-20").
  bool ok = false;
  const unsigned direct = itemId.toUInt(&ok);
  if (ok && direct < 21u)
    return findCampaignSpellboxIngredientByMitemId(direct);
  if (itemId.startsWith(QStringLiteral("ingredient-"))) {
    const unsigned suffixed = itemId.mid(11).toUInt(&ok);
    if (ok && suffixed < 21u)
      return findCampaignSpellboxIngredientByMitemId(suffixed);
  }
  // Backwards compatibility for pre-21-ingredient placeholder save IDs.
  if (itemId == QStringLiteral("ingredient-sulfur"))
    return findCampaignSpellboxIngredientByMitemId(1u); // Brimstone
  if (itemId == QStringLiteral("ingredient-feather"))
    return findCampaignSpellboxIngredientByMitemId(14u); // Salamanders Feather
  if (itemId == QStringLiteral("ingredient-dragonscale"))
    return findCampaignSpellboxIngredientByMitemId(20u); // Diamond (Summon Dragon)
  if (itemId == QStringLiteral("ingredient-batwing"))
    return findCampaignSpellboxIngredientByMitemId(11u); // Bloodstone (Summon Griffin)
  return nullptr;
}

std::vector<unsigned> PureNativeCampaignState::unlockedSummonRoster() const {
  // Progressive ground melee roster across all 9 supported species:
  // Start with Brownie (1), Elf (3), Crocodile (17), Faun (19).
  // Unlock Centaur (2) & Hero (5) after 1 clear; Unicorn (7), Basilisk (16), Troll (21) after 2+.
  const auto clears = completedRegionCount();
  if (clears >= 2)
    return {}; // Empty vector -> all 9 installed ordinary ground species
  if (clears >= 1)
    return {1u, 2u, 3u, 5u, 17u, 19u};
  return {1u, 3u, 17u, 19u};
}

CampaignResolvedSpellboxLoadout PureNativeCampaignState::resolveBattleLoadout() const {
  CampaignResolvedSpellboxLoadout out;
  out.talismanAssignments.fill(-1);
  out.startingMana = unsigned(std::clamp(stats[0], 1, 1000));
  out.maxHealth = unsigned(std::clamp(stats[1], 1, 800));
  out.controlLimit = unsigned(std::clamp(stats[2], 1, 40));
  for (unsigned a = 0; a < 3; ++a)
    out.talismans[a] = unsigned(std::clamp(stats[std::size_t(3 + a)], 0, 7));

  out.summonRoster = unlockedSummonRoster();
  if (out.summonRoster.empty())
    out.summonRoster = {1u, 2u, 3u, 5u, 7u, 16u, 17u, 19u, 21u};

  auto addUnique = [](std::vector<unsigned> &vec, unsigned v) {
    if (std::find(vec.begin(), vec.end(), v) == vec.end())
      vec.push_back(v);
  };

  std::array<unsigned, 3> nextSlot{0u, 0u, 0u};
  for (const auto &entry : talismanLoadout) {
    const auto *spec = findCampaignSpellboxIngredient(entry.itemId);
    if (!spec)
      continue;
    const unsigned align = unsigned(std::clamp(entry.alignment, 0, 2));
    // Parse explicit slot index from "talisman-<align>-<slot>" when available.
    unsigned slotIdx = nextSlot[align];
    const auto parts = entry.talismanId.split(QLatin1Char('-'));
    if (parts.size() == 3) {
      bool ok = false;
      const unsigned parsed = parts[2].toUInt(&ok);
      if (ok && parsed < out.talismans[align])
        slotIdx = parsed;
    }
    if (slotIdx < out.talismans[align] && slotIdx < 21u) {
      out.talismanAssignments[align * 21u + slotIdx] = int(spec->mitemId);
      nextSlot[align] = std::max(nextSlot[align], slotIdx + 1u);
    }
    addUnique(out.grantIngredients, spec->mitemId);
    const unsigned spellId = spec->spellIds[align];
    if (spellId >= 1u && spellId <= 23u) {
      addUnique(out.summonRoster, spellId);
      addUnique(out.extraSpells, spellId);
    } else if (spellId > 0u) {
      addUnique(out.extraSpells, spellId);
    }
  }
  for (unsigned ing : importedOwnedIngredients) {
    if (ing < 21u)
      addUnique(out.grantIngredients, ing);
  }
  for (unsigned sp : importedUnlockedSpells) {
    if (sp >= 1u && sp <= 23u)
      addUnique(out.summonRoster, sp);
    else if (sp > 23u && sp <= 103u)
      addUnique(out.extraSpells, sp);
  }

  // Merge researched/unlocked spells and owned ingredients from native CampaignProgression.
  for (std::uint32_t ing : progression.spellbook().ownedIngredients) {
    if (ing < 21u)
      addUnique(out.grantIngredients, ing);
  }
  for (std::uint32_t spellId : progression.spellbook().unlockedSpells) {
    if (spellId >= 1u && spellId <= 23u) {
      addUnique(out.summonRoster, spellId);
    } else if (spellId > 23u) {
      addUnique(out.extraSpells, spellId);
    }
  }
  return out;
}

CampaignBattleSummary PureNativeCampaignState::recordBattleOutcome(
    const QString &regionId,
    const QString &regionName,
    int realmIndex,
    int regionNumber,
    int difficulty,
    bool victory,
    std::uint32_t ticksElapsed,
    const std::array<int, 3> &realmRegionCounts,
    const CampaignMissionLoot &missionLoot) {
  CampaignBattleSummary summary;
  summary.regionId = regionId;
  summary.regionName = regionName;
  summary.victory = victory;
  summary.exitedViaPortal = victory && missionLoot.exitedViaPortal;
  summary.difficulty = std::clamp(difficulty, 0, 3);
  summary.ticksElapsed = ticksElapsed;

  const bool greekWasUnlocked = isRealmUnlocked(1);
  const bool medievalWasUnlocked = isRealmUnlocked(2);
  std::set<int> unlockedBefore;
  if (realmIndex >= 0 && realmIndex <= 2) {
    const int playableCount = std::min(realmRegionCounts[std::size_t(realmIndex)], 16);
    for (int n = 1; n <= playableCount; ++n) {
      if (isRegionUnlocked(realmIndex, n))
        unlockedBefore.insert(n);
    }
    playerLocationByRealm[std::size_t(realmIndex)] = regionNumber;
  }

  auto &rec = regionProgress[regionId];
  ++rec.attempts;
  regionDifficulties[regionId] = summary.difficulty;
  summary.previousBestExperience = rec.bestExperience;

  const std::uint32_t clampedScripted = std::min<std::uint32_t>(missionLoot.scriptedExperience, 5000u);
  const std::uint32_t clampedMaxScripted = std::min<std::uint32_t>(
      std::max(missionLoot.maxScriptedExperience, clampedScripted), 5000u);
  summary.maximumExperience = 40u + 3u * 20u + 30u + clampedMaxScripted;

  if (victory) {
    summary.firstClear = (rec.victories == 0);
    ++rec.victories;
    summary.baseExperience = 40u;
    summary.difficultyBonus = std::uint32_t(summary.difficulty) * 20u;
    summary.firstClearBonus = 30u;
    summary.scriptedExperience = clampedScripted;
    summary.runExperience = summary.baseExperience + summary.difficultyBonus +
                            summary.firstClearBonus + summary.scriptedExperience;
    // Replay delta-only XP cap: first clear earns full run score; replays earn only
    // max(0, runScore - previousBest) so completed regions cannot be farmed for infinite XP.
    summary.totalAwarded = summary.firstClear
                               ? summary.runExperience
                               : (summary.runExperience > rec.bestExperience
                                      ? summary.runExperience - rec.bestExperience
                                      : 0u);
    rec.bestExperience = std::max(rec.bestExperience, summary.runExperience);
    rec.maxExperience = std::max(rec.maxExperience, summary.maximumExperience);
    rec.highestDifficulty = std::max(rec.highestDifficulty, summary.difficulty);

    static const std::array<const char *, 3> kRealmNames{"Celtic", "Greek", "Medieval"};
    if (summary.firstClear && realmIndex >= 0 && realmIndex <= 2) {
      const int playableCount = std::min(realmRegionCounts[std::size_t(realmIndex)], 16);
      for (int n = 1; n <= playableCount; ++n) {
        if (unlockedBefore.count(n) == 0u && isRegionUnlocked(realmIndex, n)) {
          summary.newlyUnlockedRegions.push_back(
              QStringLiteral("%1 Region %2")
                  .arg(QLatin1String(kRealmNames[std::size_t(realmIndex)]))
                  .arg(n));
        }
      }
    }
    if (!greekWasUnlocked && isRealmUnlocked(1)) {
      summary.newlyUnlockedRegions.push_back(QStringLiteral("Greek Realm (On to Aegea)"));
      summary.newlyUnlockedRealmIndex = 1;
    }
    if (!medievalWasUnlocked && isRealmUnlocked(2)) {
      summary.newlyUnlockedRegions.push_back(QStringLiteral("Medieval Realm (On to Britannia)"));
      summary.newlyUnlockedRealmIndex = 2;
    }
  } else {
    // Unsuccessful attempts earn 0 XP (matches V23 campaign-history & original game policy).
    summary.baseExperience = 0u;
    summary.runExperience = 0u;
    summary.totalAwarded = 0u;
  }

  experiencePoints += int(summary.totalAwarded);
  totalExperienceEarned += summary.totalAwarded;

  // Mirror settlement into native 36-region CampaignProgression & GrimoireKnowledgeBook.
  const std::size_t grimoireBefore = progression.spellbook().grimoire.size();
  if (realmIndex >= 0 && realmIndex <= 2 && regionNumber >= 1) {
    game::CampaignMissionSettlement settlement;
    settlement.realmIndex = std::uint32_t(realmIndex);
    settlement.localRegionId = std::uint32_t(regionNumber);
    settlement.difficulty = std::uint32_t(summary.difficulty);
    settlement.victory = victory;
    settlement.attemptToken = nextSettlementToken++;
    settlement.experienceEarned = victory ? summary.runExperience : 0u;
    settlement.maxRegionExperience = summary.maximumExperience;
    auto pushUniqueItem = [&](std::int32_t itemId) {
      if (itemId < 0)
        return;
      if (std::find(settlement.gainedItems.begin(), settlement.gainedItems.end(), itemId) ==
          settlement.gainedItems.end()) {
        settlement.gainedItems.push_back(itemId);
      }
    };
    auto addUniqueU32 = [](std::vector<std::uint32_t> &vec, std::uint32_t v) {
      if (std::find(vec.begin(), vec.end(), v) == vec.end()) {
        vec.push_back(v);
        std::sort(vec.begin(), vec.end());
      }
    };
    if (victory) {
      for (std::uint32_t ing : missionLoot.awardedIngredients) {
        if (ing < 21u) {
          pushUniqueItem(std::int32_t(ing));
          addUniqueU32(rec.collectedIngredients, ing);
        }
      }
      for (std::int32_t itemId : missionLoot.gainedItems) {
        pushUniqueItem(itemId);
        if (itemId >= 0 && itemId < 21)
          addUniqueU32(rec.collectedIngredients, std::uint32_t(itemId));
        else if (itemId >= 97 && itemId <= 117)
          addUniqueU32(rec.collectedIngredients, std::uint32_t(itemId - 97));
        else if (itemId >= 21 && game::isPersistentCampaignArtifactId(std::uint32_t(itemId)))
          addUniqueU32(rec.collectedArtifacts, std::uint32_t(itemId));
      }
    }
    if (victory && summary.firstClear && settlement.gainedItems.empty()) {
      if (const auto gid =
              game::globalCampaignRegionId(std::uint32_t(realmIndex), std::uint32_t(regionNumber))) {
        const auto fallbackIng = (*gid - 1u) % 21u;
        pushUniqueItem(std::int32_t(fallbackIng));
        addUniqueU32(rec.collectedIngredients, fallbackIng);
      }
    }
    try {
      const auto receipt = progression.settleMission(settlement);
      summary.newlyGainedIngredients = receipt.newIngredients;
      summary.newlyGainedArtifacts = receipt.newArtifacts;
      summary.campaignCompleted = receipt.campaignCompleted;
      if (victory) {
        const auto &progRec =
            progression.regionRecord(std::uint32_t(realmIndex), std::uint32_t(regionNumber));
        rec.bestRatingMax = progRec.bestRatingMax;
        rec.bestRatingEarned = progRec.bestRatingEarned;
      }
      if (victory && progression.canAdvanceToNextRealm())
        progression.advanceToNextRealm();
    } catch (...) {
      syncProgressionFromUiState();
      if (victory) {
        auto rating = progression.campaignRating();
        const std::int32_t candRMax = static_cast<std::int32_t>(
            std::min<std::int64_t>(4ll * static_cast<std::int64_t>(summary.maximumExperience),
                                   std::numeric_limits<std::int32_t>::max()));
        const std::int32_t candREarned = static_cast<std::int32_t>(std::min<std::int64_t>(
            (static_cast<std::int64_t>(summary.difficulty) + 1ll) *
                static_cast<std::int64_t>(summary.runExperience),
            std::numeric_limits<std::int32_t>::max()));
        const std::int32_t prevRMax = rec.bestRatingMax;
        const std::int32_t prevREarned = rec.bestRatingEarned;
        const std::int32_t nextRMax = std::max(prevRMax, candRMax);
        const std::int32_t nextREarned = std::max(prevREarned, candREarned);
        rating.ratingMax = static_cast<std::int32_t>(std::clamp<std::int64_t>(
            static_cast<std::int64_t>(rating.ratingMax) + static_cast<std::int64_t>(nextRMax - prevRMax),
            0, std::numeric_limits<std::int32_t>::max()));
        rating.ratingEarned = static_cast<std::int32_t>(std::clamp<std::int64_t>(
            static_cast<std::int64_t>(rating.ratingEarned) +
                static_cast<std::int64_t>(nextREarned - prevREarned),
            0, std::numeric_limits<std::int32_t>::max()));
        rec.bestRatingMax = nextRMax;
        rec.bestRatingEarned = nextREarned;
        progression.setCampaignRating(rating);
      }
    }
    if (summary.newlyUnlockedRealmIndex.has_value()) {
      if (const auto flat =
              game::grimoireRegionIndex(std::uint32_t(*summary.newlyUnlockedRealmIndex), 1u)) {
        progression.unlockGrimoireFlat(*flat, 1u);
      }
    }
    if (victory) {
      for (const auto &deadName : missionLoot.permanentlyDeadCharacters) {
        const std::string low = toLowerAscii(deadName);
        if (!low.empty())
          deadCampaignCharacters.insert(low);
      }
      for (std::int32_t flagId : missionLoot.activeScriptFlags) {
        if (flagId >= 0 && flagId < 60)
          campaignScriptFlags.insert(flagId);
      }
    }
    if (!missionLoot.observedSpecies.empty() || !missionLoot.observedSpells.empty() ||
        !missionLoot.observedArtifacts.empty()) {
      (void)progression.recordBattleObservations(missionLoot.observedSpecies,
                                                 missionLoot.observedSpells,
                                                 missionLoot.observedArtifacts);
    }
  }
  const std::size_t grimoireAfter = progression.spellbook().grimoire.size();
  if (grimoireAfter > grimoireBefore)
    summary.newlyUnlockedGrimoireCount = grimoireAfter - grimoireBefore;
  if (isCampaignCompleted())
    summary.campaignCompleted = true;
  summary.ratingSummary = campaignRatingSummary();
  summary.wizardLevel = wizardLevel();

  return summary;
}

void PureNativeCampaignState::applyCharacterStats(int remainingExperience,
                                                  const std::array<int, 6> &newValues) {
  experiencePoints = std::max(0, remainingExperience);
  stats = newValues;
  syncProgressionFromUiState();
}

void PureNativeCampaignState::syncProgressionFromUiState() {
  try {
    const auto savedRating = progression.campaignRating();
    const auto savedPricing = progression.upgradePricingMode();
    auto cs = progression.toCampaignState();
    if (!cs.wizards.empty()) {
      cs.wizards[0].experience = std::uint64_t(std::max(0, experiencePoints));
      cs.wizards[0].attributes[0] = std::clamp(stats[0], 0, 1000);
      cs.wizards[0].attributes[1] = std::clamp(stats[1], 0, 800);
      cs.wizards[0].attributes[2] = std::clamp(stats[2], 0, 40);
      for (std::size_t a = 0; a < 3; ++a)
        cs.wizards[0].attributes[3 + a] = std::clamp(stats[3 + a], 0, 7);
    }
    if (cs.spellbook) {
      for (std::size_t a = 0; a < 3; ++a) {
        cs.spellbook->talismanCounts[a] =
            std::uint32_t(std::clamp(stats[3 + a], 0, 7));
      }
      // Build deduplicated owned ingredient set from progression + imports + assigned items.
      std::set<std::uint32_t> ownedSet(cs.spellbook->ownedIngredients.begin(),
                                       cs.spellbook->ownedIngredients.end());
      for (unsigned ing : importedOwnedIngredients) {
        if (ing < 21u)
          ownedSet.insert(std::uint32_t(ing));
      }

      std::vector<game::CampaignTalismanSlot> nextEquipped;
      std::set<std::pair<std::uint32_t, std::uint32_t>> usedSlots;
      std::set<std::uint32_t> usedIngredients;
      std::array<std::uint32_t, 3> nextSlot{0u, 0u, 0u};
      QVector<CampaignTalismanAssignment> normalizedLoadout;
      for (const auto &entry : talismanLoadout) {
        const auto *spec = findCampaignSpellboxIngredient(entry.itemId);
        if (!spec || spec->mitemId >= 21u)
          continue;
        const std::uint32_t align = std::uint32_t(std::clamp(entry.alignment, 0, 2));
        const std::uint32_t maxSlots = cs.spellbook->talismanCounts[align];
        if (maxSlots == 0u)
          continue;
        std::uint32_t slotIdx = nextSlot[align];
        const auto parts = entry.talismanId.split(QLatin1Char('-'));
        if (parts.size() == 3) {
          bool ok = false;
          const unsigned parsed = parts[2].toUInt(&ok);
          if (ok && parsed < maxSlots)
            slotIdx = std::uint32_t(parsed);
        }
        if (slotIdx >= maxSlots)
          continue;
        if (usedSlots.count({align, slotIdx}) > 0u || usedIngredients.count(spec->mitemId) > 0u)
          continue;
        usedSlots.insert({align, slotIdx});
        usedIngredients.insert(spec->mitemId);
        ownedSet.insert(spec->mitemId);
        nextSlot[align] = std::max(nextSlot[align], slotIdx + 1u);
        nextEquipped.push_back(game::CampaignTalismanSlot{align, slotIdx, spec->mitemId});

        CampaignTalismanAssignment clean;
        clean.talismanId = QStringLiteral("talisman-%1-%2").arg(align).arg(slotIdx);
        clean.itemId = QLatin1String(spec->id);
        clean.spellId = QStringLiteral("%1-a%2").arg(clean.itemId).arg(align);
        clean.alignment = int(align);
        normalizedLoadout.push_back(std::move(clean));
      }
      talismanLoadout = std::move(normalizedLoadout);

      cs.spellbook->ownedIngredients.assign(ownedSet.begin(), ownedSet.end());
      cs.spellbook->equippedTalismans = std::move(nextEquipped);
      cs.spellbook->shelfIngredients.clear();
      for (std::uint32_t ing : cs.spellbook->ownedIngredients) {
        if (usedIngredients.count(ing) == 0u)
          cs.spellbook->shelfIngredients.push_back(ing);
      }
    }
    progression = game::CampaignProgression::fromCampaignState(cs);
    progression.setCampaignRating(savedRating);
    progression.setUpgradePricingMode(savedPricing);
    for (const auto &[regId, rec] : regionProgress) {
      int rIdx = -1;
      int localNum = 0;
      if (regId.startsWith(QStringLiteral("celtic-region-"))) {
        rIdx = 0;
        localNum = regId.mid(14).toInt();
      } else if (regId.startsWith(QStringLiteral("greek-region-"))) {
        rIdx = 1;
        localNum = regId.mid(13).toInt();
      } else if (regId.startsWith(QStringLiteral("medieval-region-"))) {
        rIdx = 2;
        localNum = regId.mid(16).toInt();
      }
      if (rIdx >= 0 && localNum >= 1) {
        progression.restoreRegionHistory(
            std::uint32_t(rIdx), std::uint32_t(localNum), rec.victories, rec.attempts,
            std::uint32_t(std::clamp(rec.highestDifficulty, 0, 3)), rec.bestExperience,
            rec.maxExperience, rec.bestRatingMax, rec.bestRatingEarned);
      }
    }
  } catch (...) {
  }
}

void PureNativeCampaignState::syncUiStateFromProgression() {
  experiencePoints = int(std::min<std::uint64_t>(progression.experience(), 1000000000ull));
  totalExperienceEarned = std::max(totalExperienceEarned, progression.totalExperienceEarned());
  stats[0] = std::clamp(int(progression.maxMana()), 0, 1000);
  stats[1] = std::clamp(int(progression.maxHealth()), 0, 800);
  stats[2] = std::clamp(int(progression.controlLimit()), 0, 40);
  const auto &sb = progression.spellbook();
  for (std::size_t a = 0; a < 3; ++a)
    stats[3 + a] = std::clamp(int(sb.talismanCounts[a]), 0, 7);
  talismanLoadout.clear();
  for (const auto &eq : sb.equippedTalismans) {
    if (eq.alignment >= 3u)
      continue;
    const auto *spec = findCampaignSpellboxIngredientByMitemId(eq.ingredient);
    if (!spec)
      continue;
    CampaignTalismanAssignment assign;
    assign.talismanId = QStringLiteral("talisman-%1-%2").arg(eq.alignment).arg(eq.slot);
    assign.itemId = QLatin1String(spec->id);
    assign.spellId = QStringLiteral("%1-a%2").arg(assign.itemId).arg(eq.alignment);
    assign.alignment = int(eq.alignment);
    talismanLoadout.push_back(std::move(assign));
  }
}

std::array<std::vector<CampaignRegionRecord>, 3> discoverCampaignRegions(
    const std::filesystem::path &assetsRoot) {
  const auto scenarios = discoverPureNativeScenarios(assetsRoot);
  std::array<std::vector<CampaignRegionRecord>, 3> result;
  const QString rootQt = QString::fromStdString(assetsRoot.string());
  const auto uiCatalog = mnm::ui::loadRealmCatalog(rootQt);
  const auto viewMeta = mnm::ui::loadRealmViewMetadata(rootQt);
  const auto topology = game::canonicalInstalledCampaignTopology();

  static const std::array<const char *, 3> kRealmNames{"Celtic", "Greek", "Medieval"};
  static const std::array<const char *, 3> kRealmIds{"celtic", "greek", "medieval"};
  static const std::array<const char *, 3> kRealmCfgs{
      "Realms/Celtic/Celtic.cfg",
      "Realms/Greek/Greek.cfg",
      "Realms/Medieval/Medieval.cfg",
  };

  auto storeRes = mnm::assets::AssetStore::create(assetsRoot);
  const auto *store = std::get_if<mnm::assets::AssetStore>(&storeRes);

  auto scanScriptCatalog = [&](const char *realmName, int regionNum,
                               std::vector<std::uint32_t> &outIngredients,
                               std::vector<std::uint32_t> &outArtifacts,
                               std::uint32_t &outMaxExperience) -> bool {
    if (!store)
      return false;
    const std::string path =
        std::string("Realms/") + realmName + "/" + realmName + "Script" +
        std::to_string(regionNum) + ".CFG";
    auto opened = store->open(path);
    auto *filePtr = std::get_if<std::unique_ptr<mnm::assets::AssetFile>>(&opened);
    if (!filePtr || !*filePtr)
      return false;
    auto parsed = mnm::assets::loadScenarioScript(**filePtr);
    const auto *script = std::get_if<mnm::assets::ScenarioScript>(&parsed);
    if (!script)
      return false;
    std::set<std::uint32_t> ingIds;
    std::set<std::uint32_t> artIds;
    std::uint64_t totalXp = 0;
    auto addArtefact = [&](std::optional<std::int32_t> artId) {
      if (!artId || *artId < 0)
        return;
      if (*artId >= 97 && *artId <= 117) {
        ingIds.insert(std::uint32_t(*artId - 97));
      } else if (*artId >= 21 && game::isPersistentCampaignArtifactId(std::uint32_t(*artId))) {
        artIds.insert(std::uint32_t(*artId));
      }
    };
    for (const auto &ev : script->events) {
      if (!ev.valid)
        continue;
      if (ev.type == mnm::assets::ScenarioEventType::experience &&
          ev.experience.experiencePoints && *ev.experience.experiencePoints > 0) {
        totalXp += static_cast<std::uint64_t>(*ev.experience.experiencePoints);
      }
      if (ev.conditions.itemGained) {
        const std::int32_t item = *ev.conditions.itemGained;
        if (item >= 0 && item <= 20)
          ingIds.insert(std::uint32_t(item));
        else if (item >= 21 && game::isPersistentCampaignArtifactId(std::uint32_t(item)))
          artIds.insert(std::uint32_t(item));
      }
      addArtefact(ev.conditions.dependentArtefact);
      addArtefact(ev.deployment.deployedArtefact);
      for (std::int32_t a : ev.deployment.artefacts)
        addArtefact(a);
      addArtefact(ev.command.charactersArtefact);
      addArtefact(ev.command.commandArtefact);
      if (ev.dialogue.speechArtefact) {
        try {
          const int v = std::stoi(*ev.dialogue.speechArtefact);
          addArtefact(v);
        } catch (...) {
        }
      }
    }
    outIngredients.assign(ingIds.begin(), ingIds.end());
    outArtifacts.assign(artIds.begin(), artIds.end());
    outMaxExperience = static_cast<std::uint32_t>(std::min<std::uint64_t>(totalXp, 5000ull));
    return true;
  };

  auto applyRealmViewOwner = [&](int r, int regionNum, CampaignRegionRecord &rec) {
    const auto &meta = viewMeta[std::size_t(r)];
    int ownerWiz = regionNum;
    if (regionNum >= 1 && regionNum <= meta.regionOwners.size())
      ownerWiz = meta.regionOwners[regionNum - 1];
    else if (const auto *tn = topology[std::size_t(r)].findRegion(std::uint32_t(regionNum)))
      ownerWiz = tn->initialOwnerWizard;
    rec.initialOwnerWizard = ownerWiz;
    rec.initialFlagSequence = (ownerWiz == 0) ? 0 : std::clamp(ownerWiz, 1, 36);
    rec.initialWizardIcon = (ownerWiz == 0) ? r : (r == 0 ? 3 : (r == 1 ? 5 : 7));
    for (const auto &w : meta.wizards) {
      if (w.wizardIndex == ownerWiz) {
        rec.initialFlagSequence = std::clamp(w.flagSequence, 0, 37);
        rec.initialWizardIcon = std::clamp(w.iconIndex, 0, 7);
        break;
      }
    }
  };

  for (int r = 0; r < 3; ++r) {
    std::map<std::uint32_t, std::pair<std::string, std::string>> cfgHints;
    if (store) {
      auto opened = store->open(kRealmCfgs[std::size_t(r)]);
      if (auto *filePtr = std::get_if<std::unique_ptr<mnm::assets::AssetFile>>(&opened)) {
        auto parsed = mnm::assets::loadRealmScenarioCatalog(**filePtr);
        if (const auto *cat = std::get_if<mnm::assets::RealmScenarioCatalog>(&parsed)) {
          for (const auto &reg : cat->regions) {
            cfgHints[reg.id] = {normalizeRealmSubpath(reg.path), reg.sectionPrefix};
          }
        }
      }
    }

    for (const auto &entry : uiCatalog[std::size_t(r)]) {
      CampaignRegionRecord rec;
      rec.realmIndex = r;
      rec.regionNumber = entry.artworkNumber;
      rec.id = QStringLiteral("%1-region-%2")
                   .arg(QLatin1String(kRealmIds[std::size_t(r)]))
                   .arg(entry.artworkNumber);
      rec.name = entry.name;
      rec.flagPosition = entry.flagPosition;
      rec.flagAnchor = entry.flagAnchor;
      rec.wizardSlots = entry.wizardSlots;
      applyRealmViewOwner(r, entry.artworkNumber, rec);
      const bool scanned = scanScriptCatalog(kRealmNames[std::size_t(r)], entry.artworkNumber,
                                             rec.scriptIngredients, rec.scriptArtifacts,
                                             rec.scriptMaxExperience);
      rec.scriptIngredientsKnown = scanned;
      rec.scriptArtifactsKnown = scanned;
      rec.scriptMaxExperienceKnown = scanned;
      std::string themeHint, prefixHint;
      const auto it = cfgHints.find(std::uint32_t(entry.artworkNumber));
      if (it != cfgHints.end()) {
        themeHint = it->second.first;
        prefixHint = it->second.second;
      }
      rec.scenarioId = resolveScenarioForRegion(
          scenarios, kRealmNames[std::size_t(r)], themeHint, prefixHint);
      result[std::size_t(r)].push_back(std::move(rec));
    }

    // Append optional ship entry/exit nodes (Celtic 09, Greek 13..14, Medieval 17)
    // when their installed FlagPath files exist.
    if (store) {
      for (const auto &tn : topology[std::size_t(r)].regions) {
        if (tn.globalId.has_value() || (!tn.isEntryNode && !tn.isExitNode))
          continue;
        const int n = int(tn.localId);
        const auto suffix = QString("_%1").arg(n, 2, 10, QLatin1Char('0'));
        const std::string fpPath =
            (QStringLiteral("Interface/RealmViewer/Generic/%1_FlagPath%2.FP")
                 .arg(QLatin1String(kRealmNames[std::size_t(r)]), suffix))
                .toStdString();
        auto opened = store->open(fpPath);
        auto *filePtr = std::get_if<std::unique_ptr<mnm::assets::AssetFile>>(&opened);
        if (!filePtr || !*filePtr)
          continue;
        mnm::assets::FpLimits fpLimits;
        fpLimits.inputBytes = 64 * 1024;
        fpLimits.points = 4096;
        fpLimits.decodedBytes = 32 * 1024;
        auto fpRes = mnm::assets::loadFp(**filePtr, fpLimits);
        const auto *fp = std::get_if<mnm::assets::FpAsset>(&fpRes);
        if (!fp)
          continue;
        CampaignRegionRecord ship;
        ship.realmIndex = r;
        ship.regionNumber = n;
        ship.id = QStringLiteral("%1-ship-%2").arg(QLatin1String(kRealmIds[std::size_t(r)])).arg(n);
        ship.name = QString::fromStdString(tn.name);
        ship.flagPosition = QPoint(std::clamp(int(fp->flagPositions[0].x), 0, 752),
                                   std::clamp(int(fp->flagPositions[0].y) - 52, 0, 548));
        ship.flagAnchor = QPoint(std::clamp(int(fp->headerPoint.x), 0, 799),
                                 std::clamp(int(fp->headerPoint.y), 0, 599));
        for (std::size_t s = 0; s < 4; ++s) {
          ship.wizardSlots[s] = QPoint(std::clamp(int(fp->flagPositions[s].x), 0, 799),
                                       std::clamp(int(fp->flagPositions[s].y), 0, 599));
        }
        ship.isShipNode = true;
        ship.shipTargetRealm = tn.isExitNode ? (r + 1 <= 2 ? r + 1 : -1) : -1;
        applyRealmViewOwner(r, n, ship);
        result[std::size_t(r)].push_back(std::move(ship));
      }
    }
  }
  return result;
}

game::Pe32ManaSystemRules loadPe32ManaSystemRulesFromAssets(
    const std::filesystem::path &assetsRoot) {
  auto storeRes = mnm::assets::AssetStore::create(assetsRoot);
  if (const auto *store = std::get_if<mnm::assets::AssetStore>(&storeRes)) {
    auto opened = store->open("CFG/Encrypted/chaos.cfg");
    if (auto *filePtr = std::get_if<std::unique_ptr<mnm::assets::AssetFile>>(&opened)) {
      auto unpacked = mnm::assets::loadPackedContainer(**filePtr);
      if (const auto *container = std::get_if<mnm::assets::PackedContainer>(&unpacked)) {
        const std::string_view text(
            reinterpret_cast<const char *>(container->decoded.data()),
            container->decoded.size());
        return game::parsePe32ManaSystemRulesFromChaosCfg(text);
      }
    }
  }
  return game::canonicalPe32ManaSystemRules();
}

PureNativeCampaignState createNewPureNativeCampaign(
    const std::array<std::vector<CampaignRegionRecord>, 3> &regions,
    const game::Pe32ManaSystemRules &manaRules) {
  PureNativeCampaignState state;
  state.pe32ManaRules = manaRules;
  state.progression.setUpgradePricingMode(game::UpgradePricingMode::pe32CharacterScreen);
  state.activeRealm = 0;
  for (int r = 0; r < 3; ++r) {
    if (!regions[std::size_t(r)].empty())
      state.selectedRegionIds[std::size_t(r)] = regions[std::size_t(r)].front().id;
  }
  state.syncProgressionFromUiState();
  return state;
}

} // namespace mnm::shell
