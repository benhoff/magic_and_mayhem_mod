#pragma once
#include "encounter_types.hpp"
#include "../../assets/encrypted_cfg_catalog.hpp"
#include "../../assets/wizard.hpp"
#include "../../game/simulation/ai_decision_profile.hpp"
#include "../../game/simulation/difficulty_artifacts.hpp"
#include "../../game/simulation/pe32_combat_formulas.hpp"
#include "../../game/simulation/pe32_creature_status_fsm.hpp"
#include "../../game/simulation/pe32_iso_drowning_speech.hpp"
#include "../../game/simulation/pe32_mana_wizard_rules.hpp"
#include "../../game/simulation/pe32_progression_rules.hpp"
#include "../../reconstruction/creature-ai/contribution_account.hpp"
#include "../../reconstruction/creature-ai/regional_graph.hpp"
#include "../../reconstruction/rendering/terrain_region.hpp"
#include "../command-session/native_providers.hpp"
#include "../command-session/native_regional_graph.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace mnm::encounter {
struct Pe32DualOwnerBrain;
namespace cs = command_session;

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
  bool multiplayer = false; // Exact Chaos.exe [0x68991c] multiplayer / Quick Battle flag
  unsigned maxManaSprites = 0u;      // Exact Chaos.exe [0x6a2890] MaxManaSprites
  unsigned manaSpriteRegenRate = 0u; // Exact Chaos.exe [0x6a2894] ManaSpriteRegenRate (ticks)
  unsigned quickBattleLives = 1u;    // Exact Chaos.exe [0x6c377c] Quick Battle Lives (1..20)
  unsigned quickBattleGameTime = 0u; // Exact Chaos.exe [0x6c3778] Quick Battle GameTime (minutes)
  std::array<unsigned, 8> quickBattleHandicaps{}; // Exact Chaos.exe [0x6c3750] Handicap % (0..50)
  unsigned waterLevel = 0;
  unsigned windDirection = 0; // Exact Chaos.exe 0x006a291c (0=N, 1=NE, ..., 7=NW)
  std::optional<reconstruction::FixedRegionPlan> regionPlan;
  std::string terrainSpriteDir; // Relative asset dir for stitched regions (e.g. "Realms/Greek/Village")
  // Animated terrain tiles (flags10 & 8 in raw .map): pairs of (flat cellIndex, terrain.ani sequenceId).
  // Initial TTD frame is resolved into initial.native.cells so navigation/surface culling use
  // real TTD geometry while EncounterScene advances frames each tick from terrain.ani.
  std::vector<std::pair<std::size_t, std::uint16_t>> linkedTerrainAnimations;
  std::array<std::string, 2> wizardNames{};
  std::array<std::string, 2> wizardAnimFiles{};
  std::vector<std::string> allWizardNames;
  std::vector<std::string> allWizardAnimFiles;
  // Lowercase wizard ANI basename (without ".ani") -> groundMovementSamples(ani)
  // and animation asset index in native.animation, used to populate
  // NativeProviderState::actorMotionOverrides for rival wizards (PE32 species 24/25/26).
  struct WizardAnimMotionEntry {
    std::array<std::uint32_t, 48> type_d8{};
    unsigned animationAsset = UINT32_MAX;
    std::string animBase; // Case-preserved Creatures/<animBase>.{ani,spr} stem
  };
  std::map<std::string, WizardAnimMotionEntry> wizardAnimMotionSamples;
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
  // RBF-16 (Chaos.exe 0x00509b32): retail `cmp 0x54; jae` off-by-one leaves
  // Champion of Chaos Effigy (84) occupied at 0 charges instead of clearing.
  // Native fixes the leak by default; oracle parity opts in via this flag.
  bool strictPe32Effigy84SlotLeak = false;
  // RBF-17 (Chaos.exe 0x0051f773..0x0051f794 -> 0x0052ae60): retail Creature::Die
  // calls PromoteNextKingOnKingDeath BEFORE zeroing this->health = 0, so the dying
  // King beats heirs with <= XP and leaves the species King-less until later XP gain.
  // Native fixes succession by default; oracle parity opts in via this flag.
  bool strictPe32KingDeathSuccession = false;
  // RBF-20 (Chaos.exe 0x00467fe0 -> 0x0049612c, Sprites/Effects6.ani): retail
  // Data1 floating-pickup sequences for Weighting=0 items 47 (Dragon Statue),
  // 58 (Champion of Chaos Statue), and Effigies 81/83/84 are 1-2 record stubs
  // missing opcode-5 event-2, so creature-courier Effect 39 drops them without
  // firing 0x00496165 (sound 1022 / Effect 55 / wizard delivery). Native fixes
  // courier delivery by default; oracle parity opts in via this flag.
  bool strictPe32EmptyCourierPickupAni = false;
  // Opt-in exact Chaos.exe dual OwnerBrain (Brain 0 + Brain 1) lockstep engine.
  // Default null preserves existing native scheduling and CMD1 codec contracts.
  std::shared_ptr<Pe32DualOwnerBrain> pe32DualOwnerBrain;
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
void enablePe32DualOwnerBrain(Profile &, bool traceEnabled = false);
void placeOwnerPlannerEncounter(Profile &);
void enableOwnerPlanner(Profile &, const std::filesystem::path &brain, unsigned seed);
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

game::Bytes battleInputs(const std::filesystem::path &install, BattleMode);
game::State newBattle(const std::filesystem::path &install, BattleMode = BattleMode::standard,
                      std::uint32_t seed = 17);
void enableMixedRetreatPlanner(Profile &, const std::filesystem::path &brain);
void enableMixedGuardPlanner(Profile &, const std::filesystem::path &brain);
void enableMixedInteractionPlanner(Profile &);
void enableMixedGeneralPlanner(Profile &, const std::filesystem::path &brain);
void enableMixedGroupPlanner(Profile &);
} // namespace mnm::encounter
