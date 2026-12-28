#pragma once
#include "../../reconstruction/animation/controller.hpp"
#include "../../reconstruction/casting/admission.hpp"
#include "../../reconstruction/casting/cure_effect.hpp"
#include "../../reconstruction/casting/projectile.hpp"
#include "../../reconstruction/creature-ai/owner_planner.hpp"
#include "../../reconstruction/creature-ai/owner_brain_driver.hpp"
#include "../../reconstruction/creature-ai/wizard_projectile_task.hpp"
#include "../../reconstruction/rendering/effect_creature_collision.hpp"
#include <array>
#include <map>
#include <optional>
#include <unordered_map>
#include <vector>
namespace mnm::command_session {
enum NativeMixedEvaluator : unsigned {
  MixedFallback, MixedHostile, MixedCure, MixedSphere, MixedSummon,
  MixedEvaluatorCount
};
enum class NativeSpellCategory : unsigned {
  none = 0,
  summon = 1,
  allyBuff = 2,
  enemyDebuff = 3,
  sacrifice = 4,
  projectile = 5,
  lightning = 6,
  bombardment = 7,
  areaHazard = 8,
  totem = 9,
  terrain = 10,
  relocate = 11,
  specialSummon = 12
};
inline bool isOrdinaryCombatType(unsigned type) {
  return type >= 1u && type <= 23u;
}
inline bool isOrdinaryGroundCombatType(unsigned type) {
  switch (type) {
  case 1:  // Brownie
  case 2:  // Centaur
  case 3:  // Elf
  case 5:  // Hero
  case 7:  // Unicorn
  case 16: // Basilisk
  case 17: // Crocodile
  case 19: // Faun
  case 21: // Troll
    return true;
  default:
    return false;
  }
}
inline bool isSummonSpell(unsigned spell) {
  return isOrdinaryCombatType(spell);
}
inline bool isAnySummonSpell(unsigned spell) {
  return spell >= 1 && spell <= 23;
}
inline NativeSpellCategory classifyWizardSpell(unsigned spell) {
  if (spell >= 1 && spell <= 23)
    return NativeSpellCategory::summon;
  switch (spell) {
  case 41: // Cure
  case 42: // Blood Lust
  case 74: // Iron Skin
  case 78: // Scythian Bow
  case 82: // Haste
  case 83: // Excalibur
  case 84: // Ornithopter
  case 85: // Invisibility
    return NativeSpellCategory::allyBuff;
  case 44: // Earthbind
  case 46: // Gorgon Stare
  case 50: // Lure
  case 54: // Subversion
  case 80: // Levitate
  case 97: // Hypnotic Gaze
  case 101: // PE32 Spell 101 (EffectType 34 / Hypnotic Gaze family, 0x0057c13a)
    return NativeSpellCategory::enemyDebuff;
  case 60: // Unsummon
  case 79: // Lucifers Farewell
  case 90: // Creature Explode
    return NativeSpellCategory::sacrifice;
  case 62: // Super Fireball (lobbed)
  case 71: // Fireball
  case 73: // Magic Sphere
  case 89: // Super Fireball (straight)
  case 93: // Arrow
  case 94: // Stone
  case 95: // Spear
  case 96: // Quill
  case 98: // Magic Arrow
  case 99: // Fire Attack
  case 102: // PE32 Spell 102 (EffectType 5 INDIRECTTHROW, 0x0057bf08)
    return NativeSpellCategory::projectile;
  case 72:  // Lightning
  case 87:  // Chain Lightning
  case 100: // Bolt Lightning
    return NativeSpellCategory::lightning;
  case 34: // Meteor Shower
  case 88: // Storm Lightning
    return NativeSpellCategory::bombardment;
  case 33: // Gooey Blob
  case 35: // Tangle Vine
  case 58: // Fire
  case 65: // Pestilence
  case 68: // Sloth
  case 75: // Tornado
  case 76: // Terror
  case 77: // Magic Mist
  case 81: // Judgement
    return NativeSpellCategory::areaHazard;
  case 69: // Totem of Life
  case 70: // Guardian
  case 91: // Totem of Fear
  case 92: // Lorelei
    return NativeSpellCategory::totem;
  case 38: // Bury
  case 43: // Disenchant
    return NativeSpellCategory::terrain;
  case 55: // Teleport
    return NativeSpellCategory::relocate;
  case 52: // Raise Dead
  case 86: // Illusion
    return NativeSpellCategory::specialSummon;
  default:
    return NativeSpellCategory::none;
  }
}
inline bool isCatalogSpell(unsigned spell) {
  return classifyWizardSpell(spell) != NativeSpellCategory::none;
}
inline bool isWizardSpell(unsigned spell) {
  return isCatalogSpell(spell);
}
inline bool spellTargetsActor(unsigned spell) {
  const auto cat = classifyWizardSpell(spell);
  return cat == NativeSpellCategory::allyBuff ||
         cat == NativeSpellCategory::enemyDebuff ||
         cat == NativeSpellCategory::sacrifice ||
         cat == NativeSpellCategory::projectile ||
         cat == NativeSpellCategory::lightning ||
         spell == 86;
}
inline bool spellTargetsGround(unsigned spell) {
  const auto cat = classifyWizardSpell(spell);
  return cat == NativeSpellCategory::bombardment ||
         cat == NativeSpellCategory::areaHazard ||
         cat == NativeSpellCategory::totem ||
         cat == NativeSpellCategory::terrain ||
         cat == NativeSpellCategory::relocate ||
         spell == 52;
}
struct NativeMixedTaskDriver {
  reconstruction::combat::OwnerBrainDriver driver;
  std::vector<unsigned> pendingRoots;
};
struct NativeWizardSpell {
  int magnitude = 0, duration = 0, range = 0, speed = 0;
};
// Extended per-spell metadata from CFG/Encrypted/spells.cfg (CMD1 v32+).
struct NativeSpellMetadata {
  int damage = 0, strength = 0, data1 = 0;
  unsigned radius = 3; // 3=SMALL, 5=MEDIUM, 7=LARGE (chaos.cfg EffectRadius)
  unsigned allowedTargets = 0;
  unsigned alignment = 1; // 0=LAW, 1=NEUTRAL, 2=CHAOS
  unsigned balanceAmount = 0;
  bool checkMR = false, checkIT = false, checkBR = false;
  unsigned castWindup = 0; // Interruptible cast windup ticks (0 = immediate)
};
// Magic ingredient recipe from CFG/Encrypted/mitems.cfg (items 0..20).
struct NativeIngredientRecipe {
  std::array<unsigned, 3> spell{}; // [0]=Law, [1]=Neutral, [2]=Chaos
  unsigned weight = 0;
};
// Per-wizard talisman & ingredient spellbook (original Magic & Mayhem Spellbox).
struct NativeWizardSpellbook {
  bool enabled = false;
  std::array<unsigned, 3> talismanCounts{}; // Law(0), Neutral(1), Chaos(2)
  std::array<unsigned, 21> ingredients{};   // Quantities for items 0..20
  // Slotted ingredient per talisman slot (0..20 = ingredient ID, -1 = empty).
  // Index = alignment * 21 + slotIndex (63 slots total).
  std::array<int, 63> assignments{};
  std::array<bool, 104> innateSpells{};
  int alignmentBalance = 0; // [-1000, 1000]: >0 Law, 0 Neutral, <0 Chaos
  unsigned controlLimit = 8;
  unsigned magicResistance = 25;
  unsigned intelligence = 25;
  int aggressiveAttack = 100, cautiousAttack = 0, occupyPowerPoint = 120,
      collectMana = 120, evadeDetection = 0, scout = 90, retreat = 100,
      collectFood = 90, protectWizard = 90;
  NativeWizardSpellbook() { assignments.fill(-1); }
};
// Interruptible cast windup state on a wizard controller (save-during-cast).
struct NativePendingCast {
  unsigned spell = 0;
  unsigned target = UINT32_MAX;
  reconstruction::combat::Cell aim;
  unsigned startedTick = 0;
  unsigned remainingTicks = 0;
  unsigned totalTicks = 0;
  unsigned casterHealthAtStart = 0;
  unsigned reservedManaFixed = 0;
  bool targetIsActor = false;
};
// Original mana & power-point economy parameters from chaos.cfg [MANA_SYSTEM].
struct NativeManaEconomy {
  bool originalRules = false;
  unsigned manaGenerationPercent = 20;
  unsigned manaRecoveryDelay = 30;
  unsigned manaRecovery = 1;
  unsigned healthReductionPercent = 0;
  unsigned alignDrift = 128;
  unsigned creatureDeathsRefunded = 0;
  unsigned manaRefundedFixed = 0;
  unsigned powerPointTicks = 0;
};
// Collectible map item / artifact / mana shard / ingredient (Kind 9 strategic AI).
enum class NativeMapItemKind : unsigned {
  manaShard = 0,
  ingredient = 1,
  talisman = 2,
  food = 3
};
struct NativeMapItem {
  reconstruction::combat::Cell position;
  bool active = true;
  NativeMapItemKind kind = NativeMapItemKind::manaShard;
  unsigned itemId = 0;    // ingredient 0..20 or talisman alignment 0..2
  unsigned magnitude = 25; // mana or health amount
};
// Per-source strategic task assignment (Kinds 7, 8, 9, 11, 12, 13, 14).
struct NativeStrategicOrder {
  unsigned source = 0; // ownerSources root node or actor slot
  unsigned owner = 0;
  unsigned kind = 0; // 7=cautiousAttack, 8=powerPoint, 9=item, 11=scout, 12=retreat, 13=effect, 14=guard
  unsigned serial = 0;
  unsigned started = 0, expires = 0;
  unsigned targetIndex = 0; // powerPoint idx, item idx, effect idx, or actor slot
  reconstruction::combat::Cell destination;
  std::vector<unsigned> members;
  bool complete = false;
  // Transient runtime Brain.dat score for replaceOwnerTask lifecycle checks
  // (not serialized in CMD1 v32 wire format).
  float score = 0.0f;
};
struct NativeStrategicState {
  bool enabled = false;
  std::vector<reconstruction::combat::Cell> powerPoints;
  std::vector<NativeMapItem> items;
  std::vector<NativeStrategicOrder> orders;
  unsigned kind8Installs = 0, kind9Installs = 0, kind11Installs = 0,
           kind12Installs = 0, kind13Installs = 0, kind14Installs = 0;
  unsigned itemsCollected = 0, powerPointsCaptured = 0;
  // Transient telemetry & startup region-binding metadata (not persisted in CMD1 wire format).
  unsigned kind7Installs = 0;
  unsigned kind10Installs = 0;
  std::vector<int> powerPointRegions;
};
enum class NativeExtendedEffectKind : unsigned {
  none = 0,
  targetedBuff = 1,
  targetedDebuff = 2,
  lightning = 3,
  areaProjectile = 4,
  bombardment = 5,
  persistentZone = 6,
  totem = 7,
  terrainEdit = 8,
  summonThrow = 9,
  castDelivery = 10
};
// PE32 initial cast-orb EffectType from Chaos.exe 0x0057b710 + CFG/Encrypted/spells.cfg LOFType:
//   6  = THROWCAST (parabolic arc orb over obstacles/creatures)
//   7  = STRAIGHTCAST (straight-line orb; instant on self-cast)
//   30 = AGENT3 (LOF_PARTICLE homing particle trail; instant on self-cast)
//   0  = instant / direct missile / sky / special handler (no separate cast-orb phase)
inline unsigned pe32SpellCastDeliveryType(unsigned spell, unsigned source, unsigned target) {
  const bool selfCast = (target == source);
  switch (spell) {
  // Case 0 / Case 5 LOF_THROWCAST ground/area/totem/hazard/cleansing spells (always THROWCAST 6)
  case 33: // Gooey Blob (ANI_27)
  case 35: // Tangle Vine
  case 38: // Bury
  case 43: // Disenchant
  case 52: // Raise Dead (ground-targeted THROWCAST, never self-cast)
  case 58: // Fire
  case 62: // Super Fireball (LOF_THROWCAST)
  case 65: // Pestilence
  case 68: // Sloth (ANI_87)
  case 69: // Totem of Life
  case 70: // Guardian
  case 75: // Tornado
  case 76: // Terror
  case 77: // Magic Mist
  case 81: // Judgement
  case 91: // Totem of Fear
  case 92: // Lorelei
  case 102: // PE32 Spell 102 (INDIRECTTHROW / EffectType 5, 0x0057bf08)
    return 6u;
  // Case 2 LOF_THROWCAST targeted spells (self-cast -> instant Effect 11)
  case 50: // Lure
    return selfCast ? 0u : 6u;
  // Case 2 LOF_STRAIGHTCAST targeted spells (self-cast -> instant Effect 11)
  case 44: // Earthbind
  case 46: // Gorgon Stare
  case 54: // Subversion
  case 86: // Illusion
    return selfCast ? 0u : 7u;
  case 89: // Super Fireball (LOF_STRAIGHTCAST)
    return 7u;
  // Case 2 LOF_PARTICLE targeted spells (AGENT3 Effect 30):
  // Exact Chaos.exe 0x0057c0da..0x0057c0fa checks only target != -1 (spawns Effect 30
  // even when target == source, unlike LOF_STRAIGHTCAST/LOF_THROWCAST).
  case 60: // Unsummon
  case 78: // Scythian Bow
  case 83: // Excalibur
  case 84: // Ornithopter
  case 85: // Invisibility
    return 30u;
  default:
    return 0u;
  }
}
struct NativeExtendedEffect {
  NativeExtendedEffectKind kind = NativeExtendedEffectKind::none;
  unsigned source = 0;
  unsigned target = UINT32_MAX;
  unsigned owner = 0;
  reconstruction::combat::Cell origin;
  reconstruction::combat::Cell aim;
  unsigned radius = 3;
  int damage = 0;
  int strength = 0;
  unsigned remainingTicks = 0;
  unsigned pulseInterval = 1;
  unsigned pulseCounter = 0;
  unsigned hopsRemaining = 0;
  unsigned appliedCount = 0;
  bool resolved = false;
  std::vector<unsigned> visitedActors;
  std::vector<reconstruction::combat::Cell> trailCells;
  // Overflow Fire-cluster tile metadata for indices >= 63 beyond placement.parameters[0..62].
  std::vector<unsigned> fireTileMeta;
  // Exact 32-bit per-tile Fire birth ticks (avoids 11-bit 0x7ff wraparound after tick 2047;
  // UINT32_MAX marks a cancelled tile awaiting compaction).
  std::vector<std::uint32_t> fireTileBirthTicks;
};
struct NativeWizardPlan {
  unsigned spell = 0, target = 0, serial = 0, started = 0, expires = 0;
  reconstruction::combat::Cell stand, aim;
  float score = -1;
  bool issued = false;
  int summonWait = 0;
};
struct NativeWizardController {
  unsigned actor = 0, maximumMana = 0, cursor = 0, nextThink = 0;
  bool producing = false;
  std::array<bool, 104> learned{};
  reconstruction::combat::OwnerTaskSelection selection;
  std::optional<NativeWizardPlan> candidate, best, active;
  bool executionComplete = false;
  // v32+: talisman/ingredient spellbook & interruptible cast windup.
  NativeWizardSpellbook spellbook;
  std::optional<NativePendingCast> pendingCast;
  // Native fix for retail pause-stacking spell burst: track spells cast on the current tick.
  std::optional<unsigned> lastCastTick;
  std::array<std::uint8_t, 104> castSpellsThisTick{};
  // Exact Chaos.exe 0x00592e42..0x00592e60 (1-2KB #07 G07): runtime countdowns
  // for .wzd ACTION_01..10 scripted wizard actions (reset on spawn, persisted in CMD1 v37).
  struct ScriptedActionRuntime {
    bool valid = false;
    bool completed = false;
    int remainingActions = 0; // -1 = Infinite
    int countdownTicks = 0;
  };
  std::array<ScriptedActionRuntime, 10> scriptedActionTimers{};
  // Exact Chaos.exe Creature+0x95a (CanCastOnAllies, default false): when false,
  // friendly buff/heal AI tasks (41, 42, 74, 78, 83, 84, 85) iterate strictly owned
  // creatures (0x0040f910) instead of all allied owners (0x0040f9e0).
  bool canCastOnAllies = false;
};
struct NativeWizardEffect {
  bool active = false;
  unsigned generation = 0, spell = 0, animationAsset = 0, animationSequence = 0;
  reconstruction::casting::CureEffect cure;
  reconstruction::casting::ProjectileEffect projectile;
  reconstruction::EffectPlacementRecord placement;
  reconstruction::EffectCreatureTransitionState movement;
  reconstruction::AnimationControllerState animation;
  // v32+: full spell catalog effect continuation.
  std::optional<NativeExtendedEffect> extended;
};
struct NativeWizardState {
  // In the mixed bank this still counts wizard installations. The ordinary
  // planner's nextSerial provides the shared task identity sequence.
  unsigned tick = 0, nextSerial = 1, casts = 0, heals = 0, impacts = 0,
           summons = 0, retirements = 0, decisions = 0, manaUses = 0,
           regeneration = 0, refusedCasts = 0, bounces = 0, expirations = 0;
  unsigned planningAllocation = 4, regenerationRate = 1,
           regenerationPeriod = 20, effectCapacity = 16;
  std::vector<NativeWizardController> controllers;
  std::vector<NativeWizardSpell> spells;
  reconstruction::casting::CastAdmissionState admission;
  reconstruction::combat::RandomState random;
  std::vector<NativeWizardEffect> effects;
  std::vector<std::uint8_t> usedSummonSlots = std::vector<std::uint8_t>(8, 0);
  unsigned cureAsset = 0, cureSequence = 0, projectileAsset = 0,
           projectileSequence = 0, bloodLustAsset = 0, bloodLustSequence = 0;
  std::optional<NativeMixedTaskDriver> mixed;
  // Transient profile-only flag (not persisted in CMD1): when true on the
  // runtime's immutable initial continuation, worldSummonGenerations slots act
  // as a shared multi-species dynamic summon pool rather than fixed per-species
  // pre-allocated slots.
  bool dynamicSummonPool = false;
  // v32+: full spellbook, ingredient catalog, mana economy, strategic AI, and
  // extended spell lifecycle counters.
  std::vector<NativeSpellMetadata> spellMeta;
  std::vector<NativeIngredientRecipe> ingredientRecipes;
  NativeManaEconomy economy;
  NativeStrategicState strategic;
  unsigned interruptions = 0, subversions = 0, teleports = 0,
           terrainEdits = 0, dispels = 0;
  // v37: Exact Chaos.exe 0x004656c0 (Army::RecordDamage) friendly-fire accumulator
  // between distinct allied armies (mutual betrayal at >= 100 on unlocked alliances).
  std::array<std::array<unsigned, 8>, 8> friendlyDamage{};
  // v37: Per-continuation caches persisted in CMD1 v37 for cold-reload determinism:
  // detonation-tick 19x19x19 Super Fireball blast wave grids keyed by
  // (slotIdx<<32)|generation so delayed ET 0x2d rings evaluate against
  // detonation-tick attenuation even after earlier rings destroy terrain.
  std::unordered_map<std::uint64_t, std::vector<int>> cachedSuperFireballWaves;
  // Transient per-continuation cache (not persisted in CMD1): falling ET 14
  // Fire cluster tile gravity state ({fineZ, fallSpeed}) keyed by
  // (slotIdx<<40)|(gen<<24)|(x<<16)|(y<<8)|initZ when supporting terrain
  // collapses to air (Chaos.exe 0x004ec8b0 -> 0x00488bd0 -> 0x0049a16b).
  std::unordered_map<std::uint64_t, std::pair<int, unsigned>> fallingFireTiles;
  // v46: Exact accumulated Brain 1 planning units paid per owner across
  // partial/retained ticks (0x00415c40), persisted in CMD1 v46 for cold-reload
  // and multi-wizard lockstep determinism.
  std::array<int, 8> brain1UnitsPaid{};
  // Transient per-continuation flag (not persisted in CMD1): exact Chaos.exe
  // 0x0046a4b9 / 0x0046b598 one-shot [esi+0x100b0] bootstrap flag set on .sav
  // load so the first post-load tick runs Brain 1 with unlimited (0x7fffffff)
  // planning budget just like tick 1 of a fresh battle.
  bool pe32Brain1Bootstrap = false;
  // Transient per-continuation flag (not persisted in CMD1): true while inside
  // advanceExtendedWizardEffects after advanceSecondaryStatusesAndAlignment has
  // already decremented PRINTFX_8 illusion fade timers on the current tick.
  bool inEffectAdvanceLoop = false;
  // Transient per-continuation cache (not persisted in CMD1): exact Chaos.exe
  // 0x0048d679 -> 0x005340b0 Magic Mist per-(x,y) column [minZ, maxZ] extents
  // keyed by (slotIdx<<32)|generation -> (y<<16)|x -> {minZ, maxZ}.
  std::unordered_map<std::uint64_t, std::unordered_map<std::uint32_t, std::pair<int, int>>> magicMistColumns;
  // v39: Exact Chaos.exe 0x0050c0e4 / 0x005159c9 (+0x784/+0x788) Lure/Subversion
  // attribution owner per creature slot, persisted in CMD1 v39 for cold-reload &
  // multiplayer lockstep determinism.
  std::map<unsigned, int> subvertedOwners;
  // v40: Active timed artifact effects per slot ({objectId, remainingTicks}) and
  // Glasses of Vision base sight range per slot, persisted in CMD1 v40 so timed
  // artifacts survive cold reloads without aliasing spell buff timers.
  std::map<unsigned, std::vector<std::pair<unsigned, unsigned>>> activeArtifacts;
  std::map<unsigned, int> glassesSavedRange;
  // v42: Live PE32 EffectManager dynamic slot leases (Chaos.exe 0x0049cdb0: 1875
  // dynamic slots [125..1999]) for active BlastWave ET 44/45 clouds, persisted in
  // CMD1 v42 so cold reloads and multiplayer lockstep keep identical pool state.
  struct Pe32BlastPoolLease {
    unsigned startTick = 0u;
    unsigned admitted = 0u;
    unsigned lowSlotCredits = 0u;
    std::uint32_t occupiedMaskLow32 = 0u;
    std::array<unsigned, 32> expireHistogram{};
    std::vector<unsigned> freedFireOrds;
  };
  std::vector<Pe32BlastPoolLease> blastPoolLeases;
  // v42: Map cells where Tangle Vine spawned ET 49 (0x31) at cell.effectHead
  // (Chaos.exe 0x0049275d), shielding later appended ET 14 Fire from
  // MapCell::ApplyBlastDamage's effectHead == 0x0e destruction check.
  std::vector<reconstruction::combat::Cell> vineEntangleHeadCells;
  // v42: Spawn-time TileDef kind captured at ET 14 creation (Chaos.exe 0x004951fe /
  // 0x004952ef / 0x00497f44), keyed by (slotIdx<<40)|(generation<<24)|(x<<16)|(y<<8)|z.
  std::unordered_map<std::uint64_t, std::uint16_t> fireTileSpawnKinds;
  // Exact Chaos.exe 0x0049ce33 (EffectManager::Alloc pool-full scan): earliest tick
  // at which pool exhaustion forced anim.breakFlag = 1 on an active ET 14 Fire tile
  // (keyed identically to fireTileSpawnKinds; transient runtime state).
  std::unordered_map<std::uint64_t, unsigned> fireTileCullTicks;
  // Exact Chaos.exe 0x0049d020 (EffectManager::Alloc) slot reuse across concurrent
  // SPELL_58 Fire BlastWave clusters: sorted surviving ET 14 slotOrds occupied at
  // the moment this cluster spawned its BlastWave, keyed by (slotIdx<<32)|generation.
  std::unordered_map<std::uint64_t, std::vector<unsigned>> fireClusterOccupiedOrds;
  // v42: Place-of-Power ET 17 (0x11) glow allocation tick per site and freed low-slot credits.
  std::vector<unsigned> popEffectAllocTick;
  unsigned preClusterLowSlotCredits = 0u;
  // v42: Exact Chaos.exe 0x0051e850 (Creature::BeginTeleportFade / ColorEffect 9):
  // 9-tick fade-out countdown before 0x0051e890(9) executes performTeleport
  // (used by Drum of Convocation 13 and Shifting Sands 9).
  struct Pe32PendingTeleport {
    unsigned actor = 0u;
    unsigned remainingTicks = 0u;
    reconstruction::combat::Cell destination{};
    bool airborneDrop = false;
  };
  std::vector<Pe32PendingTeleport> pendingTeleports;
  // v42: Exact Chaos.exe 0x00468e48 -> 0x0048d417 -> 0x0049f5c0 (Holy Water 18
  // BlastWave mode=2 ET 0x2c->0x2d): delayed per-cell Bury/Banish wave nodes.
  struct Pe32HolyWaterNode {
    unsigned fireTick = 0u;
    reconstruction::combat::Cell cell{};
    int power = 0;
    unsigned source = UINT32_MAX;
  };
  std::vector<Pe32HolyWaterNode> holyWaterNodes;
  // Restored mid-wave PE32 Disenchant (SPELL_43) ET 44/45 arrival nodes from .sav
  // (processed in exact saved EffectManager slot order on each node's fireTick).
  struct Pe32DisenchantNode {
    unsigned fireTick = 0u;
    reconstruction::combat::Cell cell{};
    int power = 0;
    unsigned owner = 0u;
  };
  std::vector<Pe32DisenchantNode> disenchantNodes;
  // v43: Exact Chaos.exe Quick Battle / MP per-wizard Lives (0x6c377c),
  // 50-tick respawn timer (0x005078dd -> World+0x102f7[w] -> 0x004724c0),
  // kills/deaths/PE32 score (+/- wizardMaxHealth), handicap %, and
  // periodic ManaSpriteRegenRate tick accumulator.
  struct Pe32QuickBattleWizardRuntime {
    unsigned remainingLives = 1u;
    unsigned respawnTimerTicks = 0u;
    unsigned kills = 0u;
    unsigned deaths = 0u;
    std::int32_t score = 0;
    unsigned handicapPct = 0u;
  };
  std::vector<Pe32QuickBattleWizardRuntime> quickBattleRuntimes;
  unsigned manaSpriteRegenTicks = 0u;
  // Exact Chaos.exe 0x0046a87f..0x0046bb79 Quick Battle GameTime countdown
  // (15 ticks/sec from GameTime minutes * 60s) and timer-expiry latch.
  unsigned quickBattleRemainingTicks = 0u;
  bool quickBattleTimeExpired = false;
};
// Derive controller.learned from controller.spellbook + ingredientRecipes.
void recomputeWizardSpellbook(NativeWizardController &controller,
                              const std::vector<NativeIngredientRecipe> &recipes);
// Slot an ingredient (0..20) or empty (-1) into talisman (alignment 0..2, slotIndex).
bool assignWizardTalisman(NativeWizardController &controller,
                          const std::vector<NativeIngredientRecipe> &recipes,
                          unsigned alignment, unsigned slotIndex,
                          int ingredientId);
} // namespace mnm::command_session
