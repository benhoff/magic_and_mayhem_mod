#pragma once
#include "../../assets/encrypted_cfg_catalog.hpp"
#include "../../assets/wizard.hpp"
#include "../../game/simulation/ai_decision_profile.hpp"
#include "../../game/simulation/difficulty_artifacts.hpp"
#include "../../game/simulation/pe32_combat_formulas.hpp"
#include "../../game/simulation/pe32_creature_status_fsm.hpp"
#include "../../game/simulation/pe32_iso_drowning_speech.hpp"
#include "../../game/simulation/pe32_mana_wizard_rules.hpp"
#include "../../game/simulation/pe32_progression_rules.hpp"
#include "../../game/simulation/pe32_spell_types.hpp"
#include "../../reconstruction/creature-ai/regional_graph.hpp"
#include "../../reconstruction/creature-ai/contribution_account.hpp"
#include "../../reconstruction/rendering/terrain_region.hpp"
#include "../command-session/native_providers.hpp"
#include "../command-session/native_regional_graph.hpp"
#include "../world-scene/map_navigation.hpp"
#include <filesystem>
#include <map>
#include <unordered_map>
namespace mnm::game {
enum class Pe32TrapPromotion : std::uint8_t;
} // namespace mnm::game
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
  // Optional Quick-Battle / Multiplayer placement rules (Chaos.exe 0x004eff00 / QuickBattleSetup.cfg):
  // serialized under MNMBAT01 flag bit 2048 when any field is set.
  std::optional<unsigned> quickBattlePlacesOfPower;
  std::optional<unsigned> quickBattleManaSprites;
  std::optional<unsigned> quickBattleArtefacts;
  // Opt-in official UK SP1 (v1.100) gameplay balance overlay (spells.cfg,
  // creature.cfg, Greek31/32/51/52.wzd); serialized under MNMBAT01 flag bit 8192.
  bool sp1Balance = false;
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
struct LoadedSpecies {
  unsigned type = 0;
  unsigned maximumHealth = 0;
  int bravery = 0;
  int roamRange = 0;
  int roamInterval = 0;
  bool canFly = false;
  unsigned flyingHeight = 6;
  unsigned fireRate = 0;
  int fireRange = 0;
  unsigned rangedSpell = 0;
  bool isPhysical = true;
  bool isUndead = false;
  unsigned magicResist = 0;
  unsigned intelligence = 50;
  unsigned burnTime = 0;
  unsigned burnDamage = 0;
  unsigned weight = 1;
  unsigned artifactUseMask = 0;
  std::uint32_t aiRoleFlags = 0u; // CreatureDef +0x595 (AI_CreatureCategory: SCOUT=1, ATTACKER=2, DEFENDER=4)
  cs::NativeCreatureType nativeType;
  cs::model::SightDefinition sight;
  std::array<int, 28> hth{};
  std::array<int, 28> lrc{};
  std::array<int, 28> stun{};
  std::array<int, 28> enemyRadius{};
  std::array<int, 28> allyRadius{};
  std::array<int, 28> retaliateThreshold{};
  std::array<int, 28> taunt{};
  std::array<int, 28> lrcResponse{};
  std::int32_t lordXpThreshold = 0;
  std::int32_t kingXpThreshold = 0;
  reconstruction::combat::ContributionProfile credit;
};
struct SpellCfgEntry {
  bool loaded = false;
  int data1 = 0;
  int data2 = 0;
  int data3 = 0;
  unsigned lofType = 0u; // 0=LOF_NONE, 6=LOF_THROWCAST, 7=LOF_STRAIGHTCAST, 30=LOF_PARTICLE
  double aiAdjustment = 1.0; // spells.cfg AI_Adjustment prior for 0x0040EC70 (default 1.0)
};
struct Profile {
  game::Bytes bytes;
  cs::NativeCreatureProfile native;
  cs::Continuation initial;
  reconstruction::combat::MeleeInputs melee;
  reconstruction::combat::ContributionProfiles taskCredit;
  unsigned maximum = 0, scenario = 0;
  std::vector<std::size_t> navigationSeal;
  unsigned projectedObjects = 0, projectedReferences = 0;
  // Opt-in mixed wizard encounter; older ordinary profiles retain their input.
  std::array<std::array<int,28>,28> stun{};
  std::string realmLabel;
  std::optional<MpsPlacementSummary> mps;
  // Ordered map so deterministic fallbacks (.begin()) always pick an ordinary
  // combatant (1..23) ahead of special non-combatants like Hermes (27).
  std::map<unsigned, LoadedSpecies> dynamicSpecies;
  std::array<SpellCfgEntry, 104> spellCfg{};
  bool powerPointsOnly = false;
  bool multiplayer = false; // Exact Chaos.exe [0x68991c] multiplayer flag
  unsigned waterLevel = 0;
  unsigned windDirection = 0; // Exact Chaos.exe 0x006a291c (0=N, 1=NE, ..., 7=NW)
  std::optional<reconstruction::FixedRegionPlan> regionPlan;
  std::string terrainSpriteDir; // Relative asset dir for stitched regions (e.g. "Realms/Greek/Village")
  std::array<std::string, 2> wizardNames{};
  std::array<std::string, 2> wizardAnimFiles{};
  std::vector<std::string> allWizardNames;
  std::vector<std::string> allWizardAnimFiles;
  std::vector<unsigned> wizardTeams;
  game::CampaignDifficulty difficulty = game::CampaignDifficulty::apprentice;
  game::ArtifactCatalog artifactCatalog = game::canonicalInstalledArtifactCatalog();
  game::AiDecisionProfile aiDecisionProfile = game::canonicalInstalledAiDecisionProfile();
  game::Pe32DifficultyTable pe32DifficultyTable = game::canonicalPe32DifficultyTable();
  game::Pe32ManaSystemRules pe32ManaSystemRules = game::canonicalPe32ManaSystemRules();
  game::Pe32CombatModifiers pe32CombatModifiers = game::canonicalPe32CombatModifiers();
  game::Pe32PersonalityDefaults pe32PersonalityDefaults = game::canonicalPe32PersonalityDefaults();
  game::Pe32WaterDrowningConfig pe32WaterDrowning = game::canonicalPe32WaterDrowningConfig();
  game::Pe32RecoveryTimersConfig pe32RecoveryTimers = game::canonicalPe32RecoveryTimersConfig();
  game::Pe32SpeechBoxConfig pe32SpeechBox = game::canonicalPe32SpeechBoxConfig();
  game::simulation::Pe32StatusTickConfig pe32StatusTick{};
  std::array<game::Pe32SpeciesRankThresholds, 28> pe32SpeciesRankThresholds{};
  std::vector<game::Pe32WizardStats> wizardPe32ScaledStats;
  std::vector<std::int32_t> wizardDifficultyModifiers;
  // Exact Chaos.exe 0x00592e42..0x00592e60 (1-2KB #07 G07): normalized ACTION_01..10
  // scripted wizard actions loaded from each wizard's .wzd profile.
  std::vector<std::vector<assets::Pe32LoadedWizardAction>> wizardScriptedActions;
  unsigned wizardBaseCombatRating(unsigned slot) const {
    if (slot < wizardPe32ScaledStats.size())
      return unsigned(std::max<std::int32_t>(0, wizardPe32ScaledStats[slot].combatRating));
    return 0u;
  }
};
// Exact PE32 creature rank (0=normal, 1=Lord, 2=King) from creature.cfg thresholds
// with the unique-King-per-species guard (0x00514e40..0x00515087).
unsigned pe32CreatureRank(const cs::Continuation &, const Profile &, game::Handle);
bool grantPe32TrapPromotion(cs::Continuation &, const Profile &, game::Handle,
                            game::Pe32TrapPromotion);
// Exact Chaos.exe 0x0052ae60 (CreatureManager::PromoteNextKingOnKingDeath):
// When a King-ranked creature dies or is removed, promotes the highest-XP living
// creature of the same species exceeding kingXp from Lord -> King.
std::optional<unsigned> promoteNextKingForSpecies(cs::Continuation &, const Profile &,
                                                  unsigned species,
                                                  unsigned excludedSlot = UINT32_MAX);
// Exact Chaos.exe 0x0049e170 -> 0x00490260 (EffectManager::TeardownOwnerTotems):
// Collapses all active totem pillars (65/69/70/91/92) owned by `owner`, clearing
// their terrain tiles and deactivating the effects.
unsigned teardownOwnerTotemEffects(cs::Continuation &, const Profile &, unsigned owner);
// Exact PE32 ranged firing guard (0x0050a8d0..0x0050a92b) and 16-state AI FSM
// transition guard (0x0050aa30..0x0050ab02) wired from mnm-pe32-creature-status-fsm.
bool canPe32ActorFireRanged(const cs::Continuation &, const Profile &, unsigned slot);
game::simulation::Pe32BehaviorTransitionResult applyPe32BehaviorTransition(
    cs::Continuation &, unsigned slot, game::simulation::Pe32BehaviorState requested);
// Deterministic per-tick, per-actor PRNG word used for PE32 AIRandomness rolls
// (0x00423a21..0x00423a5c).
std::uint32_t deterministicAiRollSeed(std::uint32_t worldSeed,
                                      std::uint64_t tick,
                                      unsigned actorSlot);
// Portable immutable inputs: encrypted CFG/HTH, ANI, MAP, TTD and crop.
game::Bytes loadInputs(const std::filesystem::path &, scene::MapCrop,
                       unsigned scenario = 0);
Profile decodeInputs(game::Bytes);
std::array<cs::model::RegionalCreatureShape, 28>
navigationShapes(const Profile &);
void enableRegionalNavigation(Profile &, unsigned capacity = 512);
void enableRegionalDanger(Profile &);
void enableOwnerKnowledge(Profile &);
void enableOwnerVisibility(Profile &);
void placeOwnerPlannerEncounter(Profile &);
void enableOwnerPlanner(Profile &, const std::filesystem::path &brain, unsigned seed);
// Installed Plains battle. Keep the autonomous fixture as the default.
enum class ManaControl { neutral, player, enemy, contested };
struct ManaSite {
  // Actor stands, in cell coordinates, on the installed 32x32 Plains crop.
  static constexpr cs::model::Cell center{1, 4, 3};
  ManaControl control = ManaControl::neutral;
  int player = -1, enemy = -1;
};
ManaSite manaSite(const cs::Continuation &);
struct RealmPowerSite {
  cs::model::Cell position;
  ManaControl control = ManaControl::neutral;
  int player = -1, enemy = -1;
  int controllingOwner = -1;
  int controllingActor = -1;
  bool contested = false;
  std::uint8_t ownerMask = 0;
};
std::vector<RealmPowerSite> realmPowerSites(const cs::Continuation &, const Profile &);
enum class BattleResult { ongoing, victory, defeat, draw };
struct BattleOutcome {
  BattleResult result = BattleResult::ongoing;
  int winningOwner = -1;
  unsigned livingWizards = 0;
  unsigned survivingFactions = 0;
};
BattleOutcome evaluateBattleOutcome(const cs::Continuation &, int localOwner = 0);
bool clearSpellShot(const cs::Continuation &, const Profile &, unsigned source,
                    unsigned target);
bool hasClearProjectileShot(const cs::Continuation &, const Profile &,
                            unsigned source, unsigned target, unsigned spell);
bool hasClearProjectileShotFrom(const cs::Continuation &, const Profile &,
                                unsigned source, unsigned target,
                                unsigned spell,
                                std::array<std::int32_t, 3> originSub,
                                bool ballisticMode,
                                std::optional<bool> fineCheckOverride = std::nullopt);
// Exact Chaos.exe 0x00515350 coordinate-targeted ranged / ballistic fire-check
// wrapper (called by Status 4 0x0050CCD0).
bool hasClearProjectileShotToPoint(const cs::Continuation &, const Profile &,
                                   unsigned source,
                                   std::array<std::int32_t, 3> targetFine,
                                   unsigned spell, unsigned rangeFine,
                                   std::optional<unsigned> ignoreTarget = std::nullopt);
// Exact Chaos.exe 0x004e1740 Map::TraceStraightCastRay used by 0x0057c730
// (CheckCastAdmissible) LOFType 1 (LOF_STRAIGHTCAST):
//   0 = clear (reached target cell), 1 = out of range, 2 = out of Z bounds,
//   3 = solid terrain voxel, 4 = intervening allied creature, 5 = intervening hostile creature.
int tracePe32StraightCastRay(
    const cs::Continuation &, const Profile &, unsigned source,
    std::array<std::int32_t, 3> targetFine, int rangeFine,
    unsigned ignoreTarget = UINT32_MAX,
    std::optional<cs::model::Cell> standOverride = std::nullopt,
    std::optional<std::array<std::int32_t, 3>> originOverride = std::nullopt);
// Exact Chaos.exe 0x0057c730 CastManager::CheckCastAdmissible (G01..G08):
//   0 = admissible, 1 = ground-redirect, 2 = ally blocks LOF1, 3 = hostile blocks LOF1,
//   4 = invalid target / blocked ally / missing flags_b0 & 8, 5 = out of range / unseen,
//   6 = terrain blocks LOF1, 7 = throw-arc obstructed.
int checkPe32CastAdmissible(const cs::Continuation &, const Profile &,
                            unsigned caster, unsigned spell,
                            std::optional<unsigned> target,
                            cs::model::Cell aim,
                            std::optional<cs::model::Cell> standOverride = std::nullopt);
// Exact Chaos.exe 0x004e1db0 parabolic throw-arc voxel clearance probe used by
// 0x0057b710 (CAST.admission) and 0x0057c730 (CheckCastAdmissible) for LOF_THROWCAST.
bool hasClearBallisticThrowArc(const cs::Continuation &, const Profile &,
                               unsigned source, cs::model::Cell aimCell,
                               unsigned spell,
                               std::optional<unsigned> targetSlot = std::nullopt);
void initializeType3Projectile(
    const cs::Continuation &, const std::array<std::uint32_t, 63> &input,
    reconstruction::EffectPlacementRecord &placement,
    reconstruction::EffectTransitionState &movement);
void initializeCreatureProjectile(
    const cs::Continuation &, const Profile &, unsigned spell,
    unsigned rangeTiles, const std::array<std::uint32_t, 63> &input,
    reconstruction::EffectPlacementRecord &placement,
    reconstruction::EffectTransitionState &movement);
bool bounceType3Projectile(const cs::Continuation &, const Profile &,
                           cs::NativeWizardEffect &effect,
                           bool releaseOnExpire = true,
                           const std::function<void(unsigned)> &onUnlinkCell = {});
class SparseType3ProjectilePool {
public:
  SparseType3ProjectilePool(const cs::Continuation &c, unsigned capacity);
  void addSlot(unsigned slot,
               const reconstruction::EffectPlacementRecord &saved,
               const cs::Continuation &c);
  unsigned step(unsigned slot,
                reconstruction::EffectCreatureTransitionState &state,
                const cs::Continuation &c, const Profile &profile);
  const std::vector<reconstruction::EffectPlacementRecord> &records() const {
    return records_;
  }

private:
  struct CellHead {
    unsigned cell = 0;
    std::uint16_t head = reconstruction::NoEffect;
  };
  unsigned width_ = 0, height_ = 0, layers_ = 0;
  std::vector<reconstruction::EffectPlacementRecord> records_;
  std::vector<CellHead> cellHeads_;
  std::vector<reconstruction::EffectCollisionCreature> creatures_;
};
unsigned addWorldObject(cs::Continuation &, cs::NativeWorldObject object);
bool damageWorldObject(cs::Continuation &, unsigned objectId, unsigned amount);
// Exact Chaos.exe 0x004694e0 ArtifactManager::FindDropCell:
// 25-entry 5x5 spiral x 5 Z levels (z+2..z-2) toroidal drop-cell search
// requiring non-void cell with no object (or 0x3d PoP) and standable terrain.
// Optional excludedCell prevents dropping onto a reserved cell (e.g. an open portal).
std::optional<cs::model::Cell> findArtifactDropCell(
    const cs::Continuation &, const Profile &, cs::model::Cell origin,
    std::optional<cs::model::Cell> excludedCell = std::nullopt);
// Exact Chaos.exe 0x005137d0 -> 0x00469000 Creature::DropAllInventoryOnDeath:
// Pass 1 drops campaign relics/ingredients (kind > 96); Pass 2 drops remaining
// inventory items (skipping Mana Sprite 19 in multiplayer when skipManaSpriteInMp).
unsigned dropActorInventoryOnDeath(cs::Continuation &, const Profile &,
                                   cs::model::AutonomousCreature &,
                                   bool skipManaSpriteInMp = false);
struct SpawnOrPedestalResult {
  bool triggeredPedestal = false;
  bool spawned = false;
  unsigned objectId = 0;
  std::uint32_t doorsAniSequence = 0;
  std::uint32_t spawnData76 = 0; // Forced to 1 for object types 0x35..0x38
  std::optional<cs::model::Cell> modifiedUpperCell;
};
// Exact Chaos.exe 0x00469170 ArtifactManager::SpawnWorldObjectOrTriggerPedestal:
// When checkPedestalFlag is true and object.position holds an active WorldObject
// of type 0x32 (pedestal), scans cardinal neighbors for TerrainDef+0xb0 & 0x10,
// computes doors.ani sequence (dir + 4 + (upper in 0xd9..0xdc ? 8 : 0)), marks/swaps
// the upper cell, and records itemType on the pedestal without allocating a new object.
// Otherwise spawns a new WorldObject (forcing +0x76 = 1 for object types 0x35..0x38).
SpawnOrPedestalResult spawnWorldObjectOrTriggerPedestal(
    cs::Continuation &, const Profile &, cs::NativeWorldObject object,
    bool checkPedestalFlag, unsigned charges = 0u,
    const std::function<std::optional<std::uint16_t>(std::uint32_t seq)>
        &resolveDoorsAniTile = {});
struct CollectedScrollEvent {
  unsigned scrollId = 0; // 1..4 matching objects.cfg 53..56 (objectId - 52)
  unsigned actorSlot = 0;
  int owner = -1;
  unsigned tick = 0;
};
enum class ArtifactPickupKind : std::uint8_t {
  eatFood = 38,        // Chaos.exe Effect 38 (0x26): EAT_FOOD (floats above head, 4 bites)
  objectTeleport = 39, // Chaos.exe Effect 39 (0x27) + 55 (0x37): floats above creature -> teleports -> appears over wizard -> delivers
  wizardPickup = 88    // Chaos.exe Effect 88 (0x58): floats above wizard's head on direct pickup
};
enum class ArtifactPickupPhase : std::uint8_t {
  risingOnCarrier = 0,
  teleportOut = 1,
  teleportIn = 2,
  descendingOnWizard = 3,
  eating = 4
};
struct ActiveArtifactPickup {
  std::uint64_t id = 0;
  ArtifactPickupKind kind = ArtifactPickupKind::wizardPickup;
  ArtifactPickupPhase phase = ArtifactPickupPhase::risingOnCarrier;
  unsigned objectType = 0;
  unsigned magnitude = 0;
  unsigned spellGrant = 0;
  unsigned charges = 1;
  unsigned carrierSlot = 0;
  unsigned wizardSlot = 0;
  int owner = 0;
  unsigned phaseTick = 0;
  unsigned totalTick = 0;
  unsigned bitesApplied = 0;
};
std::vector<ActiveArtifactPickup> activeArtifactPickups(const cs::Continuation &);
std::vector<CollectedScrollEvent> collectedScrollEvents(const cs::Continuation &);
game::Pe32SpellJournalState spellJournalState(const cs::Continuation &);
bool recordAuraSpellJournalDiscovery(const cs::Continuation &, unsigned spellId,
                                     bool isLocalPlayerTarget,
                                     unsigned targetSlot = UINT32_MAX,
                                     cs::model::Cell pos = {});
std::vector<cs::model::InventoryEntry>
lastRemovedPlayerWizardInventory(const cs::Continuation &);
std::optional<unsigned> lastCollectedScrollId(const cs::Continuation &);
std::vector<cs::model::Cell> registeredCorpseCells(const cs::Continuation &);
bool activateInventoryArtifact(cs::Continuation &, const Profile &,
                               cs::model::OwnedCreatureCommands &,
                               unsigned actorSlot, unsigned invIndex);
bool activateInventoryArtifact(cs::LiveSession &, const Profile &,
                               unsigned actorSlot, unsigned invIndex);
void addObservationPoint(cs::Continuation &, const cs::NativeObservationPoint &point);
bool cellObservedByOwner(const cs::Continuation &, const Profile &, int owner,
                         cs::model::Cell cell);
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
game::Bytes loadSpeciesSkirmishInputs(const std::filesystem::path &install,
                                      scene::MapCrop crop,
                                      const std::vector<SkirmishUnitSpec> &units);
game::Bytes loadRealmMapSkirmishInputs(const std::filesystem::path &install,
                                       const RealmMapRequest &request,
                                       const std::vector<SkirmishUnitSpec> &units);
game::Bytes loadRealmBattleInputs(const std::filesystem::path &install,
                                  const RealmBattleRequest &request);
game::State newRealmBattle(const std::filesystem::path &install,
                           const RealmBattleRequest &request,
                           std::uint32_t seed = 17);

struct Veterancy {
  unsigned xp, rank, next; // Next threshold is zero at the highest rank.
};
void initializeVeterancy(cs::Continuation &);
void resetVeterancy(cs::Continuation &, unsigned slot);
void resetCombatSlot(cs::Continuation &, unsigned slot, unsigned maxHealth);
std::optional<Veterancy> veterancy(const cs::Continuation &, game::Handle);

game::Bytes battleInputs(const std::filesystem::path &install, BattleMode);
game::State newBattle(const std::filesystem::path &install, BattleMode = BattleMode::standard,
                      std::uint32_t seed = 17);
void enableMixedRetreatPlanner(Profile &, const std::filesystem::path &brain);
void enableMixedGuardPlanner(Profile &, const std::filesystem::path &brain);
void enableMixedInteractionPlanner(Profile &);
void enableMixedGeneralPlanner(Profile &, const std::filesystem::path &brain);
void enableMixedGroupPlanner(Profile &);
void editTerrain(game::CreatureRuleSession &, const Profile &,
                 const std::vector<cs::NativeTerrainEdit> &);
unsigned addWorldObject(game::CreatureRuleSession &, const Profile &,
                        cs::NativeWorldObject object);
bool damageWorldObject(game::CreatureRuleSession &, const Profile &,
                       unsigned objectId, unsigned amount);
cs::NativeConsequenceFactory consequences(const Profile &);
using WizardVerifier = std::function<void(const cs::Continuation &)>;
std::shared_ptr<const cs::Runtime> runtime(const Profile &,cs::NativeOwnerTaskVerifier = {}, WizardVerifier = {}, bool deferOwnerVisibility = false);
game::CreatureRuleSession create(const Profile &, unsigned seed,cs::NativeOwnerTaskVerifier = {}, WizardVerifier = {});
cs::LiveSession createLive(const Profile &, unsigned seed,cs::NativeOwnerTaskVerifier = {}, WizardVerifier = {});
struct Statistics {
  unsigned hits = 0, damage = 0, stuns = 0, knockbacks = 0, deaths = 0,
           cues = 0;
};
Statistics statistics(const cs::Continuation &);

enum class SimulationCueKind : unsigned {
  cast = 0,
  effectCue = 1,
  cureFeedback = 2,
  visibleDamage = 3,
  projectileFollow = 4,
  visibilityNotice = 5,
  artifactAudio = 6,
  // Direct creature action/melee/taunt SFX from 0x0050e7a0, 0x005170e0, 0x0050f090, 0x00570a90.
  // auxArg == 0: spellOrCueId is a direct Sounds.ini sound ID (419, 279, 1, 125, 252, 198, 54, 192, 515).
  // auxArg == 1: spellOrCueId is a creature species ID for 0x00570a90 taunt lookup.
  // auxArg == 2: spellOrCueId is a creature species ID for 0x0050e90a / 0x005170e0 strike vocalization.
  // auxArg == 3: spellOrCueId is a creature species ID for 0x0050f71c pain/flinch vocalization.
  // auxArg == 4: spellOrCueId is a creature species ID for 0x0050f090 action 1 -> 0x005705e0 idle sound.
  // auxArg == 5: spellOrCueId is a creature species ID for 0x0050f090 action 19 -> 0x00570bd0 remove/death sound.
  actionAudio = 7
};
struct SimulationAudioCue {
  std::uint64_t seq = 0;
  std::uint32_t tick = 0;
  SimulationCueKind kind = SimulationCueKind::cast;
  unsigned spellOrCueId = 0;
  unsigned actorSlot = 0;
  unsigned auxArg = 0;
  cs::model::Cell position{};
};
struct EffectImpactEvent {
  std::uint64_t seq = 0;
  std::uint32_t tick = 0;
  unsigned spell = 0;
  unsigned effectSlot = 0;
  unsigned effectGeneration = 0;
  cs::model::Cell fine{};
  cs::model::Cell cell{};
  bool largeExplosion = false;
};
void recordEffectImpact(const cs::Continuation &, EffectImpactEvent);
std::vector<EffectImpactEvent> effectImpacts(const cs::Continuation &);
void recordSimulationCue(const cs::Continuation &, SimulationAudioCue);
std::vector<SimulationAudioCue> simulationCues(const cs::Continuation &);
std::vector<SimulationAudioCue> drainSimulationCues(const cs::Continuation &);
std::uint32_t actorColorMask(const cs::Continuation &, unsigned slot);
void pushActorColorBit(const cs::Continuation &, unsigned slot, unsigned key);
} // namespace mnm::encounter
