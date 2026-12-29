#include "realm_battle_internal.hpp"
#include "../../game/simulation/pe32_ai_loadout_deploy.hpp"
#include "../../reconstruction/motion/creature_profile.hpp"
#include "../../reconstruction/rendering/terrain_power_points.hpp"
#include <algorithm>
#include <cstring>
#include <limits>

namespace mnm::encounter::detail {

void populateWizardStatsAndTypes(DecodedRealmBattleInputs &d, Profile &p) {
  const unsigned wizardCount = unsigned(d.wizardDefs.size());
  d.wizardMaxHealth.assign(wizardCount, 0u);
  d.wizardMaxMana.assign(wizardCount, 0u);
  d.wizardStartMana.assign(wizardCount, 0u);
  p.allWizardNames.clear();
  p.allWizardAnimFiles.clear();
  p.wizardTeams = d.wizardTeams;
  p.wizardPe32ScaledStats.clear();
  p.wizardDifficultyModifiers.clear();
  p.wizardScriptedActions.clear();
  p.wizardPe32ScaledStats.reserve(wizardCount);
  p.wizardDifficultyModifiers.reserve(wizardCount);
  p.wizardScriptedActions.reserve(wizardCount);
  unsigned maxWizardHealth = 0u;
  unsigned primaryHuman = 0u;
  for (unsigned w = 0; w < wizardCount && w < d.wizardHumans.size(); ++w) {
    if (d.wizardHumans[w]) {
      primaryHuman = w;
      break;
    }
  }
  for (unsigned w = 0; w < wizardCount; ++w) {
    const auto &wd = d.wizardDefs[w];
    const std::int32_t diffMod = wd.stats.difficultyModifier.value_or(0);
    game::Pe32WizardStats baseStats;
    baseStats.health = (w == primaryHuman && d.playerMaxHealth > 0u)
                           ? int(d.playerMaxHealth)
                           : wd.stats.maxHealth.value_or(configInt(d.cfg, "CREATURE_0", "Health", 200));
    // Exact Chaos.exe Wizard::Wizard constructor defaults (0x005909eb..0x00590a2b):
    // MaxHealth=100 (or CREATURE_0 fallback), MaxMana=50 (0 allowed for non-casting .wzd
    // like Medieval43 Ambrosius / Medieval82 Lucan), ControlLimit=25, MagicResistance=50,
    // Intelligence=50 when omitted from .wzd (e.g. _startGREEK/_startMEDIEVAL).
    baseStats.mana = std::max(0, wd.stats.maxMana.value_or(50));
    // Exact Chaos.exe Wizard::Load non-zero overwrite guard (0x00590e1a..0x00590f1e):
    // omitted or 0 ControlLimit preserves Wizard::Reset default 25 (e.g. Celtic82/84.wzd).
    const int rawControlLimit =
        (wd.stats.controlLimit && *wd.stats.controlLimit != 0)
            ? *wd.stats.controlLimit
            : 25;
    baseStats.controlLimit = std::clamp(rawControlLimit, 1, 40);
    baseStats.magicResist = std::clamp(wd.stats.magicResistance.value_or(50), 0, 1000);
    baseStats.intelligence = std::clamp(wd.stats.intelligence.value_or(50), 0, 1000);
    baseStats.combatRating = wd.stats.combatModifier.value_or(0);
    // Exact Chaos.exe (40209ca7) 0x00592450..0x00592500 (Quick Battle / MP mode 1) vs
    // 0x005929ae..0x00592b33 (Campaign mode 0) 6-stat difficulty scaling:
    //   - Quick Battle: ALL wizards start from g_qbHealth / g_qbMana / g_qbControlLimit
    //     scaled down by per-wizard handicap: val - (val * handicap[w]) / 100 (NO campaign
    //     difficulty multiplier).
    //   - Campaign: diffMod == 0 -> unchanged; +100 -> +table[d]; -50 -> inverted -50%.
    if (d.hasQuickBattleRules) {
      const unsigned handicap =
          w < p.quickBattleHandicaps.size() ? p.quickBattleHandicaps[w] : 0u;
      const unsigned qbBaseHp =
          d.quickBattleHealth.value_or(d.playerMaxHealth > 0u ? d.playerMaxHealth : 400u);
      const unsigned qbBaseMana =
          d.startingMana > 0u ? d.startingMana : unsigned(std::max(0, baseStats.mana));
      const unsigned qbBaseCtrl =
          d.quickBattleControlLimit.value_or(
              d.playerControlLimit > 0u ? d.playerControlLimit
                                        : unsigned(std::max(0, baseStats.controlLimit)));
      const unsigned scaledHp = std::max(1u, qbBaseHp - (qbBaseHp * handicap) / 100u);
      const unsigned scaledMana = qbBaseMana - (qbBaseMana * handicap) / 100u;
      const unsigned scaledCtrl = qbBaseCtrl - (qbBaseCtrl * handicap) / 100u;
      baseStats.health = int(scaledHp);
      baseStats.mana = int(scaledMana);
      baseStats.controlLimit = int(scaledCtrl);
      p.wizardDifficultyModifiers.push_back(0);
      p.wizardPe32ScaledStats.push_back(baseStats);
      p.wizardScriptedActions.push_back(assets::normalizePe32WizardLoad(wd).actions);
      need(scaledHp > 0 && scaledHp <= 100000 && scaledMana <= 0x7fffff,
           "realm battle quick battle wizard stats");
      d.wizardMaxHealth[w] = scaledHp;
      d.wizardMaxMana[w] = scaledMana;
      d.wizardStartMana[w] = scaledMana;
      maxWizardHealth = std::max(maxWizardHealth, scaledHp);
      p.maximum = std::max(p.maximum, scaledHp);
    } else {
      const auto scaledStats = game::applyPe32DifficultyStats(
          baseStats, static_cast<std::uint32_t>(p.difficulty), diffMod,
          /*gameMode=*/0, p.pe32DifficultyTable);
      p.wizardDifficultyModifiers.push_back(diffMod);
      p.wizardPe32ScaledStats.push_back(scaledStats);
      p.wizardScriptedActions.push_back(assets::normalizePe32WizardLoad(wd).actions);

      const unsigned mh = unsigned(std::max(1, scaledStats.health));
      const unsigned rawMm = unsigned(std::max(0, scaledStats.mana));
      const bool respectRawMana =
          d.hasMultiWizard ? (w != 0) : (w == 1 && d.hasWizardProfiles);
      // When an explicit continuous-campaign player loadout sets startingMana,
      // treat it as Cornelius's authoritative MaxMana so entering Greek/Medieval
      // does not silently inflate MaxMana from _startGREEK/_startMEDIEVAL.wzd.
      const unsigned mm = (w == 0 && d.hasPlayerLoadout && d.startingMana > 0u)
                              ? d.startingMana
                              : (respectRawMana ? rawMm : std::max(d.startingMana, rawMm));
      // Authentic Chaos.exe (0x005929ae..0x00592b33): wizards with .wzd profiles
      // start at their own ManaModify-scaled MaxMana without a second legacy
      // difficulty multiplier or player-mana cap (when d.startingMana == 0, use full mm).
      const unsigned sm = (respectRawMana || d.startingMana == 0u) ? mm : d.startingMana;
      need(mh > 0 && mh <= 100000 && mm <= 0x7fffff,
           "realm battle wizard stats");
      d.wizardMaxHealth[w] = mh;
      d.wizardMaxMana[w] = mm;
      d.wizardStartMana[w] = sm;
      maxWizardHealth = std::max(maxWizardHealth, mh);
      p.maximum = std::max(p.maximum, mh);
    }
    const std::string customName =
        (w < d.wizardDisplayNames.size()) ? d.wizardDisplayNames[w] : std::string{};
    const std::string name =
        !customName.empty()
            ? customName
            : (wd.stats.name.empty() ? (w == 0 ? "Player" : ("Rival " + std::to_string(w)))
                                     : wd.stats.name);
    std::string anim = resolveWizardAnimBaseName(wd, p.realmLabel, "");
    if (w == 0 && !p.native.animation.empty()) {
      std::string simSprite;
      for (char ch : p.native.animation[0].spriteName) {
        if (ch == '\0')
          break;
        simSprite.push_back(ch);
      }
      if (simSprite.size() > 4 &&
          (simSprite.substr(simSprite.size() - 4) == ".spr" ||
           simSprite.substr(simSprite.size() - 4) == ".SPR")) {
        simSprite.resize(simSprite.size() - 4);
      }
      if (!simSprite.empty())
        anim = simSprite;
    }
    p.allWizardNames.push_back(name);
    p.allWizardAnimFiles.push_back(anim);
    if (w < 2) {
      p.wizardNames[w] = name;
      p.wizardAnimFiles[w] = anim;
    }
  }
  p.stun[0] = matrixRow(d.hth, "Stun_Matrix", 0);
  {
    auto &wt = p.native.types[0];
    wt.bodyAsset = 0;
    wt.regularOverlayAsset = 0;
    wt.meleeOverlayAsset = 0;
    // Exact Chaos.exe 0x0052008a ([ANI_36] regular Excalibur overlay, EFFECTS2 seq 40)
    // and 0x0050e280 ([ANI_35] melee Excalibur overlay, EFFECTS2 seq 32 with event 2).
    if (d.recipes.entries.size() > 36u) {
      const auto &ani35 = d.recipes.entries[35u];
      const auto &ani36 = d.recipes.entries[36u];
      const unsigned meleeAsset = d.firstEffect + ani35.assetIndex;
      const unsigned regAsset = d.firstEffect + ani36.assetIndex;
      if (meleeAsset < p.native.animation.size() &&
          regAsset < p.native.animation.size()) {
        wt.regularOverlayAsset = regAsset;
        wt.regularOverlayOffset = ani36.sequence;
        wt.meleeOverlayAsset = meleeAsset;
        wt.meleeOverlayOffset = ani35.sequence;
        for (auto &ct : p.native.types) {
          ct.regularOverlayAsset = regAsset;
          ct.regularOverlayOffset = ani36.sequence;
          ct.meleeOverlayAsset = meleeAsset;
          ct.meleeOverlayOffset = ani35.sequence;
        }
      }
    }
    wt.width = configInt(d.cfg, "CREATURE_0", "TileSizeXY", 1);
    wt.height = configInt(d.cfg, "CREATURE_0", "TileHeight", 4);
    wt.movementKind = configInt(d.cfg, "CREATURE_0", "SwimmingAbility", 1);
    wt.periodicResistance =
        unsigned(configInt(d.cfg, "CREATURE_0", "ImmuneSystem", 0));
    wt.scalar.type_10 = configInt(d.cfg, "CREATURE_0", "Acceleration", 4);
    const unsigned slopeBits = 0x3f781062u;
    std::memcpy(&wt.scalar.slope_global, &slopeBits, 4);
    wt.scalar.type_d8 =
        reconstruction::groundMovementSamples(p.native.animation[0]);
    wt.scalar.type_3c = reconstruction::groundMovementMaximum(wt.scalar.type_d8);
    wt.scalar.default_scalar = p.native.defaultScalar;
    wt.routeCostFactor = std::max(1, int(wt.scalar.type_3c));
    wt.magicResist = unsigned(std::clamp(configInt(d.cfg, "CREATURE_0", "MagicResist", 50), 0, 100));
    wt.intelligence = unsigned(std::max(0, configInt(d.cfg, "CREATURE_0", "Intelligence", 50)));
    wt.burnTime = unsigned(std::max(0, configInt(d.cfg, "CREATURE_0", "BurnTime", 100)));
    wt.burnDamage = unsigned(std::max(0, configInt(d.cfg, "CREATURE_0", "BurnDamage", 9)));
    wt.routeFlagPenalty = (wt.burnDamage != 0u);
    wt.weight = unsigned(std::clamp(configInt(d.cfg, "CREATURE_0", "Weight", 4), 1, 100));
    {
      auto parseMarker8 = [&](const char *key, std::size_t dstOffset) {
        const auto *raw = d.cfg.find("CREATURE_0", key);
        if (!raw || raw->empty())
          return;
        std::istringstream ss(*raw);
        std::string tok;
        std::size_t idx = 0u;
        while (idx < 8u && std::getline(ss, tok, ',')) {
          const auto first = tok.find_first_not_of(" \t");
          const auto last = tok.find_last_not_of(" \t");
          if (first == std::string::npos)
            continue;
          wt.markerOffsets[dstOffset + idx] =
              std::stoi(tok.substr(first, last - first + 1));
          ++idx;
        }
      };
      parseMarker8("MarkerHoriz", 0u);
      parseMarker8("MarkerVert", 8u);
      parseMarker8("MarkerDiag", 16u);
    }
    // Exact Chaos.exe CreatureType::Load (0x00502cf9..0x005034c0) +0x00..+0x74
    // 30 int32 header words immediately preceding MarkerHoriz (+0x78).
    wt.headerWords = {};
    wt.headerWords[1] = wt.height;
    wt.headerWords[2] = wt.width;
    wt.headerWords[3] = wt.height;
    wt.headerWords[4] = wt.scalar.type_10;
    wt.headerWords[5] = int(wt.intelligence);
    wt.headerWords[6] = configInt(d.cfg, "CREATURE_0", "Health", maxWizardHealth);
    wt.headerWords[7] = configInt(d.cfg, "CREATURE_0", "Stamina", 0);
    wt.headerWords[8] = configInt(d.cfg, "CREATURE_0", "Defense", 0);
    wt.headerWords[10] = int(wt.magicResist);
    wt.headerWords[11] = int(wt.periodicResistance);
    wt.headerWords[12] = configInt(d.cfg, "CREATURE_0", "FireRate", 0);
    wt.headerWords[13] = configInt(d.cfg, "CREATURE_0", "FireRange", 0);
    wt.headerWords[14] = configInt(d.cfg, "CREATURE_0", "ViewRange", 15);
    wt.headerWords[15] = wt.canFly ? 1 : 0;
    wt.headerWords[16] = configInt(d.cfg, "CREATURE_0", "FlyingHeight", 6);
    wt.headerWords[17] = wt.movementKind;
    wt.headerWords[21] = 1; // IsPhysical
    wt.headerWords[22] = 0; // IsUndead
    wt.headerWords[29] = -1; // RangedSpell
    wt.hasHeaderWords = true;
    wt.artifactUseMask =
        ArtifactUseEat | ArtifactUsePickup | ArtifactUseCollect | ArtifactUseOpenChest;
    wt.isPhysical = true;
    wt.isUndead = false;
  }
  {
    auto &wc = p.taskCredit[0];
    wc.kind = 0;
    wc.capacity = maxWizardHealth;
    wc.flag58 = 1;
    const auto lrc = matrixRow(d.hth, "LRC_Matrix", 0);
    const auto hth0 = matrixRow(d.hth, "HTH_Matrix", 0);
    for (unsigned i = 0; i < 28; ++i) {
      wc.first[i] = unsigned(lrc[i]);
      wc.second[i] = unsigned(hth0[i]);
    }
  }
}

namespace {

using MapRng = decltype(cs::model::seedRandom(0u));

struct WeightedAnchor {
  cs::model::Cell pos{};
  int chance = 0;
};

struct PowerPointCandidate {
  cs::model::Cell ground{};
  unsigned variant = 0;
  int chance = 0;
};

struct CollectedMpsPlacements {
  MpsPlacementSummary summary;
  std::vector<WeightedAnchor> friendlyAnchors;
  std::vector<cs::model::Cell> otherWizardAnchors;
  std::vector<PowerPointCandidate> guaranteedPoPs;
  std::vector<PowerPointCandidate> optionalPoPs;
  std::vector<cs::model::Cell> fallbackKind6PoPs;
};

bool isSourceMapInBounds(const assets::MapAsset &map, const cs::model::Cell &c) {
  return c.x >= 0 && unsigned(c.x) < map.width &&
         c.y >= 0 && unsigned(c.y) < map.height &&
         c.z >= 0 && unsigned(c.z) < map.layers;
}

bool isSourceMapTerrainClass16(const assets::MapAsset &map,
                               const assets::TerrainCatalog &catalog,
                               const cs::model::Cell &c) {
  if (!isSourceMapInBounds(map, c))
    return false;
  const auto def = map.cell(unsigned(c.x), unsigned(c.y), unsigned(c.z)).definition;
  if (def == 0u || def >= catalog.records.size())
    return false;
  const auto &rec = catalog.records[def];
  return rec.size() >= 0x98u && rec[0x94] == 0x10u && rec[0x95] == 0u &&
         rec[0x96] == 0u && rec[0x97] == 0u;
}

CollectedMpsPlacements collectMpsPlacements(DecodedRealmBattleInputs &d) {
  CollectedMpsPlacements out;
  for (const auto &item : d.mps.placements) {
    const cs::model::Cell pos{item.position[0], item.position[1], item.position[2]};
    const int rawKind = static_cast<int>(item.kind);
    if (item.kind == assets::MpsKind::friendlyWizard) {
      out.friendlyAnchors.push_back({pos, item.parameters[1]});
    } else if (item.kind == assets::MpsKind::enemyWizard) {
      d.enemyWizardAnchors.push_back(pos);
      out.otherWizardAnchors.push_back(pos);
    } else if (item.kind == assets::MpsKind::multiplayerWizard) {
      out.otherWizardAnchors.push_back(pos);
    } else if (item.kind == assets::MpsKind::creature) {
      out.summary.creatures.push_back({pos, unsigned(std::max(0, item.parameters[0])),
                                       unsigned(std::max(0, item.parameters[1])),
                                       unsigned(std::max(0, item.parameters[2])),
                                       item.parameters[3], item.parameters[4],
                                       item.parameters[5]});
    } else if (item.kind == assets::MpsKind::artifact) {
      if (item.parameters[0] == 61) {
        // Authentic PE32 Place of Power (artifact type 61 / 0x3d):
        // parameters[1] = spawn chance (100 = authored/guaranteed),
        // parameters[2] = 3x3 rune stone ring variant (0 or 1).
        const unsigned variant = unsigned(std::clamp(item.parameters[2], 0, 1));
        const int chance = item.parameters[1];
        if (chance >= 100)
          out.guaranteedPoPs.push_back({pos, variant, chance});
        else if (chance > 0)
          out.optionalPoPs.push_back({pos, variant, chance});
      } else {
        out.summary.artifacts.push_back(pos);
        out.summary.artifactSpawns.push_back({pos, unsigned(std::max(0, item.parameters[0])),
                                              item.parameters[1], item.parameters[2],
                                              item.parameters[3]});
        // Exact Chaos.exe 0x004f0015 (Map::DeployQuickBattleArtefacts G04):
        // Record non-kind-6 objectId == 0x32 (50) markers for 4-way door-wall
        // animation attachment probing in realm_battle_arena_setup.cpp.
        if (item.parameters[0] == 0x32)
          out.summary.doorWallMarkers.push_back(pos);
      }
    } else if (rawKind == 6) {
      out.fallbackKind6PoPs.push_back(pos);
    }
  }
  return out;
}

std::vector<PowerPointCandidate> selectPowerPointsFromMps(
    const DecodedRealmBattleInputs &d,
    const CollectedMpsPlacements &collected,
    MapRng &mapRng,
    MpsPlacementSummary &summary) {
  const std::size_t popCap =
      d.quickBattlePlacesOfPower.has_value()
          ? std::min<std::size_t>(*d.quickBattlePlacesOfPower, 15u)
          : (d.stitchedMaxRegionOfPower.has_value()
                 ? std::min<std::size_t>(*d.stitchedMaxRegionOfPower, 15u)
                 : std::min<std::size_t>(
                       collected.guaranteedPoPs.size() + collected.optionalPoPs.size(), 15u));
  struct OptionalPoPEntry {
    int cumWeight = 0;
    PowerPointCandidate cand;
  };
  std::vector<PowerPointCandidate> selectedPoPs;
  std::vector<OptionalPoPEntry> optEntries;
  std::set<std::tuple<int, int, int>> occupiedPoPCells;
  const bool isQuickBattleMode = d.quickBattlePlacesOfPower.has_value();
  int totalWeight = 0;
  for (const auto &item : d.mps.placements) {
    if (item.kind != assets::MpsKind::artifact || item.parameters[0] != 61)
      continue;
    const cs::model::Cell pos{item.position[0], item.position[1], item.position[2]};
    if (!isSourceMapInBounds(d.sourceMap, pos))
      continue;
    if (isSourceMapTerrainClass16(d.sourceMap, d.catalog, pos))
      break;
    const auto cellKey = std::make_tuple(pos.x, pos.y, pos.z);
    if (occupiedPoPCells.count(cellKey) != 0u)
      continue;
    const unsigned variant = unsigned(std::clamp(item.parameters[2], 0, 1));
    const int chance = item.parameters[1];
    // Exact Chaos.exe 0x004f07da/0x004f07df: in Quick Battle / Multiplayer (mode 1 or 2),
    // redirect chance == 100 PoP markers into the optional weighted random pool instead
    // of greedily placing them in pass 1.
    if (chance == 100 && !isQuickBattleMode) {
      if (selectedPoPs.size() < popCap) {
        occupiedPoPCells.insert(cellKey);
        selectedPoPs.push_back({pos, variant, chance});
        if (selectedPoPs.size() >= popCap)
          break;
      }
    } else if (chance > 0) {
      totalWeight += chance;
      optEntries.push_back({totalWeight, {pos, variant, chance}});
    }
  }
  while (selectedPoPs.size() < popCap && totalWeight > 0 && !optEntries.empty()) {
    const int r =
        int((cs::model::nextRandom(mapRng) & 0x7fffffffu) % unsigned(totalWeight));
    ++summary.popRngDraws;
    // Exact Chaos.exe 0x004f08e0..0x004f092c (Map::DeployPlacesOfPower):
    // compare r against the static cumulative weight array (picked entries
    // are marked -1 so r < -1 is false) WITHOUT rebuilding cumulative sums.
    std::size_t picked = optEntries.size();
    std::size_t lastLive = optEntries.size();
    for (std::size_t i = 0; i < optEntries.size(); ++i) {
      if (optEntries[i].cumWeight < 0)
        continue;
      lastLive = i;
      if (r < optEntries[i].cumWeight) {
        picked = i;
        break;
      }
    }
    if (picked >= optEntries.size())
      picked = lastLive;
    if (picked >= optEntries.size())
      break;
    optEntries[picked].cumWeight = -1;
    totalWeight -= optEntries[picked].cand.chance;
    const auto &pickedCand = optEntries[picked].cand;
    const auto cellKey =
        std::make_tuple(pickedCand.ground.x, pickedCand.ground.y, pickedCand.ground.z);
    if (occupiedPoPCells.insert(cellKey).second)
      selectedPoPs.push_back(pickedCand);
  }
  return selectedPoPs;
}

void selectWizardStartAnchorsFromMps(DecodedRealmBattleInputs &d,
                                     const CollectedMpsPlacements &collected,
                                     MapRng &mapRng,
                                     MpsPlacementSummary &summary) {
  // Exact Chaos.exe 0x004f09e0 Map::GetWizardStartPos (GAP-1K-08):
  // Select friendly start anchor via pe32SelectWizardStartPos using the live
  // post-DeployPoP mapRng stream (guaranteed chance==100 takes 0 draws;
  // weighted optional friendly anchors consume 1 draw r % totalWeight).
  if (!collected.friendlyAnchors.empty()) {
    std::vector<game::Pe32WizardStartAnchor> startAnchors;
    startAnchors.reserve(collected.friendlyAnchors.size());
    for (const auto &fa : collected.friendlyAnchors) {
      game::Pe32WizardStartAnchor a{};
      a.x = fa.pos.x;
      a.y = fa.pos.y;
      a.z = fa.pos.z;
      a.mode = 1;
      a.chance = fa.chance;
      a.owner = -1;
      a.occupied = false;
      startAnchors.push_back(a);
    }
    const auto sel = game::pe32SelectWizardStartPos(
        startAnchors, /*requestedMode=*/1, /*argOwner=*/-1,
        /*activeWizards=*/{}, int(d.sourceMap.width), int(d.sourceMap.height),
        [&]() { return cs::model::nextRandom(mapRng); });
    summary.wizardStartRngDraws = sel.rngDraws;
    if (sel.found && sel.anchorIndex < collected.friendlyAnchors.size()) {
      summary.wizardAnchors.push_back(collected.friendlyAnchors[sel.anchorIndex].pos);
      for (std::size_t i = 0; i < collected.friendlyAnchors.size(); ++i) {
        if (i != sel.anchorIndex)
          summary.wizardAnchors.push_back(collected.friendlyAnchors[i].pos);
      }
    } else {
      for (const auto &fa : collected.friendlyAnchors)
        summary.wizardAnchors.push_back(fa.pos);
    }
  }
  for (const auto &oa : collected.otherWizardAnchors)
    summary.wizardAnchors.push_back(oa);
  if (!summary.wizardAnchors.empty()) {
    d.hasAuthoredPlayerStart = true;
    d.authoredPlayerStart = summary.wizardAnchors.front();
  }
}

void stampPowerPointsOntoSourceMap(DecodedRealmBattleInputs &d,
                                   const std::vector<PowerPointCandidate> &selectedPoPs,
                                   MpsPlacementSummary &summary) {
  // Stamp authentic 3x3 Place of Power rune circles (TTD center frame 285, class 16)
  // onto sourceMap before navigation projection so both visuals and walkable elevation
  // match Chaos.exe (0x4ecc80).
  constexpr unsigned kPowerPointCenterFrame = 285u;
  const bool canStampPoP =
      d.catalog.records.size() > kPowerPointCenterFrame &&
      d.catalog.records[kPowerPointCenterFrame][0x94] == 16 &&
      d.catalog.records[kPowerPointCenterFrame][0x95] == 0 &&
      d.catalog.records[kPowerPointCenterFrame][0x96] == 0 &&
      d.catalog.records[kPowerPointCenterFrame][0x97] == 0;
  for (const auto &pop : selectedPoPs) {
    const auto g = pop.ground;
    const bool inBounds =
        g.x >= 0 && unsigned(g.x) < d.sourceMap.width &&
        g.y >= 0 && unsigned(g.y) < d.sourceMap.height &&
        g.z >= 0 && unsigned(g.z) + 1u < d.sourceMap.layers;
    bool stamped = false;
    if (canStampPoP && inBounds) {
      try {
        reconstruction::stampCampaignPowerPointTerrain(
            d.sourceMap, d.catalog, g.x, g.y, unsigned(g.z),
            pop.variant, kPowerPointCenterFrame);
        stamped = true;
      } catch (const std::exception &) {
        stamped = false;
      }
    }
    const int standZ =
        stamped ? std::min(g.z + 1, int(d.sourceMap.layers) - 1) : g.z;
    // Ensure a stamped Place of Power center has 4-layer vertical headroom
    // for a wizard (TileHeight=4) by clearing any non-structural same-level
    // hanging pillar/prop tiles intruding into [standZ, standZ + 3] without
    // disturbing upper-floor roof slabs (different flags8 level bits).
    if (stamped && standZ + 4 <= int(d.sourceMap.layers)) {
      const auto &groundCell =
          d.sourceMap.cell(unsigned(g.x), unsigned(g.y), unsigned(g.z));
      const std::uint16_t baseLevel = groundCell.flags8 & 3u;
      for (int hz = standZ; hz < standZ + 4; ++hz) {
        const std::size_t idx =
            (std::size_t(hz) * d.sourceMap.height + std::size_t(g.y)) *
                d.sourceMap.width +
            std::size_t(g.x);
        auto &above = d.sourceMap.cells[idx];
        if (above.definition != 0u &&
            (above.flags8 & 3u) == baseLevel &&
            (above.flags10 & 0x4000u) == 0u) {
          above.definition = 0u;
          above.flags10 &= std::uint16_t(~0x0001u);
        }
      }
    }
    summary.powerPoints.push_back({g.x, g.y, standZ});
  }
}

void selectFallbackKind6PowerPoints(const DecodedRealmBattleInputs &d,
                                    const std::vector<cs::model::Cell> &fallbackKind6PoPs,
                                    MpsPlacementSummary &summary) {
  // Fallback for legacy single-section skirmish maps that have no artifact-61 PoPs.
  const std::optional<unsigned> effectiveFallbackPoPCap =
      d.quickBattlePlacesOfPower.has_value() ? d.quickBattlePlacesOfPower
                                             : d.stitchedMaxRegionOfPower;
  if (!summary.powerPoints.empty() || fallbackKind6PoPs.empty() ||
      (effectiveFallbackPoPCap.has_value() && *effectiveFallbackPoPCap == 0u)) {
    return;
  }
  const std::size_t cap = effectiveFallbackPoPCap.has_value()
                              ? std::min<std::size_t>(*effectiveFallbackPoPCap, 15u)
                              : fallbackKind6PoPs.size();
  std::vector<cs::model::Cell> selected;
  std::vector<bool> taken(fallbackKind6PoPs.size(), false);
  const std::size_t firstIdx =
      std::size_t(d.stitchedRegionSeed) % fallbackKind6PoPs.size();
  selected.push_back(fallbackKind6PoPs[firstIdx]);
  taken[firstIdx] = true;
  while (selected.size() < cap && selected.size() < fallbackKind6PoPs.size()) {
    std::size_t bestIdx = fallbackKind6PoPs.size();
    int bestMinDistSq = -1;
    for (std::size_t i = 0; i < fallbackKind6PoPs.size(); ++i) {
      if (taken[i])
        continue;
      int minDistSq = std::numeric_limits<int>::max();
      for (const auto &chosen : selected) {
        const int dx = fallbackKind6PoPs[i].x - chosen.x;
        const int dy = fallbackKind6PoPs[i].y - chosen.y;
        minDistSq = std::min(minDistSq, dx * dx + dy * dy);
      }
      if (minDistSq > bestMinDistSq) {
        bestMinDistSq = minDistSq;
        bestIdx = i;
      }
    }
    if (bestIdx >= fallbackKind6PoPs.size())
      break;
    selected.push_back(fallbackKind6PoPs[bestIdx]);
    taken[bestIdx] = true;
  }
  summary.powerPoints = std::move(selected);
}

void projectMapNavigationAndMaintenance(const DecodedRealmBattleInputs &d,
                                        scene::MapNavigation &map,
                                        Profile &p) {
  p.navigationSeal = std::move(map.navigationSeal);
  p.projectedObjects = map.projectedObjects;
  p.projectedReferences = map.projectedReferences;
  p.native.terrain.resize(d.catalog.records.size());
  p.native.terrainPropertyA0.resize(d.catalog.records.size());
  for (unsigned i = 0; i < d.catalog.records.size(); ++i) {
    std::memcpy(&p.native.terrain[i], d.catalog.records[i].data(), 356);
    unsigned prop = 0;
    std::memcpy(&prop, d.catalog.records[i].data() + 0xa0, 4);
    p.native.terrainPropertyA0[i] = prop != 0;
  }
  int primaryLocalOwner = 0;
  for (std::size_t w = 0; w < d.wizardHumans.size() && w < 8u; ++w) {
    if (d.wizardHumans[w]) {
      primaryLocalOwner = int(w);
      break;
    }
  }
  p.native.maintenance.localOwner = primaryLocalOwner;
  p.native.maintenance.drainDivisor = 1;
  p.pe32StatusTick.manaGenDelay =
      std::max<std::int32_t>(1, p.pe32ManaSystemRules.manaRecoveryDelay);
  p.pe32StatusTick.manaPerPulse =
      std::max<std::int32_t>(0, p.pe32ManaSystemRules.manaRecovery);
  p.pe32StatusTick.poisonDelay =
      std::clamp<std::int32_t>(p.pe32RecoveryTimers.poisonDelay, 0,
                               game::simulation::kPe32PoisonDelayMax);
  p.pe32StatusTick.mrRecoveryDelay =
      std::clamp<std::int32_t>(p.pe32RecoveryTimers.mrDelay, 0,
                               game::simulation::kPe32MrRecoveryDelayNativeMax);
  if (d.enableFullSpellbook || d.enableStrategicAI) {
    // [POISON_POINTS] PoisonDelay (0x004e7c42: missing def=5, clamped [0, 25]),
    // [MR_RECOVERY] MRDelay (native fix: honor retail chaos.cfg MRDelay = 60, clamped [0, 1000]),
    // PoP upkeep delay (0x005e1904 = [MANA_SYSTEM] ManaRecoveryDelay, default 30), and SPELL_58/80 intervals.
    p.native.maintenance.upkeepInterval =
        unsigned(std::max<std::int32_t>(1, p.pe32StatusTick.manaGenDelay));
    p.native.maintenance.poisonInterval =
        unsigned(std::max<std::int32_t>(1, p.pe32StatusTick.poisonDelay));
    p.native.maintenance.powerInterval =
        unsigned(std::max<std::int32_t>(1, p.pe32StatusTick.mrRecoveryDelay));
    p.native.maintenance.restoreMode =
        unsigned(std::max<std::int32_t>(0, p.pe32StatusTick.spell80Strength));
    p.native.maintenance.statusInterval = 10;
    p.native.maintenance.statusDamage =
        unsigned(std::max<std::int32_t>(1, p.pe32StatusTick.spell58FireData1));
    p.native.maintenance.effectDamage = 4;
  }

  const auto &firstSp = p.dynamicSpecies.at(d.roster.front());
  p.melee.base = firstSp.hth[d.roster.front()];
  p.melee.stunThreshold = firstSp.stun[d.roster.front()];

  auto &c = p.initial;
  c.world.dimensions = {int(d.sourceMap.width), int(d.sourceMap.height),
                        int(d.sourceMap.layers)};
  c.native.cells.resize(d.sourceMap.cells.size());
  for (std::size_t i = 0; i < c.native.cells.size(); ++i) {
    const auto &v = d.sourceMap.cells[i];
    c.native.cells[i] = {v.definition, 0xffff, v.flags10, v.flags8};
  }
}

} // namespace

void buildMpsSummaryAndProjectMap(DecodedRealmBattleInputs &d, Profile &p) {
  // Exact Chaos.exe Map::GenerateRegion order (0x004ee9dc -> 0x004eea1f -> 0x004eea38):
  // 1. Project terrain geometry and cull enclosed underground surfaces (0x4ecf20) FIRST.
  // 2. Deploy artifacts and Places of Power (0x4f06b0 -> 0x4ecc80) onto the prepared map
  //    so stamped class-16 PoP centers are never subsequently culled to 0x4000 void.
  auto map = scene::projectFullMapNavigation(d.sourceMap, d.catalog, d.sealBorder);
  d.sourceMap = std::move(map.geometry);

  d.hasAuthoredPlayerStart = false;
  d.authoredPlayerStart = {};
  d.enemyWizardAnchors.clear();

  auto collected = collectMpsPlacements(d);
  auto mapRng = cs::model::seedRandom(d.stitchedRegionSeed);
  for (const auto &art : collected.summary.artifactSpawns) {
    if (!isSourceMapInBounds(d.sourceMap, art.position))
      continue;
    if (isSourceMapTerrainClass16(d.sourceMap, d.catalog, art.position))
      break;
    (void)cs::model::nextRandom(mapRng);
  }
  // Exact Chaos.exe 0x004eff96..0x004efff3: collect in-bounds kind==6 Quick-Battle/MP
  // random artifact spawn candidates whose tile does not have classification_94 == 0x10.
  for (const auto &k6 : collected.fallbackKind6PoPs) {
    if (isSourceMapInBounds(d.sourceMap, k6) &&
        !isSourceMapTerrainClass16(d.sourceMap, d.catalog, k6)) {
      collected.summary.kind6ArtifactAnchors.push_back(k6);
    }
  }
  const auto selectedPoPs = selectPowerPointsFromMps(d, collected, mapRng, collected.summary);
  selectWizardStartAnchorsFromMps(d, collected, mapRng, collected.summary);
  stampPowerPointsOntoSourceMap(d, selectedPoPs, collected.summary);
  if (d.sealBorder) {
    for (unsigned z = 0u; z < d.sourceMap.layers; ++z) {
      for (unsigned y = 0u; y < d.sourceMap.height; ++y) {
        for (unsigned x = 0u; x < d.sourceMap.width; ++x) {
          if (x == 0u || y == 0u || x + 1u == d.sourceMap.width ||
              y + 1u == d.sourceMap.height) {
            const std::size_t idx =
                (std::size_t(z) * d.sourceMap.height + y) * d.sourceMap.width + x;
            d.sourceMap.cells[idx].flags10 |= 0x4000u;
          }
        }
      }
    }
  }
  selectFallbackKind6PowerPoints(d, collected.fallbackKind6PoPs, collected.summary);
  p.mps = std::move(collected.summary);

  projectMapNavigationAndMaintenance(d, map, p);
}

} // namespace mnm::encounter::detail
