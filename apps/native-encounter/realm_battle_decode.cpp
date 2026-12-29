#include "realm_battle_internal.hpp"
#include "region_stitch.hpp"
#include "species.hpp"
#include "../../assets/sp1_balance.hpp"
#include "../../game/simulation/pe32_world_tick.hpp"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <map>
#include <sstream>

namespace mnm::encounter::detail {

std::array<int, 28> matrixRow(const assets::Config &hth, const char *section,
                              unsigned type) {
  const auto *text =
      hth.find(section, "Creat_" + std::string(type < 10 ? "0" : "") +
                            std::to_string(type));
  need(text != nullptr, "realm battle combat matrix row");
  std::istringstream in(*text);
  std::array<int, 28> out{};
  std::string token;
  unsigned i = 0;
  while (std::getline(in, token, ',')) {
    need(i < 28, "realm battle matrix width");
    const auto first = token.find_first_not_of(" \t");
    const auto last = token.find_last_not_of(" \t");
    need(first != std::string::npos, "realm battle matrix value");
    out[i++] = parseInt(token.substr(first, last - first + 1));
  }
  need(i == 28, "realm battle matrix width");
  return out;
}

void parseMuzzleOffsets(const assets::Config &cfg, unsigned mtype,
                        std::array<cs::model::Cell, 8> &out) {
  const auto *text = cfg.find("CREATURE_" + std::to_string(mtype), "LRCOffsets");
  need(text != nullptr, "realm battle muzzle definition");
  std::istringstream values(*text);
  std::string token;
  unsigned n = 0;
  while (std::getline(values, token, ',')) {
    need(n < 24, "realm battle muzzle extent");
    const auto first = token.find_first_not_of(" \t");
    const auto last = token.find_last_not_of(" \t");
    need(first != std::string::npos, "realm battle muzzle value");
    const int val = parseInt(token.substr(first, last - first + 1));
    need(val >= -128 && val <= 128, "realm battle muzzle bound");
    if (n % 3 == 0)
      out[n / 3].x = val;
    else if (n % 3 == 1)
      out[n / 3].y = val;
    else
      out[n / 3].z = val;
    ++n;
  }
  need(n == 24, "realm battle muzzle count");
}

cs::model::BrainInferenceModel
convertBrainModel(const assets::BrainModel &found) {
  cs::model::BrainInferenceModel model;
  model.key = found.key;
  model.dimension = found.dimension;
  auto asFloat = [](unsigned bits) {
    float f = 0.0f;
    std::memcpy(&f, &bits, 4);
    return f;
  };
  for (const auto &layer : found.layers) {
    cs::model::BrainInferenceLayer out;
    out.observations = asFloat(layer.scalarBits);
    out.outside = asFloat(layer.tailBits);
    for (const auto &node : layer.nodes) {
      std::array<float, 12> values{};
      for (unsigned i = 0; i < 12; ++i)
        values[i] = asFloat(node[i]);
      out.nodes.push_back(values);
    }
    for (unsigned v : layer.matrix)
      out.matrix.push_back(asFloat(v));
    model.layers.push_back(std::move(out));
  }
  return model;
}

std::unordered_map<unsigned, cs::model::BrainInferenceModel>
decodeAllOwnerModels(const game::Bytes &datBytes) {
  auto result = assets::decodeBrainDat(datBytes);
  need(std::holds_alternative<assets::BrainDat>(result),
       "realm battle Brain.dat decode");
  std::unordered_map<unsigned, cs::model::BrainInferenceModel> out;
  for (const auto &m : std::get<assets::BrainDat>(result).models) {
    out.emplace(m.key, convertBrainModel(m));
  }
  return out;
}

cs::model::BrainInferenceModel decodeOwnerModel(const game::Bytes &datBytes,
                                                unsigned kind) {
  auto all = decodeAllOwnerModels(datBytes);
  const auto found = all.find(kind);
  need(found != all.end(), "realm battle owner planner model missing");
  return std::move(found->second);
}

namespace {

void unpackHeaderFlagsRosterAndGuards(const game::Bytes &bytes,
                                      std::size_t &at,
                                      DecodedRealmBattleInputs &d,
                                      std::string &label) {
  const unsigned flags = takeWord(bytes, at);
  need((flags & ~262143u) == 0, "realm battle unknown flags");
  d.humanPlayer = (flags & 1u) != 0;
  d.powerPointsOnly = (flags & 2u) != 0;
  d.sealBorder = (flags & 4u) != 0;
  d.enableFullSpellbook = (flags & 8u) != 0;
  d.enableStrategicAI = (flags & 16u) != 0;
  d.hasPlayerLoadout = (flags & 32u) != 0;
  d.stitchedRegion = (flags & 64u) != 0;
  d.hasWizardProfiles = (flags & 128u) != 0;
  d.hasMultiWizard = (flags & 256u) != 0;
  d.hasRulesCfg = (flags & 512u) != 0;
  d.hasPlayerMaxHealth = (flags & 1024u) != 0;
  d.hasQuickBattleRules = (flags & 2048u) != 0;
  d.hasHermesSpecies = (flags & 4096u) != 0;
  d.sp1Balance = (flags & 8192u) != 0;
  d.hasTerrainAnimation = (flags & 16384u) != 0;
  d.hasWizardDisplayNames = (flags & 32768u) != 0;
  d.strictPe32V1000Data = (flags & 65536u) != 0;
  d.enablePe32DualOwnerBrain = (flags & 131072u) != 0;

  d.poolCapacity = takeWord(bytes, at);
  d.startingMana = takeWord(bytes, at);
  need(d.startingMana <= 10000, "realm battle starting mana bound");

  const unsigned labelLen = takeWord(bytes, at);
  need(labelLen > 0 && labelLen <= 256 && at <= bytes.size() &&
           labelLen <= bytes.size() - at,
       "realm battle label extent");
  label.assign(reinterpret_cast<const char *>(bytes.data() + at), labelLen);
  at += labelLen;

  const unsigned rosterCount = takeWord(bytes, at);
  need(rosterCount >= 1 && rosterCount <= 23, "realm battle roster count");
  d.roster.reserve(rosterCount);
  for (unsigned i = 0; i < rosterCount; ++i) {
    const unsigned sp = takeWord(bytes, at);
    need(isSupportedSpecies(sp) && d.rosterSet.insert(sp).second,
         "realm battle roster species invalid or duplicate");
    d.roster.push_back(sp);
  }

  const unsigned guardCount = takeWord(bytes, at);
  const unsigned minGuards = d.hasQuickBattleRules ? 0u : 1u;
  need(guardCount >= minGuards && guardCount <= 16 &&
           d.poolCapacity >= 2 + guardCount + 1 && d.poolCapacity <= 125,
       "realm battle guard/pool capacity mismatch");
  d.guards.reserve(guardCount);
  const unsigned maxHeaderOwner = d.hasMultiWizard ? 8u : 2u;
  for (unsigned i = 0; i < guardCount; ++i) {
    const unsigned type = takeWord(bytes, at);
    const unsigned owner = takeWord(bytes, at);
    need(d.rosterSet.count(type) == 1 && owner < maxHeaderOwner,
         "realm battle guard spec invalid");
    d.guards.push_back({type, owner});
  }
}

void unpackCoreAssetBlobsAndAnimations(const game::Bytes &bytes,
                                       std::size_t &at,
                                       std::string &&label,
                                       DecodedRealmBattleInputs &d,
                                       Profile &p,
                                       assets::WizardDefinition &wizardDef) {
  const auto cfgBytes = takeBlob(bytes, at);
  const auto hthBytes = takeBlob(bytes, at);
  const auto spellsBytes = takeBlob(bytes, at);
  const auto effectAniCfgBytes = takeBlob(bytes, at);
  const auto wzdBytes = takeBlob(bytes, at);
  const auto wizardAniBytes = takeBlob(bytes, at);
  const auto brainDatBytes = takeBlob(bytes, at);
  const auto mapBytes = takeBlob(bytes, at);
  const auto ttdBytes = takeBlob(bytes, at);
  const auto mpsBytes = takeBlob(bytes, at);

  d.cfg = unpackConfig(cfgBytes);
  d.hth = unpackConfig(hthBytes);
  d.spells = unpackConfig(spellsBytes);
  if (d.sp1Balance) {
    assets::applySp1CreatureBalance(d.cfg);
    assets::applySp1SpellBalance(d.spells);
  }
  d.recipes = assets::readEffectAnimationRecipes(unpackConfig(effectAniCfgBytes));
  auto wizardResult = assets::decodeWizard(wzdBytes, {}, d.strictPe32V1000Data);
  need(std::holds_alternative<assets::WizardDefinition>(wizardResult),
       "realm battle WZD decode");
  wizardDef = std::get<assets::WizardDefinition>(std::move(wizardResult));
  if (d.sp1Balance)
    assets::applySp1WizardBalance(wizardDef);
  auto wizardAniDecoded = assets::decodeAnimation(wizardAniBytes);
  need(std::holds_alternative<assets::Animation>(wizardAniDecoded),
       "realm battle wizard ANI decode");
  p.native.brainModels = decodeAllOwnerModels(brainDatBytes);
  const auto k6 = p.native.brainModels.find(6u);
  need(k6 != p.native.brainModels.end(),
       "realm battle owner planner model 6 missing");
  d.brainModel = k6->second;
  auto ttdDecoded = assets::decodeTerrainCatalog(ttdBytes);
  need(std::holds_alternative<assets::TerrainCatalog>(ttdDecoded),
       "realm battle TTD decode");
  d.catalog = std::get<assets::TerrainCatalog>(std::move(ttdDecoded));
  if (!d.stitchedRegion) {
    auto mapDecoded = assets::decodeMap(mapBytes);
    auto mpsDecoded = assets::decodeMps(mpsBytes);
    need(std::holds_alternative<assets::MapAsset>(mapDecoded) &&
             std::holds_alternative<assets::MpsAsset>(mpsDecoded),
         "realm battle MAP/MPS decode");
    d.sourceMap = std::get<assets::MapAsset>(std::move(mapDecoded));
    d.mps = std::get<assets::MpsAsset>(std::move(mpsDecoded));
  } else {
    need(mapBytes.empty() && mpsBytes.empty(),
         "stitched realm battle must leave single-section MAP/MPS empty");
  }

  const unsigned effectCount = takeWord(bytes, at);
  need(effectCount == d.recipes.fileCount && effectCount <= 64,
       "realm battle effect ANI count");

  p.bytes = bytes;
  p.scenario = 10;
  p.realmLabel = std::move(label);
  p.powerPointsOnly = d.powerPointsOnly;

  // Animation table: [0] wizard, [1..effectCount] effects, [1+effectCount..] species.
  p.native.animation.push_back(
      std::get<assets::Animation>(std::move(wizardAniDecoded)));
  d.firstEffect = 1u;
  for (unsigned i = 0; i < effectCount; ++i) {
    auto ani = assets::decodeAnimation(takeBlob(bytes, at));
    need(std::holds_alternative<assets::Animation>(ani),
         "realm battle effect ANI decode");
    p.native.animation.push_back(std::get<assets::Animation>(std::move(ani)));
  }

  for (unsigned i = 0; i < d.roster.size(); ++i) {
    const unsigned spType = takeWord(bytes, at);
    need(spType == d.roster[i], "realm battle species ANI order mismatch");
    auto ani = assets::decodeAnimation(takeBlob(bytes, at));
    need(std::holds_alternative<assets::Animation>(ani),
         "realm battle species ANI decode");
    const unsigned assetIndex = unsigned(p.native.animation.size());
    p.native.animation.push_back(std::get<assets::Animation>(std::move(ani)));
    auto loaded = loadSpeciesProfile(d.cfg, d.hth, spType, assetIndex,
                                     p.native.animation.back(),
                                     p.native.defaultScalar);
    p.native.types[spType] = loaded.nativeType;
    p.stun[spType] = loaded.stun;
    p.taskCredit[spType] = loaded.credit;
    p.maximum = std::max(p.maximum, loaded.maximumHealth);
    p.dynamicSpecies.emplace(spType, std::move(loaded));
  }
}

void unpackChaosSpellbookAndLoadout(const game::Bytes &bytes,
                                    std::size_t &at,
                                    DecodedRealmBattleInputs &d,
                                    Profile &p) {
  p.native.corpseLifetime = 200u; // Retail chaos.cfg [GLOBAL_OPTIONS] CreatureDieTime default
  if (d.enableFullSpellbook || d.enableStrategicAI) {
    const auto chaosBlob = takeBlob(bytes, at);
    auto chaosPacked = assets::decodePackedContainer(chaosBlob);
    need(std::holds_alternative<assets::PackedContainer>(chaosPacked),
         "realm battle packed chaos.cfg");
    const auto &chaosDecoded =
        std::get<assets::PackedContainer>(chaosPacked).decoded;
    const std::string_view chaosIniText(
        reinterpret_cast<const char *>(chaosDecoded.data()),
        chaosDecoded.size());
    p.pe32DifficultyTable =
        game::parsePe32DifficultyTableFromChaosCfg(chaosIniText);
    p.pe32ManaSystemRules =
        game::parsePe32ManaSystemRulesFromChaosCfg(chaosIniText);
    p.pe32CombatModifiers =
        game::parsePe32CombatModifiersFromChaosCfg(chaosIniText);
    p.pe32PersonalityDefaults =
        game::parsePe32PersonalityDefaultsFromChaosCfg(chaosIniText);
    p.pe32WaterDrowning =
        game::parsePe32WaterDrowningConfigFromChaosCfg(chaosIniText);
    p.pe32RecoveryTimers =
        game::parsePe32RecoveryTimersConfigFromChaosCfg(chaosIniText);
    p.pe32SpeechBox =
        game::parsePe32SpeechBoxConfigFromChaosCfg(chaosIniText);
    auto chaosParsed = assets::decodeConfig(chaosDecoded);
    need(std::holds_alternative<assets::Config>(chaosParsed),
         "realm battle chaos.cfg");
    d.chaosCfg = std::get<assets::Config>(std::move(chaosParsed));
    // Exact Chaos.exe 0x004e53c5..0x004e53f7: [GLOBAL_OPTIONS] CreatureDieTime
    // (fallback 400 in .data at 0x5e4e6c, retail chaos.cfg sets "200;", clamped >= 1).
    int dieTime = 400;
    if (const auto *raw = d.chaosCfg->find("GLOBAL_OPTIONS", "CreatureDieTime")) {
      std::string_view sv(*raw);
      const auto semi = sv.find(';');
      if (semi != std::string_view::npos)
        sv = sv.substr(0, semi);
      while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t'))
        sv.remove_prefix(1);
      while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t'))
        sv.remove_suffix(1);
      int parsed = 0;
      const auto res = std::from_chars(sv.data(), sv.data() + sv.size(), parsed);
      if (res.ec == std::errc{})
        dieTime = parsed;
    }
    p.native.corpseLifetime = unsigned(std::max(1, dieTime));

    d.mitemsCfg = unpackConfig(takeBlob(bytes, at));
    d.defaultCastWindup = takeWord(bytes, at);
    need(d.defaultCastWindup <= 1000, "realm battle cast windup bound");
    for (unsigned a = 0; a < 3; ++a) {
      d.talismans[a] = takeWord(bytes, at);
      need(d.talismans[a] <= 21, "realm battle talisman count bound");
    }
    const unsigned extraCount = takeWord(bytes, at);
    need(extraCount <= 104, "realm battle extra spell count bound");
    d.extraSpells.reserve(extraCount);
    for (unsigned i = 0; i < extraCount; ++i) {
      const unsigned sp = takeWord(bytes, at);
      need(sp < 104 && cs::isCatalogSpell(sp), "realm battle extra spell id");
      d.extraSpells.push_back(sp);
    }
    const unsigned grantCount = takeWord(bytes, at);
    need(grantCount <= 64, "realm battle grant ingredient count bound");
    d.grantIngredients.reserve(grantCount);
    for (unsigned i = 0; i < grantCount; ++i) {
      const unsigned item = takeWord(bytes, at);
      need(item < 21, "realm battle grant ingredient id");
      d.grantIngredients.push_back(item);
    }
  }
  if (d.hasPlayerLoadout) {
    d.playerControlLimit = takeWord(bytes, at);
    need(d.playerControlLimit <= 40, "realm battle player control limit bound");
    const unsigned hasAssignments = takeWord(bytes, at);
    need(hasAssignments <= 1, "realm battle talisman assignment flag");
    if (hasAssignments) {
      std::array<int, 63> assign{};
      for (unsigned i = 0; i < 63; ++i) {
        const unsigned encoded = takeWord(bytes, at);
        need(encoded <= 21, "realm battle talisman assignment value");
        assign[i] = int(encoded) - 1;
      }
      d.playerTalismanAssignments = assign;
    }
  }
}

void unpackStitchedRegionSection(const game::Bytes &bytes,
                                 std::size_t &at,
                                 DecodedRealmBattleInputs &d) {
  if (!d.stitchedRegion)
    return;
  d.stitchedRegionId = takeWord(bytes, at);
  d.stitchedRegionSeed = takeWord(bytes, at);
  d.stitchedWaterLevel = takeWord(bytes, at);
  need(d.stitchedWaterLevel <= 32, "realm battle water level bound");
  d.stitchedRealmCfgBlob = takeBlob(bytes, at);
  const unsigned secCount = takeWord(bytes, at);
  need(secCount >= 1 && secCount <= 64, "realm battle stitched section count");
  for (unsigned i = 0; i < secCount; ++i) {
    const unsigned secId = takeWord(bytes, at);
    need(secId <= 99 && !d.stitchedSecMaps.count(secId),
         "realm battle stitched section id invalid or duplicate");
    d.stitchedSecMaps.emplace(secId, takeBlob(bytes, at));
    d.stitchedSecMps.emplace(secId, takeBlob(bytes, at));
  }
}

void finalizeTerrainAndStitchedRegion(DecodedRealmBattleInputs &d, Profile &p) {
  const assets::Animation *terrainAniPtr =
      d.terrainAni.has_value() ? &(*d.terrainAni) : nullptr;
  if (d.stitchedRegion) {
    const unsigned regionId = d.stitchedRegionId;
    const unsigned regionSeed = d.stitchedRegionSeed;
    const unsigned waterLevel = d.stitchedWaterLevel;
    const auto &realmCfgBlob = d.stitchedRealmCfgBlob;
    const auto recipesRes = assets::decodeRegionRecipes(realmCfgBlob, {}, d.strictPe32V1000Data);
    need(std::holds_alternative<std::vector<assets::RegionRecipe>>(recipesRes),
         "realm battle stitched region recipe decode");
    const assets::RegionRecipe *matchedRecipe = nullptr;
    for (const auto &rec : std::get<std::vector<assets::RegionRecipe>>(recipesRes)) {
      if (rec.id == regionId) {
        matchedRecipe = &rec;
        break;
      }
    }
    need(matchedRecipe != nullptr, "realm battle stitched region ID missing");
    if (const auto catRes = assets::decodeRealmScenarioCatalog(realmCfgBlob, {}, d.strictPe32V1000Data);
        std::holds_alternative<assets::RealmScenarioCatalog>(catRes)) {
      auto parseWindDir = [](std::string_view raw) -> unsigned {
        std::string up;
        up.reserve(raw.size());
        for (unsigned char ch : raw) {
          if (!std::isspace(ch))
            up.push_back(char(std::toupper(ch)));
        }
        // Exact Chaos.exe 0x0052dc9e..0x0052ddaa -> 0x006a291c mapping.
        if (up == "NORTH") return 0u;
        if (up == "NORTHEAST") return 1u;
        if (up == "EAST") return 2u;
        if (up == "SOUTHEAST") return 3u;
        if (up == "SOUTH") return 4u;
        if (up == "SOUTHWEST") return 5u;
        if (up == "WEST") return 6u;
        if (up == "NORTHWEST") return 7u;
        return 0u;
      };
      for (const auto &sr : std::get<assets::RealmScenarioCatalog>(catRes).regions) {
        if (sr.id == regionId) {
          if (sr.maxRegionOfPower && *sr.maxRegionOfPower >= 0)
            d.stitchedMaxRegionOfPower = static_cast<unsigned>(*sr.maxRegionOfPower);
          if (sr.maxManaSprites && *sr.maxManaSprites >= 0)
            d.stitchedMaxManaSprites = static_cast<unsigned>(*sr.maxManaSprites);
          if (sr.manaSpriteRegenRate && *sr.manaSpriteRegenRate >= 0)
            d.stitchedManaSpriteRegenRate = static_cast<unsigned>(*sr.manaSpriteRegenRate);
          if (sr.windDirection)
            p.windDirection = parseWindDir(*sr.windDirection);
          break;
        }
      }
    }
    const auto sectionAssets = decodeRegionSectionAssets(d.stitchedSecMaps, d.stitchedSecMps);
    auto stitched = stitchCampaignRegion(*matchedRecipe, sectionAssets, d.catalog,
                                         regionSeed, waterLevel, 16u, terrainAniPtr);
    d.sourceMap = std::move(stitched.map);
    d.mps = std::move(stitched.mps);
    p.linkedTerrainAnimations = std::move(stitched.linkedTerrainAnimations);
    // Exact Chaos.exe 0x004f3230 (Map::SetWaterlineClamped): clamp waterline to [0, mapZ - 1].
    const std::int32_t clampedWater = game::pe32ClampMapWaterline(
        static_cast<std::int32_t>(stitched.waterLevel),
        static_cast<std::int32_t>(d.sourceMap.layers));
    p.waterLevel = static_cast<unsigned>(clampedWater);
    p.native.environment.waterline = clampedWater;
    p.native.boundary = clampedWater;
    p.regionPlan = std::move(stitched.plan);
    std::string spriteDir = matchedRecipe->spritePath.empty()
                                ? matchedRecipe->path
                                : matchedRecipe->spritePath;
    for (char &ch : spriteDir)
      if (ch == '\\')
        ch = '/';
    while (!spriteDir.empty() && spriteDir.back() == '/')
      spriteDir.pop_back();
    p.terrainSpriteDir = std::move(spriteDir);
    d.stitchedRealmCfgBlob.clear();
    d.stitchedSecMaps.clear();
    d.stitchedSecMps.clear();
    return;
  }

  // Single-section map: resolve flags10 & 8 animated terrain cells using terrain.ani
  // so initial TTD frames are used for navigation/surface culling while EncounterScene
  // advances frames per tick.
  if (terrainAniPtr != nullptr && terrainAniPtr->starts.size() >= 2u) {
    const std::size_t seqCount = terrainAniPtr->starts.size() - 1u;
    for (std::size_t i = 0; i < d.sourceMap.cells.size(); ++i) {
      auto &c = d.sourceMap.cells[i];
      if ((c.flags10 & 8u) == 0u)
        continue;
      const std::uint16_t seqId = c.definition;
      std::int32_t firstFrame = -1;
      if (seqId < seqCount) {
        const std::uint32_t s0 = terrainAniPtr->starts[seqId];
        const std::uint32_t s1 = terrainAniPtr->starts[seqId + 1u];
        for (std::uint32_t r = s0; r < s1 && r < terrainAniPtr->records.size(); ++r) {
          if (terrainAniPtr->records[r].opcode == 0u) {
            firstFrame = terrainAniPtr->records[r].argument;
            break;
          }
          if (terrainAniPtr->records[r].opcode == 6u)
            break;
        }
      }
      if (firstFrame >= 0 && static_cast<std::size_t>(firstFrame) < d.catalog.records.size()) {
        c.definition = static_cast<std::uint16_t>(firstFrame);
        p.linkedTerrainAnimations.emplace_back(i, seqId);
      } else {
        c.definition = 0u;
      }
      c.flags10 &= static_cast<std::uint16_t>(~8u);
    }
  }
}

void unpackWizardDefinitions(const game::Bytes &bytes,
                             std::size_t &at,
                             const assets::WizardDefinition &wizardDef,
                             DecodedRealmBattleInputs &d) {
  assets::WizardDefinition enemyWizardDef = wizardDef;
  bool useAuthenticEnemySpellbook = false;
  bool useAuthenticPlayerSpellbook = false;
  if (d.hasWizardProfiles) {
    const unsigned profileFlags = takeWord(bytes, at);
    need((profileFlags & ~3u) == 0, "realm battle wizard profile flags");
    useAuthenticEnemySpellbook = (profileFlags & 1u) != 0;
    useAuthenticPlayerSpellbook = (profileFlags & 2u) != 0;
    const auto enemyWzdBlob = takeBlob(bytes, at);
    auto enemyWzdRes = assets::decodeWizard(enemyWzdBlob, {}, d.strictPe32V1000Data);
    need(std::holds_alternative<assets::WizardDefinition>(enemyWzdRes),
         "realm battle enemy WZD decode");
    enemyWizardDef = std::get<assets::WizardDefinition>(std::move(enemyWzdRes));
    if (d.sp1Balance)
      assets::applySp1WizardBalance(enemyWizardDef);
  }

  if (d.hasMultiWizard) {
    const unsigned wc = takeWord(bytes, at);
    need(wc >= 2u && wc <= 8u, "realm battle multi-wizard count");
    need(d.poolCapacity >= wc + d.guards.size() + 1 && d.poolCapacity <= 125,
         "realm battle multi-wizard pool capacity mismatch");
    d.wizardDefs.reserve(wc);
    d.wizardTeams.reserve(wc);
    d.wizardHumans.reserve(wc);
    d.wizardAuthenticSpellbook.reserve(wc);
    for (unsigned w = 0; w < wc; ++w) {
      const unsigned team = takeWord(bytes, at);
      need(team < 8u, "realm battle wizard team out of range");
      const unsigned wFlags = takeWord(bytes, at);
      need((wFlags & ~3u) == 0, "realm battle wizard slot flags");
      const auto wzdBlob = takeBlob(bytes, at);
      auto wzdRes = assets::decodeWizard(wzdBlob, {}, d.strictPe32V1000Data);
      need(std::holds_alternative<assets::WizardDefinition>(wzdRes),
           "realm battle multi-wizard WZD decode");
      auto wzdDef = std::get<assets::WizardDefinition>(std::move(wzdRes));
      if (d.sp1Balance)
        assets::applySp1WizardBalance(wzdDef);
      d.wizardDefs.push_back(std::move(wzdDef));
      d.wizardTeams.push_back(team);
      d.wizardHumans.push_back((wFlags & 1u) != 0);
      d.wizardAuthenticSpellbook.push_back((wFlags & 2u) != 0);
    }
  } else {
    d.wizardDefs.push_back(wizardDef);
    d.wizardDefs.push_back(enemyWizardDef);
    d.wizardTeams = {0u, 1u};
    d.wizardHumans = {d.humanPlayer, false};
    d.wizardAuthenticSpellbook = {useAuthenticPlayerSpellbook, useAuthenticEnemySpellbook};
  }
}

void unpackOptionalRulesAndHermes(const game::Bytes &bytes,
                                  std::size_t &at,
                                  DecodedRealmBattleInputs &d,
                                  Profile &p) {
  if (d.hasRulesCfg) {
    const unsigned rawDiff = takeWord(bytes, at);
    need(rawDiff <= 3u, "realm battle difficulty out of range");
    p.difficulty = game::clampCampaignDifficulty(rawDiff);
    const auto objectsBlob = takeBlob(bytes, at);
    const auto aiBlob = takeBlob(bytes, at);
    if (!objectsBlob.empty()) {
      auto objRes = assets::decodeObjectCatalog(unpackConfig(objectsBlob));
      need(std::holds_alternative<assets::ObjectCatalog>(objRes),
           "realm battle objects.cfg decode");
      p.artifactCatalog =
          game::buildArtifactCatalog(std::get<assets::ObjectCatalog>(objRes));
    }
    if (!aiBlob.empty()) {
      auto aiRes = assets::decodeAiDecisionCatalog(unpackConfig(aiBlob));
      need(std::holds_alternative<assets::AiDecisionCatalog>(aiRes),
           "realm battle ai.cfg decode");
      p.aiDecisionProfile = game::buildAiDecisionProfile(
          std::get<assets::AiDecisionCatalog>(aiRes), p.difficulty);
    } else {
      p.aiDecisionProfile = game::canonicalInstalledAiDecisionProfile(p.difficulty);
    }
  }
  if (d.hasPlayerMaxHealth) {
    d.playerMaxHealth = takeWord(bytes, at);
    need(d.playerMaxHealth >= 1u && d.playerMaxHealth <= 100000u,
         "realm battle player max health bound");
  }
  if (d.hasQuickBattleRules) {
    // Exact Chaos.exe: Quick Battle / Multiplayer runs with g_isMultiplayer = 1 (0x68991c).
    p.multiplayer = true;
    const unsigned qbMask = takeWord(bytes, at);
    need((qbMask & ~1023u) == 0, "realm battle quick battle rules mask");
    if (qbMask & 1u) {
      const unsigned v = takeWord(bytes, at);
      need(v <= 15u, "realm battle quick battle places of power bound");
      d.quickBattlePlacesOfPower = v;
    }
    if (qbMask & 2u) {
      const unsigned v = takeWord(bytes, at);
      need(v <= 50u, "realm battle quick battle mana sprites bound");
      d.quickBattleManaSprites = v;
    }
    if (qbMask & 4u) {
      const unsigned v = takeWord(bytes, at);
      need(v <= 50u, "realm battle quick battle artefacts bound");
      d.quickBattleArtefacts = v;
    }
    if (qbMask & 8u) {
      const unsigned v = takeWord(bytes, at);
      need(v >= 1u && v <= 100000u, "realm battle quick battle health bound");
      d.quickBattleHealth = v;
    }
    if (qbMask & 16u) {
      const unsigned v = takeWord(bytes, at);
      need(v <= 40u, "realm battle quick battle control limit bound");
      d.quickBattleControlLimit = v;
    }
    if (qbMask & 32u) {
      const unsigned v = takeWord(bytes, at);
      need(v >= 1u && v <= 20u, "realm battle quick battle lives bound");
      d.quickBattleLives = v;
      p.quickBattleLives = v;
    }
    if (qbMask & 64u) {
      std::array<unsigned, 8> hc{};
      for (unsigned &h : hc) {
        h = takeWord(bytes, at);
        need(h <= 50u, "realm battle quick battle handicap bound");
      }
      d.quickBattleHandicaps = hc;
      p.quickBattleHandicaps = hc;
    }
    if (qbMask & 128u) {
      d.quickBattleNoInitialGuards = true;
    }
    if (qbMask & 256u) {
      const unsigned v = takeWord(bytes, at);
      need(v <= 240u, "realm battle quick battle game time bound");
      d.quickBattleGameTime = v;
      p.quickBattleGameTime = v;
    }
    if (qbMask & 512u) {
      const unsigned v = takeWord(bytes, at);
      need(v <= 21u, "realm battle quick battle magic items bound");
      d.quickBattleMagicItems = v;
    }
  }
  if (d.hasHermesSpecies) {
    auto ani = assets::decodeAnimation(takeBlob(bytes, at));
    need(std::holds_alternative<assets::Animation>(ani),
         "realm battle Hermes ANI decode");
    const unsigned assetIndex = unsigned(p.native.animation.size());
    p.native.animation.push_back(std::get<assets::Animation>(std::move(ani)));
    auto loaded = loadSpeciesProfile(d.cfg, d.hth, 27u, assetIndex,
                                     p.native.animation.back(),
                                     p.native.defaultScalar);
    p.native.types[27u] = loaded.nativeType;
    p.stun[27u] = loaded.stun;
    p.taskCredit[27u] = loaded.credit;
    p.dynamicSpecies.emplace(27u, std::move(loaded));
  }
  if (d.hasTerrainAnimation) {
    auto tani = assets::decodeAnimation(takeBlob(bytes, at));
    need(std::holds_alternative<assets::Animation>(tani),
         "realm battle terrain ANI decode");
    d.terrainAni = std::get<assets::Animation>(std::move(tani));
  }
  if (d.hasWizardDisplayNames) {
    const unsigned nameCount = takeWord(bytes, at);
    need(nameCount >= 1u && nameCount <= 8u, "realm battle wizard display name count");
    d.wizardDisplayNames.reserve(nameCount);
    for (unsigned i = 0u; i < nameCount; ++i) {
      const unsigned len = takeWord(bytes, at);
      need(len <= 128u && at <= bytes.size() && len <= bytes.size() - at,
           "realm battle wizard display name extent");
      d.wizardDisplayNames.emplace_back(
          reinterpret_cast<const char *>(bytes.data() + at), len);
      at += len;
    }
  }
}

void populateSpeciesRankThresholdsAndAiGuard(DecodedRealmBattleInputs &d,
                                             Profile &p) {
  // Populate exact PE32 creature Lord/King XP thresholds (atoi-truncated from creature.cfg).
  for (unsigned spId = 0; spId < 28u; ++spId) {
    const std::string sec = "CREATURE_" + std::to_string(spId);
    auto parseAtoi = [&](const char *key) -> std::int32_t {
      const auto *val = d.cfg.find(sec, key);
      if (!val || val->empty())
        return 0;
      char *endPtr = nullptr;
      const long parsed = std::strtol(val->c_str(), &endPtr, 10);
      return (endPtr == val->c_str() || parsed <= 0)
                 ? 0
                 : static_cast<std::int32_t>(parsed);
    };
    p.pe32SpeciesRankThresholds[spId].lordXp = parseAtoi("LordExperienceLevel");
    p.pe32SpeciesRankThresholds[spId].kingXp = parseAtoi("KingExperienceLevel");
  }

  // Propagate effective MaxManaSprites (0x6a2890) and ManaSpriteRegenRate (0x657cdc)
  // onto Profile: Quick Battle slider overrides Multiplayer.cfg MaxManaSprites.
  // Exact Chaos.exe 0x0052db54..0x0052db63: zero ManaSpriteRegenRate defaults to 4000 ticks (0xfa0).
  if (d.quickBattleManaSprites.has_value())
    p.maxManaSprites = *d.quickBattleManaSprites;
  else if (d.stitchedMaxManaSprites.has_value())
    p.maxManaSprites = *d.stitchedMaxManaSprites;
  if (d.stitchedManaSpriteRegenRate.has_value())
    p.manaSpriteRegenRate = *d.stitchedManaSpriteRegenRate;
  if (p.manaSpriteRegenRate == 0u)
    p.manaSpriteRegenRate = 4000u;

  const unsigned wizardCount = unsigned(d.wizardDefs.size());
  const bool hasAnyAiWizard =
      std::any_of(d.wizardHumans.begin(), d.wizardHumans.end(),
                  [](bool h) { return !h; });
  std::optional<unsigned> aiGuardSlot;
  unsigned aiGuardOwner = 1u;
  for (unsigned i = 0; i < d.guards.size(); ++i) {
    const unsigned owner = d.guards[i].owner;
    need(owner < wizardCount, "realm battle guard owner exceeds wizard count");
    const bool isAiOwner = !d.wizardHumans[owner] && (d.hasMultiWizard || owner == 1u);
    if (isAiOwner && !aiGuardSlot) {
      aiGuardOwner = owner;
      aiGuardSlot = wizardCount + i;
    }
  }
  if (!aiGuardSlot && (d.quickBattleNoInitialGuards || !hasAnyAiWizard)) {
    unsigned firstAiOwner = 8u;
    for (unsigned w = 0; w < wizardCount; ++w) {
      if (!d.wizardHumans[w]) {
        firstAiOwner = w;
        break;
      }
    }
    aiGuardOwner = firstAiOwner;
    aiGuardSlot = wizardCount; // Dormant summon pool slot (or unused when all-human)
  }
  need(aiGuardSlot.has_value(), "realm battle requires an AI guard");
  d.aiGuardSlot = *aiGuardSlot;
  d.aiGuardOwner = aiGuardOwner;
}

} // namespace

DecodedRealmBattleInputs unpackRealmBattleBlobs(const game::Bytes &bytes,
                                                Profile &p) {
  need(isRealmBattle(bytes), "realm battle input version");
  DecodedRealmBattleInputs d;
  std::size_t at = 8;
  std::string label;
  unpackHeaderFlagsRosterAndGuards(bytes, at, d, label);
  assets::WizardDefinition wizardDef;
  unpackCoreAssetBlobsAndAnimations(bytes, at, std::move(label), d, p, wizardDef);
  unpackChaosSpellbookAndLoadout(bytes, at, d, p);
  unpackStitchedRegionSection(bytes, at, d);
  unpackWizardDefinitions(bytes, at, wizardDef, d);
  unpackOptionalRulesAndHermes(bytes, at, d, p);
  need(at == bytes.size(), "realm battle trailing data");
  finalizeTerrainAndStitchedRegion(d, p);
  populateSpeciesRankThresholdsAndAiGuard(d, p);
  return d;
}

} // namespace mnm::encounter::detail
