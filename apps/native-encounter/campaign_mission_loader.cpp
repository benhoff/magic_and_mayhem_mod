#include "campaign_mission_internal.hpp"
#include "combat_internal.hpp"
#include "pe32_dual_owner_brain.hpp"
#include "encounter_projectiles.hpp"
#include "region_stitch.hpp"
#include "species.hpp"
#include "spell_catalog.hpp"
#include "../../game/simulation/pe32_ballistic_solver.hpp"
#include "../../game/simulation/pe32_blast_wave.hpp"
#include "../../game/simulation/pe32_kinematics_pushback.hpp"
#include "../../game/simulation/pe32_spell_hazards.hpp"
#include "../../game/simulation/pe32_spell_mechanics.hpp"
#include "../../game/simulation/pe32_spell_parity.hpp"
#include "../../assets/animation.hpp"
#include "../../assets/evt.hpp"
#include "../../assets/region_recipe.hpp"
#include "../../assets/ui_config_catalog.hpp"
#include "../../reconstruction/motion/creature_profile.hpp"
#include "../../reconstruction/pathfinding/route_search.hpp"
#include "../command-session/native_geometry.hpp"
#include "../command-session/native_owner_visibility.hpp"
#include "../command-session/native_regional.hpp"
#include "../command-session/native_regional_graph.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <stdexcept>

namespace mnm::encounter {
using namespace mission_detail;
namespace {

game::Bytes readFileCaseInsensitive(const std::filesystem::path &requested) {
  auto path = requested;
  if (!std::filesystem::exists(path)) {
    const auto parent = path.parent_path();
    need(std::filesystem::exists(parent), "campaign mission asset directory missing");
    const std::string target = asciiLower(path.filename().string());
    unsigned matches = 0;
    for (const auto &entry : std::filesystem::directory_iterator(parent)) {
      if (asciiLower(entry.path().filename().string()) == target) {
        path = entry.path();
        ++matches;
      }
    }
    need(matches == 1, "campaign mission asset not found");
  }
  const auto len = std::filesystem::file_size(path);
  need(len <= 16u * 1024u * 1024u, "campaign mission asset exceeds limit");
  std::ifstream in(path, std::ios::binary);
  need(bool(in), "failed to open campaign mission asset");
  game::Bytes bytes(len);
  in.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(len));
  need(bool(in), "failed to read campaign mission asset");
  return bytes;
}

std::string normalizePathSlashes(std::string path) {
  for (char &c : path) {
    if (c == '\\')
      c = '/';
  }
  return path;
}

struct DecodedMissionRegionInputs {
  assets::RealmScenarioRegion region;
  assets::RegionRecipe recipe;
  assets::ScenarioScript script;
  std::string scriptRel;
  std::uint32_t wantedRegionId = 0u;
};

DecodedMissionRegionInputs decodeMissionRegionInputs(
    const std::filesystem::path &realmDir,
    const InstalledMissionLoadOptions &options) {
  const auto realmBytes = readFileCaseInsensitive(realmDir / (options.realm + ".cfg"));
  const auto catalogRes =
      assets::decodeRealmScenarioCatalog(realmBytes, {}, options.strictPe32V1000Data);
  need(std::holds_alternative<assets::RealmScenarioCatalog>(catalogRes),
       "failed to decode realm scenario catalog");
  const auto &catalog = std::get<assets::RealmScenarioCatalog>(catalogRes);

  need(options.regionId >= 0, "requested campaign region ID must be non-negative");
  const auto wantedRegionId = static_cast<std::uint32_t>(options.regionId);
  const assets::RealmScenarioRegion *region = nullptr;
  for (const auto &r : catalog.regions) {
    if (r.id == wantedRegionId) {
      region = &r;
      break;
    }
  }
  need(region != nullptr, "requested campaign region ID not found in realm catalog");

  const auto recipesRes =
      assets::decodeRegionRecipes(realmBytes, {}, options.strictPe32V1000Data);
  need(std::holds_alternative<std::vector<assets::RegionRecipe>>(recipesRes),
       "failed to decode realm region recipes");
  const auto &recipes = std::get<std::vector<assets::RegionRecipe>>(recipesRes);
  const assets::RegionRecipe *recipe = nullptr;
  for (const auto &rec : recipes) {
    if (rec.id == wantedRegionId) {
      recipe = &rec;
      break;
    }
  }
  need(recipe != nullptr, "requested campaign region ID not found in region recipes");

  // Resolve script file Realms/<Realm>/<Realm>Script<regionId>.CFG (case-insensitive),
  // or decode caller-provided raw EVT scriptOverrideText verbatim.
  const std::string scriptRel = options.realm + "Script" + std::to_string(options.regionId) + ".CFG";
  std::vector<std::uint8_t> scriptBytes;
  if (options.scriptOverrideText) {
    scriptBytes.reserve(options.scriptOverrideText->size());
    for (char ch : *options.scriptOverrideText)
      scriptBytes.push_back(static_cast<std::uint8_t>(static_cast<unsigned char>(ch)));
  } else {
    scriptBytes = readFileCaseInsensitive(realmDir / scriptRel);
  }
  const auto scriptRes =
      assets::decodeScenarioScript(scriptBytes, {}, options.strictPe32V1000Data);
  need(std::holds_alternative<assets::ScenarioScript>(scriptRes),
       "failed to decode campaign scenario script");

  return {*region, *recipe, std::get<assets::ScenarioScript>(scriptRes), scriptRel, wantedRegionId};
}

RealmBattleRequest buildCampaignBattleRequest(const std::filesystem::path &installRoot,
                                              const InstalledMissionLoadOptions &options,
                                              std::uint32_t wantedRegionId) {
  // Build full-roster MNMBAT01 profile so any script-deployed species can spawn cleanly.
  RealmBattleRequest req;
  req.summonRoster = allCreatureSpecies();
  req.initialGuards = {}; // Campaign script deploys guards dynamically!
  req.poolCapacity = std::max(12u, std::min(125u, options.poolCapacity));
  req.startingMana = options.startingMana;
  req.difficulty = static_cast<std::uint32_t>(std::clamp(options.difficulty, 0, 3));
  req.humanPlayer = true;
  req.powerPointsOnly = true; // Authentic Chaos.exe: mana regenerates only via Places of Power, Mana Sprites & refunds.
  req.enableFullSpellbook = true;
  // Enable PE32 brain0 ownerSources (with admission gates for wizardless armies
  // and Guard=True) + WZD-weighted strategic task families (OccupyPoP / Guard /
  // Retreat / Scout) competing with Kind-6 Hostile Attack in campaign missions.
  req.enableStrategicAI = true;
  if (options.loadCampaignWizardProfiles) {
    auto wizRoster = resolveCampaignWizardRoster(installRoot, options.realm, wantedRegionId);
    if (options.playerWizardPathOverride && !options.playerWizardPathOverride->empty())
      wizRoster.playerWizardPath = *options.playerWizardPathOverride;
    if (wizRoster.npcWizardPaths.size() >= 2u) {
      req.wizards.push_back({wizRoster.playerWizardPath, 0u, true, true});
      for (std::size_t i = 0; i < wizRoster.npcWizardPaths.size() && req.wizards.size() < 8u; ++i) {
        req.wizards.push_back(
            {wizRoster.npcWizardPaths[i], static_cast<unsigned>(i + 1u), false, true});
      }
      // Single minimal AI guard keeps the owner planner valid while preserving
      // maximum dynamic creature/summon pool headroom for campaign scripts.
      req.initialGuards = {{10u, 1u}};
      req.poolCapacity = std::max(
          req.poolCapacity,
          std::min(125u, static_cast<unsigned>(req.wizards.size()) + 12u));
    } else {
      req.playerWizardPath = wizRoster.playerWizardPath;
      req.enemyWizardPath = wizRoster.npcWizardPaths.front();
      req.useAuthenticEnemySpellbook = true;
      req.useAuthenticPlayerSpellbook = true;
    }
  }
  req.defaultCastWindup = options.defaultCastWindup;
  if (options.talismans)
    req.talismans = *options.talismans;
  req.grantIngredients = options.grantIngredients;
  req.extraSpells = options.extraSpells;
  req.playerTalismanAssignments = options.playerTalismanAssignments;
  req.playerControlLimit = options.playerControlLimit;
  req.playerMaxHealth = options.playerMaxHealth;
  req.sp1Balance = options.sp1Balance;
  req.strictPe32V1000Data = options.strictPe32V1000Data;
  req.enablePe32DualOwnerBrain = options.enablePe32DualOwnerBrain;
  return req;
}

struct LoadedMissionTerrain {
  Profile profile;
  game::ScenarioAreaIndex areas;
  std::string terrainSpriteDir;
  int scriptW = 0;
  int scriptH = 0;
};

LoadedMissionTerrain loadStitchedMissionTerrain(const std::filesystem::path &installRoot,
                                                const InstalledMissionLoadOptions &options,
                                                std::uint32_t wantedRegionId,
                                                const assets::RegionRecipe &recipe,
                                                RealmBattleRequest &req) {
  LoadedMissionTerrain out;
  req.realm = options.realm;
  req.regionId = wantedRegionId;
  req.regionSeed = options.regionSeed;
  const auto battleBytes = loadRealmBattleInputs(installRoot, req);
  out.profile = decodeInputs(battleBytes);
  need(out.profile.regionPlan.has_value(), "stitched campaign mission missing region plan");

  // Index all placed section .evt/.nod files using exact solved (column, row, rotation).
  const auto bundle = loadInstalledRegionBundle(installRoot, options.realm, wantedRegionId, true);
  out.terrainSpriteDir = bundle.spriteDirRel;
  const auto sectionAssets = decodeRegionSectionAssets(
      bundle.sectionMapBytes, bundle.sectionMpsBytes, bundle.sectionEvtBytes,
      bundle.sectionNodBytes);
  out.areas = buildStitchedEvtAreas(*out.profile.regionPlan, recipe, sectionAssets);
  (void)applyStitchedNodNavigationGraph(out.profile, *out.profile.regionPlan, recipe, sectionAssets);
  out.scriptW = out.profile.initial.world.dimensions.x;
  out.scriptH = out.profile.initial.world.dimensions.y;
  return out;
}

LoadedMissionTerrain loadLegacySectionMissionTerrain(const std::filesystem::path &installRoot,
                                                     const std::filesystem::path &realmDir,
                                                     const InstalledMissionLoadOptions &options,
                                                     const assets::RegionRecipe &recipe,
                                                     RealmBattleRequest &req) {
  // Legacy single-section fallback with proportional EVT coordinate projection.
  LoadedMissionTerrain out;
  std::string sectionDirName = "Forest";
  std::string sectionPrefix = recipe.prefix.empty() ? "CFsec" : recipe.prefix;
  const std::string mapPathNorm = normalizePathSlashes(recipe.path);
  if (!mapPathNorm.empty()) {
    const auto slash = mapPathNorm.rfind('/');
    sectionDirName = slash == std::string::npos ? mapPathNorm : mapPathNorm.substr(slash + 1);
  }
  out.terrainSpriteDir = normalizePathSlashes(
      recipe.spritePath.empty() ? ("Realms/" + options.realm + "/" + sectionDirName)
                                : recipe.spritePath);
  std::string battleSection = sectionPrefix + "01";
  const std::filesystem::path sectionDir = realmDir / sectionDirName;
  if (!std::filesystem::exists(sectionDir / (battleSection + ".map"))) {
    battleSection = sectionPrefix + "00";
  }

  int maxCol = std::max(0, static_cast<int>(recipe.columns) - 1);
  int maxRow = std::max(0, static_cast<int>(recipe.rows) - 1);
  for (const auto &spec : recipe.specific) {
    if (spec.column < 0 || spec.row < 0)
      continue;
    maxCol = std::max(maxCol, spec.column);
    maxRow = std::max(maxRow, spec.row);
    const std::string secStr =
        (spec.section < 10 ? "0" : "") + std::to_string(spec.section);
    const std::filesystem::path evtPath = sectionDir / (sectionPrefix + secStr + ".evt");
    if (std::filesystem::exists(evtPath)) {
      const auto evtBytes = readFileCaseInsensitive(evtPath);
      const auto evtRes = assets::decodeEvt(evtBytes);
      if (std::holds_alternative<assets::EvtAsset>(evtRes)) {
        out.areas.addEvtAsset(std::get<assets::EvtAsset>(evtRes),
                              {spec.column * 20, spec.row * 20, 0},
                              spec.rotation < 0 ? 0 : spec.rotation, 20, 20);
      }
    }
  }

  req.realm = options.realm + "/" + sectionDirName;
  req.section = battleSection;
  const auto battleBytes = loadRealmBattleInputs(installRoot, req);
  out.profile = decodeInputs(battleBytes);
  out.scriptW = (maxCol + 1) * 20;
  out.scriptH = (maxRow + 1) * 20;
  return out;
}

void syncPlayerWizardAnimFile(Profile &profile) {
  // Ensure the player wizard's visual ANI name matches the ANI actually decoded
  // into profile.native.animation[0] (e.g. Greek Wizard3.ani / Medieval Wizard5.ani)
  // so SceneSession continuations never mismatch against Wizard1.ani.
  if (profile.native.animation.empty())
    return;
  const auto &rawSprite = profile.native.animation[0].spriteName;
  std::string sprName;
  for (char ch : rawSprite) {
    if (ch == '\0')
      break;
    sprName.push_back(ch);
  }
  const std::string sprLow = asciiLower(trim(sprName));
  std::string simAnimBase;
  if (sprLow == "wizard3.spr")
    simAnimBase = "Wizard3";
  else if (sprLow == "wizard5.spr")
    simAnimBase = "Wizard5";
  if (!simAnimBase.empty() && eqIgnoreCase(profile.wizardAnimFiles[0], "Wizard1")) {
    profile.wizardAnimFiles[0] = simAnimBase;
    if (!profile.allWizardAnimFiles.empty() &&
        eqIgnoreCase(profile.allWizardAnimFiles[0], "Wizard1")) {
      profile.allWizardAnimFiles[0] = simAnimBase;
    }
  }
}

void loadOptionalMissionDoorCatalog(const std::filesystem::path &installRoot,
                                    const std::string &terrainSpriteDir,
                                    CampaignMissionConfig &missionConfig) {
  // Exact Chaos.exe 0x004ee62f -> 0x00487570: doors.cfg is loaded from the
  // region's terrain directory (e.g. Realms/Celtic/Village/doors.cfg), where
  // key-locked doors specify ObjectNum = 51/52 (whereas CFG/doors.cfg lists
  // ObjectNum = NONE for all doors). Fall back to CFG/doors.cfg only when no
  // terrain-local doors.cfg exists.
  const auto tryLoad = [&](const std::filesystem::path &doorsCfgPath) -> bool {
    try {
      const auto doorBytes = readFileCaseInsensitive(doorsCfgPath);
      const auto doorRes = assets::decodeDoorConfigCatalog(doorBytes);
      if (std::holds_alternative<assets::DoorConfigCatalog>(doorRes)) {
        missionConfig.doorCatalog =
            game::buildDoorCatalog(std::get<assets::DoorConfigCatalog>(doorRes));
        return true;
      }
    } catch (...) {
      // Missing or unreadable candidate; try fallback.
    }
    return false;
  };
  if (!terrainSpriteDir.empty() &&
      tryLoad(installRoot / terrainSpriteDir / "doors.cfg")) {
    return;
  }
  (void)tryLoad(installRoot / "CFG" / "doors.cfg");
}

void resolveMissionPlayerAndRivalArmies(const assets::RealmScenarioRegion &region,
                                        const Profile &profile,
                                        CampaignMissionConfig &missionConfig) {
  if (region.armies.empty())
    return;
  // Prefer "Cornelius", then first non-NULL controlCode==0 army, else Army_0.
  const assets::RealmArmy *playerArmy = nullptr;
  for (const auto &a : region.armies) {
    if (eqIgnoreCase(a.name, "Cornelius")) {
      playerArmy = &a;
      break;
    }
  }
  if (!playerArmy) {
    for (const auto &a : region.armies) {
      if (a.controlCode == 0 && !eqIgnoreCase(a.name, "NULL")) {
        playerArmy = &a;
        break;
      }
    }
  }
  if (!playerArmy)
    playerArmy = &region.armies[0];
  missionConfig.playerName = playerArmy->name;
  missionConfig.playerArmy = playerArmy->name;

  // Pick slot 1 rival army: prefer the decoded slot-1 WZD name when present in
  // region.armies, else the first non-player/non-Wandering/non-NULL army.
  std::string chosenRival;
  if (profile.allWizardNames.size() > 1u) {
    const auto &w1Name = profile.allWizardNames[1];
    for (const auto &a : region.armies) {
      if (eqIgnoreCase(a.name, w1Name)) {
        chosenRival = a.name;
        break;
      }
    }
  }
  if (chosenRival.empty()) {
    for (const auto &a : region.armies) {
      if (!eqIgnoreCase(a.name, playerArmy->name) &&
          !eqIgnoreCase(a.name, "Wandering") &&
          !eqIgnoreCase(a.name, "NULL")) {
        chosenRival = a.name;
        break;
      }
    }
  }
  if (!chosenRival.empty()) {
    missionConfig.rivalName = chosenRival;
    missionConfig.rivalArmy = chosenRival;
  }
}

} // namespace

CampaignMissionSession LoadedCampaignMission::start(unsigned seed) const {
  game::ScenarioRunner runner(script, areas, diplomacy, runnerConfig);
  auto session = CampaignMissionSession::create(profile, seed, std::move(runner), missionConfig);
  (void)session.registerScriptDoors(script, areas);
  return session;
}

CampaignMissionSession LoadedCampaignMission::resume(const game::Bytes &checkpointBytes) const {
  game::ScenarioRunner runner(script, areas, diplomacy, runnerConfig);
  auto cp = decodeMissionCheckpoint(checkpointBytes);
  cp.config.doorCatalog = missionConfig.doorCatalog;
  return CampaignMissionSession::fromCheckpoint(profile, std::move(runner), cp);
}

void populateWizardAnimMotionBanks(
    const std::filesystem::path &installRoot,
    Profile &profile) {
  syncPlayerWizardAnimFile(profile);
  auto normalizeAnimKey = [](std::string name) {
    name = trim(name);
    const auto slash = name.find_last_of("/\\");
    if (slash != std::string::npos)
      name = name.substr(slash + 1u);
    std::string low = asciiLower(name);
    if (low.size() > 4u && low.substr(low.size() - 4u) == ".ani")
      low.resize(low.size() - 4u);
    return low;
  };
  std::set<std::string> candidateAnis = {
      "wizard1", "wizard2", "wizard3", "wizard4", "wizard5", "wizard6",
      "percival", "celticwizard", "greek male", "greek female",
      "ariadne", "lucan", "medwizard01", "med02", "overlord"};
  for (const auto &a : profile.allWizardAnimFiles) {
    const auto k = normalizeAnimKey(a);
    if (!k.empty())
      candidateAnis.insert(k);
  }
  if (profile.native.stampedAnimationCount == 0u) {
    profile.native.stampedAnimationCount = profile.native.animation.size();
  }
  std::map<std::string, std::string> diskStems;
  std::error_code ec;
  const auto creaturesDir = installRoot / "Creatures";
  if (std::filesystem::is_directory(creaturesDir, ec)) {
    for (const auto &de : std::filesystem::directory_iterator(creaturesDir, ec)) {
      if (!de.is_regular_file(ec))
        continue;
      if (asciiLower(de.path().extension().string()) == ".ani") {
        const auto stem = de.path().stem().string();
        diskStems[asciiLower(stem)] = stem;
      }
    }
  }
  for (const auto &key : candidateAnis) {
    if (profile.wizardAnimMotionSamples.count(key) != 0u)
      continue;
    try {
      const auto bytes = readFileCaseInsensitive(creaturesDir / (key + ".ani"));
      const auto decoded = assets::decodeAnimation(bytes);
      if (const auto *ani = std::get_if<assets::Animation>(&decoded)) {
        Profile::WizardAnimMotionEntry entry;
        entry.type_d8 = reconstruction::groundMovementSamples(*ani);
        entry.animationAsset = static_cast<unsigned>(profile.native.animation.size());
        const auto stemIt = diskStems.find(key);
        entry.animBase = (stemIt != diskStems.end()) ? stemIt->second : key;
        profile.native.animation.push_back(*ani);
        profile.wizardAnimMotionSamples[key] = std::move(entry);
      }
    } catch (...) {
      // Optional wizard ANI not present or non-standard; keep default CREATURE_0 bank.
    }
  }
}

LoadedCampaignMission loadInstalledCampaignMission(const std::filesystem::path &installRoot,
                                                   const InstalledMissionLoadOptions &options) {
  const std::filesystem::path realmDir = installRoot / "Realms" / options.realm;
  auto inputs = decodeMissionRegionInputs(realmDir, options);
  auto req = buildCampaignBattleRequest(installRoot, options, inputs.wantedRegionId);
  auto terrain = options.stitchFullRegion
                     ? loadStitchedMissionTerrain(installRoot, options, inputs.wantedRegionId,
                                                  inputs.recipe, req)
                     : loadLegacySectionMissionTerrain(installRoot, realmDir, options,
                                                       inputs.recipe, req);
  syncPlayerWizardAnimFile(terrain.profile);

  LoadedCampaignMission loaded;
  loaded.profile = std::move(terrain.profile);
  loaded.script = std::move(inputs.script);
  loaded.areas = std::move(terrain.areas);
  loaded.diplomacy = game::ScenarioDiplomacyState::fromRegion(inputs.region);
  loaded.runnerConfig.difficulty = options.difficulty;
  loaded.runnerConfig.autoCompleteDialogue = options.autoCompleteDialogue;
  loaded.runnerConfig.autoDialogueDismissDelayTicks = options.autoDialogueDismissDelayTicks;
  loaded.runnerConfig.deferCommandCompletion = true;
  // Exact Chaos.exe 0x0056b690 (EventManager::IsPointInNamedRegion): stitched full
  // regions use 1:1 3D coordinates and enforce inclusive Z bounds so elevated
  // sky-ring triggers (e.g. GreekScript10 GV62 Earthbind at z=13) never fire on
  // ground units below.
  loaded.runnerConfig.strictAreaZ = options.stitchFullRegion;
  loaded.realm = options.realm;
  loaded.regionId = options.regionId;
  loaded.difficulty = options.difficulty;
  loaded.regionName = inputs.region.name.empty()
                          ? ("Region " + std::to_string(inputs.region.id))
                          : inputs.region.name;
  loaded.scriptPath = std::move(inputs.scriptRel);
  loaded.terrainSpriteDir = std::move(terrain.terrainSpriteDir);
  // Exact Chaos.exe 0x0052dc57..0x0052dc61: per-region [REGIONN] NumFlagLevels & StartLevel.
  const int rawNumLevels = inputs.region.numFlagLevels.value_or(3);
  loaded.numFlagLevels = static_cast<unsigned>(std::clamp(rawNumLevels, 1, 3));
  const int rawStartLevel = inputs.region.startLevel.value_or(2);
  loaded.startDetailLevel = static_cast<unsigned>(
      std::clamp(rawStartLevel, 1, static_cast<int>(loaded.numFlagLevels)));

  loaded.missionConfig.startEnemyWizardDormant = options.startEnemyWizardDormant;
  loaded.missionConfig.pauseSimulationOnDialogue = !options.autoCompleteDialogue;
  loaded.missionConfig.populateMpsWorldObjects = options.stitchFullRegion;
  loaded.missionConfig.completedRegions = options.completedRegions;
  for (const auto &deadName : options.deadCampaignCharacters) {
    const std::string low = asciiLower(trim(deadName));
    if (!low.empty())
      loaded.missionConfig.deadCampaignCharacters.insert(low);
  }
  loaded.missionConfig.initialCampaignFlags = options.initialCampaignFlags;
  loaded.missionConfig.populateMpsWanderingCreatures = options.stitchFullRegion;
  loaded.missionConfig.mpsDeploySeed = options.regionSeed;
  loaded.missionConfig.maxWanderingCreatures =
      inputs.region.maxWanderingCreatures.value_or(60);
  loaded.missionConfig.artefactDeployOffsets = inputs.region.artefactDeployOffsets;
  loaded.missionConfig.creatureDeployOffsets = inputs.region.creatureDeployOffsets;
  for (const auto &a : inputs.region.armies) {
    const std::string key = asciiLower(trim(a.name));
    if (!key.empty()) {
      loaded.missionConfig.pe32ArmyIndices[key] = static_cast<int>(a.index);
      if (key != "null" && a.controlCode >= 0 && a.controlCode < 12) {
        loaded.missionConfig.pe32ArmyMarkerColors[key] =
            static_cast<std::uint32_t>(a.controlCode);
      }
    }
  }
  loadOptionalMissionDoorCatalog(installRoot, loaded.terrainSpriteDir,
                                 loaded.missionConfig);
  resolveMissionPlayerAndRivalArmies(inputs.region, loaded.profile, loaded.missionConfig);
  populateWizardAnimMotionBanks(installRoot, loaded.profile);
  if (options.stitchFullRegion) {
    // Exact 1:1 stitched region coordinates (identity transform).
    loaded.missionConfig.coordTransform = {};
  } else {
    loaded.missionConfig.coordTransform.scriptWidth = terrain.scriptW;
    loaded.missionConfig.coordTransform.scriptHeight = terrain.scriptH;
    loaded.missionConfig.coordTransform.arenaWidth = loaded.profile.initial.world.dimensions.x;
    loaded.missionConfig.coordTransform.arenaHeight = loaded.profile.initial.world.dimensions.y;
  }

  return loaded;
}

namespace {

bool isSavedWizardSpecies(std::uint32_t sp) {
  return sp == 0u || sp == 24u || sp == 25u || sp == 26u;
}

unsigned savedFacingToDir8(std::int32_t deg) {
  const int norm = ((deg % 360) + 360) % 360;
  return static_cast<unsigned>((norm + 22) / 45) & 7u;
}

cs::model::Cell clampSavedTileToArena(const CampaignMissionConfig &config,
                                      cs::model::Extent dims, int tileX,
                                      int tileY, int tileZ) {
  const game::Point scriptPos{
      std::clamp(tileX, 0, std::max(0, dims.x - 1)),
      std::clamp(tileY, 0, std::max(0, dims.y - 1)),
      std::clamp(tileZ, 0, std::max(0, dims.z - 1)),
  };
  return config.coordTransform.toArena(scriptPos, dims.z);
}

void restoreSavedCreatureStatuses(cs::Continuation &c, unsigned chosenSlot,
                                  const assets::SavedWorldCreature &sc) {
  auto &actor = c.world.creatures[chosenSlot];
  // Restore active PE32 status buffs, debuffs, combat timers, and flags decoded
  // from Creature::Save (0x00524df0). Scripted buffs (e.g. Greek R12 Haste=9976,
  // Medieval R2 IronSkin=65535) exceed 2000 ticks, so cap at 65535 rather than 2000.
  // Preserve full 32-bit PE32 status timers (including permanent -1 = 0xffffffff
  // and large scripted durations like Invisibility = 100000 in Medieval R13).
  auto restoreSignedBuff = [](std::uint32_t raw) -> std::uint32_t {
    return raw;
  };
  actor.specialVision = restoreSignedBuff(sc.invisibility8c);
  actor.protection8c9 = sc.protection8c9;
  actor.mode = sc.modeA0;
  actor.block7c = sc.block7c;
  actor.block784 = sc.status784;
  actor.block71c = sc.block71c;
  actor.block723 = sc.block723;
  actor.blockDE3 = sc.blockDE3;
  actor.ai.bloodLust = (sc.bloodLust94 > 0u);
  actor.ai.readiness = sc.rangedLatch164;
  actor.cooldown = sc.cooldown66c;
  actor.ai.dirty932 = sc.dirty932;
  if (sc.isUndeadF8 != 0u)
    actor.ai.physical = sc.isUndeadF8;
  actor.ai.gateFC =
      (sc.onPoPFc != 0u)
          ? ((c.native.wizards && c.native.wizards->economy.originalRules) ? 2u : 1u)
          : 0u;
  if (chosenSlot < c.actions.segments.size())
    c.actions.segments[chosenSlot].scorePendingFc = (sc.onPoPFc != 0u);
  if (sc.intelligence > 0)
    actor.intelligence = sc.intelligence;
  if (chosenSlot < c.execution.size()) {
    auto &exec = c.execution[chosenSlot];
    if (sc.magicResist84 > 0u)
      exec.power84 = sc.magicResist84;
    if (sc.mitigation90 > 0u) {
      exec.mitigation90 = restoreSignedBuff(sc.mitigation90);
      exec.dirtyValue = 1;
    }
    if (sc.rawS737) {
      // Exact Chaos.exe Creature::Save (0x005269dc..0x00526bd9):
      //   s737[5..28]  = +0x90a..+0x91e (combatValue[0..5])
      //   s737[41..44] = +0x92e         (dirtyValue)
      const auto &raw = *sc.rawS737;
      auto rdI32 = [&](std::size_t off) -> std::int32_t {
        const std::uint32_t u =
            static_cast<std::uint32_t>(raw[off]) |
            (static_cast<std::uint32_t>(raw[off + 1u]) << 8u) |
            (static_cast<std::uint32_t>(raw[off + 2u]) << 16u) |
            (static_cast<std::uint32_t>(raw[off + 3u]) << 24u);
        std::int32_t s = 0;
        std::memcpy(&s, &u, sizeof(s));
        return s;
      };
      for (std::size_t k = 0u; k < 6u; ++k)
        exec.combatValue[k] = rdI32(5u + k * 4u);
      exec.dirtyValue = static_cast<std::uint32_t>(rdI32(41u));
    }
    exec.absorptionTimer =
        sc.suspension9c > 0 ? static_cast<std::uint32_t>(sc.suspension9c) : 0u;
    exec.mode10c = sc.mode10c;
    exec.rangedDeadline = sc.rangedDeadline160;
    exec.rangedLatch = sc.rangedLatch670;
    exec.previousMove = sc.previousMove16c;
    exec.previousMoveVariant = sc.previousMoveVariant170;
    exec.block722 = sc.block722;
    exec.block962 = sc.block962;
    exec.block963 = sc.block963;
    exec.strategyGuard = sc.strategyGuard8e5;
    exec.valueScale8ed = sc.valueScale8ed;
    exec.bonusMode124 = sc.rank124;
    exec.animationFacing = sc.animFacing60c & 7u;
  }
  if (chosenSlot < c.maintenance.size()) {
    auto &maint = c.maintenance[chosenSlot];
    // Exact Chaos.exe Creature::Update MR recovery (0x0050a7ea) compares g_gameTick
    // against creature+0x8e1 (s56Off+32), falling back to powerDeadline80 only for
    // legacy synthetic fixtures that leave mrRecoveryDeadline8e1 zero.
    maint.powerDeadline =
        sc.mrRecoveryDeadline8e1 != 0u ? sc.mrRecoveryDeadline8e1 : sc.powerDeadline80;
    maint.timer94 = restoreSignedBuff(sc.bloodLust94);
    maint.timer660 = sc.timer660;
    // Exact Chaos.exe Creature::UpdateStatusAndTimers:
    //   esi+0x98 (lifespan98) -> random98 (0x00509eb3..0x00509ec9 per-tick R250 draw on raised units)
    //   esi+0xcff (printFxWordCff) -> Bury/Illusion lifespan (0x0050a198, paired with +0x750 marker750)
    maint.random98 = static_cast<unsigned>(sc.lifespan98);
    maint.lifespan = sc.printFxWordCff;
    maint.marker750 = sc.marker750;
    maint.suspension = sc.suspensionDdf;
    maint.flight110 = std::min(sc.earthbind110, 65535u);
    // Exact Chaos.exe Creature+0x114 is boolean 1 when infected; Native uses 2u
    // in maintenance/Combat::expireCreatureStatus to distinguish active Pestilence DOT.
    maint.status114 = (sc.pestilence114 != 0u) ? 2u : 0u;
    maint.status118 = sc.upkeepDeadline118;
    maint.upkeepDeadline = sc.popNextTick100;
    maint.block71d = sc.block71d;
    if (sc.status744 > 0u) {
      maint.status744 = std::min(sc.status744, 65535u);
      maint.status748 = std::min(sc.status748, 65535u);
      maint.status74c = sc.status74c < 8u ? sc.status74c : 0u;
    }
    if (sc.status778 > 0u)
      maint.status778 = restoreSignedBuff(sc.status778);
    if (sc.status77c > 0u)
      maint.status77c = restoreSignedBuff(sc.status77c);
    if (sc.status780 > 0u) {
      maint.status780 = std::min(sc.status780, 65535u);
      maint.statusEffect = 50u;
    }
    if (sc.status78c > 0u) {
      maint.status78c = std::min(sc.status78c, 65535u);
      maint.status790 = sc.status790;
      maint.damageEffect = 0x2cfu;
    }
    const std::uint32_t levTimer = sc.levitate798 > 0u ? sc.levitate798 : sc.status819;
    if (levTimer > 0u)
      maint.status819 = std::min(levTimer, 65535u);
    if (sc.animation7cc != 0u && sc.levitateAnim79c.present() &&
        maint.status819 == 0u && c.native.wizards) {
      // Exact Chaos.exe 0x00522880 -> 0x0050a3af (+0x7cc / +0x79c Effects11.ani seq 2/3):
      // restore in-progress Levitate platform warmup (EVENT 2 at rec 12 for 1x1, rec 11 for 2x2).
      const unsigned ev2Rec = (actor.width == 2u) ? 11u : 12u;
      if (sc.levitateAnim79c.frameIndex <= ev2Rec) {
        auto &wiz = *c.native.wizards;
        const unsigned minHi = std::min<unsigned>(
            wiz.effects.size() > 4u ? unsigned(wiz.effects.size() - 4u) : 0u, 24u);
        unsigned hiSlot = UINT32_MAX;
        for (unsigned j = minHi; j < wiz.effects.size(); ++j) {
          if (!wiz.effects[j].active) {
            hiSlot = j;
            break;
          }
        }
        if (hiSlot == UINT32_MAX) {
          hiSlot = unsigned(wiz.effects.size());
          wiz.effects.emplace_back();
        }
        auto &le = wiz.effects[hiSlot];
        le = {};
        le.active = true;
        le.generation = 1u;
        le.spell = 80u;
        cs::NativeExtendedEffect lex{};
        lex.kind = cs::NativeExtendedEffectKind::targetedBuff;
        lex.source = chosenSlot;
        lex.target = chosenSlot;
        lex.owner = static_cast<unsigned>(std::clamp(actor.ai.owner, 0, 7));
        lex.origin = actor.ai.position;
        lex.aim = actor.ai.position;
        lex.appliedCount = 1u;
        lex.resolved = false;
        lex.pulseInterval = 1u;
        lex.pulseCounter = ev2Rec - sc.levitateAnim79c.frameIndex;
        lex.remainingTicks = lex.pulseCounter + 2u;
        le.extended = std::move(lex);
      }
    }
    if (sc.flight809 > 0u)
      maint.flight809 = std::min(sc.flight809, 65535u);
    if (sc.status821 > 0u)
      maint.status821 = std::min(sc.status821, 65535u);
    // Exact Chaos.exe 0x005263bb / 0x00528af3: restore equipped wizard/creature overlay mode
    // (1 = Excalibur floating sword, 3 = Ornithopter wings). Excalibur persists until
    // dispelled/replaced in PE32 even when +0x821 is 0, so keep status821 nonzero.
    if (sc.modeKind == 1u) {
      actor.animationKind = 1u;
      if (maint.status821 == 0u)
        maint.status821 = 65535u;
    } else if (sc.modeKind == 3u) {
      actor.animationKind = 3u;
    }
    if (sc.status8c5 > 0u)
      maint.status8c5 = std::min(sc.status8c5, 65535u);
    // Exact Chaos.exe +0x8cd: 0 = not stoned, > 0 = petrifying countdown (1 -> -1),
    // -1 = permanently petrified (kPe32PetrifyPermanentSentinel).
    maint.status8cd = (sc.stone8cd < 0) ? -1 : std::min(sc.stone8cd, 65535);
    if (sc.poison8d5 > 0u) {
      maint.status8d5 = std::min(sc.poison8d5, 100000u);
      maint.status8d9 = sc.poisonTick8d9;
      maint.status8dd = sc.poisonSource8dd < 8u ? sc.poisonSource8dd : 0u;
    }
  }
}

void applySavedActorPlacementAndCommand(
    cs::Continuation &c, cs::NativeCreatureGeometry &geom,
    cs::model::OwnedCreatureCommands &commands,
    const CampaignMissionConfig &config, unsigned chosenSlot,
    cs::model::Cell stand, const assets::SavedWorldCreature &sc,
    CampaignMissionSession::OriginalBattleImportReport &report,
    std::optional<cs::model::Cell> reserveCell = std::nullopt) {
  auto &actor = c.world.creatures[chosenSlot];
  const auto dims = c.world.dimensions;
  actor.ai.active = true;
  actor.ai.position = stand;
  actor.destination = stand;
  if (config.coordTransform.scriptWidth <= 0 &&
      sc.chosenDestX650 >= 0 && sc.chosenDestX650 < dims.x &&
      sc.chosenDestY654 >= 0 && sc.chosenDestY654 < dims.y &&
      sc.chosenDestZ658 >= 0 && sc.chosenDestZ658 < dims.z) {
    actor.chosenDestination = {sc.chosenDestX650, sc.chosenDestY654, sc.chosenDestZ658};
  } else {
    actor.chosenDestination = clampSavedTileToArena(
        config, dims, sc.chosenDestX650, sc.chosenDestY654, sc.chosenDestZ658);
  }
  if (chosenSlot < c.execution.size()) {
    auto &exec = c.execution[chosenSlot];
    if (sc.hasRoamState) {
      exec.roamHome = (sc.roamHomeX != 0 || sc.roamHomeY != 0 || sc.roamHomeZ != 0)
                          ? clampSavedTileToArena(config, dims, sc.roamHomeX,
                                                  sc.roamHomeY, sc.roamHomeZ)
                          : stand;
      exec.roamRange = sc.roamRangeBdb;
      exec.roamKind = sc.roamKindBdf;
      exec.roamAnnulus = sc.roamAnnulusBe3;
      exec.roamInterval = sc.roamIntervalBe7;
      exec.roamCooldown = sc.roamCooldownBeb;
      exec.fearBias = sc.fearBiasBef;
    } else {
      exec.roamHome = stand;
    }
  }
  geom.snap(actor, stand);
  // Preserve exact sub-tile finePosition (worldX/Y/Z) decoded from Creature::Save
  // when placed at its saved tile cell so mid-stride movement continues seamlessly.
  const auto savedTargetCell =
      clampSavedTileToArena(config, dims, sc.tileX, sc.tileY, sc.tileZ);
  if (stand == savedTargetCell &&
      (sc.worldX != 0 || sc.worldY != 0 || sc.worldZ != 0)) {
    actor.finePosition = {sc.worldX, sc.worldY, sc.worldZ};
  }
  if (reserveCell.has_value())
    geom.reserve(actor, *reserveCell, true);
  else
    geom.reserve(actor, stand, true);
  if (chosenSlot < c.native.animation.size())
    c.native.animation[chosenSlot] = {};
  commands.reset(actor);
  if (sc.hasHome && (sc.homeX != 0 || sc.homeY != 0 || sc.homeZ != 0)) {
    actor.ai.home = clampSavedTileToArena(config, dims, sc.homeX, sc.homeY, sc.homeZ);
  } else {
    actor.ai.home = stand;
  }
  restoreSavedCreatureStatuses(c, chosenSlot, sc);
  if (!sc.commands.empty()) {
    const std::size_t cmdIdx = static_cast<std::size_t>(
        std::clamp(sc.activeCommandIndex, 0,
                   static_cast<std::int32_t>(sc.commands.size() - 1u)));
    const auto &cmd = sc.commands[cmdIdx];
    const auto cmdArena =
        clampSavedTileToArena(config, dims, cmd.x, cmd.y, cmd.z);
    actor.destination = cmdArena;
    // Resume active mid-march move commands (PE32 command type 2 = MOVE) so moving wizards
    // and creatures continue toward their saved destination rather than freezing at load.
    if (cmd.type == 2 && !(cmdArena == stand) && !sc.hasRouteSnapshot)
      commands.move(actor, cmdArena);
    ++report.restoredCommands;
  }
  const unsigned dir8 =
      (sc.behavior != 0u || sc.action != 0u || sc.direction608 < 8u)
          ? (sc.direction608 & 7u)
          : savedFacingToDir8(sc.facing);
  if (chosenSlot < c.movement.size())
    c.movement[chosenSlot].landingKind = sc.fallStartZA4;
  if (chosenSlot < c.actions.motion.size())
    c.actions.motion[chosenSlot].direction = dir8;
  if (c.native.wizards && chosenSlot < c.native.wizards->admission.direction.size())
    c.native.wizards->admission.direction[chosenSlot] = dir8;
  if (sc.regionDe7 >= 0 &&
      static_cast<std::size_t>(sc.regionDe7) < c.native.regions.size()) {
    actor.region = sc.regionDe7;
  } else if (!c.native.regions.empty()) {
    int bestReg = -1;
    int bestDist = INT32_MAX;
    for (std::size_t ri = 0u; ri < c.native.regions.size(); ++ri) {
      const int d = cs::model::creatureDistance(stand, c.native.regions[ri].position, dims);
      if (d < bestDist) {
        bestDist = d;
        bestReg = static_cast<int>(ri);
      }
    }
    actor.region = bestReg;
  }
}

void restoreSavedActorsRuntimeState(
    cs::Continuation &c,
    cs::model::OwnedCreatureCommands &commands,
    const cs::NativeCreatureProfile &nativeProfile,
    const CampaignMissionConfig &config,
    const assets::SavedWorld &savedWorld,
    const std::map<std::uint32_t, unsigned> &pe32IdToSlot,
    const std::function<int(std::int32_t, std::string &)> &resolveNativeOwner,
    CampaignMissionSession::OriginalBattleImportReport &report) {
  const auto dims = c.world.dimensions;
  auto toSigned = [](std::uint32_t v) -> int {
    return v <= 0x7fffffffu ? static_cast<int>(v) : -1 - static_cast<int>(~v);
  };
  for (const auto &sc : savedWorld.creatures) {
    const auto slotIt = pe32IdToSlot.find(sc.creatureId);
    if (slotIt == pe32IdToSlot.end())
      continue;
    const unsigned slot = slotIt->second;
    if (slot >= c.world.creatures.size())
      continue;
    auto &actor = c.world.creatures[slot];
    if (!actor.ai.active)
      continue;

    if (sc.behavior != 0u) {
      actor.ai.behavior = sc.behavior;
      if (sc.behavior >= 1u && sc.behavior <= 16u)
        commands.bindOriginal(actor, sc.behavior);
    }
    actor.ai.pending = sc.prevBehavior;
    actor.substate = sc.substate684;
    actor.ai.countdown = sc.substate684;
    actor.routePhase = sc.routePhase688;
    actor.range = sc.range68c;
    actor.routeMode = sc.routeMode698;
    actor.ai.flag704 = (sc.flag704 != 0u) ? 1u : 0u;
    if (slot < c.execution.size()) {
      c.execution[slot].marker6a0 = sc.marker6a0;
      c.execution[slot].routeRenewal = sc.routeRenewal6ac;
      c.execution[slot].displacementActive = sc.displacementActive6f4;
      c.execution[slot].displacementDestination = {
          sc.displacementDestX6f8, sc.displacementDestY6fc,
          sc.displacementDestZ700};
    }
    if (slot < c.actions.motion.size())
      c.actions.motion[slot].displacementPause = (sc.displacementPause6f0 != 0u);
    if (slot < c.native.displacementOwners.size() && sc.behavior == 13u &&
        sc.displacementOwner6ec >= 0) {
      if (const auto dispIt = pe32IdToSlot.find(sc.displacementOwner6ec);
          dispIt != pe32IdToSlot.end() &&
          dispIt->second < c.world.creatures.size()) {
        c.native.displacementOwners[slot] = static_cast<int>(dispIt->second);
      }
    }
    // Exact Chaos.exe Creature::Load (0x00528412..0x0052843b): .sav jumps
    // directly from +0x6ac (routeRenewal) to +0x6e4, never serializing +0x6b0
    // (recent6b0). Do not load the +0x6e4 word into maintenance.recent6b0.
    if (sc.action != 0u)
      actor.ai.action = sc.action;
    if (slot < c.execution.size()) {
      c.execution[slot].actionCallback =
          cs::model::actionHandler(actor.ai.action);
    }
    auto restoreSavedAnimRef = [&](unsigned asset, const assets::SavedWorldAnimRef &ref,
                                   cs::NativeAnimationChannel &outChannel) -> bool {
      if (!ref.present() || asset >= nativeProfile.animation.size())
        return false;
      const auto &ani = nativeProfile.animation[asset];
      const unsigned seq = ref.animId;
      if (seq + 1u >= ani.starts.size())
        return false;
      const unsigned first = ani.starts[seq];
      const unsigned last = ani.starts[seq + 1u];
      if (first >= last || last > ani.records.size() ||
          ani.records[last - 1u].opcode != 6u)
        return false;
      std::vector<assets::AnimationRecord> recs(
          ani.records.begin() + first, ani.records.begin() + last);
      // Exact Anim::Save (0x00465180) / Anim::Load (0x004652a0 -> 0x00465370):
      //   field20 (+0x20) = breakFlag, field24 (+0x24) = reverse,
      //   frameIndex (+0x18) = current record index (pc). Note that 0x00465370
      //   unconditionally zeroes [esi+0x20] (breakFlag = 0 at 0x0046538d) after
      //   reading field20, walks records 0..frameIndex-1 to reconstruct
      //   displayedRecord (+0x04), delay (+0x0c), and repeats (+0x14) with
      //   elapsed (+0x10) reset to 0, and if reversed (0x004653e6..0x00465433)
      //   scans forward FROM pc=frameIndex (not 0) to set reverseLength (+0x2c)
      //   = steps and reverseCursor (+0x28) = steps - 1 while keeping pc &
      //   displayedRecord at the pre-scan state.
      const bool rev = (ref.field24 != 0u);
      mnm::reconstruction::NoCdAnimationController player(recs);
      player.start(false);
      auto st = player.state();
      st.forward.breakFlag = 0u;
      if (ref.frameIndex < recs.size()) {
        st.forward.active = true;
        st.forward.elapsed = 0u;
        st.forward.delay = 0u;
        st.forward.repeats = 0u;
        std::optional<std::size_t> disp;
        if (recs[0].opcode == 0u && recs[0].argument >= 0)
          disp = 0u;
        for (std::size_t k = 0u; k < ref.frameIndex; ++k) {
          if (recs[k].opcode == 0u && recs[k].argument >= 0) {
            disp = k;
          } else if (recs[k].opcode == 1u) {
            st.forward.delay = static_cast<std::uint32_t>(
                std::max(0, recs[k].argument));
          } else if (recs[k].opcode == 2u) {
            st.forward.repeats = static_cast<std::uint32_t>(
                std::max(0, recs[k].argument));
          }
        }
        if (!disp) {
          for (std::size_t k = ref.frameIndex; k < recs.size(); ++k) {
            if (recs[k].opcode == 0u && recs[k].argument >= 0) {
              disp = k;
              break;
            }
          }
        }
        st.forward.pc = ref.frameIndex;
        st.forward.displayedRecord = disp;
      }
      if (rev) {
        const auto savedPc = st.forward.pc;
        const auto savedDisp = st.forward.displayedRecord;
        mnm::reconstruction::NoCdAnimationController scanner(recs);
        auto scanSt = st;
        scanSt.reverse = false;
        scanSt.reverseCursor = 0u;
        scanSt.reverseLength = 0u;
        scanner.restore(scanSt);
        unsigned steps = 0u;
        for (unsigned budget = 0u; budget < 65536u; ++budget) {
          const auto preSt = scanner.state().forward;
          const auto &rec = recs.at(preSt.pc);
          const auto ev = scanner.tick();
          ++steps;
          if (!scanner.state().forward.active || ev == 2 ||
              (rec.opcode == 4u && rec.argument < 0)) {
            break;
          }
        }
        st = scanner.state();
        st.forward.pc = savedPc;
        st.forward.displayedRecord = savedDisp;
        st.forward.active = true;
        st.reverse = true;
        st.reverseLength = steps;
        st.reverseCursor = steps > 0u ? (steps - 1u) : 0u;
      }
      outChannel = {asset, seq, true, st};
      return true;
    };
    if (slot < c.native.animation.size() && actor.ai.type < nativeProfile.types.size()) {
      const auto &nt = nativeProfile.types[actor.ai.type];
      unsigned bodyAsset = nt.bodyAsset;
      if (const auto ovIt = c.native.actorMotionOverrides.find(slot);
          ovIt != c.native.actorMotionOverrides.end() &&
          ovIt->second.bodyAsset < nativeProfile.animation.size()) {
        bodyAsset = ovIt->second.bodyAsset;
      }
      if (restoreSavedAnimRef(bodyAsset, sc.primaryAnim, c.native.animation[slot].body)) {
        if (slot < c.actions.callbacks.size()) {
          c.actions.callbacks[slot].sequence = c.native.animation[slot].body.sequence;
          c.actions.callbacks[slot].animationBreak =
              (c.native.animation[slot].body.state.forward.breakFlag != 0u);
        }
      }
      // Exact Chaos.exe 0x00528af3 (Creature::Load mode 1 Excalibur): restore saved
      // Creature+0x7d5 ([ANI_36] EFFECTS2 seq 40..47 or [ANI_35] melee seq 32..39)
      // animation phase into native.animation[slot].overlay so floating sword hover
      // offsets match PE32 to the pixel on .sav re-anchor.
      if (sc.modeKind == 1u && sc.modeAnim.present()) {
        restoreSavedAnimRef(nt.regularOverlayAsset, sc.modeAnim,
                            c.native.animation[slot].overlay);
      }
    }
    if (sc.hasVisible) {
      actor.ai.visible.fill(0);
      for (int peOwner = 0; peOwner < 8; ++peOwner) {
        if (sc.visible[static_cast<std::size_t>(peOwner)] <= 0)
          continue;
        std::string dummyArmy;
        const int natObs = resolveNativeOwner(peOwner, dummyArmy);
        if (natObs >= 0 && natObs < 8) {
          actor.ai.visible[static_cast<std::size_t>(natObs)] =
              std::clamp(sc.visible[static_cast<std::size_t>(peOwner)], 0, 30);
        }
      }
    }
    actor.ai.flag815 = sc.flag815;
    if (sc.recent80d > 0u) {
      if (const auto recIt = pe32IdToSlot.find(sc.recent80d - 1u);
          recIt != pe32IdToSlot.end()) {
        actor.ai.recent = recIt->second + 1u;
        actor.ai.age = 100;
      }
    }
    actor.ai.engaged = sc.engaged664;
    actor.ai.incoming = sc.incoming668;
    if (sc.targetCreatureId >= 0) {
      if (const auto tgtIt =
              pe32IdToSlot.find(static_cast<std::uint32_t>(sc.targetCreatureId));
          tgtIt != pe32IdToSlot.end()) {
        actor.ai.target = static_cast<std::int32_t>(tgtIt->second);
      }
    }
    if (sc.alternateTarget6a8 >= 0) {
      if (const auto altIt =
              pe32IdToSlot.find(static_cast<std::uint32_t>(sc.alternateTarget6a8));
          altIt != pe32IdToSlot.end()) {
        actor.alternateTarget = static_cast<std::int32_t>(altIt->second);
      }
    }
    if (sc.targetMovingAttacker680 > 0u) {
      if (const auto histIt = pe32IdToSlot.find(sc.targetMovingAttacker680 - 1u);
          histIt != pe32IdToSlot.end()) {
        actor.ai.history = histIt->second + 1u;
      }
    }
    if (sc.targetMovingAttacker6a4 > 0u) {
      if (const auto attIt = pe32IdToSlot.find(sc.targetMovingAttacker6a4 - 1u);
          attIt != pe32IdToSlot.end()) {
        actor.targetMovingAttacker = attIt->second + 1u;
      }
    }

    if (slot < c.execution.size() && !sc.commands.empty()) {
      auto &exec = c.execution[slot];
      exec.orders.clear();
      for (const auto &cmd : sc.commands) {
        cs::model::CreatureOrder ord{};
        ord.kind = static_cast<std::uint32_t>(std::max(0, cmd.type));
        ord.serial = exec.nextOrderSerial++;
        ord.destination = clampSavedTileToArena(config, dims, cmd.x, cmd.y, cmd.z);
        if (cmd.targetCreatureId >= 0) {
          if (const auto tIt = pe32IdToSlot.find(
                  static_cast<std::uint32_t>(cmd.targetCreatureId));
              tIt != pe32IdToSlot.end()) {
            ord.target = static_cast<std::int32_t>(tIt->second);
          }
        }
        exec.orders.push_back(ord);
      }
      if (!exec.orders.empty()) {
        const std::uint32_t cur = static_cast<std::uint32_t>(std::clamp(
            sc.activeCommandIndex, 0,
            static_cast<std::int32_t>(exec.orders.size() - 1u)));
        exec.orderCursor = exec.orders[cur].serial;
        exec.queuedCount = static_cast<std::uint32_t>(exec.orders.size());
      }
    }

    if ((sc.health > 0 || (sc.action == 2u && sc.motion618 != 0u && sc.behavior != 5u)) &&
        sc.hasRouteSnapshot && slot < c.actions.segments.size() &&
        slot < c.actions.motion.size() && slot < c.execution.size()) {
      const auto &w = sc.routeSnapshot;
      const std::uint32_t cursor = w[3];
      const std::uint32_t count = w[4];
      auto &seg = c.actions.segments[slot];
      auto &m = c.actions.motion[slot];
      auto &e = c.execution[slot];
      if (count <= 16u && cursor <= count) {
        const int h = std::max(1, int(actor.height));
        const auto cellFitsArena = [&](int x, int y, int z) -> bool {
          return x >= 0 && x < dims.x && y >= 0 && y < dims.y &&
                 z >= 0 && z + h <= dims.z;
        };
        bool routeInBounds = true;
        for (unsigned i = 0u; i < count; ++i) {
          const std::size_t at = 5u + 7u * i;
          if (!cellFitsArena(toSigned(w[at]), toSigned(w[at + 1u]),
                             toSigned(w[at + 2u]))) {
            routeInBounds = false;
            break;
          }
        }
        if (routeInBounds) {
          const int dstX = toSigned(w[0]);
          const int dstY = toSigned(w[1]);
          const int dstZ = toSigned(w[2]);
          if (config.coordTransform.scriptWidth <= 0 &&
              dstX >= 0 && dstX < dims.x && dstY >= 0 && dstY < dims.y &&
              dstZ >= 0 && dstZ < dims.z) {
            actor.destination = {dstX, dstY, dstZ};
          } else {
            actor.destination = clampSavedTileToArena(config, dims, dstX, dstY, dstZ);
          }
          seg.cursor = cursor;
          seg.count = count;
          for (unsigned i = 0u; i < 16u; ++i) {
            const std::size_t at = 5u + 7u * i;
            // Preserve all 16 saved route entries (including i >= count) because
            // segment completion (0x0050f194) inspects route[count + 2].position
            // as a regional waypoint lookahead alias.
            seg.route[i].position = {toSigned(w[at]), toSigned(w[at + 1u]),
                                     toSigned(w[at + 2u])};
            for (unsigned j = 0u; j < 4u; ++j)
              seg.route[i].remainder[j] = toSigned(w[at + 3u + j]);
          }
          m.progress = toSigned(w[117]);
          m.step = toSigned(w[118]);
          m.travelX = toSigned(w[119]);
          m.travelY = toSigned(w[120]);
          m.deltaX = toSigned(w[121]);
          m.deltaY = toSigned(w[122]);
          m.heightDelta = toSigned(w[123]);
          m.heightStep = toSigned(w[124]);
          m.heightOrigin = toSigned(w[125]);
          e.moveVariant = w[126];
          const int savedDuration = toSigned(w[127]);
          m.duration = savedDuration > 0 ? savedDuration : 1;
          m.accumulator = toSigned(w[128]);
          e.routeChanged = w[129];
          e.markerB73 = w[130];
          m.initialResidualX = sc.motionInitialResidualX;
          m.initialResidualY = sc.motionInitialResidualY;
          const bool segValid = (cursor < count);
          // Purely vertical motion only when x and y do not change across the segment;
          // diagonal flight glides change x/y AND z simultaneously (m.vertical == false).
          m.vertical = segValid &&
                       seg.route[cursor].position.x == actor.ai.position.x &&
                       seg.route[cursor].position.y == actor.ai.position.y &&
                       seg.route[cursor].position.z != actor.ai.position.z;
          if (slot < c.native.initialization.size()) {
            c.native.initialization[slot].vertical =
                segValid ? seg.route[cursor].remainder[1] : 0;
            c.native.initialization[slot].specialRate73c = sc.specialRate73c;
          }
          if (actor.ai.type < nativeProfile.types.size()) {
            const auto ovIt = c.native.actorMotionOverrides.find(slot);
            const auto &td8 =
                ovIt != c.native.actorMotionOverrides.end()
                    ? ovIt->second.type_d8
                    : nativeProfile.types[actor.ai.type].scalar.type_d8;
            const bool airborne =
                (actor.ai.flying != 0 || actor.flag104 != 0 ||
                 (slot < c.maintenance.size() && c.maintenance[slot].status819 > 0u));
            const unsigned fallbackBase =
                (airborne && td8[24] != 0u)
                    ? ((e.animationFacing & 1u) ? 36u : 24u)
                    : ((e.animationFacing & 1u) ? 12u : 0u);
            const bool inlineAirborne =
                (e.mode10c >= 1u && e.mode10c <= 3u && !actor.formCapability);
            const bool forwardDiagFlight =
                (!inlineAirborne && !e.block722 &&
                 (sc.initialSampleCursorB93 == 36 ||
                  (sc.initialSampleCursorB93 < 0 && fallbackBase == 36u)));
            if (inlineAirborne && segValid) {
              // Exact Chaos.exe full_segment_setup (0x0050e870) / native_providers.cpp:360:
              // non-flyer airborne motion (e.g. Ornithopter / Levitate) uses logical bank
              // 0x71e filled with inlineSample = ((defaultScalar * 4) / distance_metric) / 12.
              const auto to = seg.route[cursor].position;
              const int ddx = mnm::reconstruction::wrapped_difference(
                  to.x, actor.ai.position.x, dims.x);
              const int ddy = mnm::reconstruction::wrapped_difference(
                  to.y, actor.ai.position.y, dims.y);
              const int ddz = to.z - actor.ai.position.z;
              const int dist = mnm::reconstruction::distance_metric(ddx * 2, ddy * 2, ddz);
              const int inlineSample =
                  (dist > 0)
                      ? static_cast<int>(
                            ((nativeProfile.defaultScalar * 4u) / static_cast<unsigned>(dist)) /
                            12u)
                      : (m.step > 0 ? m.step : 26);
              m.samples.fill(inlineSample);
              m.sampleCursor = 0u;
              m.initialCursor = 0u;
              if (slot < c.native.initialization.size()) {
                c.native.initialization[slot].sampleBank = 0x71eu;
                c.native.initialization[slot].initialSampleBank = 0x71eu;
                c.native.initialization[slot].inlineSample = inlineSample;
              }
            } else if (forwardDiagFlight) {
              // Exact Chaos.exe native_providers.cpp:378-384: forward diagonal flight
              // (bank 0x168 -> base 36) reads aimXY at index 12 (CreatureType+0x198)
              // before the flight ANI emits event 2 and rewinds sampleCursor to 0.
              for (unsigned i = 0u; i < 48u; ++i)
                m.samples[i] = static_cast<int>(td8[36u + (i % 12u)]);
              m.samples[12] = static_cast<int>(actor.aimXY);
              m.initialCursor = 0u;
              if (sc.sampleCursorB8f >= 36 && sc.sampleCursorB8f <= 48) {
                m.sampleCursor = static_cast<unsigned>(sc.sampleCursorB8f - 36);
              } else {
                m.sampleCursor = 0u;
              }
              if (slot < c.native.initialization.size()) {
                c.native.initialization[slot].sampleBank = 0x168u;
                c.native.initialization[slot].initialSampleBank = 0x168u;
              }
            } else {
              const auto &markers = nativeProfile.types[actor.ai.type].markerOffsets;
              const bool hasMarkers =
                  std::any_of(markers.begin(), markers.end(), [](int v) { return v != 0; });
              const bool reverseCardinal =
                  (e.block722 != 0u && hasMarkers &&
                   ((sc.initialSampleCursorB93 >= 0 && sc.initialSampleCursorB93 < 12) ||
                    (sc.initialSampleCursorB93 < 0 && fallbackBase == 0u)));
              if (reverseCardinal) {
                for (unsigned i = 0u; i < 24u; ++i)
                  m.samples[i] = markers[i];
                for (unsigned i = 0u; i < 24u; ++i)
                  m.samples[24u + i] = static_cast<int>(td8[i]);
                const int curOff = sc.sampleCursorB8f + 24;
                const int initOff = sc.initialSampleCursorB93 + 24;
                m.sampleCursor =
                    (curOff >= 0 && curOff < 48) ? static_cast<unsigned>(curOff) : 24u;
                m.initialCursor =
                    (initOff >= 0 && initOff < 48) ? static_cast<unsigned>(initOff) : 24u;
                if (slot < c.native.initialization.size()) {
                  c.native.initialization[slot].sampleBank = 0xd8u;
                  c.native.initialization[slot].initialSampleBank = 0xd8u;
                }
              } else {
                for (unsigned i = 0u; i < 48u; ++i)
                  m.samples[i] = static_cast<int>(td8[i]);
                if (sc.sampleCursorB8f >= 0 && sc.sampleCursorB8f < 48) {
                  m.sampleCursor = static_cast<unsigned>(sc.sampleCursorB8f);
                } else {
                  m.sampleCursor = fallbackBase;
                }
                if (sc.initialSampleCursorB93 >= 0 && sc.initialSampleCursorB93 < 48) {
                  m.initialCursor = static_cast<unsigned>(sc.initialSampleCursorB93);
                } else {
                  m.initialCursor = fallbackBase;
                }
                if (slot < c.native.initialization.size()) {
                  const unsigned bankBase = (m.initialCursor / 12u) * 12u;
                  c.native.initialization[slot].sampleBank = 0xd8u + bankBase * 4u;
                  c.native.initialization[slot].initialSampleBank = 0xd8u + bankBase * 4u;
                }
              }
            }
          }
          e.actionRouteCounters[0] = sc.motionActiveB77;
          e.actionRouteCounters[1] = static_cast<std::uint32_t>(sc.motionResidualX);
          e.actionRouteCounters[2] = static_cast<std::uint32_t>(sc.motionResidualY);
          actor.ai.motion = (sc.motion618 != 0u && segValid);
          actor.ai.marker = (sc.routePresentB8b != 0u && count > 0u) ? 1u : 0u;
          if (actor.ai.motion || actor.ai.marker)
            ++report.restoredCommands;
        } else {
          // Discard out-of-bounds route snapshots (e.g., loading a larger-map
          // milestone save into a smaller arena envelope) so motion completion
          // never snaps to an invalid cell.
          seg.cursor = 0u;
          seg.count = 0u;
          actor.ai.motion = false;
          actor.ai.marker = 0u;
        }
      }
    }
    // Exact Chaos.exe Creature::Save (0x00527073..0x005270fd):
    // +0xd03 (regionPending) followed by 50 x int32 regionPath (+0xd07) and
    // uint32 regionCursor (+0xdcf) = 51 words stored in sc.tailExtension.
    if (sc.health > 0 && sc.tailExtension && slot < c.actions.segments.size() &&
        !c.native.regions.empty()) {
      const auto &ext = *sc.tailExtension;
      const std::uint32_t regCursor = ext[50];
      if (regCursor < 50u) {
        auto &seg = c.actions.segments[slot];
        bool allValid = true;
        std::array<int, 50> restoredPath{};
        for (std::size_t ri = 0u; ri < 50u; ++ri) {
          const int rid = toSigned(ext[ri]);
          if (rid != -1 && (rid < 0 || static_cast<std::size_t>(rid) >= c.native.regions.size())) {
            allValid = false;
            break;
          }
          restoredPath[ri] = rid;
        }
        if (allValid) {
          seg.regionPending = true;
          seg.regionPath = restoredPath;
          seg.regionCursor = regCursor;
          if (c.native.routeMetadata.size() < c.world.creatures.size())
            c.native.routeMetadata.resize(c.world.creatures.size());
          c.native.routeMetadata[slot].regionDestination = {
              sc.regionDestX, sc.regionDestY, sc.regionDestZ};
        }
      }
    }
  }
  // Exact Chaos.exe full_segment_setup (0x0050e870): a creature actively in motion
  // (ai.motion == true) holds map cell occupancy on its destination tile (seg.route[cursor]),
  // NOT on its source tile (ai.position). Transfer occupancy in two passes so trains
  // of moving creatures (A moving into B's vacated cell) never conflict.
  {
    cs::NativeCreatureGeometry geom(c, nativeProfile);
    auto footprintOwnedBy = [&](const auto &a, cs::model::Cell base,
                                std::uint16_t occId) -> bool {
      const int span = std::max(1, int(a.width));
      const int h = std::max(1, int(a.height));
      if (base.x < 0 || base.x >= dims.x || base.y < 0 || base.y >= dims.y ||
          base.z < 0 || base.z + h > dims.z)
        return false;
      for (int dz = 0; dz < h; ++dz) {
        for (int dy = 0; dy < span; ++dy) {
          const int wy = (base.y + dy) % dims.y;
          for (int dx = 0; dx < span; ++dx) {
            const int wx = (base.x + dx) % dims.x;
            const std::size_t idx =
                (static_cast<std::size_t>(base.z + dz) * static_cast<std::size_t>(dims.y) +
                 static_cast<std::size_t>(wy)) *
                    static_cast<std::size_t>(dims.x) +
                static_cast<std::size_t>(wx);
            if (idx >= c.native.cells.size() || c.native.cells[idx].occupant != occId)
              return false;
          }
        }
      }
      return true;
    };
    std::vector<std::pair<unsigned, cs::model::Cell>> movingTransfers;
    for (const auto &sc : savedWorld.creatures) {
      const auto slotIt = pe32IdToSlot.find(sc.creatureId);
      if (slotIt == pe32IdToSlot.end())
        continue;
      const unsigned slot = slotIt->second;
      if (slot >= c.world.creatures.size() || slot >= c.actions.segments.size())
        continue;
      auto &actor = c.world.creatures[slot];
      const auto &seg = c.actions.segments[slot];
      if (!actor.ai.active || !actor.ai.health || !actor.ai.motion ||
          seg.cursor >= seg.count)
        continue;
      const auto to = seg.route[seg.cursor].position;
      if (to == actor.ai.position)
        continue;
      const auto occId = static_cast<std::uint16_t>(slot + 1u);
      // If Pass 1/2 already reserved the moving destination cell (`to`), skip even
      // when a 2x2 footprint overlaps `actor.ai.position` (e.g. moving (-1, -1)).
      if (footprintOwnedBy(actor, to, occId))
        continue;
      if (!footprintOwnedBy(actor, actor.ai.position, occId))
        continue;
      geom.reserve(actor, actor.ai.position, false);
      movingTransfers.emplace_back(slot, to);
    }
    for (const auto &[slot, to] : movingTransfers) {
      auto &actor = c.world.creatures[slot];
      const auto occId = static_cast<std::uint16_t>(slot + 1u);
      const int span = std::max(1, int(actor.width));
      const int h = std::max(1, int(actor.height));
      auto cellFree = [&](cs::model::Cell target) -> bool {
        if (target.x < 0 || target.x >= dims.x || target.y < 0 || target.y >= dims.y ||
            target.z < 0 || target.z + h > dims.z)
          return false;
        for (int dz = 0; dz < h; ++dz) {
          for (int dy = 0; dy < span; ++dy) {
            const int wy = (target.y + dy) % dims.y;
            for (int dx = 0; dx < span; ++dx) {
              const int wx = (target.x + dx) % dims.x;
              const std::size_t idx =
                  (static_cast<std::size_t>(target.z + dz) * static_cast<std::size_t>(dims.y) +
                   static_cast<std::size_t>(wy)) *
                      static_cast<std::size_t>(dims.x) +
                  static_cast<std::size_t>(wx);
              if (idx >= c.native.cells.size() ||
                  (c.native.cells[idx].occupant != 0xffffu &&
                   c.native.cells[idx].occupant != occId))
                return false;
            }
          }
        }
        return true;
      };
      if (cellFree(to)) {
        geom.reserve(actor, to, true);
      } else if (cellFree(actor.ai.position)) {
        geom.reserve(actor, actor.ai.position, true);
      }
    }
  }
}

void restoreSavedActiveEffects(
    cs::Continuation &c,
    const Profile &profile,
    const CampaignMissionConfig &config,
    const assets::SavedWorld &savedWorld,
    const std::map<std::uint32_t, unsigned> &pe32IdToSlot,
    const std::function<int(std::int32_t, std::string &)> &resolveNativeOwner,
    std::vector<CampaignMissionCheckpoint::SavedBlastSparkle> &savedBlastSparkles,
    CampaignMissionSession::OriginalBattleImportReport &report) {
  savedBlastSparkles.clear();
  if (!c.native.wizards ||
      (savedWorld.effects.empty() && savedWorld.magicMistColumns.empty()))
    return;
  const auto dims = c.world.dimensions;
  auto &wiz = *c.native.wizards;
  wiz.disenchantNodes.clear();
  wiz.holyWaterNodes.clear();
  wiz.blastPoolLeases.clear();

  auto linkGooeyObject = [&](cs::model::Cell pos) {
    if (pos.x < 0 || pos.x >= dims.x || pos.y < 0 || pos.y >= dims.y ||
        pos.z < 0 || pos.z >= dims.z)
      return;
    const std::size_t idx =
        (static_cast<std::size_t>(pos.z) * static_cast<std::size_t>(dims.y) +
         static_cast<std::size_t>(pos.y)) *
            static_cast<std::size_t>(dims.x) +
        static_cast<std::size_t>(pos.x);
    if (idx >= c.actions.objects.heads.size())
      return;
    for (std::uint16_t cur = c.actions.objects.heads[idx];
         cur != 0xffffu && cur < c.actions.objects.objects.size();
         cur = c.actions.objects.objects[cur].next) {
      if (c.actions.objects.objects[cur].kind == 26u)
        return;
    }
    if (c.actions.objects.objects.size() >= 1024u)
      return;
    const std::uint16_t newIdx =
        static_cast<std::uint16_t>(c.actions.objects.objects.size());
    c.actions.objects.objects.push_back({26u, c.actions.objects.heads[idx]});
    c.actions.objects.heads[idx] = newIdx;
    if (idx < c.native.cells.size()) {
      c.native.cells[idx].flags |= 0x20u;
      ++c.native.cellEpoch;
    }
  };

  auto allocEffectSlot = [&](unsigned minDesiredSlot = 0u) -> cs::NativeWizardEffect * {
    unsigned activeProjCount = 0u;
    for (const auto &pr : c.native.projectiles) {
      if (pr.active)
        ++activeProjCount;
    }
    const unsigned cap = std::max<unsigned>(128u, wiz.effectCapacity);
    const unsigned minSlot = std::min(cap - 1u, std::max(activeProjCount, minDesiredSlot));
    while (wiz.effects.size() < minSlot && wiz.effects.size() < cap) {
      wiz.effects.emplace_back();
      if (wiz.effectCapacity < wiz.effects.size())
        wiz.effectCapacity = static_cast<unsigned>(wiz.effects.size());
    }
    for (unsigned si = minSlot; si < wiz.effects.size(); ++si) {
      if (!wiz.effects[si].active)
        return &wiz.effects[si];
    }
    if (wiz.effects.size() < cap) {
      wiz.effects.emplace_back();
      if (wiz.effectCapacity < wiz.effects.size())
        wiz.effectCapacity = static_cast<unsigned>(wiz.effects.size());
      return &wiz.effects.back();
    }
    return nullptr;
  };

  auto isLiveBallisticEt6Spell = [](unsigned sid) -> bool {
    return sid == 33u || sid == 35u || sid == 38u || sid == 43u || sid == 50u ||
           sid == 52u || sid == 58u || sid == 62u || sid == 65u || sid == 68u ||
           sid == 69u || sid == 70u || sid == 75u || sid == 76u || sid == 77u ||
           sid == 81u || sid == 91u || sid == 92u;
  };
  std::set<std::tuple<unsigned, unsigned, int, int, int>> seenEffects;
  bool hasMistWave = false;
  unsigned mistMinEffectId = UINT32_MAX;
  cs::model::Cell mistCenter{};
  int mistBestPower = -1;
  unsigned mistBestFrame = 0u;
  bool mistHasEt45 = false;
  unsigned mistMinEt44Rem = UINT32_MAX;
  unsigned mistOwner = 0u;
  unsigned mistSource = 0u;
  bool hasFireWave = false;
  cs::model::Cell fireCenter{};
  int fireBestPower = -1;
  unsigned fireBestFrame = 0u;
  bool fireHasEt45 = false;
  unsigned fireMinEt44Rem = UINT32_MAX;
  unsigned fireOwner = 0u;
  unsigned fireSource = 0u;
  std::uint32_t fireMinEffectId = UINT32_MAX;
  struct SavedSuperBlastCell {
    cs::model::Cell cell{};
    int power = 0;
    unsigned et = 0u;
    int remainingTicks = 0;
    unsigned frameIndex = 0u;
  };
  bool hasSuperBlastWave = false;
  unsigned superBlastSpellId = 0u;
  cs::model::Cell superBlastCenter{};
  int superBlastBestPower = -1;
  unsigned superBlastBestFrame = 0u;
  bool superBlastHasEt45 = false;
  unsigned superBlastMinEt44Rem = UINT32_MAX;
  unsigned superBlastOwner = 0u;
  unsigned superBlastSource = 0u;
  std::vector<SavedSuperBlastCell> superBlastCells;
  std::set<std::uint32_t> occupiedDynamicIds;
  const unsigned savTick = savedWorld.counter;
  cs::NativeWizardState::Pe32BlastPoolLease savedBlastLease{};
  savedBlastLease.startTick = savTick;
  const int spanFx = std::max(1, dims.x * 32);
  const int spanFy = std::max(1, dims.y * 32);
  const int maxFz = std::max(0, dims.z * 16 - 1);
  auto wrapSub = [](int v, int span) -> unsigned {
    int m = v % span;
    if (m < 0)
      m += span;
    return static_cast<unsigned>(m);
  };
  std::size_t savedEffectIdx = 0u;
  for (const auto &se : savedWorld.effects) {
    const std::size_t curSavedIdx = savedEffectIdx++;
    if (se.effectId >= 125u && se.effectType != 5u && se.effectType != 6u &&
        se.effectType != 7u && se.effectType != 8u && se.effectType != 19u)
      occupiedDynamicIds.insert(se.effectId);
    const unsigned et = se.effectType;
    unsigned spellId = se.spellId > 0 ? static_cast<unsigned>(se.spellId) : 0u;
    cs::NativeExtendedEffectKind extKind = cs::NativeExtendedEffectKind::none;
    auto recordSavedBlastSlot = [&](unsigned lifeTicks) {
      unsigned dt = 1u;
      if (et == 44u) {
        const unsigned rem =
            se.remainingTicks >= 0 ? static_cast<unsigned>(se.remainingTicks) : 0u;
        dt = std::min<unsigned>(31u, rem + 1u + lifeTicks);
      } else {
        const unsigned f = se.anim.frameIndex;
        dt = (f < lifeTicks) ? std::min<unsigned>(31u, lifeTicks - f) : 1u;
      }
      ++savedBlastLease.expireHistogram[dt];
      ++savedBlastLease.admitted;
    };
    // Collect in-flight Magic Mist (77) ET 44/45 wave cells into a single persistentZone
    // restored after the loop so 900+ cells never exhaust wiz.effects (64 slots).
    if ((et == 44u || et == 45u) && spellId == 77u) {
      recordSavedBlastSlot(16u);
      hasMistWave = true;
      if (se.effectId >= 125u && se.effectId < mistMinEffectId)
        mistMinEffectId = se.effectId;
      const auto mCell = clampSavedTileToArena(config, dims, se.tileX, se.tileY, se.tileZ);
      const bool betterCenter =
          (se.aux60 > mistBestPower) ||
          (se.aux60 == mistBestPower && et == 45u &&
           (!mistHasEt45 || se.anim.frameIndex > mistBestFrame));
      if (betterCenter) {
        mistBestPower = se.aux60;
        mistCenter = mCell;
        std::string dummyArmy;
        mistOwner = (se.owner >= 0 && se.owner < 8)
                        ? static_cast<unsigned>(std::clamp(resolveNativeOwner(se.owner, dummyArmy), 0, 7))
                        : 0u;
        if (se.sourceCreatureId >= 0) {
          if (const auto sit = pe32IdToSlot.find(static_cast<std::uint32_t>(se.sourceCreatureId));
              sit != pe32IdToSlot.end()) {
            mistSource = sit->second;
          }
        }
      }
      if (et == 45u) {
        if (!mistHasEt45 || se.anim.frameIndex > mistBestFrame)
          mistBestFrame = se.anim.frameIndex;
        mistHasEt45 = true;
      } else if (se.remainingTicks >= 0) {
        mistMinEt44Rem = std::min(mistMinEt44Rem, static_cast<unsigned>(se.remainingTicks));
      }
      continue;
    }
    // Collect in-flight Fire (58) ET 44/45 BlastWave cells into a single persistentZone
    // Fire cluster restored after the loop so rings ignite ET 14 tiles on exact ticks.
    if ((et == 44u || et == 45u) && spellId == 58u) {
      recordSavedBlastSlot(10u);
      hasFireWave = true;
      if (se.effectId >= 125u && se.effectId < fireMinEffectId)
        fireMinEffectId = se.effectId;
      const auto fCell = clampSavedTileToArena(config, dims, se.tileX, se.tileY, se.tileZ);
      const bool betterCenter =
          (se.aux60 > fireBestPower) ||
          (se.aux60 == fireBestPower && et == 45u &&
           (!fireHasEt45 || se.anim.frameIndex > fireBestFrame));
      if (betterCenter) {
        fireBestPower = se.aux60;
        fireCenter = fCell;
        std::string dummyArmy;
        fireOwner = (se.owner >= 0 && se.owner < 8)
                        ? static_cast<unsigned>(std::clamp(resolveNativeOwner(se.owner, dummyArmy), 0, 7))
                        : 0u;
        if (se.sourceCreatureId >= 0) {
          if (const auto sit = pe32IdToSlot.find(static_cast<std::uint32_t>(se.sourceCreatureId));
              sit != pe32IdToSlot.end()) {
            fireSource = sit->second;
          }
        }
      }
      if (et == 45u) {
        if (!fireHasEt45 || se.anim.frameIndex > fireBestFrame)
          fireBestFrame = se.anim.frameIndex;
        fireHasEt45 = true;
      } else if (se.remainingTicks >= 0) {
        fireMinEt44Rem = std::min(fireMinEt44Rem, static_cast<unsigned>(se.remainingTicks));
      }
      continue;
    }
    // Collect in-flight Super Fireball (62) / Nova (89) ET 44/45 BlastWave cells
    // into a single persistentZone + cachedSuperFireballWaves grid so remaining
    // outer blast rings deal exact saved power on their exact PE32 ticks.
    if ((et == 44u || et == 45u) && (spellId == 62u || spellId == 89u)) {
      recordSavedBlastSlot(10u);
      hasSuperBlastWave = true;
      superBlastSpellId = spellId;
      const auto sbCell = clampSavedTileToArena(config, dims, se.tileX, se.tileY, se.tileZ);
      superBlastCells.push_back({sbCell, se.aux60, et, se.remainingTicks, se.anim.frameIndex});
      const bool betterCenter =
          (se.aux60 > superBlastBestPower) ||
          (se.aux60 == superBlastBestPower && et == 45u &&
           (!superBlastHasEt45 || se.anim.frameIndex > superBlastBestFrame));
      if (betterCenter) {
        superBlastBestPower = se.aux60;
        superBlastCenter = sbCell;
        std::string dummyArmy;
        superBlastOwner =
            (se.owner >= 0 && se.owner < 8)
                ? static_cast<unsigned>(std::clamp(resolveNativeOwner(se.owner, dummyArmy), 0, 7))
                : 0u;
        if (se.sourceCreatureId >= 0) {
          if (const auto sit = pe32IdToSlot.find(static_cast<std::uint32_t>(se.sourceCreatureId));
              sit != pe32IdToSlot.end()) {
            superBlastSource = sit->second;
          }
        }
      }
      if (et == 45u) {
        if (!superBlastHasEt45 || se.anim.frameIndex > superBlastBestFrame)
          superBlastBestFrame = se.anim.frameIndex;
        superBlastHasEt45 = true;
      } else if (se.remainingTicks >= 0) {
        superBlastMinEt44Rem =
            std::min(superBlastMinEt44Rem, static_cast<unsigned>(se.remainingTicks));
      }
      continue;
    }
    // Collect in-flight Bury (38) ET 44/45 [ANI_51] blast-wave sparkle cells for
    // visual restoration in EncounterScene, and restore Disenchant (43) nodes in
    // exact saved slot order into wiz.disenchantNodes (which EncounterScene seeds
    // with [ANI_48]).
    if ((et == 44u || et == 45u) && (spellId == 38u || spellId == 43u)) {
      recordSavedBlastSlot(spellId == 38u ? 16u : 14u);
      const auto bCell = clampSavedTileToArena(config, dims, se.tileX, se.tileY, se.tileZ);
      if (spellId == 38u && savedBlastSparkles.size() < 2500u &&
          (et == 44u || se.anim.frameIndex < 24u)) {
        CampaignMissionCheckpoint::SavedBlastSparkle sp;
        sp.cell = {bCell.x, bCell.y, bCell.z};
        // Exact Chaos.exe Effect::Render (0x004f9331..0x004f936e): ET 44/45 stores
        // tile-corner fine coords (tileX*32, tileY*32, tileZ*16) and projects relative
        // to visit->anchorY (session_compose_entities.cpp subtracts 16px for ET 45).
        const int baseFx = (se.fineX != 0) ? se.fineX : (bCell.x * 32);
        const int baseFy = (se.fineY != 0) ? se.fineY : (bCell.y * 32);
        const int baseFz = (se.fineZ != 0) ? se.fineZ : (bCell.z * 16);
        sp.fine = {
            static_cast<int>(wrapSub(baseFx, spanFx)),
            static_cast<int>(wrapSub(baseFy, spanFy)),
            std::clamp(baseFz, 0, maxFz)};
        // Exact Chaos.exe 0x004970e0 case 0x2c: decrements remainingTicks and transitions
        // to ET 45 (Anim::Start) when old remainingTicks < 1, so rem=0 starts on savTick+1
        // (delayTicks = rem + 1).
        sp.delayTicks =
            (et == 44u)
                ? static_cast<std::uint32_t>(std::clamp(se.remainingTicks + 1, 1, 65))
                : 0u;
        sp.startFrame = (et == 45u) ? se.anim.frameIndex : 0u;
        savedBlastSparkles.push_back(sp);
      }
      if (spellId == 38u && wiz.holyWaterNodes.size() < 4096u) {
        // Exact Chaos.exe 0x0048d461 -> ET 44 -> ET 45 (ANI_51 event 2 at frame 13)
        // -> 0x0048d39b MR roll + Bury + SFX 731 (matches spell_catalog_delivery_tick.cpp:1355
        // and Disenchant spellId == 43u below).
        bool stillPending = true;
        unsigned fireTick = savTick + 1u;
        if (et == 45u) {
          const unsigned f = se.anim.frameIndex;
          if (f >= 13u)
            stillPending = false;
          else
            fireTick = savTick + (13u - f);
        } else {
          const unsigned rem =
              se.remainingTicks >= 0 ? static_cast<unsigned>(se.remainingTicks) : 0u;
          fireTick = savTick + rem + 1u + 13u;
        }
        if (stillPending) {
          unsigned srcSlot = UINT32_MAX;
          if (se.sourceCreatureId >= 0) {
            if (const auto sit =
                    pe32IdToSlot.find(static_cast<std::uint32_t>(se.sourceCreatureId));
                sit != pe32IdToSlot.end()) {
              srcSlot = sit->second;
            }
          }
          wiz.holyWaterNodes.push_back({fireTick, bCell, se.aux60, srcSlot});
        }
      }
      if (spellId == 43u) {
        unsigned fireTick = savTick + 1u;
        if (et == 45u) {
          const unsigned f = se.anim.frameIndex;
          if (f >= 13u)
            continue; // Already fired on or before savTick.
          fireTick = savTick + (13u - f);
        } else {
          const unsigned rem = se.remainingTicks >= 0 ? static_cast<unsigned>(se.remainingTicks) : 0u;
          fireTick = savTick + rem + 13u;
        }
        std::string dummyArmy;
        const unsigned dOwner =
            (se.owner >= 0 && se.owner < 8)
                ? static_cast<unsigned>(std::clamp(resolveNativeOwner(se.owner, dummyArmy), 0, 7))
                : 0u;
        if (wiz.disenchantNodes.size() < 16384u)
          wiz.disenchantNodes.push_back({fireTick, bCell, se.aux60, dOwner});
      }
      continue;
    }
    // Restore in-flight creature ballistic projectile (ET 4/5, SPELL 93..102) directly into
    // c.native.projectiles with exact Chaos.exe origin, float velocity, and flightTick.
    if ((et == 4u || et == 5u) && spellId >= 93u && spellId <= 102u) {
      cs::NativeCreatureProjectile *prSlot = nullptr;
      for (auto &pr : c.native.projectiles) {
        if (!pr.active) {
          prSlot = &pr;
          break;
        }
      }
      if (!prSlot && c.native.projectiles.size() < 64u) {
        c.native.projectiles.emplace_back();
        prSlot = &c.native.projectiles.back();
      }
      if (prSlot) {
        std::string dummyArmy;
        const int pOwner =
            (se.owner >= 0 && se.owner < 8) ? resolveNativeOwner(se.owner, dummyArmy) : 0;
        unsigned srcSlot = 0u;
        if (se.sourceCreatureId >= 0) {
          if (const auto sit = pe32IdToSlot.find(static_cast<std::uint32_t>(se.sourceCreatureId));
              sit != pe32IdToSlot.end()) {
            srcSlot = sit->second;
          }
        }
        unsigned tgtSlot = UINT32_MAX;
        if (se.targetCreatureId >= 0) {
          if (const auto tit = pe32IdToSlot.find(static_cast<std::uint32_t>(se.targetCreatureId));
              tit != pe32IdToSlot.end()) {
            tgtSlot = tit->second;
          }
        }
        int dmg = 6;
        unsigned dmgKind = 0u; // physical
        if (spellId == 99u) {
          dmg = 20;
          dmgKind = 1u; // fire
        } else if (spellId == 98u || spellId == 100u || spellId == 102u) {
          dmg = 20;
          dmgKind = 2u; // magic
        }
        if (srcSlot < c.world.creatures.size() && tgtSlot < c.world.creatures.size()) {
          const auto &att = c.world.creatures[srcSlot];
          const auto &tgt = c.world.creatures[tgtSlot];
          if (att.ai.type < profile.native.types.size() &&
              tgt.ai.type < profile.native.types[att.ai.type].lrc.size()) {
            const int rawLrc = profile.native.types[att.ai.type].lrc[tgt.ai.type];
            if (rawLrc > 0)
              dmg = rawLrc;
          }
        }
        const unsigned uFx = wrapSub(se.fineX, spanFx);
        const unsigned uFy = wrapSub(se.fineY, spanFy);
        const unsigned uFz = static_cast<unsigned>(std::clamp(se.fineZ, 0, maxFz));
        const unsigned cx = uFx >> 5;
        const unsigned cy = uFy >> 5;
        const unsigned cz = uFz >> 4;
        const unsigned dFx = wrapSub(se.dstFineX, spanFx);
        const unsigned dFy = wrapSub(se.dstFineY, spanFy);
        const unsigned dFz = static_cast<unsigned>(std::clamp(se.dstFineZ, 0, maxFz));
        const unsigned speed =
            (spellId < wiz.spells.size() && wiz.spells[spellId].speed > 0)
                ? static_cast<unsigned>(std::clamp(wiz.spells[spellId].speed, 4, 64))
                : (spellId == 94u ? 16u : 28u);
        const unsigned rangeTiles =
            (spellId < wiz.spells.size() && wiz.spells[spellId].range > 0)
                ? static_cast<unsigned>(wiz.spells[spellId].range)
                : 12u;
        const unsigned nextGen = prSlot->generation + 1u;
        *prSlot = {};
        prSlot->active = true;
        prSlot->generation = nextGen ? nextGen : 1u;
        prSlot->spell = spellId;
        prSlot->attacker = srcSlot;
        prSlot->target = tgtSlot;
        prSlot->owner = pOwner;
        prSlot->damage = dmg;
        prSlot->damageKind = dmgKind;
        prSlot->remaining = 48u;
        prSlot->placement.active = true;
        prSlot->placement.initialized = true;
        prSlot->placement.type = et;
        prSlot->placement.next = mnm::reconstruction::NoEffect;
        prSlot->placement.units = {uFx, uFy, uFz};
        prSlot->placement.position = {cx, cy, cz};
        prSlot->placement.initialPosition = {cx, cy, cz};
        prSlot->placement.sentinels.fill(0xffffffffu);
        prSlot->placement.cell =
            (cz * static_cast<unsigned>(dims.y) + cy) * static_cast<unsigned>(dims.x) + cx;
        prSlot->placement.parameters[0] = uFx;
        prSlot->placement.parameters[1] = uFy;
        prSlot->placement.parameters[2] = uFz;
        prSlot->placement.parameters[3] = dFx;
        prSlot->placement.parameters[4] = dFy;
        prSlot->placement.parameters[5] = dFz;
        prSlot->placement.parameters[6] = srcSlot;
        prSlot->placement.parameters[7] = tgtSlot;
        prSlot->placement.parameters[8] = 73u;
        prSlot->placement.parameters[9] = speed;
        prSlot->placement.parameters[13] = static_cast<std::uint32_t>(se.aux60);
        prSlot->placement.parameters[14] = static_cast<std::uint32_t>(se.originY64);
        prSlot->placement.parameters[15] = static_cast<std::uint32_t>(se.originZ68);
        prSlot->placement.parameters[16] = se.velBits6c[0];
        prSlot->placement.parameters[17] = se.velBits6c[1];
        prSlot->placement.parameters[18] = se.velBits6c[2];
        prSlot->placement.parameters[19] = static_cast<std::uint32_t>(std::max(0, se.frame78));
        prSlot->placement.parameters[20] = rangeTiles * 32u;
        if (se.effectId >= 125u)
          prSlot->placement.parameters[kPe32ProjectileEffSlotParam] = (se.effectId - 125u) + 1u;
        prSlot->placement.parameters[58] = savTick;
        prSlot->movement.movement.motion.previousUnits = prSlot->placement.units;
        prSlot->movement.movement.previousPosition = prSlot->placement.position;
        if (prSlot->placement.cell < c.native.cells.size())
          prSlot->movement.movement.terrain = c.native.cells[prSlot->placement.cell].kind;
        ++report.restoredActiveEffects;
      }
      continue;
    }
    // Restore in-flight Magic Sphere (ET 3, SPELL 73) non-extended projectile.
    if (et == 3u && spellId == 73u) {
      const unsigned cap = std::max<unsigned>(128u, wiz.effectCapacity);
      cs::NativeWizardEffect *slotPtr = nullptr;
      if (se.effectId >= 125u && (se.effectId - 125u) < cap) {
        const unsigned pe32Idx = se.effectId - 125u;
        while (wiz.effects.size() <= pe32Idx && wiz.effects.size() < cap) {
          wiz.effects.emplace_back();
          if (wiz.effectCapacity < wiz.effects.size())
            wiz.effectCapacity = static_cast<unsigned>(wiz.effects.size());
        }
        if (pe32Idx < wiz.effects.size() && !wiz.effects[pe32Idx].active)
          slotPtr = &wiz.effects[pe32Idx];
      }
      if (!slotPtr)
        slotPtr = allocEffectSlot();
      if (!slotPtr)
        break;
      std::string dummyArmy;
      unsigned srcSlot = 0u;
      bool hasSrcSlot = false;
      if (se.sourceCreatureId >= 0) {
        if (const auto sit = pe32IdToSlot.find(static_cast<std::uint32_t>(se.sourceCreatureId));
            sit != pe32IdToSlot.end()) {
          srcSlot = sit->second;
          hasSrcSlot = true;
        }
      }
      // Exact Chaos.exe 0x00488402: Effect+0x50 (se.owner) stores the live step-speed
      // iteration count for ET 3 (decremented on ricochets), NOT the army owner.
      int pOwner = (hasSrcSlot && srcSlot < c.world.creatures.size())
                       ? c.world.creatures[srcSlot].ai.owner
                       : 0;
      if (se.armyOwner212 >= 0 && se.armyOwner212 < 8)
        pOwner = resolveNativeOwner(se.armyOwner212, dummyArmy);
      unsigned tgtSlot = UINT32_MAX;
      if (se.targetCreatureId >= 0) {
        if (const auto tit = pe32IdToSlot.find(static_cast<std::uint32_t>(se.targetCreatureId));
            tit != pe32IdToSlot.end()) {
          tgtSlot = tit->second;
        }
      }
      const unsigned uFx = wrapSub(se.fineX, spanFx);
      const unsigned uFy = wrapSub(se.fineY, spanFy);
      const unsigned uFz = static_cast<unsigned>(std::clamp(se.fineZ, 0, maxFz));
      const unsigned lFx = wrapSub(se.launchOrigin1de[0], spanFx);
      const unsigned lFy = wrapSub(se.launchOrigin1de[1], spanFy);
      const unsigned lFz = static_cast<unsigned>(std::clamp(se.launchOrigin1de[2], 0, maxFz));
      const unsigned dFx = wrapSub(se.dstFineX, spanFx);
      const unsigned dFy = wrapSub(se.dstFineY, spanFy);
      const unsigned dFz = static_cast<unsigned>(std::clamp(se.dstFineZ, 0, maxFz));
      const bool hasRay = !(lFx == dFx && lFy == dFy && lFz == dFz);
      if (hasRay || !(uFx == dFx && uFy == dFy && uFz == dFz)) {
        cs::NativeWizardEffect ef{};
        ef.active = true;
        ef.generation = slotPtr->generation + 1u;
        ef.spell = 73u;
        ef.projectile.source = ef.projectile.attacker = srcSlot;
        ef.projectile.target = tgtSlot;
        ef.projectile.attribution = static_cast<unsigned>(std::clamp(pOwner, 0, 7));
        ef.projectile.remaining =
            (se.remainingTicks > 0 && se.remainingTicks <= 1000000)
                ? static_cast<unsigned>(se.remainingTicks)
                : 60u;
        // Exact Chaos.exe ET 3 (Magic Sphere): the Bresenham ray direction is defined
        // by launchOrigin (+0x1de) -> dstFine (+0x0c), NOT currentFine -> dstFine
        // (an in-flight orb that has already passed dstFine continues along the same ray).
        std::array<std::uint32_t, 63> input{};
        input[0] = hasRay ? lFx : uFx;
        input[1] = hasRay ? lFy : uFy;
        input[2] = hasRay ? lFz : uFz;
        input[3] = dFx;
        input[4] = dFy;
        input[5] = dFz;
        input[6] = srcSlot;
        input[7] = tgtSlot;
        input[8] = 73u;
        input[9] = (se.owner > 0 && se.owner <= 128)
                       ? static_cast<unsigned>(se.owner)
                       : ((73u < wiz.spells.size() && wiz.spells[73].speed > 0)
                              ? static_cast<unsigned>(wiz.spells[73].speed)
                              : 16u);
        initializeType3Projectile(c, input, ef.placement, ef.movement.movement);
        if (se.hasTrajectory128)
          ef.movement.movement.motion.trajectory.words = se.trajectory128;
        if (se.accDist1ce > 0)
          ef.movement.movement.motion.changes = static_cast<std::uint32_t>(se.accDist1ce);
        const unsigned curCx = uFx >> 5;
        const unsigned curCy = uFy >> 5;
        const unsigned curCz = uFz >> 4;
        ef.placement.units = {uFx, uFy, uFz};
        ef.placement.parameters[0] = uFx;
        ef.placement.parameters[1] = uFy;
        ef.placement.parameters[2] = uFz;
        ef.placement.position = {curCx, curCy, curCz};
        ef.placement.initialPosition = {curCx, curCy, curCz};
        ef.placement.cell =
            (curCz * static_cast<unsigned>(dims.y) + curCy) * static_cast<unsigned>(dims.x) + curCx;
        ef.movement.movement.motion.previousUnits = ef.placement.units;
        ef.movement.movement.previousPosition = ef.placement.position;
        if (ef.placement.cell < c.native.cells.size())
          ef.movement.movement.terrain = c.native.cells[ef.placement.cell].kind;
        ef.placement.parameters[22] = lFx;
        ef.placement.parameters[23] = lFy;
        ef.placement.parameters[24] = lFz;
        ef.placement.parameters[25] = 1u;
        if (wiz.projectileAsset < profile.native.animation.size()) {
          const auto &ani = profile.native.animation[wiz.projectileAsset];
          if (wiz.projectileSequence + 1u < ani.starts.size()) {
            const unsigned first = ani.starts[wiz.projectileSequence];
            const unsigned last = ani.starts[wiz.projectileSequence + 1u];
            if (first < last && last <= ani.records.size() && ani.records[last - 1u].opcode == 6u) {
              std::vector<assets::AnimationRecord> recs(
                  ani.records.begin() + first, ani.records.begin() + last);
              mnm::reconstruction::NoCdAnimationController player(recs);
              player.start(false);
              ef.animationAsset = wiz.projectileAsset;
              ef.animationSequence = wiz.projectileSequence;
              ef.animation = player.state();
            }
          }
        }
        *slotPtr = std::move(ef);
        ++report.restoredActiveEffects;
      }
      continue;
    }
    if ((et == 76u || et == 77u) && (spellId == 41u || spellId == 42u)) {
      // Non-extended Cure (41, ET 77 / 0x4d) / Blood Lust (42, ET 76 / 0x4c, Chaos.exe 0x0048c48c)
      // swirl (Effects3.ani seq 14 / 12): restores exact NoCdAnimationController pc from
      // se.anim.frameIndex so WizardFrame::cure / bloodLust fires on the exact tick when
      // animate(e) hits opcode 6.
      const unsigned cap = std::max<unsigned>(128u, wiz.effectCapacity);
      cs::NativeWizardEffect *slotPtr = nullptr;
      if (se.effectId >= 125u && (se.effectId - 125u) < cap) {
        const unsigned pe32Idx = se.effectId - 125u;
        while (wiz.effects.size() <= pe32Idx && wiz.effects.size() < cap) {
          wiz.effects.emplace_back();
          if (wiz.effectCapacity < wiz.effects.size())
            wiz.effectCapacity = static_cast<unsigned>(wiz.effects.size());
        }
        if (pe32Idx < wiz.effects.size() && !wiz.effects[pe32Idx].active)
          slotPtr = &wiz.effects[pe32Idx];
      }
      if (!slotPtr)
        slotPtr = allocEffectSlot();
      if (!slotPtr)
        break;
      std::string dummyArmy;
      int nativeOwner = 0;
      if (se.armyOwner212 >= 0 && se.armyOwner212 < 8)
        nativeOwner = resolveNativeOwner(se.armyOwner212, dummyArmy);
      else if (se.owner >= 0 && se.owner < 8)
        nativeOwner = resolveNativeOwner(se.owner, dummyArmy);
      unsigned srcSlot = 0u;
      if (se.sourceCreatureId >= 0) {
        if (const auto it = pe32IdToSlot.find(static_cast<std::uint32_t>(se.sourceCreatureId));
            it != pe32IdToSlot.end()) {
          srcSlot = it->second;
        }
      }
      unsigned tgtSlot = srcSlot;
      if (se.targetCreatureId >= 0) {
        if (const auto tit = pe32IdToSlot.find(static_cast<std::uint32_t>(se.targetCreatureId));
            tit != pe32IdToSlot.end()) {
          tgtSlot = tit->second;
        }
      }
      const unsigned animAsset = (spellId == 41u) ? wiz.cureAsset : wiz.bloodLustAsset;
      const unsigned animSeq = (spellId == 41u) ? wiz.cureSequence : wiz.bloodLustSequence;
      if (animAsset < profile.native.animation.size()) {
        const auto &ani = profile.native.animation[animAsset];
        if (animSeq + 1u < ani.starts.size()) {
          const unsigned first = ani.starts[animSeq];
          const unsigned last = ani.starts[animSeq + 1u];
          if (first < last && last <= ani.records.size() &&
              ani.records[last - 1u].opcode == 6u) {
            std::vector<assets::AnimationRecord> recs(
                ani.records.begin() + first, ani.records.begin() + last);
            mnm::reconstruction::NoCdAnimationController player(recs);
            player.start(false);
            auto st = player.state();
            const std::size_t pc =
                std::min<std::size_t>(se.anim.frameIndex, recs.size() - 1u);
            st.forward.active = true;
            st.forward.elapsed = 0u;
            st.forward.delay = 0u;
            st.forward.repeats = 0u;
            std::optional<std::size_t> disp;
            if (recs[0].opcode == 0u && recs[0].argument >= 0)
              disp = 0u;
            for (std::size_t k = 0u; k < pc; ++k) {
              if (recs[k].opcode == 0u && recs[k].argument >= 0)
                disp = k;
              else if (recs[k].opcode == 1u)
                st.forward.delay = static_cast<std::uint32_t>(std::max(0, recs[k].argument));
              else if (recs[k].opcode == 2u)
                st.forward.repeats = static_cast<std::uint32_t>(std::max(0, recs[k].argument));
            }
            st.forward.pc = pc;
            st.forward.displayedRecord = disp;

            cs::NativeWizardEffect ef{};
            ef.active = true;
            ef.generation = slotPtr->generation + 1u;
            ef.spell = spellId;
            ef.cure.type = 77u;
            ef.cure.spell = spellId;
            ef.cure.source = srcSlot;
            ef.cure.target = tgtSlot;
            ef.cure.deliveryMode = 0u;
            ef.cure.attribution = static_cast<unsigned>(std::clamp(nativeOwner, 0, 7));
            ef.cure.position = {se.fineX, se.fineY, se.fineZ};
            ef.animationAsset = animAsset;
            ef.animationSequence = animSeq;
            ef.animation = st;
            *slotPtr = std::move(ef);
            ++report.restoredActiveEffects;
          }
        }
      }
      continue;
    }
    if (et == 25u || et == 26u) {
      spellId = 33u; // Gooey Blob warmup (ET 25) or active cell (ET 26)
      extKind = cs::NativeExtendedEffectKind::persistentZone;
    } else if (et == 2u && (spellId == 71u || spellId == 62u || spellId == 89u)) {
      extKind = cs::NativeExtendedEffectKind::areaProjectile;
    } else if (et == 14u) {
      spellId = 58u; // Fire active cell
      extKind = cs::NativeExtendedEffectKind::persistentZone;
    } else if (et == 33u && spellId == 65u) {
      // Pestilence totem (SPELL_65) dispatches through tickPestilenceZone (persistentZone).
      extKind = cs::NativeExtendedEffectKind::persistentZone;
    } else if (et == 33u && (spellId == 69u || spellId == 70u ||
                             spellId == 91u || spellId == 92u)) {
      extKind = cs::NativeExtendedEffectKind::totem;
    } else if ((et == 67u || et == 68u) && spellId == 46u) {
      extKind = cs::NativeExtendedEffectKind::targetedBuff;
    } else if (et == 72u && spellId == 82u) {
      extKind = cs::NativeExtendedEffectKind::targetedBuff;
    } else if (et == 51u || et == 52u) {
      spellId = 78u;
      extKind = cs::NativeExtendedEffectKind::targetedBuff;
    } else if (et == 30u && spellId > 0u && spellId < wiz.spells.size()) {
      extKind = cs::NativeExtendedEffectKind::castDelivery;
    } else if (et == 31u && (spellId == 88u || spellId == 34u)) {
      extKind = cs::NativeExtendedEffectKind::bombardment;
    } else if ((et == 35u || et == 36u || et == 37u) && spellId == 34u) {
      extKind = cs::NativeExtendedEffectKind::lightning;
    } else if ((et == 6u || et == 5u) && isLiveBallisticEt6Spell(spellId)) {
      extKind = cs::NativeExtendedEffectKind::castDelivery;
    } else if (et == 7u && (spellId == 46u || spellId == 54u || spellId == 44u ||
                            spellId == 86u || spellId == 89u)) {
      extKind = cs::NativeExtendedEffectKind::castDelivery;
    } else if (et == 21u) {
      // Exact Chaos.exe ET 0x15 (FXA_21 Lightning, LightSourceDiameter = 10):
      // restore active lightning bolt effect so [FXA_21]'s diameter-10 dynamic
      // terrain light stays synchronized with restored 0x004e0fd0 (records-40)
      // 3D lightning segments across .sav loads / visual re-anchors.
      if (spellId != 72u && spellId != 87u && spellId != 88u && spellId != 100u)
        spellId = 72u;
      extKind = cs::NativeExtendedEffectKind::lightning;
    } else if (et == 69u) {
      // Exact Chaos.exe ET 69 (persistent shield/aura slot holder, e.g. SPELL_81):
      // keep slot occupied so subsequent EffectManager::Alloc (e.g. ET 35 Meteors
      // below ET 31) cannot recycle this live slot.
      if (spellId == 0u)
        spellId = 81u;
      extKind = cs::NativeExtendedEffectKind::terrainEdit;
    } else if (et == 23u) {
      // Exact Chaos.exe ET 0x17 (falling collapsed terrain block, 0x00496827 / 0x0049a0d1):
      spellId = 38u;
      extKind = cs::NativeExtendedEffectKind::terrainEdit;
    } else if (et == 60u || et == 85u || et == 49u || et == 88u || et == 19u ||
               et == 17u || et == 38u) {
      // Exact Chaos.exe ET 0x3c (persistent world-object animation, 0x00499332),
      // ET 0x55 (collapsed terrain debris animation, 0x00499d5f), ET 0x31 (Tangle
      // Vine blocking wall tile, 0x0049811e), ET 0x58 (artifact pickup flash,
      // 0x004986ca), ET 0x13 (projectile trail, 0x004983e9), ET 0x11 (Place of
      // Power permanent ambient slot), and ET 0x26 (eatFood floating icon): hold
      // their exact EffectManager slot so subsequent EffectManager::Alloc preserves
      // exact slot order. Use catalog spell 38u.
      spellId = 38u;
      extKind = cs::NativeExtendedEffectKind::terrainEdit;
    } else if (et == 22u) {
      // Exact Chaos.exe ET 0x16 (FXA_22 WIZARD_DIE, LightSourceDiameter = 10):
      // restore active wizard-death explosion slot (hopsRemaining = 22u, matching
      // combat_damage.cpp:696) so [FXA_22] dynamic terrain light, Effects9.ani burst,
      // and ET 71 firework PRNG cadence stay aligned across .sav loads / re-anchors.
      spellId = 38u;
      extKind = cs::NativeExtendedEffectKind::terrainEdit;
    } else if (et == 56u && spellId == 35u) {
      // Exact Chaos.exe ET 0x38 (SPELL_35 Tangle Seed / Tangle Vine):
      // restore germination fuse countdown (remaining1d2) so it sprouts on the exact tick.
      extKind = cs::NativeExtendedEffectKind::persistentZone;
    } else if (et == 40u && spellId == 35u) {
      // Exact Chaos.exe ET 0x28 (SPELL_35 Tangle Seed glow, 0x00498dfd): holds its
      // EffectManager slot until the parent ET 56 Tangle Seed fuse expires.
      extKind = cs::NativeExtendedEffectKind::terrainEdit;
    } else if ((spellId == 35u || spellId == 75u || spellId == 76u || spellId == 77u) &&
               et != 6u && et != 7u && et != 30u && et != 8u && et != 13u &&
               et != 17u && et != 40u && et != 44u && et != 45u && et != 56u) {
      extKind = cs::NativeExtendedEffectKind::persistentZone;
    } else {
      continue;
    }

    const auto cell = clampSavedTileToArena(config, dims, se.tileX, se.tileY, se.tileZ);
    if (et == 26u) {
      linkGooeyObject(cell);
    } else if (et == 25u) {
      const std::size_t idx =
          (static_cast<std::size_t>(cell.z) * static_cast<std::size_t>(dims.y) +
           static_cast<std::size_t>(cell.y)) *
              static_cast<std::size_t>(dims.x) +
          static_cast<std::size_t>(cell.x);
      if (idx < c.native.cells.size()) {
        c.native.cells[idx].flags |= 0x20u;
        ++c.native.cellEpoch;
      }
    }

    if (et != 5u && et != 6u && et != 7u && et != 17u && et != 19u && et != 23u &&
        et != 35u && et != 36u && et != 37u && et != 38u && et != 49u && et != 67u &&
        et != 68u && et != 72u && et != 88u &&
        !seenEffects.insert({et, spellId, cell.x, cell.y, cell.z}).second)
      continue;

    // Exact Chaos.exe EffectManager::Save/Load preserves exact slot indices
    // (effectId = 125 + index): restore each saved effect at its exact PE32
    // index when it fits in wiz.effects capacity so later EffectManager::Alloc
    // recycling and same-tick stepping (child slot > parent slot) match PE32.
    const unsigned cap = std::max<unsigned>(128u, wiz.effectCapacity);
    cs::NativeWizardEffect *slotPtr = nullptr;
    if (se.effectId >= 125u && (se.effectId - 125u) < cap) {
      const unsigned pe32Idx = se.effectId - 125u;
      while (wiz.effects.size() <= pe32Idx && wiz.effects.size() < cap) {
        wiz.effects.emplace_back();
        if (wiz.effectCapacity < wiz.effects.size())
          wiz.effectCapacity = static_cast<unsigned>(wiz.effects.size());
      }
      if (pe32Idx < wiz.effects.size() && !wiz.effects[pe32Idx].active)
        slotPtr = &wiz.effects[pe32Idx];
    }
    if (!slotPtr) {
      const unsigned desiredMinSlot =
          curSavedIdx < 120u ? static_cast<unsigned>(curSavedIdx) : 0u;
      slotPtr = allocEffectSlot(desiredMinSlot);
    }
    if (!slotPtr)
      break;
    std::string dummyArmy;
    unsigned srcSlot = 0u;
    bool hasSourceActor = false;
    if (se.sourceCreatureId >= 0) {
      if (const auto it = pe32IdToSlot.find(static_cast<std::uint32_t>(se.sourceCreatureId));
          it != pe32IdToSlot.end()) {
        srcSlot = it->second;
        hasSourceActor = true;
      }
    }
    int nativeOwner =
        (hasSourceActor && srcSlot < c.world.creatures.size())
            ? c.world.creatures[srcSlot].ai.owner
            : 0;
    // Exact Chaos.exe: Effect+0x212 (se.armyOwner212) is the authoritative PE32
    // army owner used by Guardian Totem (0x00490fbe), Pestilence (0x004909d0),
    // Fear/Lorelei (0x00490ab2), Scythian Bow (0x00491c18), and Judgement (0x00493a38).
    // Effect+0x50 (se.owner) is reused by ET 56 TangleVine for wing-chain hops.
    if (se.armyOwner212 >= 0 && se.armyOwner212 < 8)
      nativeOwner = resolveNativeOwner(se.armyOwner212, dummyArmy);
    else if (et != 56u && et != 2u && et != 25u && et != 26u &&
             se.owner >= 0 && se.owner < 8)
      nativeOwner = resolveNativeOwner(se.owner, dummyArmy);

    cs::NativeWizardEffect ef{};
    ef.active = true;
    ef.generation = slotPtr->generation + 1u;
    ef.spell = spellId;
    ef.placement.type = et;
    ef.placement.position = {
        static_cast<unsigned>(std::max(0, cell.x)),
        static_cast<unsigned>(std::max(0, cell.y)),
        static_cast<unsigned>(std::max(0, cell.z))};
    ef.placement.units = {
        static_cast<unsigned>(std::max(0, se.fineX)),
        static_cast<unsigned>(std::max(0, se.fineY)),
        static_cast<unsigned>(std::max(0, se.fineZ))};

    cs::NativeExtendedEffect ex{};
    ex.kind = extKind;
    ex.source = srcSlot < c.world.creatures.size() ? srcSlot : 0u;
    ex.target = UINT32_MAX;
    if (se.targetCreatureId >= 0) {
      if (const auto tit = pe32IdToSlot.find(static_cast<std::uint32_t>(se.targetCreatureId));
          tit != pe32IdToSlot.end()) {
        ex.target = tit->second;
      }
    }
    ex.owner = static_cast<unsigned>(std::clamp(nativeOwner, 0, 7));
    ex.origin = cell;
    ex.aim = cell;
    const auto *sp = (spellId < wiz.spells.size()) ? &wiz.spells[spellId] : nullptr;
    const auto *sm = (spellId < wiz.spellMeta.size()) ? &wiz.spellMeta[spellId] : nullptr;
    ex.radius = sm && sm->radius > 0u ? std::min<unsigned>(sm->radius, 32u) : 3u;
    ex.damage = sm ? std::clamp(sm->damage, 0, 100000) : 0;
    ex.strength = sm ? std::clamp(sm->strength, 0, 100000) : 0;
    const unsigned defaultRem =
        (sp && sp->duration > 0) ? static_cast<unsigned>(sp->duration) : 150u;
    ex.remainingTicks = (se.remainingTicks > 0 && se.remainingTicks <= 1000000)
                            ? static_cast<unsigned>(se.remainingTicks)
                            : defaultRem;
    if (et == 25u) {
      // Exact Chaos.exe ET 25 (GOOEY_BLOBSTART, 14-tick warmup before 0x004956b1):
      // appliedCount = 0; blooms into ET 26 after (14 - frameIndex) ticks.
      // Mark hopsRemaining = kPe32GooeyBlob2x2SiblingCount because .sav already
      // stores all expanded 2x2 sibling blobs individually.
      ex.appliedCount = 0u;
      ex.hopsRemaining = game::kPe32GooeyBlob2x2SiblingCount;
      ex.pulseInterval = (sm && sm->data1 > 0) ? static_cast<unsigned>(sm->data1) : 18u;
      const unsigned f = se.anim.frameIndex;
      ex.pulseCounter = (f < 13u) ? (13u - f) : 0u;
      // Exact Chaos.exe 0x0048acbc: Effect+0x50 (se.owner) stores initial duration.
      ef.placement.parameters[4] =
          (se.owner > 0 && se.owner <= 1000000) ? static_cast<unsigned>(se.owner)
                                              : ex.remainingTicks;
    } else if (et == 26u) {
      // Exact Chaos.exe ET 26 (GOOEY_BLOBNORM): already past warmup (appliedCount >= 1)
      // with pulse cadence Data1 (18 ticks).
      ex.appliedCount = 1u;
      ex.hopsRemaining = game::kPe32GooeyBlob2x2SiblingCount;
      ex.pulseInterval = (sm && sm->data1 > 0) ? static_cast<unsigned>(sm->data1) : 18u;
      // Exact Chaos.exe 0x00497d79: `mov eax,[esi+0x1d6]; test eax,eax; lea edx,[eax-1];
      // mov [esi+0x1d6],edx; jg skip; call 0x48b0f0`. Thus aux1d6 == 0 spreads on the
      // very next tick (pulseCounter == 0), NOT pulseInterval!
      ex.pulseCounter = (se.aux1d6 >= 0 && se.aux1d6 <= static_cast<std::int32_t>(ex.pulseInterval))
                            ? static_cast<unsigned>(se.aux1d6)
                            : ex.pulseInterval;
      ef.placement.parameters[4] =
          (se.owner > 0 && se.owner <= 1000000) ? static_cast<unsigned>(se.owner)
                                              : ex.remainingTicks;
    } else if (et == 67u && spellId == 46u) {
      // Exact Chaos.exe ET 67 (Gorgon Mask, Effects10.ani seq 0: event 2 at index 7,
      // stop at index 24).
      const unsigned f = se.anim.frameIndex;
      ex.resolved = (f >= 8u);
      ex.pulseCounter = (f < 8u) ? (7u - f) : 0u;
      ex.remainingTicks = (f < 24u) ? (24u - f) : 1u;
    } else if (et == 68u && spellId == 46u) {
      // Exact Chaos.exe ET 68 (Gorgon Stare beam, Effects5.ani seq 10: 10 frames before
      // event 2 at index 10, stop at index 17).
      const unsigned f = se.anim.frameIndex;
      ex.resolved = (f >= 11u);
      ex.pulseCounter = (f < 11u) ? (10u - f) : 0u;
      ex.remainingTicks = (f < 17u) ? (17u - f) : 1u;
    } else if (et == 72u && spellId == 82u) {
      // Exact Chaos.exe ET 72 (Haste swirl, Effects3.ani seq 11: 33 frames before stop at 33).
      const unsigned f = se.anim.frameIndex;
      ex.resolved = false;
      ex.pulseCounter = (f < 33u) ? (33u - f) : 0u;
      ex.remainingTicks = ex.pulseCounter + 2u;
    } else if (et == 18u && spellId == 76u) {
      // Exact Chaos.exe 0x00496844 / 0x004995da (ET 18 Terror, [ANI_50] Effects8.ani seq 0):
      // r=0 SET_SPEED(1) (2 ticks/frame), r=1..7 intro (pc=2..8), r=8 EVENT(2) (724 + resist),
      // r=9..45 outro (37 frames), r=46 STOP. Animation::Load resets elapsed = 0.
      const unsigned f = se.anim.frameIndex;
      ex.pulseInterval = 1u;
      if (f <= 8u) {
        ex.resolved = false;
        const unsigned ticksToEvent2 = (8u - f + 1u) * 2u;
        ex.pulseCounter = ticksToEvent2 > 0u ? (ticksToEvent2 - 1u) : 0u;
        ex.remainingTicks = (46u - f) * 2u + 1u;
      } else {
        ex.resolved = true;
        ex.pulseCounter = 0u;
        ex.remainingTicks = (f < 46u) ? ((46u - f) * 2u + 1u) : 1u;
      }
    } else if ((et == 51u || et == 52u) && spellId == 78u) {
      // Exact Chaos.exe 0x00498c69..0x00498cd5 (ET 51 firing / ET 52 hovering Scythian Bow):
      // sourceCreatureId (+0x44) is the equipped wizard, targetCreatureId (+0x48) is
      // the previously locked enemy (-1 if none), and remainingTicks (+0x1d2) is the
      // 30-tick scan countdown (fires 0x00491b30 when --remainingTicks <= 0 or > 30).
      // ET 51 finishes [ANI_44] (Effects2.ani seq 0, STOP at rec 13 after delay=5 at rec 11)
      // and transitions to ET 52 with +0x1d2 = 1 (scanning on the following tick).
      ex.resolved = true;
      ex.target = srcSlot;
      if (se.targetCreatureId >= 0) {
        if (const auto tit = pe32IdToSlot.find(static_cast<std::uint32_t>(se.targetCreatureId));
            tit != pe32IdToSlot.end()) {
          ef.placement.parameters[0] = tit->second + 1u;
        }
      }
      if (srcSlot < c.world.creatures.size()) {
        auto &wizActor = c.world.creatures[srcSlot];
        const unsigned bowRange = static_cast<unsigned>(
            std::max(1, sm && sm->damage > 0 ? sm->damage : 9));
        wizActor.rangedDistance = bowRange;
        wizActor.animationKind = 2u;
      }
      if (srcSlot < c.maintenance.size()) {
        // Exact Chaos.exe 0x0052007e..0x005200d6 (Creature::EquipWizardMode mode 2):
        // Scythian Bow sets creature+0x7cd=2 and +0x7d1=ET52 without setting +0x8c5,
        // so sc.status8c5 is 0 in .sav; arm status8c5 so advanceScythianBow() runs.
        if (c.maintenance[srcSlot].status8c5 == 0u)
          c.maintenance[srcSlot].status8c5 = 65535u;
        ex.remainingTicks = c.maintenance[srcSlot].status8c5;
      }
      if (srcSlot < c.execution.size()) {
        unsigned scanDelay = 1u;
        if (et == 51u) {
          // Exact Effects2.ani seq 0 remaining ticks after Anim::Load (elapsed=0) + 1 tick for ET 52 (+0x1d2=1).
          const unsigned f = se.anim.frameIndex;
          unsigned remAnim = 1u;
          if (f <= 1u) remAnim = 36u;
          else if (f <= 5u) remAnim = (6u - f) + 14u;
          else if (f <= 7u) remAnim = 14u;
          else if (f <= 10u) remAnim = (11u - f) + 6u;
          else remAnim = 6u;
          scanDelay = remAnim + 1u;
        } else {
          scanDelay =
              (se.remainingTicks >= 1 && se.remainingTicks <= 30)
                  ? static_cast<unsigned>(se.remainingTicks)
                  : 1u;
        }
        c.execution[srcSlot].rangedDeadline = savedWorld.counter + scanDelay;
      }
    } else if (et == 21u) {
      // Exact Chaos.exe 0x004970e0 case 0x15 (ET 21 LIGHTNING):
      // +0x1d2 (remainingTicks) counts down to 0, reloads to 1 (DAT_006bde91), and
      // decrements +0x1da (aux1da) on each flash; once aux1da == 0, fires 0x0048b0f0
      // (strike + 0x0048eb5a fire ignition + ET 14 Fire morph) on the next tick.
      ef.placement.active = true;
      if (se.worldX > 0 || se.worldY > 0 || se.worldZ > 0) {
        ef.placement.units = {
            static_cast<unsigned>(std::max(0, se.worldX)),
            static_cast<unsigned>(std::max(0, se.worldY)),
            static_cast<unsigned>(std::max(0, se.worldZ))};
      } else {
        ef.placement.units = {
            static_cast<unsigned>(std::max(0, cell.x) * 32 + 16),
            static_cast<unsigned>(std::max(0, cell.y) * 32 + 16),
            static_cast<unsigned>(std::max(0, cell.z) * 16 + 16)};
      }
      ex.origin = {cell.x, cell.y, std::max(0, dims.z - 1)};
      ex.aim = cell;
      if (se.aux1da > 0 || (se.aux1da == 0 && se.remainingTicks <= 1)) {
        const unsigned ticksToStrike =
            (se.aux1da > 0)
                ? (static_cast<unsigned>(std::max(0, se.remainingTicks)) +
                   2u * static_cast<unsigned>(se.aux1da))
                : 1u;
        ex.resolved = false;
        ex.hopsRemaining = (ex.target == UINT32_MAX) ? 1u : 0u;
        ex.pulseCounter = 0u;
        ex.pulseInterval = ticksToStrike;
        ex.remainingTicks = ticksToStrike + 2u;
      } else {
        ex.resolved = true;
        ex.remainingTicks =
            (se.remainingTicks > 0 && se.remainingTicks <= 60)
                ? static_cast<unsigned>(se.remainingTicks)
                : 3u;
        ex.pulseInterval = 6u;
        ex.pulseCounter = 6u;
      }
    } else if (et == 35u && spellId == 34u) {
      // Exact Chaos.exe ET 35 (in-flight Meteor descending at SPELL_34.Speed = 24 fineZ/tick):
      // restore exact fineZ into ex.strength and placement.units so tickMeteorEffect
      // continues descending seamlessly and impacts on the exact tick.
      const unsigned uFx = wrapSub(se.fineX, spanFx);
      const unsigned uFy = wrapSub(se.fineY, spanFy);
      const unsigned uFz = static_cast<unsigned>(std::clamp(se.fineZ, 0, maxFz));
      ef.placement.active = true;
      ef.placement.units = {uFx, uFy, uFz};
      ef.placement.position = {
          static_cast<unsigned>(std::clamp(cell.x, 0, std::max(0, dims.x - 1))),
          static_cast<unsigned>(std::clamp(cell.y, 0, std::max(0, dims.y - 1))),
          static_cast<unsigned>(std::clamp(static_cast<int>(uFz >> 4), 0, std::max(0, dims.z - 1)))};
      const unsigned fallSpeed =
          (34u < wiz.spells.size() && wiz.spells[34].speed > 0)
              ? static_cast<unsigned>(wiz.spells[34].speed)
              : 24u;
      ex.origin = {cell.x, cell.y, std::max(0, dims.z - 1)};
      ex.aim = {cell.x, cell.y, 0};
      ex.radius = 0u;
      ex.strength = static_cast<int>(uFz);
      ex.pulseInterval = 1u;
      ex.hopsRemaining = fallSpeed;
      ex.resolved = false;
      ex.remainingTicks = 64u;
    } else if ((et == 36u || et == 37u) && spellId == 34u) {
      // Exact Chaos.exe ET 36 (7-frame explosion, frees on t+8) / ET 37 (13-frame, frees on t+14):
      const unsigned uFx = wrapSub(se.fineX, spanFx);
      const unsigned uFy = wrapSub(se.fineY, spanFy);
      const unsigned uFz = static_cast<unsigned>(std::clamp(se.fineZ, 0, maxFz));
      ef.placement.active = true;
      ef.placement.units = {uFx, uFy, uFz};
      ef.placement.position = {
          static_cast<unsigned>(std::clamp(cell.x, 0, std::max(0, dims.x - 1))),
          static_cast<unsigned>(std::clamp(cell.y, 0, std::max(0, dims.y - 1))),
          static_cast<unsigned>(std::clamp(cell.z, 0, std::max(0, dims.z - 1)))};
      const unsigned totalFrames = (et == 37u) ? 14u : 8u;
      const unsigned f = se.anim.frameIndex;
      ex.resolved = true;
      ex.remainingTicks = (f < totalFrames) ? (totalFrames - f) : 1u;
    } else if (et == 31u) {
      // Exact Chaos.exe 0x004970e0 case 0x1f (ET 31 Storm Lightning 88 / Meteor Shower 34):
      // calls 0x0048b0f0 every tick, then decrements +0x1d2 (remainingTicks) and destroys
      // when old remainingTicks < 1 (so remainingTicks == 0 still ticks once).
      ex.remainingTicks =
          (se.remainingTicks >= 0 && se.remainingTicks <= 1000000)
              ? (static_cast<unsigned>(se.remainingTicks) + 1u)
              : defaultRem;
      ex.pulseInterval = (sm && sm->data1 > 0) ? static_cast<unsigned>(sm->data1) : 1u;
      ex.pulseCounter = 0u;
    } else if (et == 69u) {
      // Exact Chaos.exe 0x00494ab0 case 0x45 (ET 69 Judgement, Effects10.ani seq 1):
      // 43 ANI records total before opcode 6 destroys the effect and frees its slot.
      const unsigned f = se.anim.frameIndex;
      ex.resolved = true;
      ex.hopsRemaining = 69u;
      ex.pulseInterval = 1u;
      ex.remainingTicks = (f < 43u) ? (43u - f) : 1u;
    } else if (et == 23u) {
      // Exact Chaos.exe ET 0x17 (0x0049a0d1): falling collapsed terrain block.
      const unsigned uFx = wrapSub(se.fineX, spanFx);
      const unsigned uFy = wrapSub(se.fineY, spanFy);
      const unsigned uFz = static_cast<unsigned>(std::clamp(se.fineZ, 0, maxFz));
      ef.placement.active = true;
      ef.placement.type = 23u;
      ef.placement.parameters[0] = se.tileKind58;
      ef.placement.units = {uFx, uFy, uFz};
      ef.placement.position = {
          static_cast<unsigned>(std::clamp(cell.x, 0, std::max(0, dims.x - 1))),
          static_cast<unsigned>(std::clamp(cell.y, 0, std::max(0, dims.y - 1))),
          static_cast<unsigned>(std::clamp(static_cast<int>(uFz >> 4), 0, std::max(0, dims.z - 1)))};
      unsigned collapseWeight = 0u;
      if (se.tileKind58 < profile.native.terrain.size()) {
        const auto *raw = reinterpret_cast<const std::uint8_t *>(
            &profile.native.terrain[se.tileKind58]);
        const std::uint32_t h =
            static_cast<std::uint32_t>(raw[0x80]) |
            (static_cast<std::uint32_t>(raw[0x81]) << 8u) |
            (static_cast<std::uint32_t>(raw[0x82]) << 16u) |
            (static_cast<std::uint32_t>(raw[0x83]) << 24u);
        // Exact Chaos.exe 0x004e119b: shl eax, 2 -> h * 4 quarter-Z layers (each 8 bytes).
        const unsigned layers = std::min<unsigned>(4u, h * 4u);
        for (unsigned bi = 0u; bi < layers * 8u; ++bi) {
          unsigned byteVal = raw[bi];
          while (byteVal != 0u) {
            collapseWeight += byteVal & 1u;
            byteVal >>= 1u;
          }
        }
      }
      ex.source = UINT32_MAX;
      ex.target = UINT32_MAX;
      ex.owner = 0u;
      ex.origin = cell;
      ex.aim = {cell.x, cell.y, std::clamp(static_cast<int>(uFz >> 4), 0, std::max(0, dims.z - 1))};
      ex.resolved = true;
      ex.radius = 0x17u;
      ex.damage = static_cast<int>(collapseWeight);
      ex.strength = static_cast<int>(uFz);
      ex.appliedCount = se.gravityArmed222 != 0u ? 1u : 0u;
      ex.pulseCounter = se.fallSpeed226;
      ex.pulseInterval = 1u;
      ex.remainingTicks = 256u;
    } else if (et == 60u || et == 85u || et == 49u || et == 88u || et == 19u ||
               et == 17u || et == 38u) {
      ef.placement.active = true;
      ef.placement.type = et;
      ex.source = UINT32_MAX;
      ex.target = UINT32_MAX;
      ex.owner = 0u;
      ex.origin = cell;
      ex.aim = cell;
      ex.resolved = true;
      ex.hopsRemaining = et;
      ex.pulseInterval = 1u;
      if (et == 49u) {
        ex.remainingTicks =
            se.remainingTicks > 0 ? static_cast<unsigned>(se.remainingTicks) : 1u;
      } else if (et == 88u) {
        const unsigned objType = se.spellId >= 0 ? static_cast<unsigned>(se.spellId) : 0u;
        unsigned pickupTicks = 26u;
        if (objType == 29u || objType == 35u)
          pickupTicks = 30u;
        else if (objType == 0u || (objType >= 120u && objType <= 122u))
          pickupTicks = 27u;
        else if (objType == 21u)
          pickupTicks = 18u;
        else if (objType == 81u || objType == 83u || objType == 84u)
          pickupTicks = 1u;
        ex.remainingTicks =
            (pickupTicks > se.anim.frameIndex) ? (pickupTicks - se.anim.frameIndex) : 1u;
      } else if (et == 19u) {
        // Exact Chaos.exe ET 19 trail animation lengths: ANI_89 (SPELL_68 Sloth) = 5 frames
        // + stop (6 updates incl. start), ANI_40/76/77 (SPELL_93/94/96/98) = 7 frames + stop (8u).
        const unsigned trailLife = (se.spellId == 68) ? 6u : 8u;
        ex.remainingTicks =
            (trailLife > se.anim.frameIndex) ? (trailLife - se.anim.frameIndex) : 1u;
      } else if (et == 38u) {
        // Exact Chaos.exe 0x00498264..0x00498367 (ET 38 EAT_FOOD, Effects6.ani seq 171+foodId):
        // se.spellId is foodId (0..6), se.owner (+0x50) is heal per bite, se.sourceCreatureId
        // (+0x44) is eater. Compute exact remaining ticks after Anim::Load (elapsed=0) and
        // persist ActiveArtifactPickup in c.backend so Combat::advanceActivePickups heals on bites.
        const unsigned foodId =
            (se.spellId >= 0 && se.spellId <= 6) ? static_cast<unsigned>(se.spellId) : 0u;
        const unsigned f = se.anim.frameIndex;
        unsigned firstEventIdx = 14u;
        unsigned firstBiteTick = 20u;
        unsigned totalEvents = 4u;
        unsigned endTick = 62u;
        if (foodId == 1u || foodId == 4u || foodId == 6u) {
          firstEventIdx = 13u;
          firstBiteTick = 18u;
          endTick = 60u;
        } else if (foodId == 2u) {
          firstEventIdx = 12u;
          firstBiteTick = 17u;
          totalEvents = 5u;
          endTick = 71u;
        } else if (foodId == 3u) {
          firstEventIdx = 17u;
          firstBiteTick = 27u;
          endTick = 69u;
        } else if (foodId == 5u) {
          firstEventIdx = 1u;
          firstBiteTick = 2u;
          totalEvents = 0u;
          endTick = 2u;
        }
        unsigned bitesApplied = 0u;
        unsigned phaseTick = 0u;
        if (totalEvents > 0u) {
          if (f >= firstEventIdx) {
            const unsigned delta = f - firstEventIdx;
            const unsigned passedEvents = (delta + 1u) / 2u;
            bitesApplied = std::min<unsigned>(passedEvents, 4u);
            const unsigned remToNextEvent = (delta % 2u == 0u) ? 6u : 12u;
            const unsigned nextEventTick = firstBiteTick + passedEvents * 12u;
            phaseTick = (nextEventTick > remToNextEvent) ? (nextEventTick - remToNextEvent) : 0u;
          } else {
            // Still in intro frames before first EVENT(2)
            unsigned remBeforeFirst = 6u; // the frame immediately preceding firstEventIdx has delay=5
            if (f + 1u < firstEventIdx)
              remBeforeFirst += (firstEventIdx - 1u - f);
            phaseTick = (firstBiteTick > remBeforeFirst) ? (firstBiteTick - remBeforeFirst) : 0u;
          }
        }
        ex.remainingTicks = (endTick > phaseTick) ? (endTick - phaseTick) : 1u;
        if (hasSourceActor && srcSlot < c.world.creatures.size() && totalEvents > 0u &&
            phaseTick < endTick) {
          std::vector<ActiveArtifactPickup> pickups;
          std::uint64_t nextPickupId = 1u;
          combat_detail::loadPickupsFromBackend(c, pickups, nextPickupId);
          ActiveArtifactPickup pk{};
          pk.id = nextPickupId++;
          pk.kind = ArtifactPickupKind::eatFood;
          pk.phase = ArtifactPickupPhase::eating;
          pk.objectType = foodId;
          pk.magnitude = (se.owner > 0 && se.owner <= 1000)
                             ? static_cast<unsigned>(se.owner) * 4u
                             : 60u;
          pk.charges = 1u;
          pk.carrierSlot = srcSlot;
          pk.wizardSlot = (ex.target != UINT32_MAX && ex.target < c.world.creatures.size())
                              ? ex.target
                              : srcSlot;
          pk.owner = std::clamp(nativeOwner, 0, 7);
          pk.phaseTick = phaseTick;
          pk.totalTick = phaseTick;
          pk.bitesApplied = bitesApplied;
          pickups.push_back(pk);
          combat_detail::savePickupsToBackend(c, pickups, nextPickupId);
        }
      } else {
        ex.remainingTicks = 1000000u;
      }
    } else if (et == 56u && spellId == 35u && se.aux1da == 0 && se.aux58 < 0 &&
               se.remainingTicks > 0) {
      // Exact Chaos.exe 0x00467eed / 0x00498f30: ungerminated Tangle Seed has
      // heightStep (aux1da) == 0, wingDir (aux58) == -1, and fuse remainingTicks >= 1
      // (sprouted root vines have aux1da >= 1 and wing children have aux58 >= 0).
      const unsigned fuseRem = static_cast<unsigned>(se.remainingTicks);
      unsigned vineSrc = UINT32_MAX;
      if (se.sourceCreatureId >= 0) {
        if (const auto it = pe32IdToSlot.find(static_cast<std::uint32_t>(se.sourceCreatureId));
            it != pe32IdToSlot.end()) {
          vineSrc = it->second;
        }
      }
      ex.source = vineSrc;
      ex.target = UINT32_MAX;
      ex.owner = static_cast<unsigned>(std::clamp(nativeOwner, 0, 7));
      ex.origin = cell;
      ex.aim = cell;
      ex.radius = 2u;
      ef.placement.parameters[54] = 4u; // Exact Chaos.exe 0x00467eed Tangle Seed flag (+0x5c == 4)
      ex.damage = 0; // root vine (wingDir = -1 => damage = 0)
      ex.strength = (35u < wiz.spellMeta.size() && wiz.spellMeta[35].strength > 0)
                        ? wiz.spellMeta[35].strength
                        : 5;
      ex.hopsRemaining =
          (se.targetCreatureId > 1 && se.targetCreatureId <= 255)
              ? static_cast<unsigned>(se.targetCreatureId - 1)
              : 3u; // Exact Chaos.exe Effect+0x48 = SPELL[35].Data1 (4 wings = 3..0)
      ex.appliedCount = 0u;
      ex.pulseInterval = 1u;
      ex.pulseCounter = fuseRem;
      ex.remainingTicks = fuseRem + 40u;
      ex.trailCells = {cell};
    } else if (et == 40u && spellId == 35u) {
      unsigned parentFuse = 97u;
      for (const auto &other : savedWorld.effects) {
        if (other.effectType == 56u && other.spellId == 35 &&
            other.tileX == se.tileX && other.tileY == se.tileY &&
            other.tileZ == se.tileZ && other.remainingTicks > 0) {
          parentFuse = static_cast<unsigned>(other.remainingTicks);
          break;
        }
      }
      unsigned vineSrc = UINT32_MAX;
      if (se.sourceCreatureId >= 0) {
        if (const auto it = pe32IdToSlot.find(static_cast<std::uint32_t>(se.sourceCreatureId));
            it != pe32IdToSlot.end()) {
          vineSrc = it->second;
        }
      }
      ef.placement.active = true;
      ef.placement.type = 40u;
      ex.source = vineSrc;
      ex.target = UINT32_MAX;
      ex.owner = static_cast<unsigned>(std::clamp(nativeOwner, 0, 7));
      ex.origin = cell;
      ex.aim = cell;
      ex.resolved = true;
      ex.hopsRemaining = 40u;
      ex.pulseInterval = 1u;
      ex.remainingTicks = parentFuse;
    } else if (et == 22u) {
      ef.placement.active = true;
      if (se.worldX > 0 || se.worldY > 0 || se.worldZ > 0) {
        ef.placement.units = {
            static_cast<unsigned>(std::max(0, se.worldX)),
            static_cast<unsigned>(std::max(0, se.worldY)),
            static_cast<unsigned>(std::max(0, se.worldZ))};
      } else {
        ef.placement.units = {
            static_cast<unsigned>(std::max(0, cell.x) * 32 + 16),
            static_cast<unsigned>(std::max(0, cell.y) * 32 + 16),
            static_cast<unsigned>(std::max(0, cell.z) * 16 + 16)};
      }
      const unsigned frameIdx = std::min<unsigned>(se.anim.frameIndex, 28u);
      ex.resolved = true;
      ex.hopsRemaining = 22u;
      ex.appliedCount = (savTick >= frameIdx) ? (savTick - frameIdx) : 0u;
      ex.remainingTicks = (29u > frameIdx) ? (29u - frameIdx) : 1u;
    } else if (et == 14u) {
      // Exact Chaos.exe ET 14 (SPELL_58 Fire active ground tile, 0x00497e89..0x00497f31):
      // restore as a cluster Fire tile (hopsRemaining = 64, appliedCount = 17, damage = 0)
      // with exact birthTick reconstructed from burnTime_c4 - remainingTicks (+0x1d2) so
      // 0x00497e93 spread, burn damage, and burnout cadence continue seamlessly.
      ex.damage = 0;
      ex.remainingTicks = 600u;
      ex.pulseInterval = 1u;
      ex.pulseCounter = 0u;
      ex.appliedCount = 17u;
      ex.hopsRemaining = 64u;
      ex.radius = 1u;
      unsigned burnC4 = 1u;
      std::uint16_t spawnKind = 0u;
      if (se.effectTableIdx190 > 0 &&
          static_cast<std::size_t>(se.effectTableIdx190) < profile.native.terrain.size()) {
        spawnKind = static_cast<std::uint16_t>(se.effectTableIdx190);
      } else if (cell.x >= 0 && cell.x < dims.x && cell.y >= 0 && cell.y < dims.y &&
                 cell.z >= 0 && cell.z < dims.z) {
        const std::size_t cIdx =
            (static_cast<std::size_t>(cell.z) * static_cast<std::size_t>(dims.y) +
             static_cast<std::size_t>(cell.y)) *
                static_cast<std::size_t>(dims.x) +
            static_cast<std::size_t>(cell.x);
        if (cIdx < c.native.cells.size())
          spawnKind = c.native.cells[cIdx].kind;
      }
      if (spawnKind != 0u && spawnKind < profile.native.terrain.size()) {
        const auto &b1 = profile.native.terrain[spawnKind].unknown_b1;
        const std::uint32_t rawBurn =
            static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(b1[0x13])) |
            (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(b1[0x14])) << 8u) |
            (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(b1[0x15])) << 16u) |
            (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(b1[0x16])) << 24u);
        if (rawBurn > 0u)
          burnC4 = rawBurn;
      }
      const unsigned savTick = savedWorld.counter;
      const unsigned remPos = se.remainingTicks >= 0 ? static_cast<unsigned>(se.remainingTicks) : 0u;
      unsigned ageSoFar =
          se.remainingTicks >= 0
              ? (burnC4 >= remPos ? (burnC4 - remPos) : 0u)
              : (burnC4 + static_cast<unsigned>(-se.remainingTicks));
      unsigned effectiveBurnC4 = burnC4;
      // Native->Wine export synthesizes remainingTicks == 0 for post-break tiles still
      // inside the Effects3.ani loop (working around Chaos.exe Anim::Load 0x46538d
      // clearing breakFlag=0). Reconstruct effective age from anim.frameIndex so
      // both Wine and Native share the exact same break tick, spread tick, and expiry tick.
      if (se.remainingTicks == 0 && se.attached != 0u && se.anim.present() &&
          se.anim.frameIndex > 2u) {
        const unsigned loopOp = (se.anim.animId == 2u) ? 28u : 29u;
        if (se.anim.frameIndex <= loopOp && burnC4 < se.anim.frameIndex - 2u) {
          const unsigned effAge = se.anim.frameIndex - 2u;
          ageSoFar = effAge;
          effectiveBurnC4 = effAge;
        }
      }
      const unsigned birthTick = savTick >= ageSoFar ? (savTick - ageSoFar) : 0u;
      ef.placement.parameters[0] =
          (birthTick & 0x7ffu) | ((std::min(effectiveBurnC4, 0x7ffu) & 0x7ffu) << 11u);
      ex.fireTileBirthTicks = {birthTick};
      if (spawnKind != 0u) {
        const unsigned efSlotIdx = static_cast<unsigned>(slotPtr - wiz.effects.data());
        const std::uint64_t fk =
            (std::uint64_t(efSlotIdx & 0xffu) << 40u) |
            (std::uint64_t(ef.generation & 0xffffu) << 24u) |
            (std::uint64_t(cell.x & 0xff) << 16u) |
            (std::uint64_t(cell.y & 0xff) << 8u) |
            std::uint64_t(cell.z & 0xff);
        wiz.fireTileSpawnKinds[fk] = spawnKind;
      }
    } else if (et == 2u && (spellId == 71u || spellId == 62u || spellId == 89u)) {
      // Exact Chaos.exe ET 2 in-flight Fireball / Super Fireball (0x00488a00..0x00488b51):
      // restore live fine position, exact 3D Bresenham trajectory (+0x128..+0x15f),
      // accumulated distance (+0x1ce), and range limit so detonation & blast damage match.
      const unsigned uFx = wrapSub(se.fineX, spanFx);
      const unsigned uFy = wrapSub(se.fineY, spanFy);
      const unsigned uFz = static_cast<unsigned>(std::clamp(se.fineZ, 0, maxFz));
      const unsigned lFx = wrapSub(se.launchOrigin1de[0], spanFx);
      const unsigned lFy = wrapSub(se.launchOrigin1de[1], spanFy);
      const unsigned lFz = static_cast<unsigned>(std::clamp(se.launchOrigin1de[2], 0, maxFz));
      const unsigned dFx = wrapSub(se.dstFineX, spanFx);
      const unsigned dFy = wrapSub(se.dstFineY, spanFy);
      const unsigned dFz = static_cast<unsigned>(std::clamp(se.dstFineZ, 0, maxFz));
      const bool hasRay = !(lFx == dFx && lFy == dFy && lFz == dFz);
      std::array<std::uint32_t, 63> input{};
      input[0] = hasRay ? lFx : uFx;
      input[1] = hasRay ? lFy : uFy;
      input[2] = hasRay ? lFz : uFz;
      input[3] = dFx;
      input[4] = dFy;
      input[5] = dFz;
      input[6] = ex.source;
      input[7] = ex.target;
      input[8] = 73u;
      input[9] = (se.owner > 0 && se.owner <= 128)
                     ? static_cast<unsigned>(se.owner)
                     : static_cast<unsigned>(std::clamp(
                           (sp && sp->speed > 0) ? sp->speed : 24, 4, 64));
      initializeType3Projectile(c, input, ef.placement, ef.movement.movement);
      if (se.hasTrajectory128)
        ef.movement.movement.motion.trajectory.words = se.trajectory128;
      if (se.accDist1ce > 0)
        ef.movement.movement.motion.changes = static_cast<std::uint32_t>(se.accDist1ce);
      const unsigned curCx = uFx >> 5;
      const unsigned curCy = uFy >> 5;
      const unsigned curCz = uFz >> 4;
      ef.placement.type = 2u;
      ef.placement.units = {uFx, uFy, uFz};
      ef.placement.parameters[0] = uFx;
      ef.placement.parameters[1] = uFy;
      ef.placement.parameters[2] = uFz;
      ef.placement.position = {curCx, curCy, curCz};
      ef.placement.initialPosition = {curCx, curCy, curCz};
      ef.placement.cell =
          (curCz * static_cast<unsigned>(dims.y) + curCy) * static_cast<unsigned>(dims.x) + curCx;
      ef.movement.movement.motion.previousUnits = ef.placement.units;
      ef.movement.movement.previousPosition = ef.placement.position;
      if (ef.placement.cell < c.native.cells.size())
        ef.movement.movement.terrain = c.native.cells[ef.placement.cell].kind;
      ef.placement.parameters[22] = lFx;
      ef.placement.parameters[23] = lFy;
      ef.placement.parameters[24] = lFz;
      ef.placement.parameters[25] = 1u;
      if (sp && sp->range > 0)
        ef.placement.parameters[20] = static_cast<unsigned>(sp->range) * 32u;
      ex.pulseInterval = 1u;
      ex.remainingTicks = (se.remainingTicks > 0 && se.remainingTicks <= 1000000)
                              ? static_cast<unsigned>(se.remainingTicks)
                              : 60u;
    } else if (et == 33u &&
               (extKind == cs::NativeExtendedEffectKind::totem || spellId == 65u)) {
      // Exact Chaos.exe 0x00490110..0x0049013e: ET 0x20 increments totem cellZ during
      // warmup so saved ET 0x21 (33) rests at baseZ + (pillarHeight - 1). Restore ex.aim.z
      // as baseZ so totem pulse handlers (which add pillarHeight - 1) compute the exact
      // saved topZ, and restore the rolling creature scan cursor from Effect+0x60 (0x004908b2).
      const auto pillarSpec = game::pe32TotemPillarSpec(spellId);
      const int pillarDelta =
          (pillarSpec.valid && pillarSpec.pillarHeight > 1) ? (pillarSpec.pillarHeight - 1) : 0;
      ex.aim.z = std::max(0, cell.z - pillarDelta);
      ex.origin.z = ex.aim.z;
      ex.appliedCount = 1u;
      ex.hopsRemaining =
          (se.aux60 >= 0 && static_cast<std::size_t>(se.aux60) < game::kPe32GuardianScanPoolCap)
              ? static_cast<unsigned>(se.aux60)
              : 0u;
      // Exact Chaos.exe 0x004908a0: Pestilence (65), Totem of Fear (91), and Lorelei (92)
      // step rolling creature batches every tick (pulseCounter = 0), whereas Guardian (70)
      // and Totem of Life (69) use target-gated cooldown reloads (remainingTicks / +0x1d2).
      if (spellId == 65u || spellId == 91u || spellId == 92u) {
        ex.pulseInterval = 1u;
        ex.pulseCounter = 0u;
      } else {
        // Exact Chaos.exe 0x00490ed9 (Guardian 70) & 0x004912d9 (Totem of Life 69):
        // pre-decrements Effect+0x1d2 (se.remainingTicks) before checking > 0, so
        // remainingTicks == N waits N ticks before next pulse (pulseCounter = N - 1).
        // On fire/heal, reloads Effect+0x1d2 from SPELL[id].SpellStrength (0x6b1274:
        // 50 for Totem of Life 69, 100 for Guardian 70), NOT Data1.
        ex.pulseInterval =
            (sm && sm->strength > 0)
                ? static_cast<unsigned>(sm->strength)
                : (spellId == 70u ? 100u : 50u);
        ex.pulseCounter =
            (se.remainingTicks > 1 && se.remainingTicks <= 10000)
                ? static_cast<unsigned>(se.remainingTicks - 1)
                : 0u;
      }
    } else if (et == 56u && spellId == 35u) {
      // Exact Chaos.exe 0x004970e0 case 0x38 -> 0x00492450 (ET 56 Tangle Vine):
      // +0x50 (se.owner) = remaining wing pillars to spawn (root starts at 4,
      // wings decrement 3 -> 2 -> 1 -> 0); Native root passes hopsRemaining
      // unchanged to step-1 wings while wing children decrement hopsRemaining - 1,
      // so root (se.aux58 < 0) needs (se.owner - 1) to match 4 wings (3..0).
      // +0x58 (se.aux58) = wingDir (-1 root, 0..7 wing),
      // +0x1da (se.aux1da) = heightStep, +0x1d2 (se.remainingTicks) = 2-tick cadence countdown.
      ex.hopsRemaining = static_cast<unsigned>(
          std::max(0, se.aux58 < 0 ? (se.owner - 1) : se.owner));
      ex.damage = se.aux58 + 1;
      ex.appliedCount = static_cast<unsigned>(std::max(0, se.aux1da));
      ex.strength = (sm && sm->strength > 0) ? sm->strength : 5;
      ex.pulseInterval = 1u;
      ex.pulseCounter =
          (se.remainingTicks > 1) ? static_cast<unsigned>(se.remainingTicks - 1) : 0u;
      ex.remainingTicks = 40u;
      if (se.flag5c == 4u && se.targetCreatureId >= 0) {
        static constexpr int kDirDx[8] = {0, 1, 1, 1, 0, -1, -1, -1};
        static constexpr int kDirDy[8] = {-1, -1, 0, 1, 1, 1, 0, -1};
        const unsigned dir = static_cast<unsigned>(se.targetCreatureId) & 7u;
        ex.origin = {cell.x - kDirDx[dir], cell.y - kDirDy[dir], cell.z};
        ef.placement.parameters[54] = 4u;
      } else if (srcSlot < c.world.creatures.size() && c.world.creatures[srcSlot].ai.active) {
        ex.origin = c.world.creatures[srcSlot].ai.position;
      }
    } else if (et == 6u || et == 5u) {
      // Exact Chaos.exe ET 5/6 in-flight ballistic orb (0x00489080 -> 0x004883f0):
      // restore live origin (+0x60..+0x68), velocity floats (+0x6c..+0x74), frame (+0x78),
      // current subcell (+0x2c..+0x34), accDist (+0x1ce), lastBlastCell (+0x1f6..+0x1fe),
      // and prevCell (+0x202..+0x20a).
      const int spanFx = std::max(1, dims.x * 32);
      const int spanFy = std::max(1, dims.y * 32);
      const int maxFz = std::max(0, dims.z * 16 - 1);
      auto wrapSub = [](int v, int span) -> unsigned {
        int m = v % span;
        if (m < 0)
          m += span;
        return static_cast<unsigned>(m);
      };
      const unsigned uFx = wrapSub(se.fineX, spanFx);
      const unsigned uFy = wrapSub(se.fineY, spanFy);
      const unsigned uFz = static_cast<unsigned>(std::clamp(se.fineZ, 0, maxFz));
      const unsigned cx = uFx >> 5;
      const unsigned cy = uFy >> 5;
      const unsigned cz = uFz >> 4;
      const cs::model::Cell curCell{static_cast<int>(cx), static_cast<int>(cy),
                                    static_cast<int>(cz)};
      ex.hopsRemaining = 6u;
      ex.pulseInterval = 80u;
      ex.pulseCounter = static_cast<unsigned>(std::max(0, se.frame78));
      ex.remainingTicks = 85u;
      ex.origin = curCell;
      ex.aim = curCell;
      ef.placement.active = true;
      ef.placement.initialized = true;
      ef.placement.type = et;
      ef.placement.units = {uFx, uFy, uFz};
      ef.placement.position = {cx, cy, cz};
      ef.placement.cell =
          (cz * static_cast<unsigned>(dims.y) + cy) * static_cast<unsigned>(dims.x) + cx;
      ef.placement.parameters[0] = static_cast<std::uint32_t>(se.aux60);
      ef.placement.parameters[1] = static_cast<std::uint32_t>(se.originY64);
      ef.placement.parameters[2] = static_cast<std::uint32_t>(se.originZ68);
      ef.placement.parameters[3] = se.velBits6c[0];
      ef.placement.parameters[4] = se.velBits6c[1];
      ef.placement.parameters[5] = se.velBits6c[2];
      ef.placement.parameters[6] = static_cast<std::uint32_t>(std::max(0, se.accDist1ce));
      ef.placement.parameters[7] = 1u;
      ef.placement.parameters[8] = static_cast<std::uint32_t>(std::clamp(se.lastBlast1f6[0], 0, std::max(0, dims.x - 1)));
      ef.placement.parameters[9] = static_cast<std::uint32_t>(std::clamp(se.lastBlast1f6[1], 0, std::max(0, dims.y - 1)));
      ef.placement.parameters[10] = static_cast<std::uint32_t>(std::clamp(se.lastBlast1f6[2], 0, std::max(0, dims.z - 1)));
      const cs::model::Cell prevCell = clampSavedTileToArena(
          config, dims, se.prevCell202[0], se.prevCell202[1], se.prevCell202[2]);
      if (!(prevCell == curCell))
        ex.trailCells.push_back(prevCell);
      ex.trailCells.push_back(curCell);
    } else if (et == 7u) {
      // Exact Chaos.exe ET 7 straight-ray cast orb (SPELL 46/54/44/86/89):
      // restore current subcell as ray origin -> dstFine target for stepLiveStraightMeteorDelivery.
      const int spanFx = std::max(1, dims.x * 32);
      const int spanFy = std::max(1, dims.y * 32);
      const int maxFz = std::max(0, dims.z * 16 - 1);
      auto wrapSub = [](int v, int span) -> unsigned {
        int m = v % span;
        if (m < 0)
          m += span;
        return static_cast<unsigned>(m);
      };
      const unsigned uFx = wrapSub(se.fineX, spanFx);
      const unsigned uFy = wrapSub(se.fineY, spanFy);
      const unsigned uFz = static_cast<unsigned>(std::clamp(se.fineZ, 0, maxFz));
      const unsigned dFx = wrapSub(se.dstFineX, spanFx);
      const unsigned dFy = wrapSub(se.dstFineY, spanFy);
      const unsigned dFz = static_cast<unsigned>(std::clamp(se.dstFineZ, 0, maxFz));
      const unsigned cx = uFx >> 5;
      const unsigned cy = uFy >> 5;
      const unsigned cz = uFz >> 4;
      const cs::model::Cell curCell{static_cast<int>(cx), static_cast<int>(cy),
                                    static_cast<int>(cz)};
      ex.hopsRemaining = 7u;
      ex.pulseInterval = 80u;
      ex.pulseCounter = 0u;
      ex.remainingTicks = 85u;
      ex.origin = curCell;
      ex.aim = {static_cast<int>(dFx >> 5), static_cast<int>(dFy >> 5),
                static_cast<int>(dFz >> 4)};
      ef.placement.active = true;
      ef.placement.initialized = true;
      ef.placement.type = et;
      ef.placement.units = {uFx, uFy, uFz};
      ef.placement.position = {cx, cy, cz};
      ef.placement.cell =
          (cz * static_cast<unsigned>(dims.y) + cy) * static_cast<unsigned>(dims.x) + cx;
      ef.placement.parameters[0] = uFx;
      ef.placement.parameters[1] = uFy;
      ef.placement.parameters[2] = uFz;
      ef.placement.parameters[3] = dFx;
      ef.placement.parameters[4] = dFy;
      ef.placement.parameters[5] = dFz;
      ef.placement.parameters[6] = static_cast<std::uint32_t>(std::max(0, se.accDist1ce));
      ef.placement.parameters[7] = 0u;
      ex.trailCells.push_back(curCell);
    } else if (et == 30u) {
      // Exact Chaos.exe ET 30 (equipment warmup for Scythian Bow 82 / Excalibur 83 /
      // Ornithopter 84, 0x004980e8): decrements timer (+0x1da) while > 0, then fires
      // 0x0048b0f0 on the following tick (savTick + remainingTicks + 1).
      const unsigned rem =
          (se.remainingTicks >= 0 && se.remainingTicks <= 1000000)
              ? static_cast<unsigned>(se.remainingTicks)
              : 0u;
      ex.hopsRemaining = 30u;
      ex.pulseInterval = rem + 1u;
      ex.pulseCounter = 0u;
      ex.remainingTicks = ex.pulseInterval + 1u;
      const unsigned spanFx = static_cast<unsigned>(std::max(1, dims.x * 32));
      const unsigned spanFy = static_cast<unsigned>(std::max(1, dims.y * 32));
      const unsigned maxFz = static_cast<unsigned>(std::max(0, dims.z * 16 - 1));
      const bool hasWorldPos = (se.worldX > 0 || se.worldY > 0 || se.worldZ > 0);
      const int srcFx = hasWorldPos ? se.worldX : se.fineX;
      const int srcFy = hasWorldPos ? se.worldY : se.fineY;
      const int srcFz = hasWorldPos ? se.worldZ : se.fineZ;
      const unsigned uFx =
          (srcFx >= 0 && static_cast<unsigned>(srcFx) < spanFx)
              ? static_cast<unsigned>(srcFx)
              : static_cast<unsigned>(std::max(0, cell.x)) * 32u + 16u;
      const unsigned uFy =
          (srcFy >= 0 && static_cast<unsigned>(srcFy) < spanFy)
              ? static_cast<unsigned>(srcFy)
              : static_cast<unsigned>(std::max(0, cell.y)) * 32u + 16u;
      const unsigned uFz =
          (srcFz >= 0 && static_cast<unsigned>(srcFz) <= maxFz)
              ? static_cast<unsigned>(srcFz)
              : static_cast<unsigned>(std::max(0, cell.z)) * 16u + 8u;
      ef.placement.active = true;
      ef.placement.initialized = true;
      ef.placement.units = {uFx, uFy, uFz};
      ef.placement.position = {uFx >> 5, uFy >> 5, uFz >> 4};
      ef.placement.cell =
          (ef.placement.position[2] * static_cast<unsigned>(dims.y) +
           ef.placement.position[1]) *
              static_cast<unsigned>(dims.x) +
          ef.placement.position[0];
      ef.placement.parameters[0] = uFx;
      ef.placement.parameters[1] = uFy;
      ef.placement.parameters[2] = uFz;
      ef.placement.parameters[3] = uFx;
      ef.placement.parameters[4] = uFy;
      ef.placement.parameters[5] = uFz;
      ef.placement.parameters[6] = 0u;
    } else if (et == 9u && spellId == 75u) {
      // Exact Chaos.exe 0x0048e900 / 0x00492de0 (ET 9 Tornado persistent vortex):
      // ticks every tick (pulseInterval = 1), remaining lifetime in +0x1d2 (se.remainingTicks),
      // and when saved with ET 20 sub-vortices already present has finished spin-up.
      ex.pulseInterval = 1u;
      ex.pulseCounter = 0u;
      ex.remainingTicks =
          (se.remainingTicks > 0 && se.remainingTicks <= 1000000)
              ? static_cast<unsigned>(se.remainingTicks)
              : 1u;
      ex.hopsRemaining = 0u;
      ex.appliedCount = 9u;
    } else {
      ex.pulseInterval = (sm && sm->data1 > 0) ? static_cast<unsigned>(sm->data1) : 1u;
      ex.pulseCounter = 0u;
    }
    if (ex.trailCells.empty())
      ex.trailCells.push_back(cell);
    ef.extended = std::move(ex);
    *slotPtr = std::move(ef);
    ++report.restoredActiveEffects;
  }

  if (savedBlastLease.admitted > 0u) {
    bool lowSlotsPlugged = true;
    for (std::uint32_t id = 125u; id < 125u + 16u; ++id) {
      if (occupiedDynamicIds.count(id) == 0u) {
        lowSlotsPlugged = false;
        break;
      }
    }
    if (lowSlotsPlugged || savedBlastLease.admitted < 64u) {
      savedBlastLease.lowSlotCredits =
          (lowSlotsPlugged && savedBlastLease.admitted >= 512u) ? 1u : 0u;
      wiz.blastPoolLeases.push_back(std::move(savedBlastLease));
    }
  }
  if (hasSuperBlastWave && !superBlastCells.empty()) {
    if (auto *slotPtr = allocEffectSlot(24u)) {
      const unsigned slotIdx = static_cast<unsigned>(slotPtr - wiz.effects.data());
      const unsigned prevGen = slotPtr->generation;
      cs::NativeWizardEffect ef{};
      ef.active = true;
      ef.generation = (prevGen + 1u) ? (prevGen + 1u) : 1u;
      ef.spell = superBlastSpellId;
      ef.placement.type = 45u;
      cs::NativeExtendedEffect ex{};
      ex.kind = cs::NativeExtendedEffectKind::persistentZone;
      ex.owner = superBlastOwner;
      ex.source = superBlastSource < c.world.creatures.size() ? superBlastSource : 0u;
      ex.target = UINT32_MAX;
      ex.origin = superBlastCenter;
      ex.aim = superBlastCenter;
      ex.damage = std::max(1, superBlastBestPower);
      ex.strength = 20;
      ex.radius = 9u;
      ex.pulseInterval = 1u;
      ex.pulseCounter = 0u;
      unsigned elapsedAtSave = 0u;
      if (superBlastHasEt45) {
        elapsedAtSave = superBlastBestFrame + 1u;
      } else if (superBlastMinEt44Rem != UINT32_MAX) {
        elapsedAtSave = 0u;
      }
      ex.appliedCount = elapsedAtSave;
      std::vector<int> wavePower(game::kPe32BlastGridCells, 0);
      unsigned maxRingElapsed = 0u;
      for (const auto &scCell : superBlastCells) {
        const int rx = game::pe32TorusSignedDelta(scCell.cell.x, superBlastCenter.x, dims.x);
        const int ry = game::pe32TorusSignedDelta(scCell.cell.y, superBlastCenter.y, dims.y);
        const int rz = scCell.cell.z - superBlastCenter.z;
        if (std::abs(rx) > game::kPe32BlastGridCenter ||
            std::abs(ry) > game::kPe32BlastGridCenter ||
            std::abs(rz) > game::kPe32BlastGridCenter)
          continue;
        const std::size_t idx = game::Pe32BlastWaveGrid::index(
            rx + game::kPe32BlastGridCenter,
            ry + game::kPe32BlastGridCenter,
            rz + game::kPe32BlastGridCenter);
        if (scCell.power > wavePower[idx])
          wavePower[idx] = scCell.power;
        const int dist = game::pe32CreatureDistance3D(
            {0, 0, 0}, {std::abs(rx), std::abs(ry), std::abs(rz) / 2}, dims.x, dims.y);
        maxRingElapsed = std::max(maxRingElapsed, unsigned((dist / 2) + 1) + 9u);
      }
      ex.remainingTicks =
          (maxRingElapsed > elapsedAtSave) ? (maxRingElapsed - elapsedAtSave + 1u) : 1u;
      const std::uint64_t waveKey =
          (static_cast<std::uint64_t>(slotIdx) << 32u) | static_cast<std::uint64_t>(ef.generation);
      wiz.cachedSuperFireballWaves[waveKey] = std::move(wavePower);
      ef.extended = std::move(ex);
      *slotPtr = std::move(ef);
      ++report.restoredActiveEffects;
    }
  }

  // Restore active Magic Mist (SPELL_77) from MagicMist::Save columns (optional-records-6)
  // and/or in-flight ET 44/45 wave cells into a single persistentZone slot.
  if (hasMistWave || !savedWorld.magicMistColumns.empty()) {
    const unsigned mistMinSlot =
        (mistMinEffectId >= 125u && mistMinEffectId != UINT32_MAX)
            ? std::min<unsigned>(120u, mistMinEffectId - 125u)
            : 0u;
    if (auto *slotPtr = allocEffectSlot(mistMinSlot)) {
      const unsigned slotIdx = static_cast<unsigned>(slotPtr - wiz.effects.data());
      const auto *sp77 = (77u < wiz.spells.size()) ? &wiz.spells[77] : nullptr;
      const auto *sm77 = (77u < wiz.spellMeta.size()) ? &wiz.spellMeta[77] : nullptr;
      cs::NativeWizardEffect ef{};
      ef.active = true;
      ef.generation = slotPtr->generation + 1u;
      ef.spell = 77u;
      ef.placement.type = 45u;
      cs::NativeExtendedEffect ex{};
      ex.kind = cs::NativeExtendedEffectKind::persistentZone;
      ex.owner = mistOwner;
      ex.source = mistSource < c.world.creatures.size() ? mistSource : 0u;
      ex.target = UINT32_MAX;
      ex.origin = mistCenter;
      ex.aim = mistCenter;
      ex.radius = sm77 && sm77->radius > 0u ? std::min<unsigned>(sm77->radius, 32u) : 8u;
      ex.damage = sm77 && sm77->damage > 0 ? sm77->damage : 40;
      ex.strength = sm77 && sm77->strength > 0 ? sm77->strength : 40;
      ex.pulseInterval = 1u;
      unsigned maxLife = (sp77 && sp77->duration > 0) ? static_cast<unsigned>(sp77->duration) : 450u;
      if (!savedWorld.magicMistColumns.empty()) {
        const std::uint64_t mistKey =
            (static_cast<std::uint64_t>(slotIdx) << 32u) | static_cast<std::uint64_t>(ef.generation);
        auto &cols = wiz.magicMistColumns[mistKey];
        unsigned colMaxLife = 0u;
        for (const auto &col : savedWorld.magicMistColumns) {
          const std::uint32_t colKey =
              ((col.y & 0xffffu) << 16u) | (col.x & 0xffffu);
          cols[colKey] = {static_cast<int>(col.zMin), static_cast<int>(col.zMax)};
          if (col.life > colMaxLife)
            colMaxLife = col.life;
          if (!hasMistWave)
            mistCenter = {static_cast<int>(col.x), static_cast<int>(col.y), static_cast<int>(col.zMin)};
        }
        if (colMaxLife > 0u)
          maxLife = colMaxLife;
        ex.origin = mistCenter;
        ex.aim = mistCenter;
      }
      if (hasMistWave) {
        if (mistHasEt45) {
          ex.pulseCounter = (mistBestFrame < 16u) ? (16u - mistBestFrame) : 0u;
        } else if (mistMinEt44Rem != UINT32_MAX) {
          ex.pulseCounter = mistMinEt44Rem + 16u;
        } else {
          ex.pulseCounter = 0u;
        }
        ex.appliedCount = 0u;
      } else {
        ex.pulseCounter = 0u;
        ex.appliedCount = 10u; // Already fully materialized in magicMistColumns.
      }
      ex.remainingTicks = std::max(maxLife, ex.pulseCounter + 12u);
      ex.trailCells.push_back(ex.aim);
      ef.extended = std::move(ex);
      *slotPtr = std::move(ef);
      ++report.restoredActiveEffects;
    }
  }
  if (hasFireWave) {
    if (auto *slotPtr = allocEffectSlot()) {
      const auto *sm58 = (58u < wiz.spellMeta.size()) ? &wiz.spellMeta[58] : nullptr;
      const unsigned metaRad = sm58 ? sm58->radius : 5u;
      const int fireRadEnum = metaRad >= 3u ? int((metaRad - 3u) / 2u) : 0;
      const int defaultPwr = (fireRadEnum * 5 + 15) * 4;
      cs::NativeWizardEffect ef{};
      ef.active = true;
      ef.generation = slotPtr->generation + 1u;
      ef.spell = 58u;
      cs::NativeExtendedEffect ex{};
      ex.kind = cs::NativeExtendedEffectKind::persistentZone;
      ex.owner = fireOwner;
      ex.source = fireSource < c.world.creatures.size() ? fireSource : 0u;
      ex.target = UINT32_MAX;
      ex.origin = fireCenter;
      ex.aim = fireCenter;
      ex.damage = fireBestPower > 0 ? fireBestPower : defaultPwr;
      ex.strength = 20;
      ex.radius = 0u;
      ex.hopsRemaining = 64u;
      ex.pulseInterval = 1u;
      if (fireHasEt45) {
        ex.pulseCounter = 0u;
        ex.appliedCount = std::min<unsigned>(fireBestFrame + 1u, 15u);
      } else if (fireMinEt44Rem != UINT32_MAX) {
        ex.pulseCounter = fireMinEt44Rem;
        ex.appliedCount = 0u;
      } else {
        ex.pulseCounter = 0u;
        ex.appliedCount = 0u;
      }
      ex.remainingTicks = 600u;
      ex.resolved = false;
      if (fireMinEffectId != UINT32_MAX && fireMinEffectId > 125u) {
        unsigned freeBelow = 0u;
        for (std::uint32_t id = 125u; id < fireMinEffectId; ++id) {
          if (occupiedDynamicIds.count(id) == 0u)
            ++freeBelow;
        }
        ef.placement.units[1] = freeBelow;
      }
      ef.extended = std::move(ex);
      *slotPtr = std::move(ef);
      ++report.restoredActiveEffects;
    }
  }
}

} // namespace

bool CampaignMissionSession::isDynamicSavedPoolSlot(
    const cs::Continuation &c, unsigned slot,
    unsigned firstCreatureSlot) const {
  if (slot < firstCreatureSlot || slot >= c.world.creatures.size() ||
      slot >= profile_.initial.world.creatures.size())
    return false;
  if (c.native.ownerPlanner) {
    const auto &primary = *c.native.ownerPlanner;
    if (primary.actor == slot ||
        std::find(primary.members.begin(), primary.members.end(), slot) !=
            primary.members.end()) {
      return false;
    }
  }
  const auto &initActor = profile_.initial.world.creatures[slot].ai;
  return cs::isOrdinaryCombatType(initActor.type) && !initActor.active &&
         initActor.health == 0u;
}

void CampaignMissionSession::hydrateSavedCampaignFlagsAndRegions(
    const assets::SavedCampaignProgress &savedCampaign,
    OriginalBattleImportReport &report) {
  if (!savedCampaign.scriptState.populated)
    return;
  for (std::uint32_t flagId : savedCampaign.scriptState.activeFlags) {
    if (flagId < 60u) {
      runner_.setFlag(static_cast<std::int32_t>(flagId), true);
      ++report.restoredFlags;
    }
  }
  for (std::uint32_t regFlag : savedCampaign.scriptState.completedRegionFlags) {
    if (regFlag < 44u) {
      config_.completedRegions.insert(static_cast<std::int32_t>(regFlag + 1u));
      ++report.restoredCompletedRegions;
    }
  }
}

void CampaignMissionSession::restoreSavedActorInventory(
    cs::Continuation &c, cs::model::AutonomousCreature &actor,
    unsigned chosenSlot, int nativeOwner, const assets::SavedWorldCreature &sc,
    MissionActorBinding &binding, OriginalBattleImportReport &report) {
  actor.inventory = {};
  actor.inventoryCount = 0u;
  bool playerSpellbookDirty = false;
  for (const auto &item : sc.inventory) {
    if (item.available == 0u || item.slotIndex >= actor.inventory.size())
      continue;
    auto &slot = actor.inventory[item.slotIndex];
    slot.kind = item.objectType;
    slot.magnitude = item.magnitude;
    slot.count = item.charges > 0u ? item.charges : 1u;
    slot.available = 1u;
    ++actor.inventoryCount;
    ++report.restoredInventoryItems;

    const auto objId = static_cast<std::int32_t>(item.objectType);
    if (std::find(binding.artefacts.begin(), binding.artefacts.end(), objId) ==
        binding.artefacts.end()) {
      binding.artefacts.push_back(objId);
    }
    if (chosenSlot == 0u || nativeOwner == 0) {
      gainedItems_.insert(objId);
      pickedUpArtefacts_.insert(objId);
      if (objId == 51 || objId == 16) {
        keyUsesRemaining_[objId] +=
            std::max<std::int32_t>(1, static_cast<std::int32_t>(slot.count));
      }
      if (item.objectType >= 97u && item.objectType <= 117u) {
        const std::uint32_t ingId = item.objectType - 97u;
        awardedIngredients_.insert(ingId);
        gainedItems_.insert(static_cast<std::int32_t>(ingId));
        if (c.native.wizards && !c.native.wizards->controllers.empty()) {
          auto &ctrl = c.native.wizards->controllers[0];
          if (ctrl.spellbook.ingredients[ingId] == 0u) {
            ctrl.spellbook.ingredients[ingId] = 1u;
            playerSpellbookDirty = true;
          }
        }
      }
    }
  }
  if (playerSpellbookDirty && c.native.wizards &&
      !c.native.wizards->controllers.empty()) {
    auto &ctrl = c.native.wizards->controllers[0];
    if (ctrl.spellbook.enabled)
      cs::recomputeWizardSpellbook(ctrl, c.native.wizards->ingredientRecipes);
  }
}

void CampaignMissionSession::restoreSavedWizards(
    cs::Continuation &c, cs::model::OwnedCreatureCommands &commands,
    const assets::SavedWorld &savedWorld,
    const assets::SavedCampaignProgress &savedCampaign,
    unsigned firstCreatureSlot,
    const std::function<int(std::int32_t, std::string &)> &resolveNativeOwner,
    const std::map<std::int32_t, const assets::SavedScriptCharacter *> &scriptCharById,
    std::map<std::uint32_t, unsigned> &pe32IdToSlot,
    std::vector<MissionActorBinding> &newBindings,
    OriginalBattleImportReport &report) {
  cs::NativeCreatureGeometry geom(c, profile_.native);
  const auto dims = c.world.dimensions;
  bool playerWizardPlaced = false;
  std::set<unsigned> usedWizardSlots;

  for (const auto &sc : savedWorld.creatures) {
    if (!isSavedWizardSpecies(sc.speciesId))
      continue;
    if (sc.health <= 0) {
      ++report.skippedDeadCreatures;
      continue;
    }
    std::string armyName;
    const int nativeOwner = resolveNativeOwner(sc.owner, armyName);
    unsigned chosenSlot = UINT32_MAX;
    if (!playerWizardPlaced && nativeOwner == 0) {
      chosenSlot = 0u;
      playerWizardPlaced = true;
    } else if (c.native.wizards) {
      for (const auto &ctrl : c.native.wizards->controllers) {
        if (ctrl.actor > 0u && ctrl.actor < c.world.creatures.size() &&
            !usedWizardSlots.count(ctrl.actor) &&
            c.world.creatures[ctrl.actor].ai.owner == nativeOwner) {
          chosenSlot = ctrl.actor;
          break;
        }
      }
      if (chosenSlot == UINT32_MAX) {
        // Prefer any remaining unused wizard controller slot before falling back to
        // a dynamic creature pool slot (which has no NativeWizardController entry).
        for (const auto &ctrl : c.native.wizards->controllers) {
          if (ctrl.actor > 0u && ctrl.actor < c.world.creatures.size() &&
              !usedWizardSlots.count(ctrl.actor)) {
            chosenSlot = ctrl.actor;
            c.world.creatures[chosenSlot].ai.owner = nativeOwner;
            break;
          }
        }
      }
      if (chosenSlot == UINT32_MAX) {
        for (unsigned s = firstCreatureSlot; s < c.world.creatures.size(); ++s) {
          if (isDynamicSavedPoolSlot(c, s, firstCreatureSlot) &&
              !c.world.creatures[s].ai.active) {
            chosenSlot = s;
            break;
          }
        }
      }
    }
    if (chosenSlot == UINT32_MAX || chosenSlot >= c.world.creatures.size()) {
      ++report.skippedUnplacedCreatures;
      continue;
    }
    usedWizardSlots.insert(chosenSlot);

    auto &actor = c.world.creatures[chosenSlot];
    if (actor.ai.active)
      geom.reserve(actor, actor.ai.position, false);

    if (chosenSlot >= firstCreatureSlot) {
      const auto &wizTemplate = c.world.creatures[0];
      const auto &wizDef = profile_.native.types.at(0);
      actor.ai.slot = chosenSlot;
      actor.ai.owner = nativeOwner;
      actor.ai.type = 0;
      actor.ai.kind = 0;
      actor.width = static_cast<unsigned>(wizDef.width);
      actor.height = static_cast<unsigned>(wizDef.height);
      actor.movementKind = static_cast<unsigned>(wizDef.movementKind);
      actor.aimXY = actor.width == 1 ? 16 : 32;
      actor.aimZ = int(actor.height) * 8;
      actor.flag104 = wizTemplate.flag104;
      actor.formCapability = wizTemplate.formCapability;
      actor.block723 = wizTemplate.block723;
      actor.rangedDistance = wizTemplate.rangedDistance;
      actor.specialVision = 0u;
      actor.ai.flying = 0;
      actor.ai.physical = 0u;
      actor.hazardSensitive = wizDef.burnDamage != 0u ? 1u : 0u;
      actor.ai.ranged = wizTemplate.ai.ranged;
      actor.ai.bravery = wizTemplate.ai.bravery;
      actor.intelligence = wizTemplate.intelligence;
      actor.ai.hth = wizTemplate.ai.hth;
      actor.ai.enemyRadius = wizTemplate.ai.enemyRadius;
      actor.ai.allyRadius = wizTemplate.ai.allyRadius;
      actor.ai.retaliateThreshold = wizTemplate.ai.retaliateThreshold;
      if (c.native.ownerVisibility &&
          chosenSlot < c.native.ownerVisibility->definitions.size() &&
          !c.native.ownerVisibility->definitions.empty()) {
        c.native.ownerVisibility->definitions[chosenSlot] =
            c.native.ownerVisibility->definitions[0];
      }
      if (c.native.worldSummonGenerations &&
          chosenSlot < c.native.worldSummonGenerations->size()) {
        (*c.native.worldSummonGenerations)[chosenSlot] = 0u;
      }
      if (c.native.wizards && chosenSlot < c.native.wizards->usedSummonSlots.size())
        c.native.wizards->usedSummonSlots[chosenSlot] = 0u;
      syncMixedSummonSource(c, chosenSlot);
    } else if (chosenSlot == 0u) {
      actor.ai.owner = 0;
    }

    // Preserve saved wizard maximumHealth overrides (including dynamic pool wizard
    // slots and difficulty-scaled / scripted wizard HP overrides; validated by
    // validateNativeWizardConfiguration up to 100000).
    const unsigned restoredMaxHp = std::clamp(
        std::max({actor.ai.maximumHealth,
                  sc.maxHealth > 0 ? static_cast<unsigned>(sc.maxHealth) : 0u,
                  sc.health > 0 ? static_cast<unsigned>(sc.health) : 0u}),
        1u, 100000u);
    if (sc.intelligence > 0)
      actor.intelligence = sc.intelligence;
    else if (actor.intelligence < 0 && !profile_.native.types.empty())
      actor.intelligence = int(profile_.native.types[0].intelligence);
    actor.ai.maximumHealth = restoredMaxHp;
    resetCombatSlot(c, chosenSlot, restoredMaxHp);
    actor.ai.health = std::clamp(static_cast<unsigned>(sc.health), 1u, restoredMaxHp);

    if (c.native.wizards && chosenSlot < c.native.wizards->admission.resource.size()) {
      unsigned maxMana = 0u;
      for (auto &ctrl : c.native.wizards->controllers) {
        if (ctrl.actor == chosenSlot) {
          maxMana = ctrl.maximumMana;
          ctrl.canCastOnAllies = (sc.canCastOnAllies95a != 0u);
          if (sc.rawS737) {
            // Exact Chaos.exe Creature::Save (0x00526c18..0x00526d78):
            // s737[49..84] = Creature+0x936..+0x956 (9 AI personality weights read by 0x0040edb0).
            const auto &raw = *sc.rawS737;
            auto rdI32 = [&](std::size_t off) -> int {
              const std::uint32_t u =
                  static_cast<std::uint32_t>(raw[off]) |
                  (static_cast<std::uint32_t>(raw[off + 1u]) << 8u) |
                  (static_cast<std::uint32_t>(raw[off + 2u]) << 16u) |
                  (static_cast<std::uint32_t>(raw[off + 3u]) << 24u);
              std::int32_t s = 0;
              std::memcpy(&s, &u, sizeof(s));
              return int(s);
            };
            ctrl.spellbook.aggressiveAttack = rdI32(49u);
            ctrl.spellbook.cautiousAttack = rdI32(53u);
            ctrl.spellbook.occupyPowerPoint = rdI32(57u);
            ctrl.spellbook.collectMana = rdI32(61u);
            ctrl.spellbook.evadeDetection = rdI32(65u);
            ctrl.spellbook.scout = rdI32(69u);
            ctrl.spellbook.retreat = rdI32(73u);
            ctrl.spellbook.collectFood = rdI32(77u);
            ctrl.spellbook.protectWizard = rdI32(81u);
          }
          break;
        }
      }
      const unsigned capFp8 =
          maxMana > 0u ? (maxMana * 256u) : static_cast<unsigned>(std::max(0, sc.manaFp8));
      const unsigned manaFp8 =
          std::min(static_cast<unsigned>(std::max(0, sc.manaFp8)), capFp8);
      c.native.wizards->admission.resource[chosenSlot] = manaFp8;
      if (chosenSlot == 0u) {
        report.playerManaFp8 = static_cast<std::int32_t>(manaFp8);
        report.playerMaxMana = static_cast<std::int32_t>(
            sc.maxMana > 0 ? sc.maxMana : static_cast<std::int32_t>(maxMana));
      }
    }

    actor.ai.flying = (sc.flying108 != 0u) ? 1 : 0;
    if (sc.flag104 != 0u)
      actor.flag104 = sc.flag104;
    const auto targetCell =
        clampSavedTileToArena(config_, dims, sc.tileX, sc.tileY, sc.tileZ);
    // Exact Chaos.exe .sav load places creatures at their saved tile even when standing
    // inside active hazards (Gooey Blob, Fire, Tangle Vine, water) or mid-air; only fall
    // back to findLegalStandNear when the saved footprint is occupied by another actor.
    auto savedFootprintUnoccupied = [&](cs::model::Cell cell) -> bool {
      const int span = std::max(1, int(actor.width));
      const int h = std::max(1, int(actor.height));
      if (cell.x < 0 || cell.x >= dims.x || cell.y < 0 || cell.y >= dims.y ||
          cell.z < 0 || cell.z + h > dims.z)
        return false;
      for (int dz = 0; dz < h; ++dz) {
        for (int dy = 0; dy < span; ++dy) {
          const int wy = (cell.y + dy) % dims.y;
          for (int dx = 0; dx < span; ++dx) {
            const int wx = (cell.x + dx) % dims.x;
            const std::size_t idx =
                (static_cast<std::size_t>(cell.z + dz) * static_cast<std::size_t>(dims.y) +
                 static_cast<std::size_t>(wy)) *
                    static_cast<std::size_t>(dims.x) +
                static_cast<std::size_t>(wx);
            if (idx < c.native.cells.size() && c.native.cells[idx].occupant != 0xffffu)
              return false;
          }
        }
      }
      return true;
    };
    std::optional<cs::model::Cell> savedMoveDest;
    if (sc.motion618 != 0u && sc.hasRouteSnapshot) {
      const std::uint32_t cursor = sc.routeSnapshot[3];
      const std::uint32_t count = sc.routeSnapshot[4];
      if (count <= 16u && cursor < count) {
        auto toSigned = [](std::uint32_t v) -> int {
          return v <= 0x7fffffffu ? static_cast<int>(v) : -1 - static_cast<int>(~v);
        };
        const std::size_t at = 5u + 7u * cursor;
        const cs::model::Cell dest{
            toSigned(sc.routeSnapshot[at]),
            toSigned(sc.routeSnapshot[at + 1u]),
            toSigned(sc.routeSnapshot[at + 2u]),
        };
        if (!(dest == targetCell) && savedFootprintUnoccupied(dest))
          savedMoveDest = dest;
      }
    }
    const auto stand =
        savedMoveDest.has_value()
            ? std::optional<cs::model::Cell>(targetCell)
            : (savedFootprintUnoccupied(targetCell)
                   ? std::optional<cs::model::Cell>(targetCell)
                   : findLegalStandNear(c, actor, targetCell, actor.ai.flying != 0));
    if (!stand) {
      actor.ai.active = false;
      actor.ai.health = 0;
      ++report.skippedUnplacedCreatures;
      continue;
    }
    // Exact Chaos.exe CreatureType[24..26]+0xd8: rival wizards (Percival.ani,
    // Ariadne.ani, Lucan.ani, etc.) carry per-ANI walk sample banks that differ
    // from Cornelius's CREATURE_0 wizard1/3/5.ani. Populate BEFORE
    // applySavedActorPlacementAndCommand so restored m.samples uses ov.type_d8.
    {
      auto normalizeAnimKey = [](std::string name) {
        name = trim(name);
        const auto slash = name.find_last_of("/\\");
        if (slash != std::string::npos)
          name = name.substr(slash + 1u);
        std::string low = asciiLower(name);
        if (low.size() > 4u && low.substr(low.size() - 4u) == ".ani")
          low.resize(low.size() - 4u);
        return low;
      };
      std::string animKey = normalizeAnimKey(sc.animationFile);
      if (animKey.empty() && nativeOwner >= 0 &&
          static_cast<std::size_t>(nativeOwner) < profile_.allWizardAnimFiles.size()) {
        animKey = normalizeAnimKey(profile_.allWizardAnimFiles[static_cast<std::size_t>(nativeOwner)]);
      }
      if (!animKey.empty()) {
        if (const auto it = profile_.wizardAnimMotionSamples.find(animKey);
            it != profile_.wizardAnimMotionSamples.end() &&
            !profile_.native.types.empty()) {
          const bool diffSamples = it->second.type_d8 != profile_.native.types[0].scalar.type_d8;
          const bool diffRivalBody = (chosenSlot != 0u &&
                                      it->second.animationAsset < profile_.native.animation.size());
          if (diffSamples || diffRivalBody) {
            cs::NativeProviderState::ActorMotionOverride ov;
            ov.type_d8 = it->second.type_d8;
            ov.type_3c = reconstruction::groundMovementMaximum(ov.type_d8);
            ov.routeCostFactor = std::max(1, int(ov.type_3c));
            ov.bodyAsset = it->second.animationAsset;
            c.native.actorMotionOverrides[chosenSlot] = ov;
          }
        }
      }
    }
    applySavedActorPlacementAndCommand(c, geom, commands, config_, chosenSlot,
                                       *stand, sc, report, savedMoveDest);
    pe32IdToSlot[sc.creatureId] = chosenSlot;
    if (nativeOwner >= 0 &&
        static_cast<std::size_t>(nativeOwner) < c.environment.ownerController.size()) {
      c.environment.ownerController[static_cast<std::size_t>(nativeOwner)] =
          static_cast<int>(chosenSlot);
    }

    if (chosenSlot == 0u) {
      report.playerHealth = static_cast<std::int32_t>(actor.ai.health);
      report.playerMaxHealth = static_cast<std::int32_t>(actor.ai.maximumHealth);
    }
    ++report.restoredWizards;

    std::string actorName;
    if (const auto it = scriptCharById.find(static_cast<std::int32_t>(sc.creatureId));
        it != scriptCharById.end()) {
      actorName = it->second->name;
    } else if (chosenSlot == 0u) {
      actorName = savedCampaign.playerWizard.name.empty() ? config_.playerName
                                                          : savedCampaign.playerWizard.name;
    } else {
      actorName = armyName.empty() ? ("SavedWizard_" + std::to_string(sc.creatureId)) : armyName;
    }

    MissionActorBinding b;
    b.name = std::move(actorName);
    b.army = armyName.empty() ? config_.playerArmy : armyName;
    b.slot = chosenSlot;
    b.generation = chosenSlot < c.generations.size() ? c.generations[chosenSlot] : 1u;
    b.owner = nativeOwner;
    b.speciesId = static_cast<std::int32_t>(sc.speciesId);
    b.isWizard = true;
    // Exact Chaos.exe 0x0056c290 / 0x0046b133 (matching campaign_mission_init.cpp:371):
    // the player wizard is only an immediate-defeat KeyCharacter when explicitly marked
    // KeyCharacter=True in the EVT script (restored below at lines 4393-4408); otherwise
    // player death runs the 120-tick defeat countdown.
    b.keyCharacter = false;
    b.lastArenaPosition = *stand;
    b.lastScriptPosition = {sc.tileX, sc.tileY, sc.tileZ};
    restoreSavedActorInventory(c, actor, chosenSlot, nativeOwner, sc, b, report);
    newBindings.push_back(std::move(b));
  }
  if (!playerWizardPlaced && !c.world.creatures.empty() && c.world.creatures[0].ai.active) {
    if (!savedWorld.creatures.empty()) {
      // Player wizard is dead or already exited through a victory portal in the .sav:
      // deactivate slot 0 rather than resurrecting him at the mission spawn tile.
      // Exact Chaos.exe 0x00465490 -> 0x004667c0 (Owner::SetWizard(-1)):
      // clear ownerController[0] and set localOwner = -1 so post-death spectator
      // FOW (0x004f2825 / 0x004f2a9f) and orphaned-minion AI match retail.
      c.world.creatures[0].ai.active = false;
      c.world.creatures[0].ai.health = 0;
      c.environment.ownerController[0] = -1;
      if (c.native.wizards && c.native.wizards->economy.originalRules &&
          c.native.wizards->quickBattleRuntimes.empty()) {
        c.environment.localOwner = -1;
      }
    } else {
      geom.reserve(c.world.creatures[0], c.world.creatures[0].ai.position, true);
    }
  }
}

void CampaignMissionSession::restoreSavedCreatures(
    cs::Continuation &c, cs::model::OwnedCreatureCommands &commands,
    const assets::SavedWorld &savedWorld, unsigned firstCreatureSlot,
    const std::function<int(std::int32_t, std::string &)> &resolveNativeOwner,
    const std::map<std::int32_t, const assets::SavedScriptCharacter *> &scriptCharById,
    std::map<std::uint32_t, unsigned> &pe32IdToSlot,
    std::vector<MissionActorBinding> &newBindings,
    OriginalBattleImportReport &report) {
  cs::NativeCreatureGeometry geom(c, profile_.native);
  const auto dims = c.world.dimensions;

  for (const auto &sc : savedWorld.creatures) {
    if (isSavedWizardSpecies(sc.speciesId))
      continue;
    const bool isDeadCorpse =
        (sc.health <= 0 &&
         (sc.corpseState[0] != 0u || sc.corpseState[1] != 0u ||
          sc.behavior != 0u || sc.action != 0u));
    if (sc.health <= 0 && !isDeadCorpse) {
      ++report.skippedDeadCreatures;
      continue;
    }
    const auto spIt = profile_.dynamicSpecies.find(sc.speciesId);
    if (spIt == profile_.dynamicSpecies.end()) {
      ++report.skippedUnplacedCreatures;
      continue;
    }
    unsigned chosenSlot = UINT32_MAX;
    for (unsigned s = firstCreatureSlot; s < c.world.creatures.size(); ++s) {
      if (isDynamicSavedPoolSlot(c, s, firstCreatureSlot) &&
          !c.world.creatures[s].ai.active) {
        chosenSlot = s;
        break;
      }
    }
    if (chosenSlot == UINT32_MAX) {
      ++report.skippedUnplacedCreatures;
      continue;
    }

    std::string armyName;
    const int nativeOwner = resolveNativeOwner(sc.owner, armyName);
    const auto &sp = spIt->second;
    auto &actor = c.world.creatures[chosenSlot];

    applyLoadedSpeciesToActor(c, chosenSlot, nativeOwner, sp);
    const bool plannerSummonEligible =
        cs::isOrdinaryCombatType(actor.ai.type) && actor.ai.kind == 1;
    const auto targetCell =
        clampSavedTileToArena(config_, dims, sc.tileX, sc.tileY, sc.tileZ);

    if (isDeadCorpse) {
      if (plannerSummonEligible && chosenSlot < c.generations.size())
        ++c.generations[chosenSlot];
      const std::uint32_t chosenGen =
          chosenSlot < c.generations.size() ? c.generations[chosenSlot] : 1u;
      resetCombatSlot(c, chosenSlot, sp.maximumHealth);
      restoreSavedCreatureStatuses(c, chosenSlot, sc);
      actor.ai.active = true;
      actor.ai.health = 0u;
      actor.ai.corpseA = sc.corpseState[0];
      actor.ai.corpseB = sc.corpseState[1];
      actor.ai.position = targetCell;
      if (sc.worldX != 0 || sc.worldY != 0 || sc.worldZ != 0)
        actor.finePosition = {sc.worldX, sc.worldY, sc.worldZ};
      else
        geom.snap(actor, targetCell);
      actor.ai.behavior = sc.behavior != 0u ? sc.behavior : 5u;
      actor.ai.action = sc.action != 0u ? sc.action : 19u;
      // Exact Chaos.exe 0x004930d0 + death_behavior.cpp: actively dying creatures
      // still playing action 19 (before corpseA/corpseB are set on transition to
      // lying corpse action 3) retain map-cell occupancy and can intercept in-flight
      // projectiles (e.g. Celtic_R5 seg 9 ET 4 hitting dying Brownie at [57,47,6]).
      if (actor.ai.action == 19u && !actor.ai.corpseA && !actor.ai.corpseB) {
        const int span = std::max(1, int(actor.width));
        const int h = std::max(1, int(actor.height));
        bool footprintFree = (actor.ai.position.x >= 0 && actor.ai.position.x < dims.x &&
                              actor.ai.position.y >= 0 && actor.ai.position.y < dims.y &&
                              actor.ai.position.z >= 0 && actor.ai.position.z + h <= dims.z);
        for (int dz = 0; dz < h && footprintFree; ++dz) {
          for (int dy = 0; dy < span && footprintFree; ++dy) {
            const int wy = (actor.ai.position.y + dy) % dims.y;
            for (int dx = 0; dx < span && footprintFree; ++dx) {
              const int wx = (actor.ai.position.x + dx) % dims.x;
              const auto &cell = c.native.cells[static_cast<std::size_t>(
                  ((actor.ai.position.z + dz) * dims.y + wy) * dims.x + wx)];
              if (cell.occupant != 0xffffu && cell.occupant != actor.ai.slot + 1u)
                footprintFree = false;
            }
          }
        }
        if (footprintFree)
          geom.reserve(actor, actor.ai.position, true);
      }
      if (chosenSlot < c.actions.motion.size()) {
        c.actions.motion[chosenSlot].direction =
            (sc.direction608 < 8u) ? (sc.direction608 & 7u) : savedFacingToDir8(sc.facing);
      }
      if (plannerSummonEligible) {
        if (c.native.worldSummonGenerations && chosenSlot < c.native.worldSummonGenerations->size())
          (*c.native.worldSummonGenerations)[chosenSlot] = chosenGen;
        if (c.native.wizards && chosenSlot < c.native.wizards->usedSummonSlots.size())
          c.native.wizards->usedSummonSlots[chosenSlot] = 1u;
        syncMixedSummonSource(c, chosenSlot);
      }
      pe32IdToSlot[sc.creatureId] = chosenSlot;
      ++report.restoredDeadCorpses;
      continue;
    }

    actor.ai.flying = (sc.flying108 != 0u) ? 1 : 0;
    if (sc.flag104 != 0u)
      actor.flag104 = sc.flag104;
    auto savedFootprintUnoccupied = [&](cs::model::Cell cell) -> bool {
      const int span = std::max(1, int(actor.width));
      const int h = std::max(1, int(actor.height));
      if (cell.x < 0 || cell.x >= dims.x || cell.y < 0 || cell.y >= dims.y ||
          cell.z < 0 || cell.z + h > dims.z)
        return false;
      for (int dz = 0; dz < h; ++dz) {
        for (int dy = 0; dy < span; ++dy) {
          const int wy = (cell.y + dy) % dims.y;
          for (int dx = 0; dx < span; ++dx) {
            const int wx = (cell.x + dx) % dims.x;
            const std::size_t idx =
                (static_cast<std::size_t>(cell.z + dz) * static_cast<std::size_t>(dims.y) +
                 static_cast<std::size_t>(wy)) *
                    static_cast<std::size_t>(dims.x) +
                static_cast<std::size_t>(wx);
            if (idx < c.native.cells.size() && c.native.cells[idx].occupant != 0xffffu)
              return false;
          }
        }
      }
      return true;
    };
    std::optional<cs::model::Cell> savedMoveDest;
    if (sc.motion618 != 0u && sc.hasRouteSnapshot) {
      const std::uint32_t cursor = sc.routeSnapshot[3];
      const std::uint32_t count = sc.routeSnapshot[4];
      if (count <= 16u && cursor < count) {
        auto toSigned = [](std::uint32_t v) -> int {
          return v <= 0x7fffffffu ? static_cast<int>(v) : -1 - static_cast<int>(~v);
        };
        const std::size_t at = 5u + 7u * cursor;
        const cs::model::Cell dest{
            toSigned(sc.routeSnapshot[at]),
            toSigned(sc.routeSnapshot[at + 1u]),
            toSigned(sc.routeSnapshot[at + 2u]),
        };
        if (!(dest == targetCell) && savedFootprintUnoccupied(dest))
          savedMoveDest = dest;
      }
    }
    const auto stand =
        savedMoveDest.has_value()
            ? std::optional<cs::model::Cell>(targetCell)
            : (savedFootprintUnoccupied(targetCell)
                   ? std::optional<cs::model::Cell>(targetCell)
                   : findLegalStandNear(c, actor, targetCell, actor.ai.flying != 0));
    if (!stand) {
      actor.ai.active = false;
      actor.ai.health = 0;
      ++report.skippedUnplacedCreatures;
      continue;
    }
    if (plannerSummonEligible && chosenSlot < c.generations.size())
      ++c.generations[chosenSlot];
    const std::uint32_t chosenGen =
        chosenSlot < c.generations.size() ? c.generations[chosenSlot] : 1u;

    if (c.native.ownerVisibility &&
        chosenSlot < c.native.ownerVisibility->definitions.size()) {
      c.native.ownerVisibility->definitions[chosenSlot] = sp.sight;
      const auto &sharing = c.native.ownerVisibility->sharing;
      const unsigned actorOwner = static_cast<unsigned>(nativeOwner);
      for (unsigned observer = 0; observer < 8u; ++observer) {
        actor.ai.visible[observer] =
            (observer == actorOwner ||
             (c.world.relation[actorOwner][observer] &&
              sharing[actorOwner][observer]))
                ? 30
                : 0;
      }
    }
    // Exact Chaos.exe Creature::GetMaxHealth (0x005075f0..0x005076a8):
    // Non-wizard creatures compute max HP dynamically from species base HP and
    // veteran rank (+0x124: 1=Lord +50%, 2=King +100%); +0x8c1 is not populated
    // for them in Creature::Save. Apply the rank booster here so wounded
    // Lord/King creatures loaded from .sav keep their true max HP (e.g. for
    // Totem of Life / Heal eligibility).
    const unsigned rankBoostedMaxHp = static_cast<unsigned>(std::max<std::int32_t>(
        1, game::pe32ApplyCreatureRankBooster(static_cast<std::int32_t>(sp.maximumHealth),
                                              sc.rank124,
                                              profile_.pe32ManaSystemRules)));
    const unsigned restoredMaxHp = std::clamp(
        std::max({rankBoostedMaxHp,
                  sc.maxHealth > 0 ? static_cast<unsigned>(sc.maxHealth) : 0u,
                  sc.health > 0 ? static_cast<unsigned>(sc.health) : 0u}),
        1u, 100000u);
    actor.ai.maximumHealth = restoredMaxHp;
    resetCombatSlot(c, chosenSlot, restoredMaxHp);
    // Exact Chaos.exe 0x005194ae: creature+0x128 (s48Off+44 = sc.field128) stores
    // accumulated veterancy XP for combat creatures (species 1..23).
    if (sc.field128 > 0u && sc.field128 < 0x40000000u &&
        isCombatCreature(actor.ai.type) &&
        combat_detail::isVeterancyBackend(c)) {
      combat_detail::put(c.backend, combat_detail::xpOffset(c, chosenSlot) + 4u, sc.field128);
    }
    actor.ai.flying = (sc.flying108 != 0u) ? 1 : 0;
    if (sc.flag104 != 0u)
      actor.flag104 = sc.flag104;
    actor.ai.health = std::clamp(static_cast<unsigned>(sc.health), 1u, actor.ai.maximumHealth);
    applySavedActorPlacementAndCommand(c, geom, commands, config_, chosenSlot,
                                       *stand, sc, report, savedMoveDest);
    pe32IdToSlot[sc.creatureId] = chosenSlot;

    if (plannerSummonEligible) {
      if (c.native.worldSummonGenerations && chosenSlot < c.native.worldSummonGenerations->size())
        (*c.native.worldSummonGenerations)[chosenSlot] = chosenGen;
      if (c.native.wizards && chosenSlot < c.native.wizards->usedSummonSlots.size())
        c.native.wizards->usedSummonSlots[chosenSlot] = 1u;
      syncMixedSummonSource(c, chosenSlot);
    } else {
      if (c.native.worldSummonGenerations && chosenSlot < c.native.worldSummonGenerations->size())
        (*c.native.worldSummonGenerations)[chosenSlot] = 0u;
      if (c.native.wizards && chosenSlot < c.native.wizards->usedSummonSlots.size())
        c.native.wizards->usedSummonSlots[chosenSlot] = 0u;
      syncMixedSummonSource(c, chosenSlot);
    }
    ++report.restoredCreatures;

    std::string actorName;
    if (const auto it = scriptCharById.find(static_cast<std::int32_t>(sc.creatureId));
        it != scriptCharById.end()) {
      actorName = it->second->name;
    } else {
      actorName = "SavedCreature_" + std::to_string(sc.creatureId);
    }

    MissionActorBinding b;
    b.name = std::move(actorName);
    b.army = armyName.empty() ? "Wandering" : armyName;
    b.slot = chosenSlot;
    b.generation = chosenGen;
    b.owner = nativeOwner;
    b.speciesId = static_cast<std::int32_t>(sc.speciesId);
    b.isWizard = false;
    b.lastArenaPosition = *stand;
    b.lastScriptPosition = {sc.tileX, sc.tileY, sc.tileZ};
    restoreSavedActorInventory(c, actor, chosenSlot, nativeOwner, sc, b, report);
    newBindings.push_back(std::move(b));
  }
}

void CampaignMissionSession::restoreSavedWorldObjects(
    cs::Continuation &c, const assets::SavedWorld &savedWorld,
    OriginalBattleImportReport &report) {
  if (savedWorld.worldObjects.empty() && savedWorld.raw.empty())
    return;
  const auto dims = c.world.dimensions;
  c.native.worldObjects.clear();
  c.native.activeManaSpriteCount = 0u;
  knownActiveWorldObjects_.clear();
  std::vector<cs::model::Cell> savedPowerPoints;
  for (const auto &so : savedWorld.worldObjects) {
    if (c.native.worldObjects.size() >= 128u)
      break;
    const auto pos =
        clampSavedTileToArena(config_, dims, so.tileX, so.tileY, so.tileZ);
    const auto *spec = profile_.artifactCatalog.find(so.objectType);
    cs::NativeWorldObject obj;
    obj.active = true;
    obj.objectType = so.objectType;
    obj.position = pos;
    obj.region = so.dataE;
    if (so.objectType == 61u) {
      obj.category = cs::NativeWorldObjectKind::manaArtifact;
      obj.magnitude = 0u;
      savedPowerPoints.push_back(pos);
    } else if (so.objectType <= 6u && so.objectType != 5u) {
      obj.category = cs::NativeWorldObjectKind::food;
      obj.magnitude = so.dataA > 0
                          ? static_cast<unsigned>(so.dataA)
                          : (spec && spec->healthRestore > 0
                                 ? static_cast<unsigned>(spec->healthRestore)
                                 : 40u);
    } else if (so.objectType == 50u) {
      obj.category = cs::NativeWorldObjectKind::chest;
      obj.magnitude = (so.dataA >= 0 && so.dataA <= 122)
                          ? (1000u + static_cast<unsigned>(so.dataA))
                          : 0u;
      if (so.dataA < 0) {
        // Exact Chaos.exe 0x004681fb..0x00468209 / 0x00468463:
        // chest with dataA (+0x6a) == -1 is already opened / empty.
        obj.health = 0u;
        obj.maximumHealth = 1u;
        obj.owner = 2; // Opened sentinel skipped by combat_world_systems.cpp
      } else if (so.dataB != -1) {
        obj.health = static_cast<unsigned>(std::max(1, so.dataB));
        obj.maximumHealth = 1u;
        obj.owner = -1;
      } else {
        obj.health = 0u;
        obj.maximumHealth = 1u;
        obj.owner = 1; // Explicit unlocked sentinel for OpenChest (0x00468219)
      }
    } else if (so.objectType >= 53u && so.objectType <= 56u) {
      obj.category = cs::NativeWorldObjectKind::manaArtifact;
      obj.magnitude = so.dataA >= 0 ? static_cast<unsigned>(so.dataA)
                                    : (so.objectType - 52u);
    } else {
      obj.category = cs::NativeWorldObjectKind::manaArtifact;
      if (so.dataA > 0)
        obj.magnitude = static_cast<unsigned>(so.dataA);
      else if (spec && spec->manaRestore > 0)
        obj.magnitude = static_cast<unsigned>(spec->manaRestore);
      else if (so.charges > 0)
        obj.magnitude = static_cast<unsigned>(so.charges);
      else if (spec && spec->initialCharges > 0u)
        obj.magnitude = spec->initialCharges;
      else
        obj.magnitude = 1u;
      if (so.objectType == 19u) {
        // Exact Chaos.exe 0x004685dc -> 0x00543ee0(0x25): collected Mana Sprites play
        // [ANI_37] (EFFECTS1 seq 11, 7 ticks) in-place before despawning and have already
        // decremented g_activeManaSpriteCount.
        if (so.anim.present() && so.anim.animId == 11u) {
          obj.owner = 2;
          obj.maximumHealth = 7u;
          obj.health = (so.anim.frameIndex < 8u) ? (8u - so.anim.frameIndex) : 1u;
        } else {
          ++c.native.activeManaSpriteCount;
        }
      }
    }
    encounter::addWorldObject(c, obj);
    knownActiveWorldObjects_.insert(obj.id);
    ++report.restoredWorldObjects;
  }
  if (!savedPowerPoints.empty()) {
    if (c.native.wizards) {
      c.native.wizards->strategic.powerPoints = savedPowerPoints;
      if (!c.native.regions.empty()) {
        // Rebind powerPointRegions directly against the restored c.native.regions
        // (savedWorld.navigationRegions may have different region indices than the
        // initial .MPS startup graph).
        std::vector<int> rebound;
        rebound.reserve(savedPowerPoints.size());
        const cs::model::RegionalQuery ppQuery{{4, 1, 0, 1, 0, 0, 0}, false, false, false};
        cs::NativeCreatureGeometry geom(c, profile_.native);
        const auto graphSvc = cs::nativeRegionalGraphServices(c, profile_.native, geom);
        cs::model::RegionalServices lookupSvc;
        lookupSvc.legal = [&](cs::model::Cell q) {
          return graphSvc.legal(q, ppQuery.movement);
        };
        lookupSvc.line = [&](cs::model::Cell a, cs::model::Cell b) {
          return graphSvc.line ? graphSvc.line(a, b, ppQuery.movement) : false;
        };
        lookupSvc.boundedRoute = [&](cs::model::Cell a, cs::model::Cell b) {
          int budget = 12;
          const auto path = graphSvc.route(a, b, ppQuery.movement, budget);
          return !path.empty() && path.back() == b;
        };
        lookupSvc.danger = [](int) { return 0; };
        for (const auto &pt : savedPowerPoints) {
          int matched = -1;
          for (std::size_t ri = 0u; ri < c.native.regions.size(); ++ri) {
            if (c.native.regions[ri].position == pt) {
              matched = int(ri);
              break;
            }
          }
          if (matched < 0) {
            matched = cs::model::lookupNavigationRegion(
                c.native.regions, pt, ppQuery, dims, profile_.native.boundary, 0, 0,
                lookupSvc);
          }
          if (matched < 0) {
            int bestDist = std::numeric_limits<int>::max();
            for (std::size_t ri = 0u; ri < c.native.regions.size(); ++ri) {
              int dx = std::abs(pt.x - c.native.regions[ri].position.x);
              int dy = std::abs(pt.y - c.native.regions[ri].position.y);
              if (dims.x > 0)
                dx = std::min(dx, dims.x - dx);
              if (dims.y > 0)
                dy = std::min(dy, dims.y - dy);
              const int dz = pt.z - c.native.regions[ri].position.z;
              const int d2 = dx * dx + dy * dy + dz * dz;
              if (d2 < bestDist) {
                bestDist = d2;
                matched = int(ri);
              }
            }
          }
          rebound.push_back(matched);
        }
        c.native.wizards->strategic.powerPointRegions = std::move(rebound);
      }
    }
    if (profile_.mps)
      profile_.mps->powerPoints = savedPowerPoints;
  }
}

void CampaignMissionSession::restoreSavedDoorStates(
    const assets::SavedWorld &savedWorld, OriginalBattleImportReport &report) {
  const auto dims = session_.continuation().world.dimensions;
  const std::size_t expectedCells =
      (dims.x > 0 && dims.y > 0 && dims.z > 0)
          ? static_cast<std::size_t>(dims.x) * static_cast<std::size_t>(dims.y) *
                static_cast<std::size_t>(dims.z)
          : 0u;
  if (expectedCells == 0u ||
      savedWorld.mapWidth != static_cast<std::uint32_t>(dims.x) ||
      savedWorld.mapHeight != static_cast<std::uint32_t>(dims.y) ||
      savedWorld.mapDepth != static_cast<std::uint32_t>(dims.z) ||
      savedWorld.mapCells.size() != expectedCells) {
    return;
  }
  game::DoorStepResult doorStep;
  const auto existingDoors = doors_.doors();
  for (const auto &door : existingDoors) {
    const auto cells = door.occupiedCells();
    if (cells.empty())
      continue;
    std::size_t validCount = 0u;
    std::size_t openCellCount = 0u;
    bool anyLockedFlag = false;
    bool anyUnlockedFlag = false;
    for (const auto &pt : cells) {
      if (pt.x < 0 || pt.x >= dims.x || pt.y < 0 || pt.y >= dims.y ||
          pt.z < 0 || pt.z >= dims.z)
        continue;
      const std::size_t idx =
          (static_cast<std::size_t>(pt.z) * static_cast<std::size_t>(dims.y) +
           static_cast<std::size_t>(pt.y)) *
              static_cast<std::size_t>(dims.x) +
          static_cast<std::size_t>(pt.x);
      const auto &mc = savedWorld.mapCells[idx];
      ++validCount;
      if (mc.tileKind == 0u && (mc.flags & 0x4000u) == 0u)
        ++openCellCount;
      if ((mc.flags & 0x0100u) != 0u)
        anyLockedFlag = true;
      if ((mc.flags & 0x0080u) != 0u)
        anyUnlockedFlag = true;
    }
    if (validCount == 0u)
      continue;
    if (openCellCount == validCount && door.blocksPassage()) {
      if (doors_.restoreDoorState(door.id, game::DoorState::open,
                                  game::DoorLockMode::unlocked, &doorStep)) {
        ++report.restoredOpenDoors;
      }
    } else if (door.lockMode == game::DoorLockMode::keyObject &&
               !anyLockedFlag && anyUnlockedFlag) {
      if (doors_.restoreDoorState(door.id, door.state,
                                  game::DoorLockMode::unlocked, &doorStep)) {
        ++report.restoredUnlockedDoors;
      }
    }
  }
  // When savedWorld.navigationRegions was already restored alongside savedWorld.mapCells,
  // c.native.cells and c.native.regions already reflect all open doors; invoking
  // applyDoorTerrainDeltas would enqueue a spurious RegionManager repair that mutates
  // the exact saved navigation graph.
  if (!doorStep.terrainDeltas.empty() && savedWorld.navigationRegions.empty())
    applyDoorTerrainDeltas(doorStep.terrainDeltas);

  // Also restore any remaining non-door mid-battle terrain edits from Map::Save (0x00501a60),
  // such as collapsed arena walls/ceilings (TerrainEvent = COLLAPSE/DESTRUCTION/CREATION),
  // bridges, Wall of Stone, Bury, or blast craters.
  const std::size_t terrainCount = profile_.native.terrain.size();
  session_.mutate([&](cs::Continuation &c) {
    if (c.native.cells.size() != expectedCells)
      return;
    bool changed = false;
    for (std::size_t idx = 0u; idx < expectedCells; ++idx) {
      const auto &mc = savedWorld.mapCells[idx];
      auto &cell = c.native.cells[idx];
      if (mc.tileKind == cell.kind)
        continue;
      if (mc.tileKind >= terrainCount)
        continue;
      cell.kind = mc.tileKind;
      if (mc.tileKind == 0u) {
        cell.flags &= static_cast<std::uint16_t>(~0x4000u);
        if (cell.occupant == 0xffffu && (cell.flags & 0x2000u) == 0u)
          cell.links |= 0x0080u;
      } else {
        if ((mc.flags & 0x4000u) != 0u)
          cell.flags |= 0x4000u;
        cell.links &= static_cast<std::uint16_t>(~0x0080u);
      }
      changed = true;
    }
    if (changed) {
      ++c.native.cellEpoch;
      c.native.geometryCache.reset();
    }
    if (c.native.wizards) {
      // Exact Chaos.exe LoadGame (0x0046a4b9 -> 0x0046b598): set the one-shot
      // Brain 1 bootstrap flag [edi+0x100b0] = 1 so the first post-load tick runs
      // with unlimited (0x7fffffff) planning budget across all ready AI wizards.
      c.native.wizards->pe32Brain1Bootstrap = true;
    }
    cs::updateNativeWorldPlannerSources(c);
    if (profile_.pe32DualOwnerBrain)
      profile_.pe32DualOwnerBrain->reset();
  });

  // Restore exact PE32 Map+0x7dc persistent 3D explored FOW shroud grid
  // (saved in Map::Save 0x00501a60 as map-byte-state of size ((depth+1)/2)*w*h).
  const std::size_t expectedShroud =
      static_cast<std::size_t>(dims.x) * static_cast<std::size_t>(dims.y) *
      static_cast<std::size_t>((dims.z + 1) / 2);
  if (savedWorld.mapShroudGrid.size() == expectedShroud) {
    savedFowShroudGrid_ = savedWorld.mapShroudGrid;
  }
  savedWorldCounter_ = savedWorld.counter;
}

std::set<std::uint32_t> CampaignMissionSession::restoreSavedEventsAndDiplomacy(
    const assets::SavedWorld &savedWorld,
    const std::map<std::int32_t, std::string> &pe32OwnerName,
    OriginalBattleImportReport &report) {
  std::set<std::uint32_t> completedPortalEventIds;
  bool anyStateSlotDiplomacy = false;
  for (const auto &slot : savedWorld.stateSlots) {
    if (slot.hasDiplomacy) {
      anyStateSlotDiplomacy = true;
      break;
    }
  }
  if (savedWorld.events.empty() && !anyStateSlotDiplomacy)
    return completedPortalEventIds;

  auto snap = runner_.snapshot();
  if (!savedWorld.events.empty()) {
    std::map<std::uint32_t, const assets::SavedWorldEvent *> evById;
    for (const auto &se : savedWorld.events) {
      if (se.valid) {
        evById[se.eventId] = &se;
        if (se.eventType == 4u && se.state == 2u)
          completedPortalEventIds.insert(se.eventId);
      }
    }
    if (savedWorld.counter > 0u)
      snap.elapsedTicks = savedWorld.counter;
    const bool fullBinaryEventTable = !savedWorld.raw.empty();
    const auto &scriptEvents = runner_.script().events;
    for (std::size_t i = 0; i < scriptEvents.size() && i < snap.slots.size(); ++i) {
      const auto &ev = scriptEvents[i];
      const auto it = evById.find(ev.id);
      if (it == evById.end()) {
        // Exact Chaos.exe EventManager::Load (0x0056cdf7..0x0056ce2a): slots beyond
        // saved eventCount (or saved with valid == 0) are reset to valid=0 and never fire.
        if (fullBinaryEventTable) {
          snap.slots[i].completed = true;
          snap.slots[i].prePauseRemaining = -1;
          snap.slots[i].postPauseRemaining = 0;
        }
        continue;
      }
      const auto &se = *it->second;
      if (se.artefactTriggerCount > 0)
        snap.slots[i].artefactTriggerCount = se.artefactTriggerCount;
      const std::int32_t limit = ev.numberOfActions.value_or(1);
      if (se.state == 2u) {
        snap.slots[i].completed = true;
        snap.slots[i].prePauseRemaining = -1;
        snap.slots[i].postPauseRemaining = 0;
        const std::uint32_t reqActs =
            limit > 0 ? static_cast<std::uint32_t>(limit) : 1u;
        snap.slots[i].actionsExecuted = std::max(snap.slots[i].actionsExecuted, reqActs);
        ++report.restoredCompletedEvents;
      } else if (se.state == 1u) {
        // Exact Chaos.exe EventManager::Update (0x00564b47): state == 1 covers BOTH
        // active prePause (+0x10 > 0) and active postPause cooldown (+0x18 > 0).
        snap.slots[i].completed = false;
        if (se.prePause > 0) {
          snap.slots[i].prePauseRemaining = se.prePause;
          snap.slots[i].postPauseRemaining = 0;
          if (limit > 0 && se.remainingActions >= 0 && se.remainingActions <= limit) {
            snap.slots[i].actionsExecuted =
                static_cast<std::uint32_t>(limit - se.remainingActions);
          }
        } else if (se.postPause > 0) {
          snap.slots[i].prePauseRemaining = -1;
          snap.slots[i].postPauseRemaining = se.postPause;
          if (limit > 0 && se.remainingActions >= 0 && se.remainingActions <= limit) {
            const std::int32_t fired = std::clamp(limit - se.remainingActions + 1, 1, limit);
            snap.slots[i].actionsExecuted = static_cast<std::uint32_t>(fired);
          } else {
            snap.slots[i].actionsExecuted = std::max(snap.slots[i].actionsExecuted, 1u);
          }
        } else {
          // Active with both live timers at 0:
          // - COMMAND events (type == 1) remain state == 1 (activeCommand) until
          //   EventManager::Update (0x00564bbf..0x00564c77) verifies Brain TaskKind 5
          //   and resets orphaned commands to state == 0 without calling FinishEvent.
          // - DIALOGUE events (type == 2) with remainingActions == 0 already fired
          //   before the save and must not re-fire a second action on tick base+1.
          snap.slots[i].prePauseRemaining = -1;
          snap.slots[i].postPauseRemaining = 0;
          if (ev.type == assets::ScenarioEventType::command) {
            snap.slots[i].activeCommand = true;
            if (limit > 0 && se.remainingActions >= 0 && se.remainingActions <= limit) {
              const std::int32_t fired = std::clamp(limit - se.remainingActions + 1, 1, limit);
              snap.slots[i].actionsExecuted = static_cast<std::uint32_t>(fired);
            } else {
              snap.slots[i].actionsExecuted = std::max(snap.slots[i].actionsExecuted, 1u);
            }
          } else if (ev.type == assets::ScenarioEventType::dialogue) {
            // Exact Chaos.exe EventManager::Update (0x00564b47): any DIALOGUE event saved
            // in state == 1 with prePause == 0 and postPause == 0 (whether remainingActions == 0
            // like Medieval_R12 EVENT_56 or > 0 like Celtic_R9 EVENT_4) remains ACTIVE
            // (state == 1): it never re-fires and does NOT satisfy Complete1..5 on downstream
            // chained dialogues until dismissed.
            snap.slots[i].activeDialogue = true;
            if (limit > 0 && se.remainingActions >= 0 && se.remainingActions <= limit) {
              snap.slots[i].actionsExecuted =
                  static_cast<std::uint32_t>(limit - se.remainingActions);
            } else if (limit > 0 && se.remainingActions == 0) {
              snap.slots[i].actionsExecuted = static_cast<std::uint32_t>(limit);
            }
          } else if (limit > 0 && se.remainingActions >= 0 && se.remainingActions <= limit) {
            snap.slots[i].actionsExecuted =
                static_cast<std::uint32_t>(limit - se.remainingActions);
          }
        }
        ++report.restoredActiveEvents;
      } else if (se.state == 3u) {
        snap.slots[i].completed = false;
        snap.slots[i].prePauseRemaining = -1;
        snap.slots[i].postPauseRemaining = se.postPause > 0 ? se.postPause : 1;
        if (limit > 0 && se.remainingActions >= 0 && se.remainingActions <= limit) {
          const std::int32_t fired = std::clamp(limit - se.remainingActions + 1, 1, limit);
          snap.slots[i].actionsExecuted = static_cast<std::uint32_t>(fired);
        } else {
          snap.slots[i].actionsExecuted = std::max(snap.slots[i].actionsExecuted, 1u);
        }
        ++report.restoredActiveEvents;
      } else if (se.state == 0u && limit > 0 && se.remainingActions >= 0 &&
                 se.remainingActions < limit) {
        snap.slots[i].actionsExecuted =
            static_cast<std::uint32_t>(limit - se.remainingActions);
      }
    }
  }

  if (anyStateSlotDiplomacy && !snap.diplomacy.armyNames.empty()) {
    const std::size_t nArmies = snap.diplomacy.armyNames.size();
    if (snap.diplomacy.visionMatrix.size() != nArmies) {
      snap.diplomacy.visionMatrix.assign(nArmies, std::vector<std::uint8_t>(nArmies, 0u));
      for (std::size_t i = 0; i < nArmies; ++i)
        snap.diplomacy.visionMatrix[i][i] = 1u;
    }
    snap.diplomacy.allianceLockMatrix.assign(nArmies, std::vector<std::uint8_t>(nArmies, 0u));
    auto findArmyIdx = [&](std::string_view name) -> std::optional<std::size_t> {
      for (std::size_t i = 0; i < nArmies; ++i) {
        if (eqIgnoreCase(snap.diplomacy.armyNames[i], name))
          return i;
      }
      return std::nullopt;
    };
    std::map<std::uint32_t, std::size_t> peSlotToDipIdx;
    for (const auto &slot : savedWorld.stateSlots) {
      if (slot.slot >= 8u)
        continue;
      const auto nameIt = pe32OwnerName.find(static_cast<std::int32_t>(slot.slot));
      if (nameIt == pe32OwnerName.end())
        continue;
      if (const auto idx = findArmyIdx(nameIt->second))
        peSlotToDipIdx[slot.slot] = *idx;
    }
    for (const auto &slotA : savedWorld.stateSlots) {
      if (!slotA.hasDiplomacy || slotA.slot >= 8u)
        continue;
      const auto itA = peSlotToDipIdx.find(slotA.slot);
      if (itA == peSlotToDipIdx.end())
        continue;
      const std::size_t idxA = itA->second;
      for (const auto &[peSlotB, idxB] : peSlotToDipIdx) {
        if (peSlotB == slotA.slot || idxA == idxB || peSlotB >= 8u)
          continue;
        snap.diplomacy.matrix[idxA][idxB] =
            (slotA.friendly[peSlotB] != 0u) ? assets::ArmyRelation::friendly
                                            : assets::ArmyRelation::enemy;
        // Exact Chaos.exe 0x004f28aa: ArmyState[sourceOwner].canView[viewerOwner] (+0x20)
        // means viewerOwner sees through sourceOwner's eyes -> visionMatrix[viewer][viewed].
        snap.diplomacy.visionMatrix[idxB][idxA] =
            (slotA.canView[peSlotB] != 0u) ? 1u : 0u;
        snap.diplomacy.allianceLockMatrix[idxA][idxB] =
            (slotA.allianceLocked[peSlotB] != 0u) ? 1u : 0u;
        ++report.restoredDiplomacyPairs;
      }
    }
  }

  runner_.restore(snap);
  return completedPortalEventIds;
}

void CampaignMissionSession::restoreSavedOpenPortals(
    const assets::SavedWorld &savedWorld,
    const std::set<std::uint32_t> &completedPortalEventIds,
    OriginalBattleImportReport &report) {
  if (savedWorld.effects.empty() && savedWorld.raw.empty())
    return;
  portals_.clear();
  const auto dims = session_.continuation().world.dimensions;
  std::vector<const assets::ScenarioEvent *> candidateEvents;
  for (const auto &ev : runner_.script().events) {
    if (ev.valid && ev.type == assets::ScenarioEventType::portal &&
        completedPortalEventIds.count(ev.id) != 0u) {
      candidateEvents.push_back(&ev);
    }
  }
  if (candidateEvents.empty()) {
    for (const auto &ev : runner_.script().events) {
      if (ev.valid && ev.type == assets::ScenarioEventType::portal)
        candidateEvents.push_back(&ev);
    }
  }
  std::set<std::uint32_t> usedEventIds;
  for (const auto &eff : savedWorld.effects) {
    if (eff.effectType != 62u && eff.effectType != 65u)
      continue;
    const game::Point scriptPos{
        std::clamp(eff.tileX, 0, std::max(0, dims.x - 1)),
        std::clamp(eff.tileY, 0, std::max(0, dims.y - 1)),
        std::clamp(eff.tileZ, 0, std::max(0, dims.z - 1)),
    };
    const bool isDeathPortal = (eff.effectType == 62u);
    const assets::ScenarioEvent *matchedEv = nullptr;
    int bestScore = std::numeric_limits<int>::max();
    for (const auto *ev : candidateEvents) {
      if (usedEventIds.count(ev->id) != 0u)
        continue;
      const bool evIsDeathPortal =
          ev->portal.portalCharacter.has_value() && !ev->portal.portalCharacter->empty() &&
          !eqIgnoreCase(*ev->portal.portalCharacter, config_.playerName) &&
          !eqIgnoreCase(*ev->portal.portalCharacter, "NULL");
      int score = (evIsDeathPortal == isDeathPortal) ? 0 : 10000;
      if (ev->portal.portalLocation && !ev->portal.portalLocation->empty()) {
        if (const auto center = runner_.areas().centerOf(*ev->portal.portalLocation)) {
          score += std::abs(center->x - scriptPos.x) + std::abs(center->y - scriptPos.y) +
                   std::abs(center->z - scriptPos.z);
        }
      }
      if (score < bestScore) {
        bestScore = score;
        matchedEv = ev;
      }
    }
    MissionPortal mp;
    mp.scriptPosition = scriptPos;
    mp.arenaPosition = config_.coordTransform.toArena(scriptPos, dims.z);
    mp.open = true;
    mp.openedTick = savedWorld.counter;
    mp.effectType = eff.effectType;
    if (matchedEv) {
      usedEventIds.insert(matchedEv->id);
      mp.eventId = matchedEv->id;
      if (matchedEv->portal.portalLocation)
        mp.locationName = *matchedEv->portal.portalLocation;
      if (matchedEv->portal.portalCharacter &&
          !eqIgnoreCase(*matchedEv->portal.portalCharacter, "NULL")) {
        mp.exitCharacter = *matchedEv->portal.portalCharacter;
      }
      if (matchedEv->portal.portalCountdown && *matchedEv->portal.portalCountdown > 0)
        mp.countdown = *matchedEv->portal.portalCountdown;
    }
    portals_.push_back(std::move(mp));
    ++report.restoredPortals;
  }
  if (!portals_.empty()) {
    // Match live portal opening (campaign_mission_dialogue_portals.cpp:539-545):
    // each open portal maintains a permanent owner-0 observation point (range 6)
    // so its surrounding cells remain illuminated across .sav loads / re-anchors.
    session_.mutate([&](cs::Continuation &c) {
      for (const auto &mp : portals_) {
        if (!mp.open)
          continue;
        const bool alreadyPresent = std::any_of(
            c.native.observationPoints.begin(), c.native.observationPoints.end(),
            [&](const cs::NativeObservationPoint &op) {
              return op.permanent && op.owner == 0 && op.position == mp.arenaPosition;
            });
        if (alreadyPresent)
          continue;
        cs::NativeObservationPoint op;
        op.position = mp.arenaPosition;
        op.owner = 0;
        op.range = 6;
        op.permanent = true;
        op.trueSight = false;
        addObservationPoint(c, op);
      }
    });
    relocateCollectibleItemsOffOpenPortals();
  }
}

CampaignMissionSession::OriginalBattleImportReport
CampaignMissionSession::applyOriginalSavedWorld(
    const assets::SavedWorld &savedWorld,
    const assets::SavedCampaignProgress &savedCampaign) {
  OriginalBattleImportReport report;
  report.realm = savedCampaign.realmName;
  report.regionId = savedCampaign.activeBattleRegionId
                        ? static_cast<std::int32_t>(*savedCampaign.activeBattleRegionId)
                        : 1;
  report.mapPath = savedWorld.mapPath.empty()
                       ? savedCampaign.activeBattleMapPath.value_or(std::string{})
                       : savedWorld.mapPath;
  report.prngSeed = savedCampaign.activeBattlePrngSeed.value_or(17u);
  savedWorldCounter_ = savedWorld.counter;

  // 1. Hydrate ScenarioRunner campaign flags (0..59) and completed regions (1..36).
  hydrateSavedCampaignFlagsAndRegions(savedCampaign, report);

  // 2. Build PE32 army slot -> native owner (0..7) and army name mappings.
  // Note: PE32 Army_0 is NOT always the human player (e.g. Greek R9 Mount Erymanthos
  // has Army_0 = Wandering (hostile) and Army_1 = Cornelius (human)). Only map a
  // state slot to native owner 0 when it is explicitly human or matches playerArmy/playerName,
  // falling back to slot 0 only when no slot identifies the player.
  std::map<std::int32_t, int> pe32OwnerToNative;
  std::map<std::int32_t, std::string> pe32OwnerName;
  bool anyExplicitPlayerSlot = false;
  for (const auto &slot : savedWorld.stateSlots) {
    if (slot.isHuman || eqIgnoreCase(slot.name, config_.playerArmy) ||
        eqIgnoreCase(slot.name, config_.playerName)) {
      anyExplicitPlayerSlot = true;
      break;
    }
  }
  ownerMarkerColors_ = {{1u, 2u, 3u, 4u, 5u, 6u, 7u, 0u}};
  hasOwnerMarkerColors_ = false;
  savedCreaturePrintFx_.clear();
  savedLightningSegments_.clear();
  savedLightningSegments_.reserve(savedWorld.lightningSegments.size());
  for (const auto &seg : savedWorld.lightningSegments) {
    if (seg.remainingTicks <= 0)
      continue;
    CampaignMissionCheckpoint::SavedLightningSegment s;
    s.x0 = seg.x0;
    s.y0 = seg.y0;
    s.z0 = seg.z0;
    s.x1 = seg.x1;
    s.y1 = seg.y1;
    s.z1 = seg.z1;
    s.remainingTicks = seg.remainingTicks;
    s.style = seg.style;
    s.param20 = seg.param20;
    s.param24 = seg.param24;
    savedLightningSegments_.push_back(s);
  }
  for (const auto &slot : savedWorld.stateSlots) {
    const std::int32_t peOwner = static_cast<std::int32_t>(slot.slot);
    const bool isPlayerSlot =
        slot.isHuman || eqIgnoreCase(slot.name, config_.playerArmy) ||
        eqIgnoreCase(slot.name, config_.playerName) ||
        (!anyExplicitPlayerSlot && slot.slot == 0u && slot.name.empty());
    std::string armyName = slot.name;
    if (armyName.empty() && !isPlayerSlot) {
      for (const auto &[cfgKey, cfgIdx] : config_.pe32ArmyIndices) {
        if (cfgIdx == peOwner) {
          armyName = cfgKey;
          break;
        }
      }
    }
    if (armyName.empty())
      armyName = isPlayerSlot ? config_.playerArmy : ("Army_" + std::to_string(slot.slot));
    pe32OwnerName[peOwner] = armyName;
    const int natOwner = isPlayerSlot ? 0 : ensureArmyOwner(armyName);
    pe32OwnerToNative[peOwner] = natOwner;
    if (natOwner >= 0 && natOwner < 8 && slot.wizardIndex >= 0 && slot.wizardIndex < 12) {
      ownerMarkerColors_[static_cast<std::size_t>(natOwner)] =
          static_cast<std::uint32_t>(slot.wizardIndex);
      hasOwnerMarkerColors_ = true;
    }
  }
  auto resolveNativeOwner = [&](std::int32_t peOwner, std::string &armyOut) -> int {
    if (const auto nameIt = pe32OwnerName.find(peOwner); nameIt != pe32OwnerName.end())
      armyOut = nameIt->second;
    else if (peOwner == 0 && !anyExplicitPlayerSlot)
      armyOut = config_.playerArmy;
    else
      armyOut = "Wandering";
    if (const auto it = pe32OwnerToNative.find(peOwner); it != pe32OwnerToNative.end())
      return it->second;
    if (peOwner == 0 && !anyExplicitPlayerSlot)
      return 0;
    return ensureArmyOwner(armyOut);
  };

  // 3. Correlate ScriptState character roster entries by PE32 creatureId.
  std::map<std::int32_t, const assets::SavedScriptCharacter *> scriptCharById;
  if (savedCampaign.scriptState.populated) {
    for (const auto &ch : savedCampaign.scriptState.characters) {
      if (ch.creatureId >= 0 && !ch.name.empty())
        scriptCharById[ch.creatureId] = &ch;
    }
  }

  std::vector<MissionActorBinding> newBindings;
  session_.mutateWithCommands([&](cs::Continuation &c,
                                  cs::model::OwnedCreatureCommands &commands) {
    const unsigned firstCreatureSlot =
        (c.native.wizards && !c.native.wizards->controllers.empty())
            ? unsigned(c.native.wizards->controllers.size())
            : 2u;
    cs::NativeCreatureGeometry geom(c, profile_.native);
    const bool playerWasActive =
        !c.world.creatures.empty() && c.world.creatures[0].ai.active;
    if (playerWasActive)
      geom.reserve(c.world.creatures[0], c.world.creatures[0].ai.position, false);
    for (unsigned s = 1u; s < c.world.creatures.size(); ++s) {
      auto &actor = c.world.creatures[s];
      if (actor.ai.active)
        geom.reserve(actor, actor.ai.position, false);
      actor.ai.active = false;
      actor.ai.health = 0;
      if (s >= firstCreatureSlot) {
        if (c.native.wizards && s < c.native.wizards->usedSummonSlots.size())
          c.native.wizards->usedSummonSlots[s] = 0u;
        syncMixedSummonSource(c, s);
      }
    }
    // Restore modified terrain cells (craters, collapsed bridges, open doors, etc.)
    // from Map::Save (0x00501a60) BEFORE placing actors so stand/route checks see the
    // exact saved terrain geometry. Strip live occupancy bits (0x0003) and clear
    // occupant IDs because restoreSavedWizards/Creatures re-reserves all living actors.
    {
      const auto dims = c.world.dimensions;
      if (savedWorld.mapWidth == static_cast<std::uint32_t>(dims.x) &&
          savedWorld.mapHeight == static_cast<std::uint32_t>(dims.y) &&
          savedWorld.mapDepth == static_cast<std::uint32_t>(dims.z) &&
          savedWorld.mapCells.size() == c.native.cells.size()) {
        for (std::size_t idx = 0; idx < c.native.cells.size(); ++idx) {
          const auto &mc = savedWorld.mapCells[idx];
          const std::uint16_t cleanFlags =
              static_cast<std::uint16_t>(mc.flags & ~0x0003u);
          if (c.native.cells[idx].kind != mc.tileKind ||
              c.native.cells[idx].links != mc.links ||
              c.native.cells[idx].flags != cleanFlags ||
              c.native.cells[idx].occupant != 0xffffu) {
            c.native.cells[idx].kind = mc.tileKind;
            c.native.cells[idx].links = mc.links;
            c.native.cells[idx].flags = cleanFlags;
            c.native.cells[idx].occupant = 0xffffu;
            ++report.restoredTerrainCells;
          }
        }
        if (report.restoredTerrainCells > 0u) {
          ++c.native.cellEpoch;
          c.native.geometryCache.reset();
        }
      }
    }
    // Restore exact RegionManager navigation graph (0x006eaf08, 660 B/node) from .sav
    // so random-stitched battle maps match Chaos.exe regional pathfinding and
    // HermesAtCharacter neighbor-region placement (0x005672da..0x005673f4).
    if (!savedWorld.navigationRegions.empty() && savedWorld.navigationRegions.size() <= 4096u) {
      const auto dims = c.world.dimensions;
      const std::size_t nReg = savedWorld.navigationRegions.size();
      std::vector<cs::model::NavigationRegion> restoredRegions(nReg);
      bool allCoordsValid = (dims.x > 0 && dims.y > 0 && dims.z > 0);
      for (std::size_t ri = 0u; ri < nReg && allCoordsValid; ++ri) {
        const auto &sr = savedWorld.navigationRegions[ri];
        if (sr.x < 0 || sr.x >= dims.x || sr.y < 0 || sr.y >= dims.y ||
            sr.z < 0 || sr.z >= dims.z) {
          allCoordsValid = false;
          break;
        }
        auto &nr = restoredRegions[ri];
        nr.position = {sr.x, sr.y, sr.z};
        nr.parameter = sr.parameter;
        nr.traffic = sr.traffic;
        for (auto &row : nr.danger)
          row.fill(0u);
        for (auto &row : nr.deductedDanger)
          row.fill(0u);
        for (int peOwner = 0; peOwner < 8; ++peOwner) {
          std::string dummyArmy;
          const int natOwner = resolveNativeOwner(peOwner, dummyArmy);
          if (natOwner >= 0 && natOwner < 8) {
            nr.danger[static_cast<std::size_t>(natOwner)] =
                sr.danger[static_cast<std::size_t>(peOwner)];
            nr.deductedDanger[static_cast<std::size_t>(natOwner)] =
                sr.deductedDanger[static_cast<std::size_t>(peOwner)];
          }
        }
        nr.dangerBase = sr.dangerBase;
        for (std::size_t ci = 0u; ci < 18u; ++ci) {
          const auto &sc = sr.connections[ci];
          if (sc.cost > 0 && sc.destination >= 0 &&
              static_cast<std::size_t>(sc.destination) < nReg) {
            nr.connections[ci].cost = sc.cost;
            nr.connections[ci].destination = sc.destination;
            nr.connections[ci].clearance = sc.clearance;
          } else {
            nr.connections[ci] = {0, -1, {}};
          }
        }
      }
      if (allCoordsValid) {
        c.native.regions = std::move(restoredRegions);
        c.native.route.useRegions = true;
        c.native.regionalSearch = {};
        for (auto &seg : c.actions.segments) {
          seg.regionPending = false;
          seg.regionCursor = 0u;
          seg.regionPath.fill(-1);
        }
        for (auto &cr : c.world.creatures)
          cr.region = -1;
        if (c.native.regionalMaintenance) {
          auto &m = c.native.regionalMaintenance->state;
          m.probe = {};
          if (savedWorld.navigationMaintenance.populated &&
              savedWorld.navigationMaintenance.queue.size() == m.queue.size()) {
            const auto &snm = savedWorld.navigationMaintenance;
            m.read = snm.read % static_cast<unsigned>(m.queue.size());
            m.write = snm.write % static_cast<unsigned>(m.queue.size());
            for (std::size_t qi = 0u; qi < m.queue.size(); ++qi) {
              const auto &qe = snm.queue[qi];
              if (qe.region >= 0 && static_cast<std::size_t>(qe.region) < nReg)
                m.queue[qi] = {qe.region, qe.mode, qe.priority};
              else
                m.queue[qi] = {-1, -1, -1};
            }
            // RegionManager::Save does not serialize the transient A* open-set probe
            // (m.probe); if a repair node was already active at save time, re-prepend
            // it at the head of m.queue with m.active = -1 so maintainNavigationGraph
            // pops it with reset = true on the next tick and drains the full queue.
            if (snm.active >= 0 && static_cast<std::size_t>(snm.active) < nReg) {
              const unsigned prevRead =
                  (m.read + static_cast<unsigned>(m.queue.size()) - 1u) %
                  static_cast<unsigned>(m.queue.size());
              if (m.queue[prevRead].node == -1) {
                const int activeMode = snm.opening ? 1 : (snm.closing ? 2 : 0);
                m.queue[prevRead] = {snm.active, activeMode, 0};
                m.read = prevRead;
              }
            }
            m.active = -1;
            m.other = 0;
            m.stage = 0;
            m.height = 0;
            m.remaining = 0;
            m.opening = false;
            m.closing = false;
            m.working = {0, -1, {}};
            m.previous = {0, -1, {}};
          } else {
            m.active = -1;
            m.other = 0;
            m.stage = 0;
            m.height = 0;
            m.remaining = 0;
            m.opening = false;
            m.closing = false;
            m.read = 0u;
            m.write = 0u;
            for (auto &qe : m.queue)
              qe = {-1, -1, -1};
            m.working = {0, -1, {}};
            m.previous = {0, -1, {}};
          }
        }
        if (c.native.regionalDanger) {
          auto &rd = *c.native.regionalDanger;
          rd.state = {};
          rd.state.pendingDanger.resize(nReg);
          rd.state.pendingDeduction.resize(nReg);
          rd.state.pendingBase.resize(nReg);
          rd.state.actorSupport.resize(rd.inputs.actors.size());
          // Exact Chaos.exe 0x0041a060 / 0x0041d270: restore published per-owner
          // regional dangerTotal (+0x922) and deductionTotal (+0x926) from each
          // active army's commander creature record in the .sav.
          for (const auto &ss : savedWorld.stateSlots) {
            if (ss.slot >= 8u || ss.commanderId < 0)
              continue;
            std::string dummyArmy;
            const int natOwner = resolveNativeOwner(static_cast<int>(ss.slot), dummyArmy);
            if (natOwner < 0 || natOwner >= 8)
              continue;
            for (const auto &sc : savedWorld.creatures) {
              if (sc.active && sc.creatureId == static_cast<std::uint32_t>(ss.commanderId)) {
                rd.state.dangerTotals[static_cast<std::size_t>(natOwner)] = sc.dangerTotal922;
                rd.state.deductionTotals[static_cast<std::size_t>(natOwner)] = sc.deductionTotal926;
                break;
              }
            }
          }
          for (auto &a : rd.inputs.actors)
            a.region = -1;
          for (auto &memVec : rd.inputs.memories) {
            for (auto &mem : memVec)
              mem.actor.region = -1;
          }
          if (c.native.ownerKnowledge) {
            for (auto &recVec : c.native.ownerKnowledge->records) {
              for (auto &rec : recVec)
                rec.memory.actor.region = -1;
            }
          }
        }
      }
    }
    std::map<std::uint32_t, unsigned> pe32IdToSlot;
    // Rebuild ownerController cleanly from restored living wizards so strategic AI,
    // army tactical orders, and Wandering StrategicCreatureWork (0x00523470) match .sav.
    c.environment.ownerController.fill(-1);
    // First pass: place living wizards (ensuring player wizard lands in slot 0).
    restoreSavedWizards(c, commands, savedWorld, savedCampaign, firstCreatureSlot,
                        resolveNativeOwner, scriptCharById, pe32IdToSlot, newBindings, report);
    if (playerWasActive && !c.world.creatures.empty() && c.world.creatures[0].ai.active) {
      const bool playerRestored = std::any_of(
          pe32IdToSlot.begin(), pe32IdToSlot.end(),
          [](const auto &kv) { return kv.second == 0u; });
      if (!playerRestored && savedWorld.creatures.empty()) {
        geom.reserve(c.world.creatures[0], c.world.creatures[0].ai.position, true);
        c.environment.ownerController[0] = 0;
      }
    }
    // Second pass: place all living non-wizard creatures (species 1..23) and active corpses.
    restoreSavedCreatures(c, commands, savedWorld, firstCreatureSlot,
                          resolveNativeOwner, scriptCharById, pe32IdToSlot, newBindings, report);
    // Exact Chaos.exe 0x0046b4b5..0x0046b596 (World::Update first-tick-after-load):
    // refresh Creature+0xde7 (region) for every living creature against the restored
    // RegionManager graph before BrainManager::Update / UpdateRegionalDeduction runs.
    if (c.native.route.useRegions && !c.native.regions.empty()) {
      for (unsigned slot = 0u; slot < c.world.creatures.size(); ++slot) {
        auto &cr = c.world.creatures[slot];
        if (!cr.ai.active || cr.ai.health == 0u)
          continue;
        const auto regQuery =
            cs::nativeRegionalQuery(geom, cr, {slot, cr.ai.owner, 0, 0});
        const auto regServices =
            cs::nativeRegionalServices(c, profile_.native, geom, cr);
        const int freshReg = cs::model::lookupNavigationRegion(
            c.native.regions, cr.ai.position, regQuery, c.world.dimensions,
            profile_.native.boundary, 0, 0, regServices);
        // Exact Chaos.exe 0x0046b57d..0x0046b587: unconditionally store the
        // lookup result into Creature+0xde7 (including -1 when off-graph so
        // BrainManager 0x0040aa40 allAssigned rejects the creature).
        cr.region = freshReg;
      }
    }
    // Exact Chaos.exe 0x0041a1c6..0x0041a1da / 0x0041d4ce..0x0041d4db: sync
    // regionalDanger->inputs.commander & enabled with the restored living wizards
    // and savedWorld.stateSlots (Army+0x0c commanderId != -1 && Army+0x04 isHuman == 0).
    if (c.native.regionalDanger) {
      auto &rd = *c.native.regionalDanger;
      for (unsigned o = 0u; o < 8u; ++o) {
        const int wizSlot = c.environment.ownerController[o];
        c.world.ownerEligible[o] = (wizSlot >= 0);
        rd.inputs.commander[o] = wizSlot;
        rd.inputs.enabled[o] = (wizSlot >= 0) && !c.world.human[o];
      }
      for (const auto &ss : savedWorld.stateSlots) {
        if (ss.slot >= 8u)
          continue;
        std::string dummyArmy;
        const int natOwner = resolveNativeOwner(static_cast<int>(ss.slot), dummyArmy);
        if (natOwner < 0 || natOwner >= 8)
          continue;
        const auto uo = static_cast<std::size_t>(natOwner);
        if (ss.commanderId < 0) {
          rd.inputs.commander[uo] = -1;
          rd.inputs.enabled[uo] = false;
        } else if (const auto slotIt =
                       pe32IdToSlot.find(static_cast<std::uint32_t>(ss.commanderId));
                   slotIt != pe32IdToSlot.end()) {
          rd.inputs.commander[uo] = static_cast<int>(slotIt->second);
          rd.inputs.enabled[uo] = !ss.isHuman;
          c.world.ownerEligible[uo] = true;
        }
      }
    }
    // Preserve decoded CColorEffect PrintFX state (creature-word-lists, +0xbf3..+0xcfb)
    // keyed by native slot so EncounterScene restores in-flight summon/illusion/fade
    // PrintFX programs across .sav loads and visual re-anchors.
    for (const auto &sc : savedWorld.creatures) {
      if (!sc.active || sc.health <= 0)
        continue;
      const auto slotIt = pe32IdToSlot.find(sc.creatureId);
      if (slotIt == pe32IdToSlot.end())
        continue;
      if (!sc.printFxStack.empty() || sc.colorLutPalette != 0u) {
        SavedCreaturePrintFx pfx;
        if (!sc.printFxStack.empty()) {
          // Exact Chaos.exe CColorEffect: active PrintFX is the top non-zero entry on
          // the stack (+0xbfb), or 0 (normal) when only baseline 0 is present.
          pfx.programId = sc.printFxStack.back();
        }
        pfx.stepIndex = sc.printFxStepIndex;
        pfx.stepTick = sc.printFxStepTick;
        pfx.colorLutPalette = sc.colorLutPalette;
        savedCreaturePrintFx_[slotIt->second] = pfx;
      }
    }
    // Align PE32 periodic phase slot indices (slot % 20 == phase20, slot % 90 == phase90)
    // with the saved PE32 creature pool IDs so scheduler timing matches Chaos.exe exactly.
    c.native.pe32PhaseSlots.assign(c.world.creatures.size(), UINT32_MAX);
    unsigned maxPe32Id = 0u;
    for (const auto &[pe32Id, nativeSlot] : pe32IdToSlot) {
      if (nativeSlot < c.native.pe32PhaseSlots.size() && pe32Id <= 4096u) {
        c.native.pe32PhaseSlots[nativeSlot] = pe32Id;
        if (pe32Id >= maxPe32Id)
          maxPe32Id = pe32Id + 1u;
      }
    }
    c.native.nextPe32PhaseSlot = maxPe32Id;
    // Third pass: cross-link targets, live behavior/action FSM, active routes, and orders.
    restoreSavedActorsRuntimeState(c, commands, profile_.native, config_, savedWorld,
                                   pe32IdToSlot, resolveNativeOwner, report);
    // Fourth pass: restore active persistent spell zones and totems (Gooey Blob, Fire, Totems).
    restoreSavedActiveEffects(c, profile_, config_, savedWorld, pe32IdToSlot, resolveNativeOwner,
                              savedBlastSparkles_, report);
    // Align periodic creature scheduler cadence with CreatureManager::Save (0x0052c079..0x0052c111)
    // or fallback to saved World::counter when scheduler metadata is absent.
    if (savedWorld.hasCreatureScheduler) {
      c.scheduler.phase20 = static_cast<std::int32_t>(savedWorld.schedulerPhase20 % 20u);
      c.scheduler.phase90 = static_cast<std::int32_t>(savedWorld.schedulerPhase90 % 90u);
      if (c.native.ownerVisibility) {
        c.native.ownerVisibility->scan.phase = savedWorld.schedulerVisPhase % 30u;
      }
      if (!c.world.creatures.empty()) {
        auto curIt = pe32IdToSlot.find(savedWorld.schedulerCursor);
        if (curIt == pe32IdToSlot.end() && !pe32IdToSlot.empty()) {
          curIt = pe32IdToSlot.lower_bound(savedWorld.schedulerCursor);
          if (curIt == pe32IdToSlot.end())
            curIt = pe32IdToSlot.begin();
        }
        c.scheduler.cursor = static_cast<std::int32_t>(
            (curIt != pe32IdToSlot.end() && curIt->second < c.world.creatures.size())
                ? curIt->second
                : (savedWorld.schedulerCursor % c.world.creatures.size()));
        const auto &curActor = c.world.creatures[static_cast<std::size_t>(c.scheduler.cursor)];
        if (curActor.ai.active && curActor.ai.health > 0 &&
            (curActor.routePhase == 1u || curActor.routePhase == 2u) &&
            savedWorld.schedulerRouteBudget > 0 && savedWorld.schedulerRouteBudget < 210 &&
            savedWorld.schedulerRouteMode <= 1u) {
          const auto dims = c.world.dimensions;
          auto exactOrClamp = [&](int rx, int ry, int rz) -> cs::model::Cell {
            if (config_.coordTransform.scriptWidth <= 0 &&
                rx >= 0 && rx < dims.x && ry >= 0 && ry < dims.y &&
                rz >= 0 && rz < dims.z) {
              return {rx, ry, rz};
            }
            return clampSavedTileToArena(config_, dims, rx, ry, rz);
          };
          const auto schedOrigin = exactOrClamp(
              savedWorld.schedulerRouteOriginX,
              savedWorld.schedulerRouteOriginY, savedWorld.schedulerRouteOriginZ);
          const auto schedDest = exactOrClamp(
              savedWorld.schedulerRouteDestX,
              savedWorld.schedulerRouteDestY, savedWorld.schedulerRouteDestZ);
          if (curActor.ai.position == schedOrigin) {
            c.native.route.active = 1u;
            c.scheduler.continuation = true;
            c.native.route.mode = savedWorld.schedulerRouteMode;
            c.native.route.displacementContinuation =
                (savedWorld.schedulerDisplacementContinuation != 0u);
            c.native.route.requestBudget = savedWorld.schedulerRouteBudget;
            c.native.route.destination = schedDest;
            c.native.route.origin = schedOrigin;
            c.native.route.scratchDirty = true;
            // Reconstruct the in-flight A* search heap (which Chaos.exe PathFinder::Save
            // omits) by pre-advancing priorSpent = maxBudget - savedRouteBudget nodes so
            // tick base+1 resumes from the exact frontier instead of restarting at node 0.
            const int maxBudget =
                (savedWorld.schedulerRouteMode == 0u && !c.native.route.useRegions) ? 70 : 210;
            const int priorSpent = maxBudget - savedWorld.schedulerRouteBudget;
            if (priorSpent > 0 && !c.native.search.empty()) {
              namespace r = mnm::reconstruction;
              r::ScopedSearchState scoped;
              auto &search = scoped.state;
              r::RouteContextPrefix context{};
              context.unknown_route_flag = 1;
              auto object = geom.routeObject(curActor);
              const auto &mot = c.actions.motion.at(curActor.ai.slot);
              const auto &seg = c.actions.segments.at(curActor.ai.slot);
              const auto &ex = c.execution.at(curActor.ai.slot);
              std::array<unsigned, 131> rw{};
              rw[0] = static_cast<unsigned>(curActor.destination.x);
              rw[1] = static_cast<unsigned>(curActor.destination.y);
              rw[2] = static_cast<unsigned>(curActor.destination.z);
              rw[3] = seg.cursor;
              rw[4] = seg.count;
              for (unsigned pi = 0u; pi < 16u; ++pi) {
                const auto &pt = seg.route[pi];
                const unsigned at = 5u + 7u * pi;
                rw[at] = static_cast<unsigned>(pt.position.x);
                rw[at + 1u] = static_cast<unsigned>(pt.position.y);
                rw[at + 2u] = static_cast<unsigned>(pt.position.z);
                for (unsigned pj = 0u; pj < 4u; ++pj)
                  rw[at + 3u + pj] = static_cast<unsigned>(pt.remainder[pj]);
              }
              const std::array<unsigned, 14> mw{
                  static_cast<unsigned>(mot.progress),
                  static_cast<unsigned>(mot.step),
                  static_cast<unsigned>(mot.travelX),
                  static_cast<unsigned>(mot.travelY),
                  static_cast<unsigned>(mot.deltaX),
                  static_cast<unsigned>(mot.deltaY),
                  static_cast<unsigned>(mot.heightDelta),
                  static_cast<unsigned>(mot.heightStep),
                  static_cast<unsigned>(mot.heightOrigin),
                  ex.moveVariant,
                  static_cast<unsigned>(mot.duration),
                  static_cast<unsigned>(mot.accumulator),
                  ex.routeChanged,
                  ex.markerB73};
              std::copy(mw.begin(), mw.end(), rw.begin() + 117);
              std::memcpy(&object.route, rw.data(), sizeof(object.route));
              auto neighbors = geom.neighbors(curActor);
              const r::Coordinates targetCoord{schedDest.x, schedDest.y, schedDest.z};
              struct PrewarmCtx {
                const r::NeighborHelpers &neighbors;
                r::Coordinates target;
                std::uint32_t token;
              } expandCtx{neighbors, targetCoord, static_cast<std::uint32_t>(curActor.ai.slot + 1u)};
              r::SearchWorld searchWorld{
                  neighbors.dimensions,
                  neighbors.node_at,
                  neighbors.coordinates,
                  {},
                  [&expandCtx](auto current, const auto &prior, const auto &obj, unsigned unknown,
                               std::vector<r::Candidate> &out) {
                    r::generate_neighbors_into(
                        current, prior,
                        r::creature_descriptor(obj, expandCtx.token, unknown, expandCtx.target),
                        expandCtx.neighbors, out);
                  }};
              // Exact Chaos.exe 0x004ec76a + 0x0052a78f: each 53-step tick slice
              // breaks on remaining_budget == 0 without popping the final expanded
              // node. A continuation that spent priorSpent across numSlices =
              // ceil(priorSpent / 53) ticks (first slice 1..53, each later tick 53)
              // has popped priorSpent - numSlices nodes; a single prewarm call pops
              // prewarmBudget - 1 nodes, so subtract (numSlices - 1).
              const int numSlices = (priorSpent + 52) / 53;
              int prewarmBudget = priorSpent - (numSlices - 1);
              r::route_search(context, object, savedWorld.schedulerRouteMode, targetCoord,
                              prewarmBudget, search, searchWorld);
              if (prewarmBudget <= 0 && search.initialized && context.unknown_route_flag == 0) {
                auto &savedSearch = c.native.search.at(0);
                savedSearch.open.clear();
                savedSearch.records.clear();
                savedSearch.open.reserve(search.open.size());
                savedSearch.records.reserve(search.records.size());
                for (const auto &v : search.open)
                  savedSearch.open.push_back({v.first, v.second});
                for (const auto &v : search.records)
                  savedSearch.records.push_back({v.first, v.second});
                savedSearch.bestNode = search.best_node;
                savedSearch.bestHeuristic = search.best_heuristic;
                savedSearch.initialized = true;
                savedSearch.destination = schedDest;
                std::memcpy(savedSearch.context.data(), &context, sizeof(context));
                c.native.route.scratchDirty = false;
              }
            }
          }
        }
      }
    } else if (savedWorld.counter > 0u) {
      c.scheduler.phase20 = static_cast<std::int32_t>(savedWorld.counter % 20u);
      c.scheduler.phase90 = static_cast<std::int32_t>(savedWorld.counter % 90u);
    }
    // 4. Restore active WorldObjects (ObjectManager::Save 0x00544ee0) and periodic
    //    Mana Sprite respawn state (Map+0x6c, Map+0x7f8, World+0xfdea).
    restoreSavedWorldObjects(c, savedWorld, report);
    if (!savedWorld.manaSpriteRespawnCells.empty()) {
      c.native.manaSpriteRespawnCells.clear();
      c.native.manaSpriteRespawnCells.reserve(savedWorld.manaSpriteRespawnCells.size());
      for (const auto &rc : savedWorld.manaSpriteRespawnCells) {
        c.native.manaSpriteRespawnCells.push_back(
            clampSavedTileToArena(config_, c.world.dimensions, rc[0], rc[1], rc[2]));
      }
    }
    if (savedWorld.hasManaSpriteState)
      c.native.activeManaSpriteCount = savedWorld.activeManaSpriteCount;
    // Exact Chaos.exe Map::Load (0x00501fa0..0x00501fd8): restore Map+0x1b0
    // (lastSeenHolderOwner[15][8]) and Map+0x390 (ticksSinceSeen[15][8]) into
    // mapObservationIntel (scanCursor resets to 0 on load).
    if (savedWorld.hasMapObservationIntel) {
      c.native.mapObservationIntel.reset();
      for (std::size_t p = 0u; p < game::kPe32MaxMapObservationPoints; ++p) {
        for (int peO = 0; peO < 8; ++peO) {
          const auto oIt = pe32OwnerToNative.find(peO);
          if (oIt == pe32OwnerToNative.end() || oIt->second < 0 || oIt->second >= 8)
            continue;
          const std::size_t natO = static_cast<std::size_t>(oIt->second);
          const std::int32_t rawHolder =
              savedWorld.mapPopHolders1b0[p][static_cast<std::size_t>(peO)];
          const std::uint32_t rawAge =
              savedWorld.mapPopTimers390[p][static_cast<std::size_t>(peO)];
          int natHolder = -1;
          if (rawHolder >= 0) {
            if (const auto hIt = pe32OwnerToNative.find(rawHolder);
                hIt != pe32OwnerToNative.end() && hIt->second >= 0 && hIt->second < 8) {
              natHolder = hIt->second;
            }
          }
          c.native.mapObservationIntel.lastSeenHolderOwner[p][natO] = natHolder;
          c.native.mapObservationIntel.ticksSinceSeen[p][natO] =
              (rawHolder < 0 && rawAge >= savedWorld.counter)
                  ? game::kPe32ObservationPointUnseenAge
                  : rawAge;
        }
      }
    }
    if (c.native.wizards && savedWorld.hasManaSpriteConfig) {
      const unsigned effectiveRate =
          profile_.manaSpriteRegenRate > 0u
              ? profile_.manaSpriteRegenRate
              : (savedWorld.savedManaSpriteRegenRate > 0u
                     ? savedWorld.savedManaSpriteRegenRate
                     : 4000u);
      if (effectiveRate > 0u) {
        if (savedWorld.nextManaSpriteRegenTick <= savedWorld.counter) {
          c.native.wizards->manaSpriteRegenTicks = effectiveRate;
        } else {
          const unsigned rem = savedWorld.nextManaSpriteRegenTick - savedWorld.counter;
          c.native.wizards->manaSpriteRegenTicks =
              (effectiveRate >= rem) ? (effectiveRate - rem) : 0u;
        }
      }
    }
    // Ensure player controller 0 has learned spells hydrated from savedCampaign
    // even when a caller invoked applyOriginalSavedWorld directly without first
    // calling populateLoadOptionsFromSavedBattle(). Preserve any spells already
    // marked learned by the caller (e.g. opcode-4 differential parity drivers).
    if (c.native.wizards && !c.native.wizards->controllers.empty()) {
      auto &pCtrl = c.native.wizards->controllers[0];
      auto markLearnedIfValid = [&](unsigned sp) {
        if (sp == 0u || sp >= pCtrl.learned.size() || !cs::isWizardSpell(sp))
          return;
        if (sp >= 1u && sp <= 23u && profile_.dynamicSpecies.count(sp) == 0u)
          return;
        pCtrl.learned[sp] = true;
      };
      for (std::uint32_t sp : savedCampaign.playerWizard.unlockedSpells)
        markLearnedIfValid(sp);
      if (savedCampaign.spellbox.populated) {
        for (const auto &a : savedCampaign.spellbox.assignments) {
          if (a.alignment < 3u && a.slot < 21u &&
              a.ingredientId < c.native.wizards->ingredientRecipes.size()) {
            markLearnedIfValid(
                c.native.wizards->ingredientRecipes[a.ingredientId].spell[a.alignment]);
          }
        }
      }
      // Exact Chaos.exe LoadGame (0x0046a4b9 -> 0x0046b598): set the one-shot
      // Brain 1 bootstrap flag [edi+0x100b0] = 1 so the first post-load tick runs
      // with unlimited (0x7fffffff) planning budget across all ready AI wizards.
      c.native.wizards->pe32Brain1Bootstrap = true;
    }
    cs::updateNativeWorldPlannerSources(c);
    if (profile_.pe32DualOwnerBrain)
      profile_.pe32DualOwnerBrain->reset();
  });

  if (!newBindings.empty()) {
    // Preserve KeyCharacter and temporary-character metadata from the mission
    // script and pre-existing bindings so allied KeyCharacters (e.g. Ariadne,
    // Lucan, Lancelot, Percival) retain exit-portal and COMMAND eligibility
    // after loading a mid-battle retail .sav.
    auto toLowerKey = [](std::string_view s) {
      std::string out(s);
      for (char &ch : out)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
      return out;
    };
    std::set<std::string> keyCharacterNames;
    for (const auto &prev : actors_) {
      if (prev.keyCharacter && !prev.name.empty())
        keyCharacterNames.insert(toLowerKey(prev.name));
    }
    for (const auto &ev : runner_.script().events) {
      if (ev.valid && ev.type == assets::ScenarioEventType::deployment &&
          ev.deployment.keyCharacter.value_or(false) && ev.deployment.deployedCharacter &&
          !ev.deployment.deployedCharacter->empty()) {
        keyCharacterNames.insert(toLowerKey(*ev.deployment.deployedCharacter));
      }
    }
    for (auto &b : newBindings) {
      if (!b.keyCharacter && !b.name.empty() &&
          keyCharacterNames.count(toLowerKey(b.name)) > 0u) {
        b.keyCharacter = true;
      }
      b.temporary = runner_.isTemporaryCharacter(b.name);
    }
    // Exact Chaos.exe 0x00566af0..0x00566b50: preserve dead/exited campaign script
    // roster characters from savedCampaign.scriptState.characters (status 2=DEAD_IN_BATTLE,
    // 4=EXITED_FROM_BATTLE, 5=DEAD_IN_CAMPAIGN) that no longer have a living creature slot
    // so DEPLOYMENT dead-guards (e.g. Medieval_R2 EVENT_65/68 Hunter 8/9) do not misclassify
    // them as ALIVE_IN_CAMPAIGN (3) and re-fire on tick base+1.
    if (savedCampaign.scriptState.populated) {
      std::set<std::string> presentNames;
      for (const auto &b : newBindings) {
        if (!b.name.empty())
          presentNames.insert(toLowerKey(b.name));
      }
      std::set<std::string> deadCampaignNames;
      for (const auto &dn : config_.deadCampaignCharacters) {
        if (!dn.empty())
          deadCampaignNames.insert(toLowerKey(dn));
      }
      for (const auto &ch : savedCampaign.scriptState.characters) {
        if (ch.name.empty())
          continue;
        const std::string low = toLowerKey(ch.name);
        if (presentNames.count(low) != 0u)
          continue;
        if (ch.campaignStatus == 2 || ch.campaignStatus == 4) {
          MissionActorBinding ghost;
          ghost.name = ch.name;
          ghost.slot = UINT32_MAX;
          ghost.exited = (ch.campaignStatus == 4);
          ghost.keyCharacter = (keyCharacterNames.count(low) != 0u);
          ghost.temporary = runner_.isTemporaryCharacter(ch.name);
          newBindings.push_back(std::move(ghost));
          presentNames.insert(low);
        } else if (ch.campaignStatus == 5 && deadCampaignNames.count(low) == 0u) {
          config_.deadCampaignCharacters.insert(ch.name);
          deadCampaignNames.insert(low);
        }
      }
    }
    actors_ = std::move(newBindings);
  }

  // Restore exact Map+0x66b2 live world-space EventAreas (map-list-72, 0x0049f3f0)
  // so SpeechLocation, DeploymentLocation, PortalLocation, and trigger areas match
  // the actual saved random section placement/rotation in the .sav file.
  if (!savedWorld.mapEventAreas.empty()) {
    const auto dims = session_.continuation().world.dimensions;
    const auto &prevAreas = runner_.areas();
    game::ScenarioAreaIndex restoredAreas;
    restoredAreas.setMapDimensions(
        dims.x > 0 ? dims.x : prevAreas.mapWidth(),
        dims.y > 0 ? dims.y : prevAreas.mapHeight());
    for (const auto &ea : savedWorld.mapEventAreas) {
      if (ea.name.empty())
        continue;
      int rot = 0;
      const auto existing = prevAreas.findAreas(ea.name);
      if (existing.size() == 1u)
        rot = existing.front().sectionRotation;
      restoredAreas.addWrappedArea(ea.name, {ea.x1, ea.y1, ea.z1}, {ea.x2, ea.y2, ea.z2}, rot);
    }
    if (restoredAreas.areaCount() > 0u) {
      runner_.replaceAreas(std::move(restoredAreas));
      hasCustomEventAreas_ = true;
    }
  }

  // 5. Restore door open/closed/unlocked states from Map::Save (0x00501a60) cells.
  restoreSavedDoorStates(savedWorld, report);
  // Exact Chaos.exe 0x0056094c: re-snapshot ChangedLocation baseline tiles against
  // the restored .sav map cells and mapEventAreas so random map sections differing
  // from fresh-init do not trigger false ChangedLocation traps (e.g. Greek R1 EVENT_36).
  initializeChangedLocationSnapshots(session_.continuation());
  // 6. Restore per-region EVT event states and mid-mission diplomacy matrix.
  const auto completedPortalEventIds =
      restoreSavedEventsAndDiplomacy(savedWorld, pe32OwnerName, report);
  // 7. Restore open exit portals (EffectManager::Save 0x0049d990).
  restoreSavedOpenPortals(savedWorld, completedPortalEventIds, report);

  syncDiplomacyToSession(false);
  updateMissionOutcome();
  runner_.seedActorPositions(buildWorldView());
  return report;
}

void populateLoadOptionsFromSavedBattle(
    InstalledMissionLoadOptions &opts,
    const assets::SavedCampaignProgress &savedCampaign,
    const assets::SavedWorld &savedWorld) {
  unsigned livingCount = 0u;
  for (const auto &sc : savedWorld.creatures) {
    if (sc.health > 0)
      ++livingCount;
  }
  opts.poolCapacity = std::clamp(std::max({opts.poolCapacity, 24u, livingCount + 8u}), 24u, 125u);

  if (savedCampaign.playerWizard.maxMana > 0) {
    opts.startingMana =
        static_cast<unsigned>(std::clamp(savedCampaign.playerWizard.maxMana, 1, 1000));
  }
  if (!opts.talismans.has_value()) {
    opts.talismans = {
        std::clamp(savedCampaign.playerWizard.talismanCounts[0], 1u, 7u),
        std::clamp(savedCampaign.playerWizard.talismanCounts[1], 1u, 7u),
        std::clamp(savedCampaign.playerWizard.talismanCounts[2], 1u, 7u),
    };
  }
  if (opts.grantIngredients.empty()) {
    for (std::uint32_t ing : savedCampaign.playerWizard.ingredients) {
      if (ing < 21u)
        opts.grantIngredients.push_back(ing);
    }
  }
  if (opts.extraSpells.empty()) {
    for (std::uint32_t sp : savedCampaign.playerWizard.unlockedSpells) {
      if (sp > 23u && sp <= 103u)
        opts.extraSpells.push_back(sp);
    }
  }
  if (!opts.playerTalismanAssignments.has_value() && savedCampaign.spellbox.populated) {
    std::array<int, 63> slots{};
    slots.fill(-1);
    for (const auto &a : savedCampaign.spellbox.assignments) {
      if (a.alignment < 3u && a.slot < 21u && a.ingredientId < 21u)
        slots[a.alignment * 21u + a.slot] = static_cast<int>(a.ingredientId);
    }
    opts.playerTalismanAssignments = slots;
  }
  if (opts.playerControlLimit == 0u && savedCampaign.playerWizard.controlLimit > 0) {
    opts.playerControlLimit =
        static_cast<unsigned>(std::clamp(savedCampaign.playerWizard.controlLimit, 1, 40));
  }
  if (opts.playerMaxHealth == 0u && savedCampaign.playerWizard.maxHealth > 0) {
    opts.playerMaxHealth =
        static_cast<unsigned>(std::clamp(savedCampaign.playerWizard.maxHealth, 1, 800));
  }
}

game::Bytes importOriginalBattleCheckpoint(
    const std::filesystem::path &installRoot,
    const assets::SavedCampaignProgress &savedCampaign,
    const assets::SavedWorld &savedWorld,
    const InstalledMissionLoadOptions &baseOptions,
    CampaignMissionSession::OriginalBattleImportReport *report) {
  InstalledMissionLoadOptions opts = baseOptions;
  if (!savedCampaign.realmName.empty())
    opts.realm = savedCampaign.realmName;
  if (savedCampaign.activeBattleRegionId && *savedCampaign.activeBattleRegionId >= 1u &&
      *savedCampaign.activeBattleRegionId <= 16u) {
    opts.regionId = static_cast<std::int32_t>(*savedCampaign.activeBattleRegionId);
  }
  opts.difficulty = static_cast<std::int32_t>(std::clamp(savedCampaign.difficulty, 0u, 3u));
  const unsigned prngSeed = savedCampaign.activeBattlePrngSeed.value_or(opts.seed ? opts.seed : 17u);
  opts.seed = prngSeed ? prngSeed : 17u;

  populateLoadOptionsFromSavedBattle(opts, savedCampaign, savedWorld);

  auto loaded = loadInstalledCampaignMission(installRoot, opts);
  auto session = loaded.start(opts.seed);
  auto rep = session.applyOriginalSavedWorld(savedWorld, savedCampaign);
  rep.realm = loaded.realm;
  rep.regionId = loaded.regionId;
  if (report)
    *report = std::move(rep);
  return session.exportCheckpointBytes();
}

} // namespace mnm::encounter
