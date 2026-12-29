#pragma once
#include "realm_battle.hpp"
#include "../../assets/dat.hpp"
#include "../../assets/effect_animation_catalog.hpp"
#include "../../assets/mps.hpp"
#include "../../assets/wizard.hpp"
#include <array>
#include <charconv>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace mnm::encounter::detail {

inline void need(bool condition, const char *message) {
  if (!condition)
    throw std::invalid_argument(message);
}

inline void putWord(game::Bytes &out, unsigned value) {
  for (unsigned i = 0; i < 4; ++i)
    out.push_back(std::uint8_t(value >> (8 * i)));
}

inline unsigned takeWord(const game::Bytes &in, std::size_t &at) {
  need(at <= in.size() && in.size() - at >= 4, "realm battle input word extent");
  unsigned value = 0;
  for (unsigned i = 0; i < 4; ++i)
    value |= unsigned(in[at++]) << (8 * i);
  return value;
}

inline void putBlob(game::Bytes &out, const game::Bytes &blob) {
  putWord(out, unsigned(blob.size()));
  out.insert(out.end(), blob.begin(), blob.end());
}

inline game::Bytes takeBlob(const game::Bytes &in, std::size_t &at) {
  const auto length = takeWord(in, at);
  need(length <= 8 * 1024 * 1024 && at <= in.size() && length <= in.size() - at,
       "realm battle input blob extent");
  game::Bytes out(in.begin() + std::ptrdiff_t(at),
                  in.begin() + std::ptrdiff_t(at + length));
  at += length;
  return out;
}

inline assets::Config unpackConfig(const game::Bytes &bytes) {
  auto packed = assets::decodePackedContainer(bytes);
  need(std::holds_alternative<assets::PackedContainer>(packed),
       "realm battle packed CFG");
  auto decoded =
      assets::decodeConfig(std::get<assets::PackedContainer>(packed).decoded);
  need(std::holds_alternative<assets::Config>(decoded), "realm battle CFG");
  return std::get<assets::Config>(std::move(decoded));
}

inline int parseInt(const std::string &text) {
  int value = 0;
  const auto result =
      std::from_chars(text.data(), text.data() + text.size(), value);
  need(result.ec == std::errc{} && result.ptr == text.data() + text.size(),
       "realm battle numeric config");
  return value;
}

inline int configInt(const assets::Config &cfg, const std::string &section,
                     const char *key, int fallback = 0) {
  const auto *found = cfg.find(section, key);
  return found ? parseInt(*found) : fallback;
}

std::array<int, 28> matrixRow(const assets::Config &hth, const char *section,
                              unsigned type);

void parseMuzzleOffsets(const assets::Config &cfg, unsigned mtype,
                        std::array<cs::model::Cell, 8> &out);

cs::model::BrainInferenceModel decodeOwnerModel(const game::Bytes &datBytes,
                                                unsigned kind);

std::unordered_map<unsigned, cs::model::BrainInferenceModel>
decodeAllOwnerModels(const game::Bytes &datBytes);

std::string resolveWizardAnimBaseName(const assets::WizardDefinition &wd,
                                      std::string_view realmLabel,
                                      std::string_view wzdPath);

struct DecodedRealmBattleInputs {
  bool humanPlayer = false;
  bool powerPointsOnly = false;
  bool sealBorder = false;
  bool enableFullSpellbook = false;
  bool enableStrategicAI = false;
  bool hasPlayerLoadout = false;
  bool stitchedRegion = false;
  bool hasWizardProfiles = false;
  bool hasMultiWizard = false;
  bool hasRulesCfg = false;
  bool hasPlayerMaxHealth = false;
  bool hasQuickBattleRules = false;
  bool hasHermesSpecies = false;
  bool sp1Balance = false;
  bool strictPe32V1000Data = false;
  bool enablePe32DualOwnerBrain = false;
  bool hasTerrainAnimation = false;
  bool hasWizardDisplayNames = false;

  unsigned poolCapacity = 0;
  unsigned startingMana = 0;
  unsigned defaultCastWindup = 0;
  unsigned playerControlLimit = 0;
  unsigned playerMaxHealth = 0;
  unsigned stitchedRegionSeed = 17u;
  unsigned firstEffect = 1u;
  std::optional<unsigned> stitchedMaxRegionOfPower;
  std::optional<unsigned> stitchedMaxManaSprites;
  std::optional<unsigned> stitchedManaSpriteRegenRate;
  std::optional<unsigned> quickBattlePlacesOfPower;
  std::optional<unsigned> quickBattleManaSprites;
  std::optional<unsigned> quickBattleArtefacts;
  std::optional<unsigned> quickBattleHealth;
  std::optional<unsigned> quickBattleControlLimit;
  std::optional<unsigned> quickBattleLives;
  std::optional<unsigned> quickBattleGameTime;
  std::optional<unsigned> quickBattleMagicItems;
  std::optional<std::array<unsigned, 8>> quickBattleHandicaps;
  bool quickBattleNoInitialGuards = false;
  std::optional<std::array<int, 63>> playerTalismanAssignments;

  std::vector<unsigned> roster;
  std::set<unsigned> rosterSet;
  std::vector<SkirmishUnitSpec> guards;
  std::array<unsigned, 3> talismans{{4u, 4u, 4u}};
  std::vector<unsigned> extraSpells;
  std::vector<unsigned> grantIngredients;

  assets::Config cfg;
  assets::Config hth;
  assets::Config spells;
  std::optional<assets::Config> chaosCfg;
  std::optional<assets::Config> mitemsCfg;
  assets::EffectAnimationRecipes recipes;
  cs::model::BrainInferenceModel brainModel;
  assets::TerrainCatalog catalog;
  assets::MapAsset sourceMap;
  assets::MpsAsset mps;
  std::optional<assets::Animation> terrainAni;
  // Deferred stitched-region payload assembled after optional terrain.ani unpack.
  unsigned stitchedRegionId = 0u;
  unsigned stitchedWaterLevel = 0u;
  game::Bytes stitchedRealmCfgBlob;
  std::map<unsigned, game::Bytes> stitchedSecMaps;
  std::map<unsigned, game::Bytes> stitchedSecMps;

  std::vector<assets::WizardDefinition> wizardDefs;
  std::vector<unsigned> wizardTeams;
  std::vector<bool> wizardHumans;
  std::vector<bool> wizardAuthenticSpellbook;
  std::vector<std::string> wizardDisplayNames;

  unsigned aiGuardSlot = 0;
  unsigned aiGuardOwner = 1u;

  std::vector<unsigned> wizardMaxHealth;
  std::vector<unsigned> wizardMaxMana;
  std::vector<unsigned> wizardStartMana;

  bool hasAuthoredPlayerStart = false;
  cs::model::Cell authoredPlayerStart{};
  std::vector<cs::model::Cell> enemyWizardAnchors;
};

DecodedRealmBattleInputs unpackRealmBattleBlobs(const game::Bytes &bytes,
                                                Profile &p);

void populateWizardStatsAndTypes(DecodedRealmBattleInputs &d, Profile &p);

void buildMpsSummaryAndProjectMap(DecodedRealmBattleInputs &d, Profile &p);

void populateWizardsAndSpellbooks(DecodedRealmBattleInputs &d, Profile &p);

void placeActorsAndFinalizeBattle(DecodedRealmBattleInputs &d, Profile &p);

} // namespace mnm::encounter::detail
