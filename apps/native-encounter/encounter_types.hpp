#pragma once
#include "../../game/simulation/world.hpp"
#include "../command-session/native_wizard_state.hpp"
#include "../command-session/runtime.hpp"
#include "../world-scene/map_navigation.hpp"
#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace mnm::encounter {
namespace cs = command_session;

struct MpsCreatureSpawn {
  cs::model::Cell position;
  unsigned type = 0, chance = 0, owner = 0;
  int roamRange = 0, roamKind = 0, flag704 = 0;
};
struct MpsArtifactSpawn {
  cs::model::Cell position;
  unsigned objectId = 0;
  int chance = 100;
  int dataA = 0;
  int dataB = 0;
};
struct MpsDoorWallAnimAttachment {
  cs::model::Cell position{};
  std::uint32_t sequenceId = 0u;
};
struct MpsPlacementSummary {
  std::vector<cs::model::Cell> wizardAnchors;
  std::vector<MpsCreatureSpawn> creatures;
  std::vector<cs::model::Cell> artifacts;
  std::vector<MpsArtifactSpawn> artifactSpawns;
  std::vector<cs::model::Cell> kind6ArtifactAnchors;
  std::vector<cs::model::Cell> doorWallMarkers;
  std::vector<MpsDoorWallAnimAttachment> doorWallAnims;
  std::vector<cs::model::Cell> powerPoints;
  unsigned popRngDraws = 0u;
  unsigned wizardStartRngDraws = 0u;
};
struct RealmMapRequest {
  std::string realm;
  std::string section;
  std::optional<scene::MapCrop> crop;
  unsigned targetWidth = 0;
  unsigned targetHeight = 0;
  bool sealBorder = false;
  bool loadMps = true;
};
struct SkirmishUnitSpec {
  unsigned type = 0;
  unsigned owner = 0;
};
struct WizardSlotSpec {
  std::string wizardPath;
  unsigned team = 0;
  bool human = false;
  bool useAuthenticSpellbook = true;
};
struct MultiplayerRegionInfo {
  unsigned id = 0;
  std::string name;
  std::string path;
  unsigned columns = 0;
  unsigned rows = 0;
  unsigned waterLevel = 0;
};
struct RealmBattleRequest {
  std::string realm;
  std::string section;
  // Subset of ordinaryGroundSpecies(); empty defaults to all 9 ground species.
  std::vector<unsigned> summonRoster;
  // Optional initial guards; empty spawns one guard per wizard from summonRoster.
  std::vector<SkirmishUnitSpec> initialGuards;
  unsigned poolCapacity = 12;
  unsigned startingMana = 100;
  bool humanPlayer = true;
  bool powerPointsOnly = false;
  bool sealBorder = false;
  // Stage S6 opt-in flags (default false preserves legacy MNMBAT01 layout).
  bool enableFullSpellbook = false;
  bool enableStrategicAI = false;
  // Optional Stage S6 overrides when enableFullSpellbook is true.
  std::vector<unsigned> extraSpells;
  std::vector<unsigned> grantIngredients;
  std::array<unsigned, 3> talismans{4, 4, 4};
  unsigned defaultCastWindup = 0; // Optional windup ticks for interruptible cast testing
  // Optional explicit player talisman slot assignments (alignment*21 + slot -> ingredientId, -1=empty)
  // and player control-limit override (0 = WZD default); serialized only when set (flag bit 32).
  std::optional<std::array<int, 63>> playerTalismanAssignments;
  unsigned playerControlLimit = 0;
  // Optional player wizard maxHealth override (0 = .wzd default); serialized under flag bit 1024.
  unsigned playerMaxHealth = 0;
  // Optional multi-section campaign region stitching (e.g., realm="Celtic", regionId=1).
  // When set, stitches the full Specific+Random RegionRecipe into MNMBAT01 (flag bit 64).
  std::optional<unsigned> regionId;
  std::uint32_t regionSeed = 17;
  // Optional per-wizard installed .wzd profile paths relative to install root
  // (e.g., "Wizards/_start.wzd", "Wizards/Celtic11.wzd"); serialized under flag bit 128.
  std::string playerWizardPath;
  std::string enemyWizardPath;
  // When true and enemyWizardPath is set, Wizard 1 learns only its authentic
  // .wzd [START_SPELLS] and [START_MAGIC_ITEMS] (filtered to loaded summonRoster).
  bool useAuthenticEnemySpellbook = false;
  // When true, Wizard 0 uses its authentic campaign .wzd/talisman spellbook
  // rather than receiving all loaded summonRoster species as innate spells.
  bool useAuthenticPlayerSpellbook = false;
  // Optional multi-wizard skirmish/campaign configuration (2..8 wizards).
  // When non-empty, serialized under MNMBAT01 flag bit 256 (hasMultiWizard)
  // and overrides playerWizardPath/enemyWizardPath/useAuthenticEnemySpellbook.
  std::vector<WizardSlotSpec> wizards;
  // Campaign/skirmish difficulty tier (0=Initiate, 1=Apprentice, 2=Adept, 3=Wizard).
  // Serialized alongside installed objects.cfg/ai.cfg under MNMBAT01 flag bit 512.
  std::uint32_t difficulty = 1u;
  // Optional Quick-Battle / Multiplayer placement & stat rules (Chaos.exe
  // 0x004eff00 / 0x00592450 / QuickBattleSetup.cfg): serialized under MNMBAT01
  // flag bit 2048 when any field is set.
  std::optional<unsigned> quickBattlePlacesOfPower;
  std::optional<unsigned> quickBattleManaSprites;
  std::optional<unsigned> quickBattleArtefacts;
  std::optional<unsigned> quickBattleHealth;       // 100..800 applied to all wizards (0x6c3770)
  std::optional<unsigned> quickBattleControlLimit; // 0..30 applied to all wizards (0x6c378c)
  std::optional<unsigned> quickBattleLives;        // 1..20 lives per wizard (0x6c377c)
  std::optional<unsigned> quickBattleGameTime;     // 0..240 minutes (0x6c3778)
  std::optional<unsigned> quickBattleMagicItems;   // 0..21 starting magic items (0x5751b0)
  std::optional<std::array<unsigned, 8>> quickBattleHandicaps; // 0..50% per wizard (0x6c3750)
  bool quickBattleNoInitialGuards = false;         // Authentic Quick Battle: spawn wizards alone
  // Opt-in official UK SP1 (v1.100) gameplay balance overlay (spells.cfg,
  // creature.cfg, Greek31/32/51/52.wzd); serialized under MNMBAT01 flag bit 8192.
  bool sp1Balance = false;
  // Opt-in oracle parity flag preserving unpatched retail v1.000 data fixes
  // (RBF-09/11); serialized under MNMBAT01 flag bit 65536.
  bool strictPe32V1000Data = false;
  // Exact Chaos.exe dual OwnerBrain (Brain 0 + Brain 1) AI engine (default true
  // when enableStrategicAI is enabled; set false to opt out to legacy strategic AI);
  // serialized under MNMBAT01 flag bit 131072.
  bool enablePe32DualOwnerBrain = true;
  // Optional per-wizard display-name overrides (indexed by wizard slot 0..7, e.g.
  // Quick Battle Setup names); serialized under MNMBAT01 flag bit 32768 when any is non-empty.
  std::vector<std::string> wizardDisplayNames;
};
struct CampaignWizardPaths {
  std::string playerWizardPath;
  std::string enemyWizardPath;
};
struct CampaignWizardRoster {
  std::string playerWizardPath;
  std::vector<std::string> npcWizardPaths;
};
CampaignWizardPaths resolveCampaignWizardPaths(const std::filesystem::path &installRoot,
                                               const std::string &realm,
                                               unsigned regionId);
CampaignWizardRoster resolveCampaignWizardRoster(const std::filesystem::path &installRoot,
                                                 const std::string &realm,
                                                 unsigned regionId);
std::vector<MultiplayerRegionInfo>
listMultiplayerRegions(const std::filesystem::path &installRoot);
enum ArtifactUseFlag : unsigned {
  ArtifactUseEat = 1u << 0,
  ArtifactUsePickup = 1u << 1,
  ArtifactUseCollect = 1u << 2,
  ArtifactUseOpenChest = 1u << 3,
};
// Installed Plains battle. Keep the autonomous fixture as the default.
enum class ManaControl { neutral, player, enemy, contested };
struct ManaSite {
  // Actor stands, in cell coordinates, on the installed 32x32 Plains crop.
  static constexpr cs::model::Cell center{1, 4, 3};
  ManaControl control = ManaControl::neutral;
  int player = -1, enemy = -1;
};
struct RealmPowerSite {
  cs::model::Cell position;
  ManaControl control = ManaControl::neutral;
  int player = -1, enemy = -1;
  int controllingOwner = -1;
  int controllingActor = -1;
  bool contested = false;
  std::uint8_t ownerMask = 0;
};
enum class BattleResult { ongoing, victory, defeat, draw };
struct BattleOutcome {
  BattleResult result = BattleResult::ongoing;
  int winningOwner = -1;
  unsigned livingWizards = 0;
  unsigned survivingFactions = 0;
};
enum class BattleMode { standard, power, veterancy, roster };
BattleMode battleMode(const game::Bytes &inputs);
bool isManaBattle(const game::Bytes &inputs);
bool isRealmBattle(const game::Bytes &inputs);
inline bool isVeterancyBattle(BattleMode mode) {
  return mode == BattleMode::veterancy || mode == BattleMode::roster;
}
inline bool isVeterancyBattle(const game::Bytes &inputs) {
  return isRealmBattle(inputs) || isVeterancyBattle(battleMode(inputs));
}
inline bool isRosterBattle(const game::Bytes &inputs) {
  return battleMode(inputs) == BattleMode::roster;
}
struct SpeciesMetadata {
  unsigned type = 0;
  const char *name = "";
  const char *animationPath = "";
};
std::optional<SpeciesMetadata> speciesMetadata(unsigned type);
inline bool isCombatCreature(unsigned type) {
  return cs::isOrdinaryCombatType(type);
}
bool isOrdinaryGroundSpecies(unsigned type);
std::vector<unsigned> ordinaryGroundSpecies();
bool isSupportedSpecies(unsigned type);
std::vector<unsigned> allCreatureSpecies();
unsigned speciesRangedSpell(unsigned type);
const char *creatureName(unsigned type);
bool isSpeciesSkirmish(const game::Bytes &inputs);
bool isRealmMapSkirmish(const game::Bytes &inputs);
struct Veterancy {
  unsigned xp, rank, next; // Next threshold is zero at the highest rank.
};
struct Statistics {
  unsigned hits = 0, damage = 0, stuns = 0, knockbacks = 0, deaths = 0,
           cues = 0;
};
} // namespace mnm::encounter
