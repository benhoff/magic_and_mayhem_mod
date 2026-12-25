#include "../apps/native-encounter/campaign_mission.hpp"
#include "../apps/qt-shell/pure_native_campaign_state.hpp"
#include "../assets/encrypted_cfg_catalog.hpp"
#include "../assets/evt.hpp"
#include "../assets/grimoire_catalog.hpp"
#include "../assets/region_recipe.hpp"
#include "../assets/scenario_script.hpp"
#include "../game/simulation/campaign_playthrough.hpp"
#include "../game/simulation/campaign_progression.hpp"
#include "../game/simulation/grimoire_research.hpp"
#include <QCoreApplication>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
namespace assets = mnm::assets;
namespace enc = mnm::encounter;
namespace game = mnm::game;
namespace shell = mnm::shell;

void require(bool ok, const std::string &msg) {
  if (!ok)
    throw std::runtime_error(msg);
}

struct SplitMix64 {
  std::uint64_t state;
  explicit SplitMix64(std::uint64_t seed) : state(seed ? seed : 0x9e3779b97f4a7c15ull) {}
  std::uint64_t next() {
    std::uint64_t z = (state += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
  }
  unsigned range(unsigned n) { return n == 0u ? 0u : unsigned(next() % n); }
};

QString regionIdFor(int realmIndex, int regionNumber) {
  static const std::array<const char *, 3> kPrefixes{
      "celtic-region-", "greek-region-", "medieval-region-"};
  return QStringLiteral("%1%2")
      .arg(QLatin1String(kPrefixes[std::size_t(realmIndex)]))
      .arg(regionNumber);
}

const char *realmNameFor(int realmIndex) {
  static const std::array<const char *, 3> kNames{"Celtic", "Greek", "Medieval"};
  return kNames[std::size_t(std::clamp(realmIndex, 0, 2))];
}

void assertCampaignInvariants(const shell::PureNativeCampaignState &st,
                              const std::string &ctx,
                              const std::map<std::uint16_t, std::uint8_t> *prevGrimoire = nullptr) {
  require(st.experiencePoints >= 0, ctx + ": negative experiencePoints");
  require(st.activeRealm >= 0 && st.activeRealm <= 2, ctx + ": activeRealm OOB");
  require(st.defaultDifficulty >= 0 && st.defaultDifficulty <= 3, ctx + ": defaultDifficulty OOB");
  require(st.stats[0] >= 0 && st.stats[0] <= 1000, ctx + ": maxMana OOB");
  require(st.stats[1] >= 0 && st.stats[1] <= 800, ctx + ": maxHealth OOB");
  require(st.stats[2] >= 0 && st.stats[2] <= 40, ctx + ": controlLimit OOB");
  for (std::size_t a = 0; a < 3; ++a) {
    require(st.stats[3 + a] >= 0 && st.stats[3 + a] <= 7,
            ctx + ": talismanCount OOB for align " + std::to_string(a));
  }

  // UI vs CampaignProgression XP & core stat parity.
  require(std::uint64_t(st.experiencePoints) == st.progression.experience(),
          ctx + ": UI experiencePoints (" + std::to_string(st.experiencePoints) +
              ") != progression.experience() (" + std::to_string(st.progression.experience()) + ")");
  require(st.stats[0] == st.progression.maxMana(),
          ctx + ": UI maxMana (" + std::to_string(st.stats[0]) + ") != progression (" +
              std::to_string(st.progression.maxMana()) + ")");
  require(st.stats[1] == st.progression.maxHealth(),
          ctx + ": UI maxHealth (" + std::to_string(st.stats[1]) + ") != progression (" +
              std::to_string(st.progression.maxHealth()) + ")");
  require(st.stats[2] == st.progression.controlLimit(),
          ctx + ": UI controlLimit (" + std::to_string(st.stats[2]) + ") != progression (" +
              std::to_string(st.progression.controlLimit()) + ")");

  // Spellbook & talisman invariants.
  const auto &sb = st.progression.spellbook();
  for (std::size_t a = 0; a < 3; ++a) {
    require(std::uint32_t(st.stats[3 + a]) == sb.talismanCounts[a],
            ctx + ": UI talisman count != progression spellbook talismanCounts[" +
                std::to_string(a) + "]");
  }
  require(std::size_t(st.talismanLoadout.size()) == sb.equippedTalismans.size(),
          ctx + ": UI talismanLoadout.size() (" + std::to_string(st.talismanLoadout.size()) +
              ") != progression equippedTalismans.size() (" +
              std::to_string(sb.equippedTalismans.size()) + ")");

  std::set<std::uint32_t> ownedSet(sb.ownedIngredients.begin(), sb.ownedIngredients.end());
  require(ownedSet.size() == sb.ownedIngredients.size(), ctx + ": duplicate ownedIngredients");
  for (std::uint32_t ing : sb.ownedIngredients)
    require(ing < 21u, ctx + ": ownedIngredient >= 21");

  std::set<std::uint32_t> shelfSet(sb.shelfIngredients.begin(), sb.shelfIngredients.end());
  require(shelfSet.size() == sb.shelfIngredients.size(), ctx + ": duplicate shelfIngredients");

  std::set<std::uint32_t> eqIngSet;
  std::set<std::pair<std::uint32_t, std::uint32_t>> eqSlotSet;
  for (const auto &eq : sb.equippedTalismans) {
    require(eq.alignment < 3u, ctx + ": equipped alignment >= 3");
    require(eq.slot < sb.talismanCounts[eq.alignment],
            ctx + ": equipped slot >= talismanCount");
    require(eq.ingredient < 21u, ctx + ": equipped ingredient >= 21");
    require(eqSlotSet.insert({eq.alignment, eq.slot}).second, ctx + ": duplicate equipped slot");
    require(eqIngSet.insert(eq.ingredient).second, ctx + ": duplicate equipped ingredient");
    require(ownedSet.count(eq.ingredient) == 1u, ctx + ": equipped ingredient not in owned");
    require(shelfSet.count(eq.ingredient) == 0u, ctx + ": ingredient in both equipped & shelf");
  }
  std::set<std::uint32_t> unionSet = shelfSet;
  unionSet.insert(eqIngSet.begin(), eqIngSet.end());
  require(unionSet == ownedSet, ctx + ": equipped U shelf != ownedIngredients");

  // Unlocked spells uniqueness & bounds.
  std::set<std::uint32_t> spellSet(sb.unlockedSpells.begin(), sb.unlockedSpells.end());
  require(spellSet.size() == sb.unlockedSpells.size(), ctx + ": duplicate unlockedSpells");
  for (std::uint32_t sp : sb.unlockedSpells)
    require(sp <= 103u, ctx + ": unlockedSpell > 103");

  // Grimoire strictly ascending, valid indices/levels, and monotonic vs previous snapshot.
  for (std::size_t i = 0; i < sb.grimoire.size(); ++i) {
    require(sb.grimoire[i].index < 1240u, ctx + ": grimoire index >= 1240");
    require(sb.grimoire[i].level >= 1u && sb.grimoire[i].level <= 4u,
            ctx + ": grimoire level outside 1..4");
    if (i > 0u)
      require(sb.grimoire[i].index > sb.grimoire[i - 1u].index,
              ctx + ": grimoire not strictly ascending");
  }
  if (prevGrimoire) {
    std::map<std::uint16_t, std::uint8_t> cur;
    for (const auto &g : sb.grimoire)
      cur[g.index] = g.level;
    for (const auto &[idx, oldLvl] : *prevGrimoire) {
      auto it = cur.find(idx);
      require(it != cur.end() && it->second >= oldLvl,
              ctx + ": grimoire knowledge regressed at index " + std::to_string(idx));
    }
  }

  // Campaign rating sanity.
  const auto rating = st.progression.campaignRating();
  require(rating.ratingMax >= 0 && rating.ratingEarned >= 0,
          ctx + ": negative PE32 campaign rating");

  // Battle loadout resolution must never throw and must match talisman counts.
  const auto loadout = st.resolveBattleLoadout();
  require(loadout.startingMana >= 1u && loadout.maxHealth >= 1u && loadout.controlLimit >= 1u,
          ctx + ": resolved loadout has zero stats");
  for (unsigned a = 0; a < 3u; ++a)
    require(loadout.talismans[a] == std::uint32_t(std::clamp(st.stats[3 + a], 0, 7)),
            ctx + ": loadout talisman count mismatch");

  // MNMCAMP binary round-trip must always succeed cleanly.
  const auto bin = st.progression.exportBytes();
  const auto reProg = game::CampaignProgression::importBytes(bin);
  require(reProg.exportBytes() == bin, ctx + ": MNMCAMP binary export not idempotent");
}

std::map<std::uint16_t, std::uint8_t> snapshotGrimoire(const shell::PureNativeCampaignState &st) {
  std::map<std::uint16_t, std::uint8_t> out;
  for (const auto &g : st.progression.spellbook().grimoire)
    out[g.index] = g.level;
  return out;
}

void verifyJsonAndMnmcRoundTrip(const fs::path &saveDir,
                                const QString &slotName,
                                const shell::PureNativeCampaignState &st,
                                const std::array<std::vector<shell::CampaignRegionRecord>, 3> &regions,
                                const std::string &ctx) {
  QString savedId, err;
  const auto mnmBytes = st.progression.exportBytes();
  require(shell::savePureNativeCampaignWithMnmcamp(saveDir, slotName, st, mnmBytes, &savedId, &err),
          ctx + ": savePureNativeCampaignWithMnmcamp failed: " + err.toStdString());

  auto loadedJson = shell::loadPureNativeCampaign(saveDir, savedId, &err);
  require(loadedJson.has_value(),
          ctx + ": loadPureNativeCampaign failed: " + err.toStdString());
  assertCampaignInvariants(*loadedJson, ctx + "/jsonReload");
  require(loadedJson->experiencePoints == st.experiencePoints,
          ctx + ": JSON reload experiencePoints mismatch");
  require(loadedJson->stats == st.stats, ctx + ": JSON reload stats mismatch");
  require(loadedJson->completedRegionCount() == st.completedRegionCount(),
          ctx + ": JSON reload completedRegionCount mismatch");
  require(loadedJson->talismanLoadout.size() == st.talismanLoadout.size(),
          ctx + ": JSON reload talismanLoadout size mismatch");
  require(loadedJson->progression.spellbook().ownedIngredients ==
              st.progression.spellbook().ownedIngredients,
          ctx + ": JSON reload ownedIngredients mismatch");
  require(loadedJson->progression.spellbook().unlockedSpells ==
              st.progression.spellbook().unlockedSpells,
          ctx + ": JSON reload unlockedSpells mismatch");
  require(loadedJson->progression.spellbook().grimoire.size() ==
              st.progression.spellbook().grimoire.size(),
          ctx + ": JSON reload grimoire size mismatch");
  require(loadedJson->progression.campaignRating().ratingMax ==
              st.progression.campaignRating().ratingMax &&
              loadedJson->progression.campaignRating().ratingEarned ==
                  st.progression.campaignRating().ratingEarned,
          ctx + ": JSON reload PE32 rating mismatch");
  require(loadedJson->resolveBattleLoadout().talismanAssignments ==
              st.resolveBattleLoadout().talismanAssignments,
          ctx + ": JSON reload resolved talismanAssignments mismatch");

  const fs::path mnmcPath = saveDir / (savedId.toStdString() + ".mnmc");
  auto loadedMnmc = shell::loadPureNativeCampaignFromMnmc(mnmcPath, regions, &err);
  require(loadedMnmc.has_value(),
          ctx + ": loadPureNativeCampaignFromMnmc failed: " + err.toStdString());
  assertCampaignInvariants(*loadedMnmc, ctx + "/mnmcReload");
  require(loadedMnmc->experiencePoints == st.experiencePoints,
          ctx + ": MNMC reload experiencePoints mismatch");
  require(loadedMnmc->stats == st.stats, ctx + ": MNMC reload stats mismatch");
  require(loadedMnmc->completedRegionCount() == st.completedRegionCount(),
          ctx + ": MNMC reload completedRegionCount mismatch");
  require(loadedMnmc->progression.spellbook().ownedIngredients ==
              st.progression.spellbook().ownedIngredients,
          ctx + ": MNMC reload ownedIngredients mismatch");
  require(loadedMnmc->progression.spellbook().unlockedSpells ==
              st.progression.spellbook().unlockedSpells,
          ctx + ": MNMC reload unlockedSpells mismatch");
}

// ===========================================================================
// ARM 1: Full 36-Region Progression, Economy, Grimoire, Spellbox & Realms
// ===========================================================================
void arm1Full36RegionProgressionEconomy(const fs::path &install, std::uint64_t seed) {
  const auto t0 = std::chrono::steady_clock::now();
  SplitMix64 rng(seed ^ 0x10101010ull);

  const auto regions = shell::discoverCampaignRegions(install);
  const auto manaRules = shell::loadPe32ManaSystemRulesFromAssets(install);
  auto st = shell::createNewPureNativeCampaign(regions, manaRules);
  const std::array<int, 3> counts{8, 12, 16};
  const auto recipes = game::canonicalInstalledSpellRecipes();

  const fs::path tmpSaveDir =
      fs::temp_directory_path() / ("mnm_camp_prog_arm1_" + std::to_string(seed));
  fs::remove_all(tmpSaveDir);
  fs::create_directories(tmpSaveDir);

  assertCampaignInvariants(st, "Arm1/init");
  auto prevGrim = snapshotGrimoire(st);

  unsigned regionsCleared = 0u;
  unsigned upgradesBought = 0u;
  unsigned spellsResearched = 0u;
  unsigned replaysVerified = 0u;
  unsigned roundTrips = 0u;

  for (int realm = 0; realm < 3; ++realm) {
    require(st.isRealmUnlocked(realm), "Arm1: realm " + std::to_string(realm) + " not unlocked");
    if (st.progression.activeRealmIndex() != std::uint32_t(realm)) {
      require(st.progression.switchRealm(std::uint32_t(realm)),
              "Arm1: switchRealm failed for realm " + std::to_string(realm));
    }
    st.activeRealm = realm;

    const int nPlayable = counts[std::size_t(realm)];
    std::set<int> remaining;
    for (int r = 1; r <= nPlayable; ++r)
      remaining.insert(r);

    while (!remaining.empty()) {
      // Pick any currently unlocked remaining region (preferring non-boss before boss so we test
      // branching adjacency thoroughly, and checking UI unlock parity with progression!).
      std::vector<int> candidates;
      for (int r : remaining) {
        const bool uiUnlocked = st.isRegionUnlocked(realm, r);
        const bool progUnlocked = st.progression.canEnterRegion(std::uint32_t(realm), std::uint32_t(r));
        require(uiUnlocked == progUnlocked,
                "Arm1: UI/Progression unlock mismatch at realm=" + std::to_string(realm) +
                    " region=" + std::to_string(r) + " ui=" + std::to_string(uiUnlocked) +
                    " prog=" + std::to_string(progUnlocked));
        if (uiUnlocked)
          candidates.push_back(r);
      }
      require(!candidates.empty(),
              "Arm1: SOFT-LOCK! No unlocked regions remaining in realm " + std::to_string(realm));

      // Defer final boss until other regions in this realm are cleared to exercise all 36!
      int chosen = candidates.front();
      if (candidates.size() > 1u) {
        std::vector<int> nonBoss;
        for (int c : candidates) {
          if (c != nPlayable)
            nonBoss.push_back(c);
        }
        if (!nonBoss.empty())
          chosen = nonBoss[rng.range(unsigned(nonBoss.size()))];
      }

      const QString regId = regionIdFor(realm, chosen);
      const QString regName =
          QStringLiteral("%1 Region %2").arg(QLatin1String(realmNameFor(realm))).arg(chosen);
      const std::string ctx = "Arm1/" + regId.toStdString();

      // 1. Test defeat first on every 5th region: must award 0 XP and NOT complete region.
      if (regionsCleared % 5u == 0u) {
        const int xpBefore = st.experiencePoints;
        const auto defeatSum =
            st.recordBattleOutcome(regId, regName, realm, chosen, 1, false, 90u, counts);
        require(!defeatSum.victory && defeatSum.totalAwarded == 0u,
                ctx + ": defeat awarded XP");
        require(st.experiencePoints == xpBefore, ctx + ": defeat changed experiencePoints");
        require(!st.isRegionCompleted(regId), ctx + ": defeat marked region completed");
        assertCampaignInvariants(st, ctx + "/afterDefeat", &prevGrim);
      }

      // 2. Victory with realistic loot (ingredients + persistent artifacts + scripted XP).
      shell::CampaignMissionLoot loot;
      loot.exitedViaPortal = true;
      loot.scriptedExperience = 60u + rng.range(140u);
      loot.maxScriptedExperience = loot.scriptedExperience + 40u;
      const auto gid = *game::globalCampaignRegionId(std::uint32_t(realm), std::uint32_t(chosen));
      loot.awardedIngredients.push_back((gid - 1u) % 21u);
      loot.gainedItems.push_back(std::int32_t(97u + ((gid + 3u) % 21u))); // PE32 97..117 offset
      if (chosen % 3 == 0)
        loot.gainedItems.push_back(21 + int(gid % 20u)); // Persistent artifact

      const int xpBeforeWin = st.experiencePoints;
      const int diff0 = int(rng.range(2u)); // 0 or 1
      const auto winSum =
          st.recordBattleOutcome(regId, regName, realm, chosen, diff0, true, 180u, counts, loot);
      require(winSum.victory && winSum.firstClear && winSum.totalAwarded > 0u,
              ctx + ": first clear failed to award XP");
      require(st.experiencePoints == xpBeforeWin + int(winSum.totalAwarded),
              ctx + ": XP balance delta mismatch after first clear");
      require(st.isRegionCompleted(regId) &&
                  st.progression.isRegionCompleted(std::uint32_t(realm), std::uint32_t(chosen)),
              ctx + ": region not marked completed in both UI and progression");
      assertCampaignInvariants(st, ctx + "/afterFirstClear", &prevGrim);
      prevGrim = snapshotGrimoire(st);

      // 3. Replay at SAME or LOWER score: must award 0 XP (no infinite XP farming!).
      if (regionsCleared % 4u == 1u) {
        const int xpBeforeReplay = st.experiencePoints;
        const auto replaySame =
            st.recordBattleOutcome(regId, regName, realm, chosen, diff0, true, 120u, counts, loot);
        require(replaySame.victory && !replaySame.firstClear && replaySame.totalAwarded == 0u,
                ctx + ": replay at same score awarded XP");
        require(st.experiencePoints == xpBeforeReplay,
                ctx + ": replay at same score mutated XP");

        // Replay at HIGHER difficulty (+20/tier) & higher scripted XP: must award exact delta!
        shell::CampaignMissionLoot betterLoot = loot;
        betterLoot.scriptedExperience += 30u;
        betterLoot.maxScriptedExperience = betterLoot.scriptedExperience;
        const auto replayBetter = st.recordBattleOutcome(
            regId, regName, realm, chosen, 3, true, 110u, counts, betterLoot);
        require(replayBetter.totalAwarded > 0u &&
                    st.experiencePoints == xpBeforeReplay + int(replayBetter.totalAwarded),
                ctx + ": higher-score replay failed to award exact delta XP");
        assertCampaignInvariants(st, ctx + "/afterReplay", &prevGrim);
        prevGrim = snapshotGrimoire(st);
        ++replaysVerified;
      }

      // 4. Exercise Character Screen upgrades & downgrade refund consistency.
      st.progression.setUpgradePricingMode(
          (regionsCleared % 2u == 0u) ? game::UpgradePricingMode::pe32CharacterScreen
                                      : game::UpgradePricingMode::nativeFlatPolicy);
      const std::array<game::WizardAttribute, 6> attrs{
          game::WizardAttribute::maxMana,        game::WizardAttribute::maxHealth,
          game::WizardAttribute::controlLimit,   game::WizardAttribute::talismanLaw,
          game::WizardAttribute::talismanNeutral, game::WizardAttribute::talismanChaos,
      };
      const auto chosenAttr = attrs[regionsCleared % attrs.size()];
      if (st.progression.canUpgradeAttribute(chosenAttr)) {
        const auto cost = st.progression.attributeUpgradeCost(chosenAttr);
        const auto xpPre = st.progression.experience();
        require(cost.has_value() && st.progression.upgradeAttribute(chosenAttr),
                ctx + ": upgradeAttribute failed despite canUpgradeAttribute");
        require(st.progression.experience() == xpPre - *cost,
                ctx + ": upgradeAttribute XP cost mismatch");
        st.syncUiStateFromProgression();
        assertCampaignInvariants(st, ctx + "/afterUpgrade", &prevGrim);
        ++upgradesBought;

        // Test downgrade refund on every 3rd upgrade.
        if (upgradesBought % 3u == 0u && st.progression.canDowngradeAttribute(chosenAttr)) {
          const auto refund = st.progression.attributeDowngradeRefund(chosenAttr);
          require(refund.has_value() && *refund == *cost,
                  ctx + ": downgrade refund != upgrade cost");
          require(st.progression.downgradeAttribute(chosenAttr),
                  ctx + ": downgradeAttribute failed");
          require(st.progression.experience() == xpPre,
                  ctx + ": XP not restored after upgrade+downgrade");
          st.syncUiStateFromProgression();
          assertCampaignInvariants(st, ctx + "/afterDowngrade", &prevGrim);
        }
      }

      // 5. Exercise Spellbox equip, unequip-all-to-empty, re-equip, and Spell Research!
      const auto &sbNow = st.progression.spellbook();
      if (!sbNow.shelfIngredients.empty()) {
        const std::uint32_t ing = sbNow.shelfIngredients.front();
        const std::uint32_t align = regionsCleared % 3u;
        for (std::uint32_t slot = 0u; slot < sbNow.talismanCounts[align]; ++slot) {
          if (st.progression.equipIngredient(align, slot, ing)) {
            (void)game::syncEquippedTalismanRecipes(st.progression, recipes);
            st.syncUiStateFromProgression();
            assertCampaignInvariants(st, ctx + "/afterEquip", &prevGrim);
            break;
          }
        }
      }

      // Every 6th region, unequip ALL talismans to empty and verify syncUiStateFromProgression
      // clears talismanLoadout cleanly (no phantom equipped ingredients!).
      if (regionsCleared % 6u == 3u) {
        const auto copyEq = st.progression.spellbook().equippedTalismans;
        for (const auto &eq : copyEq)
          require(st.progression.unequipIngredient(eq.alignment, eq.slot),
                  ctx + ": unequipIngredient failed");
        st.syncUiStateFromProgression();
        require(st.talismanLoadout.isEmpty(),
                ctx + ": syncUiStateFromProgression left phantom talismanLoadout when empty!");
        assertCampaignInvariants(st, ctx + "/afterUnequipAll", &prevGrim);
        // Re-equip one back so loadout stays populated for subsequent regions.
        if (!st.progression.spellbook().shelfIngredients.empty()) {
          (void)st.progression.equipIngredient(
              0u, 0u, st.progression.spellbook().shelfIngredients.front());
          (void)game::syncEquippedTalismanRecipes(st.progression, recipes);
          st.syncUiStateFromProgression();
          assertCampaignInvariants(st, ctx + "/afterReequip", &prevGrim);
        }
      }

      // Research eligible spells in alternating Native XP and PE32 Free Portmanteau modes.
      const auto mode = (regionsCleared % 2u == 0u)
                            ? game::SpellDiscoveryMode::nativeXpResearch
                            : game::SpellDiscoveryMode::pe32FreePortmanteau;
      const auto cands = game::listSpellResearchCandidates(st.progression, recipes, mode);
      for (const auto &c : cands) {
        if (c.canResearch) {
          const auto rcpt = game::researchSpell(st.progression, c.spellId, recipes, mode);
          require(rcpt.researched, ctx + ": researchSpell failed for canResearch candidate");
          st.syncUiStateFromProgression();
          assertCampaignInvariants(st, ctx + "/afterResearch", &prevGrim);
          prevGrim = snapshotGrimoire(st);
          ++spellsResearched;
          break;
        }
      }

      // 6. Cold JSON + MNMCAMP round-trip every 4 regions and on every realm boss.
      if (regionsCleared % 4u == 0u || chosen == nPlayable) {
        verifyJsonAndMnmcRoundTrip(
            tmpSaveDir, QStringLiteral("ckpt-r%1-%2").arg(realm).arg(chosen), st, regions, ctx);
        ++roundTrips;
      }

      remaining.erase(chosen);
      ++regionsCleared;
    }
  }

  require(regionsCleared == 36u, "Arm1: expected all 36 regions cleared");
  require(st.isCampaignCompleted(), "Arm1: campaign not marked completed after 36 clears");
  require(st.isRealmUnlocked(0) && st.isRealmUnlocked(1) && st.isRealmUnlocked(2),
          "Arm1: not all 3 realms unlocked");
  fs::remove_all(tmpSaveDir);

  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now() - t0)
                      .count();
  std::cout << "[PASS] Arm1_Full36Region_Progression_Economy seed=" << seed
            << " regions=" << regionsCleared << " upgrades=" << upgradesBought
            << " researched=" << spellsResearched << " replays=" << replaysVerified
            << " roundTrips=" << roundTrips << " xp=" << st.experiencePoints
            << " spells=" << st.progression.spellbook().unlockedSpells.size()
            << " grimoire=" << st.progression.spellbook().grimoire.size()
            << " rating=" << st.wizardRating().toStdString()
            << " ms=" << ms << "\n";
}

// ===========================================================================
// ARM 2: Live Encounter Mission Loadout Handoff Across All 3 Realms
// ===========================================================================
void arm2LiveEncounterLoadoutHandoff(const fs::path &install, std::uint64_t seed) {
  const auto t0 = std::chrono::steady_clock::now();
  const auto regions = shell::discoverCampaignRegions(install);
  const auto manaRules = shell::loadPe32ManaSystemRulesFromAssets(install);
  auto st = shell::createNewPureNativeCampaign(regions, manaRules);
  const std::array<int, 3> counts{8, 12, 16};
  const auto recipes = game::canonicalInstalledSpellRecipes();

  const fs::path tmpDir =
      fs::temp_directory_path() / ("mnm_camp_prog_arm2_" + std::to_string(seed));
  fs::remove_all(tmpDir);
  fs::create_directories(tmpDir);

  struct BoundaryMission {
    int realmIndex;
    int regionId;
  };
  const std::array<BoundaryMission, 6> chain{{
      {0, 1}, {0, 8}, {1, 1}, {1, 12}, {2, 1}, {2, 16},
  }};

  unsigned missionsRun = 0u;
  unsigned totalTicks = 0u;

  for (const auto &bm : chain) {
    const auto loadout = st.resolveBattleLoadout();
    enc::InstalledMissionLoadOptions opts;
    opts.realm = realmNameFor(bm.realmIndex);
    opts.regionId = bm.regionId;
    opts.difficulty = 1;
    opts.seed = unsigned((seed + unsigned(bm.realmIndex * 31 + bm.regionId)) & 0xffffu);
    opts.regionSeed = opts.seed;
    opts.autoCompleteDialogue = true;
    opts.startEnemyWizardDormant = true;
    opts.stitchFullRegion = true;
    opts.loadCampaignWizardProfiles = true;
    opts.startingMana = loadout.startingMana;
    opts.playerMaxHealth = loadout.maxHealth;
    opts.playerControlLimit = loadout.controlLimit;
    opts.talismans = loadout.talismans;
    opts.playerTalismanAssignments = loadout.talismanAssignments;
    opts.grantIngredients = loadout.grantIngredients;
    opts.extraSpells = loadout.extraSpells;

    auto loaded = enc::loadInstalledCampaignMission(install, opts);
    auto session = loaded.start(opts.seed);
    for (int t = 0; t < 20; ++t) {
      if (const auto dlg = session.pendingDialogue())
        (void)session.acknowledgeDialogue(dlg->eventId);
      (void)session.step();
      ++totalTicks;
    }

    // Harvest real mission telemetry into PureNativeCampaignState & persist across realm jump!
    shell::CampaignMissionLoot loot;
    loot.exitedViaPortal = true;
    loot.scriptedExperience = std::uint32_t(std::max<std::int64_t>(0, session.totalExperience()));
    loot.maxScriptedExperience =
        std::uint32_t(std::max<std::int64_t>(loot.scriptedExperience, session.maxRegionExperience()));
    for (auto ing : session.awardedIngredients())
      loot.awardedIngredients.push_back(ing);
    for (auto item : session.gainedItems())
      loot.gainedItems.push_back(item);

    const QString regId = regionIdFor(bm.realmIndex, bm.regionId);
    const QString regName = QString::fromStdString(loaded.regionName);
    (void)st.recordBattleOutcome(
        regId, regName, bm.realmIndex, bm.regionId, 1, true, 20u, counts, loot);

    // Equip newly gained ingredient + upgrade mana if affordable before next mission!
    if (!st.progression.spellbook().shelfIngredients.empty()) {
      for (std::uint32_t a = 0u; a < 3u; ++a) {
        bool placed = false;
        for (std::uint32_t sl = 0u; sl < st.progression.spellbook().talismanCounts[a]; ++sl) {
          if (st.progression.equipIngredient(
                  a, sl, st.progression.spellbook().shelfIngredients.front())) {
            (void)game::syncEquippedTalismanRecipes(st.progression, recipes);
            st.syncUiStateFromProgression();
            placed = true;
            break;
          }
        }
        if (placed)
          break;
      }
    }
    if (st.progression.canUpgradeAttribute(game::WizardAttribute::maxMana)) {
      (void)st.progression.upgradeAttribute(game::WizardAttribute::maxMana);
      st.syncUiStateFromProgression();
    }

    assertCampaignInvariants(st, "Arm2/" + regId.toStdString());
    verifyJsonAndMnmcRoundTrip(tmpDir, QStringLiteral("handoff-%1").arg(missionsRun), st, regions,
                               "Arm2/" + regId.toStdString());
    // Reload from disk to prove next mission truly inherits cold-persisted loadout!
    QString err;
    auto reloaded =
        shell::loadPureNativeCampaign(tmpDir, QStringLiteral("handoff-%1").arg(missionsRun), &err);
    require(reloaded.has_value(), "Arm2: reload failed: " + err.toStdString());
    st = std::move(*reloaded);
    ++missionsRun;
  }

  fs::remove_all(tmpDir);
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now() - t0)
                      .count();
  std::cout << "[PASS] Arm2_LiveEncounterMission_LoadoutHandoff seed=" << seed
            << " missions=" << missionsRun << " ticks=" << totalTicks
            << " finalMana=" << st.stats[0] << " finalXp=" << st.experiencePoints
            << " spells=" << st.progression.spellbook().unlockedSpells.size()
            << " ms=" << ms << "\n";
}

// ===========================================================================
// ARM 3: CampaignPlaythroughSession All-36-Region Sweep (Native + PE32 Rules)
// ===========================================================================
void arm3PlaythroughAll36BothModes(const fs::path &install, std::uint64_t seed) {
  const auto t0 = std::chrono::steady_clock::now();
  auto storeRes = assets::AssetStore::create(install);
  require(std::holds_alternative<assets::AssetStore>(storeRes), "Arm3: AssetStore::create failed");
  auto &store = std::get<assets::AssetStore>(storeRes);

  auto grimRes = assets::loadGrimoireCatalog(store);
  require(std::holds_alternative<assets::GrimoireCatalog>(grimRes),
          "Arm3: loadGrimoireCatalog failed");
  const auto &grimCatalog = std::get<assets::GrimoireCatalog>(grimRes);

  auto recipeRes = assets::loadSpellRecipeCatalog(store, &grimCatalog, false);
  require(std::holds_alternative<assets::SpellRecipeCatalog>(recipeRes),
          "Arm3: loadSpellRecipeCatalog failed");
  const auto &recipes = std::get<assets::SpellRecipeCatalog>(recipeRes);

  struct CachedScript {
    assets::ScenarioScript script;
    game::ScenarioAreaIndex areas;
  };
  const std::array<std::uint32_t, 3> realmCounts{8u, 12u, 16u};
  std::map<std::pair<std::uint32_t, std::uint32_t>, CachedScript> scripts;

  for (std::uint32_t r = 0; r < 3u; ++r) {
    const std::string realm = realmNameFor(int(r));
    const std::string cfgPath = "Realms/" + realm + "/" + realm + ".cfg";
    auto rf = store.open(cfgPath);
    require(std::holds_alternative<std::unique_ptr<assets::AssetFile>>(rf), "Arm3: open " + cfgPath);
    auto recsRes = assets::loadRegionRecipes(*std::get<std::unique_ptr<assets::AssetFile>>(rf));
    require(std::holds_alternative<std::vector<assets::RegionRecipe>>(recsRes),
            "Arm3: decodeRegionRecipes " + cfgPath);
    const auto &recs = std::get<std::vector<assets::RegionRecipe>>(recsRes);

    for (std::uint32_t loc = 1u; loc <= realmCounts[r]; ++loc) {
      const std::string sp = "Realms/" + realm + "/" + realm + "Script" + std::to_string(loc) + ".CFG";
      auto sf = store.open(sp);
      require(std::holds_alternative<std::unique_ptr<assets::AssetFile>>(sf), "Arm3: open " + sp);
      auto scRes = assets::loadScenarioScript(*std::get<std::unique_ptr<assets::AssetFile>>(sf));
      require(std::holds_alternative<assets::ScenarioScript>(scRes), "Arm3: decode " + sp);

      CachedScript cs;
      cs.script = std::get<assets::ScenarioScript>(std::move(scRes));
      for (const auto &rec : recs) {
        if (rec.id != loc)
          continue;
        std::string baseDir = rec.path;
        for (char &ch : baseDir) {
          if (ch == '\\')
            ch = '/';
        }
        while (!baseDir.empty() && baseDir.back() == '/')
          baseDir.pop_back();
        for (const auto &spSec : rec.specific) {
          char buf[16];
          std::snprintf(buf, sizeof(buf), "%02u", spSec.section);
          auto ef = store.open(baseDir + "/" + rec.prefix + buf + ".evt");
          if (!std::holds_alternative<std::unique_ptr<assets::AssetFile>>(ef))
            continue;
          auto evRes = assets::loadEvt(*std::get<std::unique_ptr<assets::AssetFile>>(ef));
          if (auto *evt = std::get_if<assets::EvtAsset>(&evRes)) {
            cs.areas.addEvtAsset(*evt,
                                 {(spSec.column >= 0 ? spSec.column : 0) * 20,
                                  (spSec.row >= 0 ? spSec.row : 0) * 20, 0},
                                 spSec.rotation >= 0 ? spSec.rotation : 0, 20, 20);
          }
        }
        break;
      }
      scripts.emplace(std::make_pair(r, loc), std::move(cs));
    }
  }

  unsigned totalMissions = 0u;
  for (int modeIdx = 0; modeIdx < 2; ++modeIdx) {
    const bool usePe32 = (modeIdx == 1);
    auto session = game::CampaignPlaythroughSession::startNew(
        game::canonicalInstalledCampaignTopology(), game::defaultStartingCorneliusProfile(),
        usePe32 ? game::CampaignDifficulty::adept : game::CampaignDifficulty::apprentice,
        recipes);
    if (usePe32)
      session.mutableProgression().setUpgradePricingMode(
          game::UpgradePricingMode::pe32CharacterScreen);

    SplitMix64 rng(seed ^ (usePe32 ? 0x33333333ull : 0x44444444ull));
    for (std::uint32_t r = 0; r < 3u; ++r) {
      std::set<std::uint32_t> rem;
      for (std::uint32_t loc = 1u; loc <= realmCounts[r]; ++loc)
        rem.insert(loc);
      while (!rem.empty()) {
        std::vector<std::uint32_t> avail;
        for (std::uint32_t loc : rem) {
          if (session.progression().canEnterRegion(r, loc))
            avail.push_back(loc);
        }
        require(!avail.empty(), "Arm3: soft-lock in realm " + std::to_string(r));
        std::uint32_t chosen = avail.front();
        if (avail.size() > 1u) {
          std::vector<std::uint32_t> nonBoss;
          for (auto a : avail) {
            if (a != realmCounts[r])
              nonBoss.push_back(a);
          }
          if (!nonBoss.empty())
            chosen = nonBoss[rng.range(unsigned(nonBoss.size()))];
        }

        const auto &cs = scripts.at({r, chosen});
        game::PlaythroughMissionInput in;
        in.realmIndex = r;
        in.localRegionId = chosen;
        in.script = cs.script;
        in.areas = cs.areas;
        in.totalTicks = 18u;
        in.snapshotRoundTripTick = 9u;
        in.victory = true;
        in.bonusBaseExperience = 75u;
        in.autoAdvanceRealmOnConquest = (rem.size() == 1u);
        in.autoEquipAndResearch = true;
        in.maxSpellsToResearch = 2u;
        in.verifyCampaignRoundTrip = (chosen % 3u == 0u || chosen == realmCounts[r]);
        in.usePe32ProgressionRules = usePe32;
        in.extraGainedItems.push_back(std::int32_t((r * 7u + chosen) % 21u));

        const auto rep = session.runMission(in);
        require(rep.scenarioSnapshotVerified, "Arm3: MNMSCR01 v2 snapshot round-trip failed");
        require(rep.settlement.applied && rep.settlement.firstClear,
                "Arm3: mission settlement not applied");
        rem.erase(chosen);
        ++totalMissions;
      }
    }
    require(session.progression().completed(), "Arm3: campaign not completed after 36 missions");
    const auto chapters = session.grimoireBook().summarizeAgainstCatalog(grimCatalog);
    require(chapters.size() == assets::kGrimoireChapterCount,
            "Arm3: Grimoire chapter summary count mismatch");
    std::size_t bytes = 0u;
    require(session.verifyColdCampaignRoundTrip(&bytes) && bytes > 0u,
            "Arm3: final cold MNMCAMP round-trip failed");
  }

  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now() - t0)
                      .count();
  std::cout << "[PASS] Arm3_CampaignPlaythroughSession_All36_BothModes seed=" << seed
            << " missions=" << totalMissions << " ms=" << ms << "\n";
}

// ===========================================================================
// ARM 4: Randomized Chaos State-Machine + Corrupted Save-Library Fuzz
// ===========================================================================
void arm4RandomizedChaosStateMachine(const fs::path &install, std::uint64_t seed) {
  const auto t0 = std::chrono::steady_clock::now();
  SplitMix64 rng(seed ^ 0x55555555ull);

  const auto regions = shell::discoverCampaignRegions(install);
  const auto manaRules = shell::loadPe32ManaSystemRulesFromAssets(install);
  auto st = shell::createNewPureNativeCampaign(regions, manaRules);
  const std::array<int, 3> counts{8, 12, 16};
  const auto recipes = game::canonicalInstalledSpellRecipes();

  const fs::path tmpDir =
      fs::temp_directory_path() / ("mnm_camp_prog_arm4_" + std::to_string(seed));
  fs::remove_all(tmpDir);
  fs::create_directories(tmpDir);

  auto prevGrim = snapshotGrimoire(st);
  unsigned actionsExecuted = 0u;

  for (unsigned step = 0; step < 450u; ++step) {
    const unsigned op = rng.range(11u);
    const std::string ctx = "Arm4/step=" + std::to_string(step) + "/op=" + std::to_string(op);

    if (op == 0u) {
      // Settle a random (possibly locked, defeated, replayed, or huge-XP) battle outcome.
      const int realm = int(rng.range(3u));
      const int reg = 1 + int(rng.range(unsigned(counts[std::size_t(realm)])));
      const int diff = int(rng.range(4u));
      const bool win = (rng.range(3u) != 0u);
      shell::CampaignMissionLoot loot;
      loot.exitedViaPortal = win;
      loot.scriptedExperience = (rng.range(10u) == 0u) ? 999999u : rng.range(400u);
      loot.maxScriptedExperience = rng.range(500u);
      if (rng.range(2u) == 0u)
        loot.awardedIngredients.push_back(rng.range(25u)); // includes out-of-range 21..24
      if (rng.range(2u) == 0u)
        loot.gainedItems.push_back(int(rng.range(135u)) - 5); // includes negative, 0..20, 50..56, 97..117, 125+

      // Only settle unlocked realms/regions normally, or test locked-region resilience cleanly.
      if (st.isRegionUnlocked(realm, reg)) {
        (void)st.recordBattleOutcome(regionIdFor(realm, reg),
                                     QStringLiteral("R%1").arg(reg),
                                     realm, reg, diff, win, 50u + rng.range(500u), counts, loot);
      }
    } else if (op == 1u) {
      // Random attribute upgrade / downgrade (both pricing modes).
      st.progression.setUpgradePricingMode(
          (rng.range(2u) == 0u) ? game::UpgradePricingMode::pe32CharacterScreen
                                : game::UpgradePricingMode::nativeFlatPolicy);
      const auto attr = static_cast<game::WizardAttribute>(rng.range(8u));
      if (rng.range(3u) != 0u)
        (void)st.progression.upgradeAttribute(attr);
      else
        (void)st.progression.downgradeAttribute(attr);
      st.syncUiStateFromProgression();
    } else if (op == 2u) {
      // Random equip / unequip / duplicate-equip / out-of-range-slot stress.
      const std::uint32_t align = rng.range(4u); // includes invalid 3
      const std::uint32_t slot = rng.range(9u);  // includes OOB 7..8
      const std::uint32_t ing = rng.range(24u);  // includes OOB 21..23
      if (rng.range(2u) == 0u)
        (void)st.progression.equipIngredient(align, slot, ing);
      else
        (void)st.progression.unequipIngredient(align, slot);
      (void)game::syncEquippedTalismanRecipes(st.progression, recipes);
      st.syncUiStateFromProgression();
    } else if (op == 3u) {
      // Random UI talismanLoadout churn -> syncProgressionFromUiState() -> syncUiStateFromProgression().
      if (rng.range(3u) == 0u) {
        st.talismanLoadout.clear();
      } else {
        shell::CampaignTalismanAssignment a;
        const unsigned al = rng.range(3u);
        const unsigned sl = rng.range(7u);
        const unsigned ing = rng.range(21u);
        const auto *spec = shell::findCampaignSpellboxIngredientByMitemId(ing);
        a.talismanId = QStringLiteral("talisman-%1-%2").arg(al).arg(sl);
        a.itemId = spec ? QLatin1String(spec->id) : QStringLiteral("bogus-item");
        a.alignment = int(al);
        st.talismanLoadout.push_back(a);
      }
      st.syncProgressionFromUiState();
      st.syncUiStateFromProgression();
    } else if (op == 4u) {
      // Random applyCharacterStats (including downgrading talisman count while slots are occupied!).
      auto nextStats = st.stats;
      const std::size_t idx = rng.range(6u);
      if (idx == 0u)
        nextStats[0] = std::clamp(nextStats[0] + (rng.range(2u) ? 10 : -10), 10, 1000);
      else if (idx == 1u)
        nextStats[1] = std::clamp(nextStats[1] + (rng.range(2u) ? 20 : -20), 50, 800);
      else if (idx == 2u)
        nextStats[2] = std::clamp(nextStats[2] + (rng.range(2u) ? 2 : -2), 5, 40);
      else
        nextStats[idx] = std::clamp(nextStats[idx] + (rng.range(2u) ? 1 : -1), 1, 7);
      st.applyCharacterStats(st.experiencePoints, nextStats);
    } else if (op == 5u) {
      // Spell research + Portmanteau discovery + battle observations.
      const auto mode = (rng.range(2u) == 0u) ? game::SpellDiscoveryMode::nativeXpResearch
                                              : game::SpellDiscoveryMode::pe32FreePortmanteau;
      const auto cands = game::listSpellResearchCandidates(st.progression, recipes, mode);
      if (!cands.empty()) {
        const auto &pick = cands[rng.range(unsigned(cands.size()))];
        (void)game::researchSpell(st.progression, pick.spellId, recipes, mode);
      }
      (void)game::discoverPortmanteauSpell(st.progression, rng.range(23u), rng.range(4u), recipes);
      (void)st.progression.recordBattleObservations(
          {1u + rng.range(25u)}, {1u + rng.range(103u)}, {1u + rng.range(125u)});
      st.syncUiStateFromProgression();
    } else if (op == 6u) {
      // Grimoire monotonic unlock edge values (0..1250, levels 0..5).
      (void)st.progression.unlockGrimoireFlat(
          static_cast<std::uint16_t>(rng.range(1260u)),
          static_cast<std::uint8_t>(rng.range(6u)));
    } else if (op == 7u) {
      // Realm switching + advanceToNextRealm attempts.
      const std::uint32_t targetRealm = rng.range(3u);
      if (st.progression.switchRealm(targetRealm))
        st.activeRealm = int(targetRealm);
      if (st.progression.canAdvanceToNextRealm()) {
        require(st.progression.advanceToNextRealm(), ctx + ": advanceToNextRealm failed");
        st.activeRealm = int(st.progression.activeRealmIndex());
      }
    } else if (op == 8u) {
      // Rolling autosave + save/rename/export/delete library churn.
      QString autoId, err;
      require(shell::autosavePureNativeCampaign(tmpDir, st, 3u, &autoId, &err),
              ctx + ": autosave failed: " + err.toStdString());
      if (step % 25u == 0u) {
        QString sid, newId;
        require(shell::savePureNativeCampaign(tmpDir, QStringLiteral("chaos-%1").arg(step), st,
                                              &sid, &err),
                ctx + ": save failed");
        (void)shell::renamePureNativeCampaignSave(tmpDir, sid, QStringLiteral("renamed-%1").arg(step),
                                                  &newId, &err);
        const fs::path expPath = tmpDir / "exported.json";
        (void)shell::exportPureNativeCampaignSave(tmpDir, newId, expPath, true, &err);
        (void)shell::deletePureNativeCampaignSave(tmpDir, newId, &err);
      }
    } else if (op == 9u) {
      // Cold JSON + MNMCAMP reload and adopt reloaded state.
      verifyJsonAndMnmcRoundTrip(tmpDir, QStringLiteral("chaos-rt"), st, regions, ctx);
      QString err;
      auto reloaded = shell::loadPureNativeCampaign(tmpDir, QStringLiteral("chaos-rt"), &err);
      require(reloaded.has_value(), ctx + ": reload failed");
      st = std::move(*reloaded);
    } else {
      // Preferences atomic round-trip + save directory scan with injected corrupt/truncated files.
      shell::PureNativeCampaignPreferences prefs;
      prefs.musicLevel = -int(rng.range(5001u));
      prefs.soundLevel = -int(rng.range(5001u));
      prefs.difficulty = int(rng.range(4u));
      prefs.fullscreen = (rng.range(2u) == 0u);
      QString err;
      require(shell::savePureNativeCampaignPreferences(tmpDir, prefs, &err),
              ctx + ": save preferences failed");
      const auto loadedPrefs = shell::loadPureNativeCampaignPreferences(tmpDir, &err);
      require(loadedPrefs.has_value() && loadedPrefs->musicLevel == prefs.musicLevel &&
                  loadedPrefs->difficulty == prefs.difficulty,
              ctx + ": preferences round-trip mismatch");

      // Inject corrupt JSON & truncated .mnmc files and scan library cleanly.
      {
        std::ofstream badJson(tmpDir / "corrupt_save.json", std::ios::binary);
        badJson << "{bad json\x00\xff";
        std::ofstream badMnmc(tmpDir / "corrupt_save.mnmc", std::ios::binary);
        badMnmc << "MNMCAMP\x06\x00\x00";
      }
      const auto report = shell::scanUnifiedSaveLibrary(tmpDir);
      require(report.invalidCount >= 1u, ctx + ": scanUnifiedSaveLibrary missed corrupt saves");
      for (const auto &item : report.items)
        (void)shell::formatSaveLibraryDetail(item);
    }

    assertCampaignInvariants(st, ctx, &prevGrim);
    prevGrim = snapshotGrimoire(st);
    ++actionsExecuted;
  }

  fs::remove_all(tmpDir);
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now() - t0)
                      .count();
  std::cout << "[PASS] Arm4_Randomized_Chaos_StateMachine seed=" << seed
            << " actions=" << actionsExecuted << " completed=" << st.completedRegionCount()
            << " xp=" << st.experiencePoints
            << " spells=" << st.progression.spellbook().unlockedSpells.size()
            << " ms=" << ms << "\n";
}

// ===========================================================================
// ARM 5: Real Retail .sav Import -> Continue Campaign -> Save/Reload
// ===========================================================================
void arm5RetailSavImportAndContinue(const fs::path &install,
                                    const std::vector<fs::path> &savPaths,
                                    std::uint64_t seed) {
  const auto t0 = std::chrono::steady_clock::now();
  const auto regions = shell::discoverCampaignRegions(install);
  const std::array<int, 3> counts{8, 12, 16};
  const auto recipes = game::canonicalInstalledSpellRecipes();

  const fs::path tmpDir =
      fs::temp_directory_path() / ("mnm_camp_prog_arm5_" + std::to_string(seed));
  fs::remove_all(tmpDir);
  fs::create_directories(tmpDir);

  unsigned importedCount = 0u;
  for (const auto &sp : savPaths) {
    if (!fs::exists(sp))
      continue;
    // Policy 1: refuse active-battle saves cleanly.
    const auto refused = shell::importOriginalCampaignSaveFile(sp, regions, false);
    if (refused.hadActiveBattle) {
      require(refused.status == shell::OriginalSaveImportStatus::ActiveBattleRefused,
              "Arm5: active-battle save should refuse when allowStripActiveBattle=false");
    }

    // Policy 2: strip active battle and continue campaign seamlessly!
    auto imp = shell::importOriginalCampaignSaveFile(sp, regions, true);
    require(imp.status == shell::OriginalSaveImportStatus::Ok,
            "Arm5: importOriginalCampaignSaveFile failed for " + sp.string() + ": " +
                imp.error.toStdString());
    auto st = std::move(imp.state);
    const std::string ctx = "Arm5/" + sp.filename().string();
    assertCampaignInvariants(st, ctx + "/afterImport");
    auto prevGrim = snapshotGrimoire(st);

    // Save imported campaign + MNMCAMP, reload, then settle next unlocked region & equip/research.
    verifyJsonAndMnmcRoundTrip(
        tmpDir, QStringLiteral("imp-%1").arg(importedCount), st, regions, ctx + "/initialRT");

    const int realm = st.activeRealm;
    const int nPlayable = counts[std::size_t(realm)];
    for (int r = 1; r <= nPlayable; ++r) {
      if (st.isRegionUnlocked(realm, r)) {
        shell::CampaignMissionLoot loot;
        loot.exitedViaPortal = true;
        loot.scriptedExperience = 100u;
        loot.maxScriptedExperience = 120u;
        loot.awardedIngredients.push_back(unsigned(r % 21));
        (void)st.recordBattleOutcome(regionIdFor(realm, r), QStringLiteral("Cont R%1").arg(r),
                                     realm, r, 1, true, 140u, counts, loot);
        (void)game::syncEquippedTalismanRecipes(st.progression, recipes);
        st.syncUiStateFromProgression();
        assertCampaignInvariants(st, ctx + "/afterContinue", &prevGrim);
        verifyJsonAndMnmcRoundTrip(tmpDir, QStringLiteral("cont-%1").arg(importedCount), st,
                                   regions, ctx + "/continueRT");
        break;
      }
    }
    ++importedCount;
  }

  fs::remove_all(tmpDir);
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now() - t0)
                      .count();
  std::cout << "[PASS] Arm5_RealRetailSav_Import_And_Continue seed=" << seed
            << " imported=" << importedCount << " ms=" << ms << "\n";
}

} // namespace

int main(int argc, char **argv) try {
  std::cout << std::unitbuf;
  std::cerr << std::unitbuf;
  QCoreApplication app(argc, argv);

  if (argc < 2) {
    std::cerr << "Usage: native-campaign-progression-economy-fuzz-test INSTALL_ROOT "
                 "[--seed N] [--arm 1..5] [--sav PATH]\n";
    return 2;
  }
  const fs::path install(argv[1]);
  std::uint64_t seed = 20261225ull;
  unsigned onlyArm = 0u;
  std::vector<fs::path> savPaths;
  for (int i = 2; i < argc; ++i) {
    const std::string arg(argv[i]);
    if (arg == "--seed" && i + 1 < argc)
      seed = std::stoull(argv[++i]);
    else if (arg == "--arm" && i + 1 < argc)
      onlyArm = static_cast<unsigned>(std::stoul(argv[++i]));
    else if (arg == "--sav" && i + 1 < argc)
      savPaths.emplace_back(argv[++i]);
  }

  const auto tStart = std::chrono::steady_clock::now();
  if (onlyArm == 0u || onlyArm == 1u)
    arm1Full36RegionProgressionEconomy(install, seed);
  if (onlyArm == 0u || onlyArm == 2u)
    arm2LiveEncounterLoadoutHandoff(install, seed);
  if (onlyArm == 0u || onlyArm == 3u)
    arm3PlaythroughAll36BothModes(install, seed);
  if (onlyArm == 0u || onlyArm == 4u)
    arm4RandomizedChaosStateMachine(install, seed);
  if ((onlyArm == 0u || onlyArm == 5u) && !savPaths.empty())
    arm5RetailSavImportAndContinue(install, savPaths, seed);

  const auto totalMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::steady_clock::now() - tStart)
                           .count();
  std::cout << "native-campaign-progression-economy-fuzz-test: ALL ARMS PASSED (seed=" << seed
            << ", total_ms=" << totalMs << ")\n";
  return 0;
} catch (const std::exception &e) {
  std::cerr << "native-campaign-progression-economy-fuzz-test FAILED: " << e.what() << "\n";
  return 1;
}
