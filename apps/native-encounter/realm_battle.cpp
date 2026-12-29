#include "realm_battle_internal.hpp"
#include "region_stitch.hpp"
#include "species.hpp"
#include <algorithm>
#include <fstream>
#include <map>
#include <set>

namespace mnm::encounter {
namespace {

using detail::need;
using detail::putBlob;
using detail::putWord;
using detail::unpackConfig;

game::Bytes readCaseInsensitive(const std::filesystem::path &requested) {
  auto path = requested;
  if (!std::filesystem::exists(path)) {
    const auto fold = [](std::string text) {
      for (auto &ch : text)
        if (ch >= 'A' && ch <= 'Z')
          ch = char(ch - 'A' + 'a');
      return text;
    };
    unsigned matches = 0;
    const auto parent = path.parent_path();
    need(std::filesystem::exists(parent), "realm battle asset directory missing");
    for (const auto &entry : std::filesystem::directory_iterator(parent)) {
      if (fold(entry.path().filename().string()) ==
          fold(requested.filename().string())) {
        path = entry.path();
        ++matches;
      }
    }
    need(matches == 1, "realm battle asset case match missing or ambiguous");
  }
  const auto length = std::filesystem::file_size(path);
  need(length <= 8 * 1024 * 1024, "realm battle asset extent");
  std::ifstream input(path, std::ios::binary);
  need(bool(input), "realm battle asset missing");
  game::Bytes bytes(length);
  input.read(reinterpret_cast<char *>(bytes.data()), std::streamsize(length));
  need(bool(input), "realm battle asset read");
  return bytes;
}

bool hasCaseInsensitiveFile(const std::filesystem::path &requested) {
  if (std::filesystem::exists(requested))
    return true;
  const auto parent = requested.parent_path();
  if (!std::filesystem::exists(parent))
    return false;
  auto fold = [](std::string text) {
    for (auto &ch : text)
      if (ch >= 'A' && ch <= 'Z')
        ch = char(ch - 'A' + 'a');
    return text;
  };
  const std::string target = fold(requested.filename().string());
  unsigned matches = 0;
  for (const auto &entry : std::filesystem::directory_iterator(parent)) {
    if (fold(entry.path().filename().string()) == target)
      ++matches;
  }
  return matches == 1;
}

} // namespace

namespace detail {

std::string resolveWizardAnimBaseName(const assets::WizardDefinition &wd,
                                      std::string_view realmLabel,
                                      std::string_view wzdPath) {
  if (wd.stats.animationFile && !wd.stats.animationFile->empty())
    return *wd.stats.animationFile;
  auto lower = [](std::string_view s) {
    std::string out(s.size(), '\0');
    for (std::size_t i = 0; i < s.size(); ++i) {
      const char ch = s[i];
      out[i] = (ch >= 'A' && ch <= 'Z') ? char(ch - 'A' + 'a') : ch;
    }
    return out;
  };
  const std::string nameLow = lower(wd.stats.name);
  const std::string realmLow = lower(realmLabel);
  const std::string pathLow = lower(wzdPath);
  const bool isCornelius =
      nameLow == "cornelius" || pathLow.find("_start") != std::string::npos ||
      pathLow.find("_tutwiz") != std::string::npos;
  if (isCornelius) {
    if (pathLow.find("_start.wzd") != std::string::npos ||
        pathLow.find("_tutwiz.wzd") != std::string::npos)
      return "Wizard1";
    if (pathLow.find("medieval") != std::string::npos)
      return "Wizard5";
    if (pathLow.find("greek") != std::string::npos)
      return "Wizard3";
    if (realmLow.find("celtic") != std::string::npos)
      return "Wizard1";
    if (realmLow.find("medieval") != std::string::npos)
      return "Wizard5";
    if (realmLow.find("greek") != std::string::npos)
      return "Wizard3";
    return "Wizard1";
  }
  return "Greek Male";
}

} // namespace detail

bool isRealmBattle(const game::Bytes &inputs) {
  return inputs.size() >= 8 &&
         std::equal(inputs.begin(), inputs.begin() + 8, "MNMBAT01");
}

CampaignWizardPaths resolveCampaignWizardPaths(const std::filesystem::path &installRoot,
                                               const std::string &realm,
                                               unsigned regionId) {
  auto lower = [](std::string s) {
    for (char &c : s)
      if (c >= 'A' && c <= 'Z')
        c = char(c - 'A' + 'a');
    return s;
  };
  const std::string rlow = lower(realm);
  CampaignWizardPaths out;
  if (rlow == "greek" && hasCaseInsensitiveFile(installRoot / "Wizards/_startGREEK.wzd"))
    out.playerWizardPath = "Wizards/_startGREEK.wzd";
  else if (rlow == "medieval" && hasCaseInsensitiveFile(installRoot / "Wizards/_startMEDIEVAL.wzd"))
    out.playerWizardPath = "Wizards/_startMEDIEVAL.wzd";
  else if (hasCaseInsensitiveFile(installRoot / "Wizards/_start.wzd"))
    out.playerWizardPath = "Wizards/_start.wzd";
  else
    out.playerWizardPath = "Wizards/Greek41.wzd";

  const std::string bossRel =
      "Wizards/" + realm + std::to_string(regionId) + "1.wzd";
  if (hasCaseInsensitiveFile(installRoot / bossRel))
    out.enemyWizardPath = bossRel;
  else if (regionId == 0 && hasCaseInsensitiveFile(installRoot / "Wizards/_tutwiz.wzd"))
    out.enemyWizardPath = "Wizards/_tutwiz.wzd";
  else
    out.enemyWizardPath = "Wizards/Greek41.wzd";
  return out;
}

CampaignWizardRoster resolveCampaignWizardRoster(const std::filesystem::path &installRoot,
                                                 const std::string &realm,
                                                 unsigned regionId) {
  CampaignWizardRoster roster;
  const auto base = resolveCampaignWizardPaths(installRoot, realm, regionId);
  roster.playerWizardPath = base.playerWizardPath;
  for (unsigned k = 1u; k <= 7u; ++k) {
    const std::string rel =
        "Wizards/" + realm + std::to_string(regionId) + std::to_string(k) + ".wzd";
    if (hasCaseInsensitiveFile(installRoot / rel))
      roster.npcWizardPaths.push_back(rel);
  }
  if (roster.npcWizardPaths.empty())
    roster.npcWizardPaths.push_back(base.enemyWizardPath);
  return roster;
}

std::vector<MultiplayerRegionInfo>
listMultiplayerRegions(const std::filesystem::path &installRoot) {
  const auto cfgBytes =
      readCaseInsensitive(installRoot / "Realms/Multiplayer/Multiplayer.cfg");
  const auto recipesRes = assets::decodeRegionRecipes(cfgBytes);
  need(std::holds_alternative<std::vector<assets::RegionRecipe>>(recipesRes),
       "multiplayer region recipes decode");
  std::map<unsigned, unsigned> waterById;
  if (const auto catRes = assets::decodeRealmScenarioCatalog(cfgBytes);
      std::holds_alternative<assets::RealmScenarioCatalog>(catRes)) {
    for (const auto &sr : std::get<assets::RealmScenarioCatalog>(catRes).regions) {
      if (sr.waterLevel && *sr.waterLevel > 0)
        waterById[sr.id] = unsigned(*sr.waterLevel);
    }
  }
  std::vector<MultiplayerRegionInfo> out;
  for (const auto &rec : std::get<std::vector<assets::RegionRecipe>>(recipesRes)) {
    MultiplayerRegionInfo info;
    info.id = rec.id;
    info.name = rec.name;
    info.path = rec.path;
    for (char &ch : info.path)
      if (ch == '\\')
        ch = '/';
    info.columns = rec.columns;
    info.rows = rec.rows;
    if (const auto it = waterById.find(rec.id); it != waterById.end())
      info.waterLevel = it->second;
    out.push_back(std::move(info));
  }
  return out;
}

namespace {

struct NormalizedRealmBattleSpec {
  bool stitchedRegion = false;
  bool hasMultiWizard = false;
  unsigned wizardCount = 2u;
  std::vector<unsigned> roster;
  std::vector<SkirmishUnitSpec> guards;
  std::string label;
};

NormalizedRealmBattleSpec validateAndNormalizeRealmBattleRequest(
    const RealmBattleRequest &request) {
  NormalizedRealmBattleSpec spec;
  spec.stitchedRegion = request.regionId.has_value();
  spec.hasMultiWizard = !request.wizards.empty();
  spec.wizardCount = spec.hasMultiWizard ? unsigned(request.wizards.size()) : 2u;
  if (spec.hasMultiWizard) {
    need(spec.wizardCount >= 2u && spec.wizardCount <= 8u,
         "realm battle multi-wizard count must be 2..8");
    for (const auto &w : request.wizards)
      need(w.team < 8u, "realm battle wizard team out of range");
  }
  need(!request.realm.empty(), "realm battle request requires realm");
  if (!spec.stitchedRegion)
    need(!request.section.empty(), "realm battle request requires section");

  spec.roster = request.summonRoster.empty() ? ordinaryGroundSpecies() : request.summonRoster;
  std::set<unsigned> uniqueRoster;
  for (unsigned sp : spec.roster) {
    need(isSupportedSpecies(sp), "unsupported species in realm battle roster");
    uniqueRoster.insert(sp);
  }
  need(!uniqueRoster.empty() && uniqueRoster.size() <= 23,
       "realm battle summon roster count");
  spec.roster.assign(uniqueRoster.begin(), uniqueRoster.end());

  spec.guards = request.initialGuards;
  if (spec.guards.empty() && !request.quickBattleNoInitialGuards) {
    if (!spec.hasMultiWizard) {
      spec.guards.push_back({spec.roster.front(), 0});
      spec.guards.push_back({spec.roster.back(), 1});
    } else {
      for (unsigned w = 0; w < spec.wizardCount; ++w)
        spec.guards.push_back({spec.roster[w % spec.roster.size()], w});
    }
  }
  const bool hasAnyAiWizard =
      spec.hasMultiWizard
          ? std::any_of(request.wizards.begin(), request.wizards.end(),
                        [](const auto &w) { return !w.human; })
          : true;
  bool hasAiGuard = request.quickBattleNoInitialGuards || !hasAnyAiWizard;
  for (const auto &g : spec.guards) {
    need(uniqueRoster.count(g.type) == 1,
         "realm battle initial guard species must be in summon roster");
    need(g.owner < spec.wizardCount, "realm battle guard owner out of range");
    const bool ownerHuman =
        spec.hasMultiWizard ? request.wizards[g.owner].human
                            : (g.owner == 0 ? request.humanPlayer : false);
    if (!ownerHuman && (spec.hasMultiWizard || g.owner == 1))
      hasAiGuard = true;
  }
  need(hasAiGuard, "realm battle requires at least one AI guard");
  need(request.poolCapacity >= spec.wizardCount + spec.guards.size() + 1 &&
           request.poolCapacity <= 125,
       "realm battle pool capacity out of range");
  need(request.startingMana <= 10000, "realm battle starting mana bound");

  spec.label =
      spec.stitchedRegion
          ? (request.realm + "/REGION" + std::to_string(*request.regionId))
          : (request.realm + "/" + request.section);
  need(spec.label.size() <= 256, "realm battle label too long");
  return spec;
}

std::string resolvePlayerWizardAnimPath(const std::filesystem::path &install,
                                        const game::Bytes &wzdBytes,
                                        const RealmBattleRequest &request,
                                        const NormalizedRealmBattleSpec &spec,
                                        const std::string &playerWzdRel) {
  std::string playerAnimRel = "Creatures/Greek Male.ani";
  if (auto decodedPlayerWzd = assets::decodeWizard(wzdBytes);
      std::holds_alternative<assets::WizardDefinition>(decodedPlayerWzd)) {
    auto wizForAnim = std::get<assets::WizardDefinition>(decodedPlayerWzd);
    const bool slot0HumanPlayer =
        spec.hasMultiWizard ? request.wizards[0].human : request.humanPlayer;
    const bool campaignHumanCornelius = spec.stitchedRegion && slot0HumanPlayer;
    if (campaignHumanCornelius) {
      // Exact Chaos.exe 0x00592780: campaign human player slot 0 (Cornelius) always
      // uses CREATURE_0's default Wizard1.ani across all realms, ignoring any rival
      // WizardAnimFile from an overridden .wzd (0x005c78c4[+0xfc] only selects voice).
      playerAnimRel = "Creatures/wizard1.ani";
    } else {
      const std::string base = detail::resolveWizardAnimBaseName(
          wizForAnim, spec.label, std::string_view{playerWzdRel});
      const std::string candidate = "Creatures/" + base + ".ani";
      if (hasCaseInsensitiveFile(install / candidate))
        playerAnimRel = candidate;
    }
  }
  return playerAnimRel;
}

struct RealmBattleFeatureFlags {
  bool hasPlayerLoadout = false;
  bool hasWizardProfiles = false;
  bool hasRulesCfg = false;
  bool hasPlayerMaxHealth = false;
  bool hasQuickBattleRules = false;
  bool hasHermesSpecies = false;
  bool hasTerrainAnimation = false;
  bool hasWizardDisplayNames = false;
  unsigned packedBits = 0u;
};

std::vector<std::string> resolveRequestedWizardDisplayNames(
    const RealmBattleRequest &request, const NormalizedRealmBattleSpec &spec) {
  std::vector<std::string> names(spec.wizardCount);
  bool anyNonEmpty = false;
  for (unsigned w = 0u; w < spec.wizardCount; ++w) {
    if (w < request.wizardDisplayNames.size() &&
        !request.wizardDisplayNames[w].empty()) {
      names[w] = request.wizardDisplayNames[w];
    }
    if (!names[w].empty()) {
      need(names[w].size() <= 128u, "realm battle wizard display name too long");
      anyNonEmpty = true;
    }
  }
  if (!anyNonEmpty)
    names.clear();
  return names;
}

RealmBattleFeatureFlags computeRealmBattleFlags(const std::filesystem::path &install,
                                                const RealmBattleRequest &request,
                                                const NormalizedRealmBattleSpec &spec,
                                                const game::Bytes &objectsCfgBytes,
                                                const game::Bytes &aiCfgBytes,
                                                bool hasTerrainAnimation,
                                                bool hasWizardDisplayNames) {
  RealmBattleFeatureFlags f;
  f.hasPlayerLoadout =
      request.playerTalismanAssignments.has_value() || request.playerControlLimit > 0;
  f.hasWizardProfiles = !spec.hasMultiWizard &&
                        (!request.playerWizardPath.empty() ||
                         !request.enemyWizardPath.empty() ||
                         request.useAuthenticEnemySpellbook ||
                         request.useAuthenticPlayerSpellbook);
  f.hasRulesCfg =
      request.difficulty != 1u || !objectsCfgBytes.empty() || !aiCfgBytes.empty();
  f.hasPlayerMaxHealth = request.playerMaxHealth > 0u;
  f.hasQuickBattleRules = request.quickBattlePlacesOfPower.has_value() ||
                          request.quickBattleManaSprites.has_value() ||
                          request.quickBattleArtefacts.has_value() ||
                          request.quickBattleHealth.has_value() ||
                          request.quickBattleControlLimit.has_value() ||
                          request.quickBattleLives.has_value() ||
                          request.quickBattleGameTime.has_value() ||
                          request.quickBattleMagicItems.has_value() ||
                          request.quickBattleHandicaps.has_value() ||
                          request.quickBattleNoInitialGuards;
  f.hasHermesSpecies = hasCaseInsensitiveFile(install / "Creatures/Hermes.ani");
  f.hasTerrainAnimation = hasTerrainAnimation;
  f.hasWizardDisplayNames = hasWizardDisplayNames;

  const bool slot0Human = spec.hasMultiWizard ? request.wizards[0].human : request.humanPlayer;
  unsigned flags = 0u;
  if (slot0Human) flags |= 1u;
  if (request.powerPointsOnly) flags |= 2u;
  if (request.sealBorder) flags |= 4u;
  if (request.enableFullSpellbook) flags |= 8u;
  if (request.enableStrategicAI) flags |= 16u;
  if (f.hasPlayerLoadout) flags |= 32u;
  if (spec.stitchedRegion) flags |= 64u;
  if (f.hasWizardProfiles) flags |= 128u;
  if (spec.hasMultiWizard) flags |= 256u;
  if (f.hasRulesCfg) flags |= 512u;
  if (f.hasPlayerMaxHealth) flags |= 1024u;
  if (f.hasQuickBattleRules) flags |= 2048u;
  if (f.hasHermesSpecies) flags |= 4096u;
  if (request.sp1Balance) flags |= 8192u;
  if (f.hasTerrainAnimation) flags |= 16384u;
  if (f.hasWizardDisplayNames) flags |= 32768u;
  if (request.strictPe32V1000Data) flags |= 65536u;
  if (request.enableStrategicAI && request.enablePe32DualOwnerBrain) flags |= 131072u;
  f.packedBits = flags;
  return f;
}

void appendSpellbookAndLoadoutSections(const std::filesystem::path &install,
                                       const RealmBattleRequest &request,
                                       const RealmBattleFeatureFlags &feat,
                                       game::Bytes &out) {
  if (request.enableFullSpellbook || request.enableStrategicAI) {
    putBlob(out, readCaseInsensitive(install / "CFG/Encrypted/chaos.cfg"));
    putBlob(out, readCaseInsensitive(install / "CFG/Encrypted/mitems.cfg"));
    putWord(out, request.defaultCastWindup);
    for (unsigned a = 0; a < 3; ++a)
      putWord(out, request.talismans[a]);
    putWord(out, unsigned(request.extraSpells.size()));
    for (unsigned sp : request.extraSpells)
      putWord(out, sp);
    putWord(out, unsigned(request.grantIngredients.size()));
    for (unsigned item : request.grantIngredients)
      putWord(out, item);
  }
  if (feat.hasPlayerLoadout) {
    putWord(out, request.playerControlLimit);
    putWord(out, request.playerTalismanAssignments.has_value() ? 1u : 0u);
    if (request.playerTalismanAssignments) {
      for (int ing : *request.playerTalismanAssignments) {
        need(ing >= -1 && ing < 21, "realm battle talisman assignment out of range");
        putWord(out, unsigned(ing + 1));
      }
    }
  }
}

void appendStitchedAndWizardSections(const RealmBattleRequest &request,
                                     const NormalizedRealmBattleSpec &spec,
                                     const RealmBattleFeatureFlags &feat,
                                     const std::optional<LoadedRegionBundle> &stitchedBundle,
                                     const game::Bytes &enemyWzdBytes,
                                     const std::vector<game::Bytes> &multiWzdBlobs,
                                     game::Bytes &out) {
  if (spec.stitchedRegion) {
    putWord(out, *request.regionId);
    putWord(out, request.regionSeed);
    putWord(out, stitchedBundle->waterLevel);
    putBlob(out, stitchedBundle->realmCfgBytes);
    putWord(out, unsigned(stitchedBundle->sectionMapBytes.size()));
    for (const auto &[secId, secMap] : stitchedBundle->sectionMapBytes) {
      putWord(out, secId);
      putBlob(out, secMap);
      const auto mit = stitchedBundle->sectionMpsBytes.find(secId);
      putBlob(out, mit != stitchedBundle->sectionMpsBytes.end() ? mit->second : game::Bytes{});
    }
  }
  if (feat.hasWizardProfiles) {
    const unsigned profileFlags =
        (request.useAuthenticEnemySpellbook ? 1u : 0u) |
        (request.useAuthenticPlayerSpellbook ? 2u : 0u);
    putWord(out, profileFlags);
    putBlob(out, enemyWzdBytes);
  }
  if (spec.hasMultiWizard) {
    putWord(out, spec.wizardCount);
    for (unsigned w = 0; w < spec.wizardCount; ++w) {
      const auto &wSpec = request.wizards[w];
      putWord(out, wSpec.team);
      unsigned wFlags = 0;
      if (wSpec.human)
        wFlags |= 1u;
      if (wSpec.useAuthenticSpellbook)
        wFlags |= 2u;
      putWord(out, wFlags);
      putBlob(out, multiWzdBlobs[w]);
    }
  }
}

void appendRulesAndHermesSections(const std::filesystem::path &install,
                                  const RealmBattleRequest &request,
                                  const RealmBattleFeatureFlags &feat,
                                  const game::Bytes &objectsCfgBytes,
                                  const game::Bytes &aiCfgBytes,
                                  const game::Bytes &terrainAniBytes,
                                  const std::vector<std::string> &wizardDisplayNames,
                                  game::Bytes &out) {
  if (feat.hasRulesCfg) {
    putWord(out, std::min(request.difficulty, 3u));
    putBlob(out, objectsCfgBytes);
    putBlob(out, aiCfgBytes);
  }
  if (feat.hasPlayerMaxHealth) {
    need(request.playerMaxHealth <= 100000u, "realm battle player max health bound");
    putWord(out, request.playerMaxHealth);
  }
  if (feat.hasQuickBattleRules) {
    unsigned qbMask = 0u;
    if (request.quickBattlePlacesOfPower) qbMask |= 1u;
    if (request.quickBattleManaSprites) qbMask |= 2u;
    if (request.quickBattleArtefacts) qbMask |= 4u;
    if (request.quickBattleHealth) qbMask |= 8u;
    if (request.quickBattleControlLimit) qbMask |= 16u;
    if (request.quickBattleLives) qbMask |= 32u;
    if (request.quickBattleHandicaps) qbMask |= 64u;
    if (request.quickBattleNoInitialGuards) qbMask |= 128u;
    if (request.quickBattleGameTime) qbMask |= 256u;
    if (request.quickBattleMagicItems) qbMask |= 512u;
    putWord(out, qbMask);
    if (request.quickBattlePlacesOfPower)
      putWord(out, std::min(*request.quickBattlePlacesOfPower, 15u));
    if (request.quickBattleManaSprites)
      putWord(out, std::min(*request.quickBattleManaSprites, 50u));
    if (request.quickBattleArtefacts)
      putWord(out, std::min(*request.quickBattleArtefacts, 50u));
    if (request.quickBattleHealth)
      putWord(out, std::clamp(*request.quickBattleHealth, 1u, 100000u));
    if (request.quickBattleControlLimit)
      putWord(out, std::min(*request.quickBattleControlLimit, 40u));
    if (request.quickBattleLives)
      putWord(out, std::clamp(*request.quickBattleLives, 1u, 20u));
    if (request.quickBattleHandicaps) {
      for (unsigned h : *request.quickBattleHandicaps)
        putWord(out, std::min(h, 50u));
    }
    if (request.quickBattleGameTime)
      putWord(out, std::min(*request.quickBattleGameTime, 240u));
    if (request.quickBattleMagicItems)
      putWord(out, std::min(*request.quickBattleMagicItems, 21u));
  }
  if (feat.hasHermesSpecies) {
    putBlob(out, readCaseInsensitive(install / "Creatures/Hermes.ani"));
  }
  if (feat.hasTerrainAnimation) {
    putBlob(out, terrainAniBytes);
  }
  if (feat.hasWizardDisplayNames) {
    putWord(out, unsigned(wizardDisplayNames.size()));
    for (const auto &name : wizardDisplayNames) {
      putWord(out, unsigned(name.size()));
      out.insert(out.end(), name.begin(), name.end());
    }
  }
}

} // namespace

game::Bytes loadRealmBattleInputs(const std::filesystem::path &install,
                                  const RealmBattleRequest &request) {
  const auto spec = validateAndNormalizeRealmBattleRequest(request);

  const auto cfgBytes = readCaseInsensitive(install / "CFG/Encrypted/creature.cfg");
  const auto hthBytes = readCaseInsensitive(install / "CFG/Encrypted/HTH.cfg");
  const auto spellsBytes = readCaseInsensitive(install / "CFG/Encrypted/spells.cfg");
  const auto effectAniCfgBytes =
      readCaseInsensitive(install / "CFG/Encrypted/effectani.cfg");
  const game::Bytes objectsCfgBytes =
      hasCaseInsensitiveFile(install / "CFG/Encrypted/objects.cfg")
          ? readCaseInsensitive(install / "CFG/Encrypted/objects.cfg")
          : game::Bytes{};
  const game::Bytes aiCfgBytes =
      hasCaseInsensitiveFile(install / "CFG/Encrypted/ai.cfg")
          ? readCaseInsensitive(install / "CFG/Encrypted/ai.cfg")
          : game::Bytes{};

  game::Bytes mapBytes;
  game::Bytes ttdBytes;
  game::Bytes mpsBytes;
  game::Bytes terrainAniBytes;
  std::optional<LoadedRegionBundle> stitchedBundle;
  if (spec.stitchedRegion) {
    stitchedBundle = loadInstalledRegionBundle(install, request.realm,
                                               *request.regionId, false);
    ttdBytes = stitchedBundle->ttdBytes;
    terrainAniBytes = stitchedBundle->terrainAniBytes;
  } else {
    const auto realmDir = install / "Realms" / request.realm;
    mapBytes = readCaseInsensitive(realmDir / (request.section + ".map"));
    ttdBytes = readCaseInsensitive(realmDir / "Terrain.ttd");
    mpsBytes = readCaseInsensitive(realmDir / (request.section + ".mps"));
    if (hasCaseInsensitiveFile(realmDir / "terrain.ani"))
      terrainAniBytes = readCaseInsensitive(realmDir / "terrain.ani");
  }
  const auto wizardDisplayNames = resolveRequestedWizardDisplayNames(request, spec);
  const auto feat = computeRealmBattleFlags(install, request, spec, objectsCfgBytes, aiCfgBytes,
                                            !terrainAniBytes.empty(), !wizardDisplayNames.empty());

  const std::string playerWzdRel =
      spec.hasMultiWizard
          ? (request.wizards[0].wizardPath.empty() ? "Wizards/Greek41.wzd"
                                                   : request.wizards[0].wizardPath)
          : (request.playerWizardPath.empty() ? "Wizards/Greek41.wzd"
                                              : request.playerWizardPath);
  const std::string enemyWzdRel =
      request.enemyWizardPath.empty() ? "Wizards/Greek41.wzd" : request.enemyWizardPath;
  const auto wzdBytes = readCaseInsensitive(install / playerWzdRel);
  const auto enemyWzdBytes =
      feat.hasWizardProfiles ? readCaseInsensitive(install / enemyWzdRel) : game::Bytes{};
  std::vector<game::Bytes> multiWzdBlobs;
  if (spec.hasMultiWizard) {
    multiWzdBlobs.reserve(spec.wizardCount);
    multiWzdBlobs.push_back(wzdBytes);
    for (unsigned w = 1; w < spec.wizardCount; ++w) {
      const std::string rel = request.wizards[w].wizardPath.empty()
                                  ? "Wizards/Greek41.wzd"
                                  : request.wizards[w].wizardPath;
      multiWzdBlobs.push_back(readCaseInsensitive(install / rel));
    }
  }
  const std::string playerAnimRel =
      resolvePlayerWizardAnimPath(install, wzdBytes, request, spec, playerWzdRel);
  const auto wizardAniBytes = readCaseInsensitive(install / playerAnimRel);
  const auto brainDatBytes = readCaseInsensitive(install / "AI/Brain.dat");

  const auto recipes =
      assets::readEffectAnimationRecipes(unpackConfig(effectAniCfgBytes));
  need(recipes.fileCount >= 1 && recipes.fileCount <= 64,
       "realm battle effect animation count");

  game::Bytes out{'M', 'N', 'M', 'B', 'A', 'T', '0', '1'};
  putWord(out, feat.packedBits);
  putWord(out, request.poolCapacity);
  putWord(out, request.startingMana);
  putWord(out, unsigned(spec.label.size()));
  out.insert(out.end(), spec.label.begin(), spec.label.end());
  putWord(out, unsigned(spec.roster.size()));
  for (unsigned sp : spec.roster)
    putWord(out, sp);
  putWord(out, unsigned(spec.guards.size()));
  for (const auto &g : spec.guards) {
    putWord(out, g.type);
    putWord(out, g.owner);
  }
  putBlob(out, cfgBytes);
  putBlob(out, hthBytes);
  putBlob(out, spellsBytes);
  putBlob(out, effectAniCfgBytes);
  putBlob(out, wzdBytes);
  putBlob(out, wizardAniBytes);
  putBlob(out, brainDatBytes);
  putBlob(out, mapBytes);
  putBlob(out, ttdBytes);
  putBlob(out, mpsBytes);
  putWord(out, recipes.fileCount);
  for (unsigned i = 0; i < recipes.fileCount; ++i) {
    putBlob(out, readCaseInsensitive(install /
                                     ("Sprites/EFFECTS" + std::to_string(i) + ".ani")));
  }
  for (unsigned sp : spec.roster) {
    const auto meta = speciesMetadata(sp);
    need(meta.has_value(), "realm battle missing species metadata");
    putWord(out, sp);
    putBlob(out, readCaseInsensitive(install / meta->animationPath));
  }
  appendSpellbookAndLoadoutSections(install, request, feat, out);
  appendStitchedAndWizardSections(request, spec, feat, stitchedBundle,
                                  enemyWzdBytes, multiWzdBlobs, out);
  appendRulesAndHermesSections(install, request, feat, objectsCfgBytes, aiCfgBytes,
                               terrainAniBytes, wizardDisplayNames, out);
  return out;
}

Profile decodeRealmBattleInputs(game::Bytes bytes) {
  Profile p;
  auto decoded = detail::unpackRealmBattleBlobs(bytes, p);
  detail::populateWizardStatsAndTypes(decoded, p);
  detail::buildMpsSummaryAndProjectMap(decoded, p);
  detail::populateWizardsAndSpellbooks(decoded, p);
  detail::placeActorsAndFinalizeBattle(decoded, p);
  if (decoded.enableStrategicAI && decoded.enablePe32DualOwnerBrain)
    enablePe32DualOwnerBrain(p);
  return p;
}

game::State newRealmBattle(const std::filesystem::path &install,
                           const RealmBattleRequest &request,
                           std::uint32_t seed) {
  auto profile = decodeInputs(loadRealmBattleInputs(install, request));
  return createLive(profile, seed).exportState();
}

} // namespace mnm::encounter
