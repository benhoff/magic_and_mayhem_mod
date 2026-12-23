#pragma once
#include "../../assets/encrypted_cfg_catalog.hpp"
#include "campaign_progression.hpp"
#include "pe32_progression_rules.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace mnm::game {

// ---------------------------------------------------------------------------
// 1. Native CampaignDifficulty scaling modifiers (explicit native policy)
// ---------------------------------------------------------------------------
enum class CampaignDifficulty : std::uint32_t {
    initiate = 0,
    apprentice = 1,
    adept = 2,
    wizard = 3,
};

struct DifficultyModifiers {
    CampaignDifficulty level = CampaignDifficulty::apprentice;
    const char* name = "Apprentice";
    std::int32_t enemyManaRegenPct = 100;
    std::int32_t enemyDamagePct = 100;
    std::int32_t enemyAiCadencePct = 100;
    std::int32_t enemyStartingManaPct = 100;
    std::int32_t playerXpMultiplierPct = 100;
    std::int32_t aiAggressionOffset = 0;
};

CampaignDifficulty clampCampaignDifficulty(std::uint32_t raw);
const char* campaignDifficultyName(CampaignDifficulty difficulty);
DifficultyModifiers difficultyModifiers(CampaignDifficulty difficulty);
DifficultyModifiers difficultyModifiers(std::uint32_t rawDifficulty);

// Deterministic integer percentage scaling (rounded to nearest, clamped >= 0).
std::int32_t scaleByPercent(std::int32_t baseValue, std::int32_t percent);
std::uint64_t scaleExperienceReward(std::uint64_t baseXp, CampaignDifficulty difficulty);

// Exact recovered Chaos.exe (40209ca7) difficulty helpers (0x005929ae, 0x00423a21, 0x00474571):
//   - Wizard stats scale by trunc(table[d] * DifficultyModifier / 100) (+100 enemy, -50 ally, 0 player)
//   - AIRandomness = {60, 15, 0, 0}
//   - Spendable player XP is NOT scaled by difficulty (only Campaign Rating uses difficulty + 1).
Pe32WizardStats applyPe32WizardDifficulty(
    const Pe32WizardStats& base,
    CampaignDifficulty difficulty,
    std::int32_t wizardDifficultyModifier,
    std::int32_t gameMode = 0,
    const Pe32DifficultyTable& table = canonicalPe32DifficultyTable());

std::int32_t pe32DifficultyAiRandomnessPct(
    CampaignDifficulty difficulty,
    const Pe32DifficultyTable& table = canonicalPe32DifficultyTable());

std::uint64_t pe32SpendableExperienceReward(std::uint64_t baseXp);

// ---------------------------------------------------------------------------
// 2. Artifact / Equipment Catalog & Combat/Campaign Rules (from objects.cfg)
//    Exact static PE32 rules recovered from Chaos.exe (40209ca7):
//    - objects.cfg loader clamps & atoi truncation (0x005446a0)
//    - All 4 dispatch tables: Wizard Pickup (0x00468582), Creature Pickup (0x00468778),
//      UseItem (0x00468b35), Direct Trigger (0x00469329)
//    - Combat/magic consumers: ApplyDamage (0x00514884/0x005148c7), Melee 4x (0x0050c67e),
//      IsMagicImmune (0x004937b0), IsFireImmune (0x004938c0)
//    See research/runtime/pe32-artifact-object-dispatch.md.
// ---------------------------------------------------------------------------
enum class ArtifactCategory {
    foodAndDrink,
    manaPickup,
    combatBuff,
    utilityBuff,
    areaEffect,
    summoningStatue,
    chest,
    scroll,
    effigy,
    questRelic,
    other,
};

const char* artifactCategoryName(ArtifactCategory category);

enum class Pe32ObjectDispatchKind {
    noOp,
    food,                // 0..4, 6 (world pickup heals Data1 * 4 HP)
    gauntletOfMight,     // 7 (+0x81d: 4x melee, /4 incoming damage, 1000 ticks)
    cloakOfInvisibility, // 8 (+0x8c: invisibility, 1000 ticks)
    shiftingSands,       // 9 (random teleport within Data1=20 tiles)
    thorsHammer,         // 10 (nearest hostile in Data2=20 tiles + LOS, effect 0x39 param Data3=10)
    campaniformBell,     // 11 (stun all living creatures in Data1=20 tiles for Data2=200 ticks)
    dragonsTeeth,        // 12 (summon Skeleton species 11 via effect 0x29)
    drumOfConvocation,   // 13 (recall all living friendly non-wizard creatures)
    errorBuzzer,         // 14 (Skull of Baaal), 20 (Golden Wishbone): plays sound 0x3f3, no charge spent
    glassesOfVision,     // 15 (+0x819 = Data1 = 20 ticks)
    keyUnlock,           // 16 (Hand of Glory), 51 (Door Key), 52 (Chest Key)
    hexPendant,          // 17 (+0x821: full spell immunity, 1000 ticks)
    holyWater,           // 18 (spawns effect 0x0b param 0x26 at caster tile)
    manaSprite,          // 19 (wizard-only +Data1 mana / Data1<<8 fp8)
    amuletOfProtection,  // 21 (+0x8c5: 100% damage invulnerability, 1000 ticks)
    talismanOfSpite,     // 22 (casts SPELL_71 Fireball at up to 8 hostiles within Data1=8 tiles + LOS)
    salamanderSkin,      // 24 (+0x8c9: fire immunity, 1000 ticks)
    sevenLeagueBoots,    // 26 (+0x778: haste, 1000 ticks)
    syrinxPipes,         // 27 (permanent charm in Data1=5 tiles, floor((Data2*100)/(Data2+stat_84)))
    summoningStatue,     // 28..49 (species 1..22), 58 (species 23 Champion of Chaos)
    chest,               // 50 (OpenChest; locked chests consume 52 or 16)
    scroll,              // 53..56 (opens scroll text Data1 - 1)
    tangleSeed,          // 60 (places Tangle Vine trap 1 tile behind caster, duration Data1=100)
    creatureEffigy,      // 62..84 (deals clamped Data1 damage to all living creatures of species id-61)
    campaignRelic,       // 97..122 (wizard pickup effect 0x58; 120 Grail, 121 Fleece, 122 Tablet)
};

// Exact Chaos.exe (0x005447a1..0x00544cbc) objects.cfg atoi truncation & field clamps.
std::int32_t clampPe32ObjectCount(std::int32_t raw); // [0, 500] (0x1f4)
std::int32_t clampPe32ObjectData1(double raw);      // [0, 1000]
std::int32_t clampPe32ObjectData2(double raw);      // [0, 1000]
std::int32_t clampPe32ObjectData3(double raw);      // [0, 100]
std::uint32_t clampPe32ObjectData4(double raw);     // [1, 6] (initial charges)
std::int32_t clampPe32ObjectOccurrence(std::int32_t raw); // [1, 100]
std::int32_t clampPe32ObjectAnimNum(std::int32_t raw);    // [1, 999]
std::int32_t clampPe32ObjectWeighting(std::int32_t raw);  // [0, 999]

// Exact Chaos.exe artifact/object dispatch pure helpers (research/runtime/pe32-artifact-object-dispatch.md).
std::int32_t pe32FoodPickupHealHp(std::uint32_t objectId, std::int32_t clampedData1);
std::optional<std::uint32_t> pe32SummonStatueSpeciesId(std::uint32_t objectId);
std::optional<std::uint32_t> pe32EffigyTargetSpeciesId(std::uint32_t objectId);
std::int32_t pe32SyrinxPipesCharmChancePct(std::int32_t data2Strength, std::int32_t actorStat0x84);
std::int32_t pe32ApplyArtifactOutgoingMelee(std::int32_t baseDamage, bool gauntletActive);
std::int32_t pe32ApplyArtifactIncomingDamage(std::int32_t rawDamage,
                                             bool amuletActive,
                                             bool gauntletActive);
bool pe32UnlocksLockedChest(std::uint32_t objectId);
bool pe32DirectTriggerSupported(std::uint32_t objectId);

struct ArtifactRuleSpec {
    std::uint32_t objectId = 0; // 0..122 matching CFG/Encrypted/objects.cfg
    std::string name;
    ArtifactCategory category = ArtifactCategory::other;
    Pe32ObjectDispatchKind dispatchKind = Pe32ObjectDispatchKind::noOp;
    bool usableByWizard = false;
    bool usableByCreature = false;
    bool carriedAcrossCampaign = false; // >= 21 persistent artifacts & quest relics
    bool isWizardRelicPickup = false;   // 97..122 Switch 1 relic handler 0x0046869b
    bool supportsDirectTrigger = false; // Switch 4 {8, 9, 11, 12, 26, 27, 60}
    bool unlocksLockedChest = false;    // 16 (Hand of Glory) or 52 (Chest Key)

    // Clamped objects.cfg fields (0x005446a0 loader invariants).
    std::int32_t data1 = 0;
    std::int32_t data2 = 0;
    std::int32_t data3 = 0;
    std::uint32_t initialCharges = 1; // Clamped Data4 in [1, 6]
    std::int32_t occurrence = 1;      // Clamped Occurance in [1, 100]

    // Instant & timed gameplay modifiers derived from exact Chaos.exe dispatch handlers.
    std::int32_t healthRestore = 0;          // Food: Data1 * 4 HP (0x004686d2 / 0x0046877f)
    std::int32_t manaRestore = 0;            // Mana Sprite: Data1 (30 -> 30 << 8 fp8)
    std::uint32_t durationTicks = 0;         // Clamped self-buff timer (<= 1000 ticks)
    std::int32_t meleeBonusPct = 0;          // Gauntlet: +300% (4x outgoing melee)
    std::int32_t incomingDamageDivisor = 1;  // Gauntlet: 4 (/4 incoming damage)
    std::int32_t speedBonusPct = 0;          // Seven League Boots: +50% (Haste +0x778)
    std::int32_t magicResistBonus = 0;
    std::int32_t viewRangeBonus = 0;         // Glasses of Vision: Data1 (20)
    std::int32_t directDamage = 0;           // Effigy atoi(Data1), Hammer/Holy Water fallback
    std::int32_t effectRadius = 0;           // Tiles (Shifting Sands, Hammer, Bell, Spite, Pipes)
    std::int32_t effectParam = 0;            // Thor's Hammer Data3 (10)
    std::int32_t reflectedDamage = 0;        // Zero for Talisman of Spite (casts Fireball)
    std::uint32_t stunDurationTicks = 0;     // Campaniform Bell Data2 (200 ticks)
    std::int32_t charmStrength = 0;          // Syrinx Pipes Data2 (80)
    std::uint32_t trapDurationTicks = 0;     // Tangle Seed Data1 (100 ticks)
    std::optional<std::uint32_t> summonSpeciesId; // Dragon's Teeth (11), Statues (1..23)
    std::optional<std::uint32_t> effigySpeciesId; // Effigies 62..84 (1..23)
    std::optional<std::uint32_t> castSpellId;     // Talisman of Spite (71 = Fireball)
    std::uint32_t maxProjectileTargets = 0;       // Talisman of Spite (8 targets)
    bool grantsInvisibility = false;         // Cloak of Invisibility (+0x8c)
    bool grantsFireImmunity = false;         // Salamander Skin (+0x8c9)
    bool grantsMagicImmunity = false;        // Hex Pendant (+0x821)
    bool grantsDamageImmunity = false;       // Amulet of Protection (+0x8c5)
    bool grantsGiantGrowth = false;          // Gauntlet of Might (+0x81d)
    bool damagesUndeadOnly = false;          // Holy Water (18)
    std::int32_t animNum = 1;                // Clamped [1, 999]
    std::int32_t weighting = 0;              // Clamped [0, 999]
};

struct ArtifactCatalog {
    std::vector<ArtifactRuleSpec> artifacts; // Sorted by objectId

    const ArtifactRuleSpec* find(std::uint32_t objectId) const;
    std::vector<const ArtifactRuleSpec*> byCategory(ArtifactCategory category) const;
};

// Builds an ArtifactCatalog directly from decoded CFG/Encrypted/objects.cfg.
ArtifactCatalog buildArtifactCatalog(const assets::ObjectCatalog& objects);

// Canonical built-in 123-object catalog matching installed CFG/Encrypted/objects.cfg
// so headless game/ tests require no installed media.
ArtifactCatalog canonicalInstalledArtifactCatalog();

struct ActiveArtifactEffect {
    std::uint32_t objectId = 0;
    std::uint32_t remainingTicks = 0;
};

struct EffectiveUnitModifiers {
    std::int32_t meleeDamagePct = 100;
    std::int32_t incomingDamageDivisor = 1; // 4 when Gauntlet of Might (+0x81d) is active
    std::int32_t speedPct = 100;
    std::int32_t bonusMagicResist = 0;
    std::int32_t bonusViewRange = 0;
    std::int32_t reflectedDamage = 0;
    bool invisible = false;
    bool fireImmune = false;
    bool magicImmune = false;  // Hex Pendant (+0x821)
    bool damageImmune = false; // Amulet of Protection (+0x8c5)
};

struct ArtifactActivationResult {
    bool applied = false;
    bool playedErrorBuzzer = false; // Skull of Baaal (14), Golden Wishbone (20)
    bool recalledFriendlies = false; // Drum of Convocation (13)
    std::int32_t healthDelta = 0;
    std::int32_t manaDelta = 0;
    std::int32_t areaDamage = 0;
    std::int32_t areaRadius = 0;
    bool damagesUndeadOnly = false;
    std::uint32_t stunDurationTicks = 0;
    std::int32_t charmStrength = 0;
    std::uint32_t trapDurationTicks = 0;
    std::optional<std::uint32_t> summonSpeciesId;
    std::optional<std::uint32_t> effigySpeciesId;
    std::optional<std::uint32_t> castSpellId;
    std::uint32_t maxProjectileTargets = 0;
    std::optional<ActiveArtifactEffect> timedEffect;
    bool unlockedGrimoire = false;
};

// Activates an artifact or pickup for a wizard or creature, updating active timed effects
// and optionally unlocking its Chapter 7 Grimoire entry in CampaignProgression.
ArtifactActivationResult activateArtifact(const ArtifactRuleSpec& spec,
                                          bool isWizard,
                                          std::vector<ActiveArtifactEffect>& activeEffects,
                                          CampaignProgression* progression = nullptr);

// Advances active timed artifact buffs by `ticks`, removing expired entries.
// Returns the number of effects that expired during this step.
std::size_t tickActiveArtifactEffects(std::vector<ActiveArtifactEffect>& activeEffects,
                                      std::uint32_t ticks = 1);

// Combines active artifact buffs with optional CampaignDifficulty enemy scaling.
EffectiveUnitModifiers evaluateUnitModifiers(
    const std::vector<ActiveArtifactEffect>& activeEffects,
    const ArtifactCatalog& catalog,
    CampaignDifficulty difficulty = CampaignDifficulty::apprentice,
    bool isEnemy = false);

struct CampaignArtifactSummary {
    std::vector<std::uint32_t> ownedArtifacts; // From MNMCAMP v6 otherInventory
    bool hasGrail = false;                     // Object 120
    bool hasGoldenFleece = false;              // Object 121
    bool hasEmeraldTablet = false;             // Object 122
    std::size_t grimoireChapter7Discovered = 0;
};

CampaignArtifactSummary summarizeCampaignArtifacts(const CampaignProgression& progression,
                                                   const ArtifactCatalog& catalog);

// Exact Chaos.exe 0x004eff00 Map::DeployQuickBattleArtefacts constants & pure helpers.
inline constexpr std::uint32_t kPe32QuickBattleWeightedObjectLimit = 97u; // 0x61 (IDs 0..96)
inline constexpr std::array<std::pair<int, int>, 4> kPe32DoorWallCardinalOffsets{{
    {0, -1},
    {-1, 0},
    {0, 1},
    {1, 0},
}};

struct Pe32QuickBattlePlacedObject {
    std::size_t candidateIndex = 0;
    std::uint32_t objectId = 0;
    bool manaSpriteBackfill = false;
};

struct Pe32QuickBattleDeployResult {
    std::int32_t totalWeight = 0;
    std::uint32_t manaSpritesPlaced = 0;
    std::vector<Pe32QuickBattlePlacedObject> placements;
};

// Exact Chaos.exe 0x004eff00..0x004f02e9 Quick-Battle/Multiplayer weighted random object
// deployment over kind==6 candidate markers, plus 0x004f02b0 Mana Sprite (0x13) backfill.
Pe32QuickBattleDeployResult pe32DeployQuickBattleArtefacts(
    const ArtifactCatalog& catalog,
    std::size_t candidateCount,
    std::uint32_t targetArtefacts,
    std::uint32_t maxManaSprites,
    const std::function<std::uint32_t()>& nextRngRaw);

// Exact Chaos.exe 0x004f0011..0x004f0103 cardinal wall-pair probe (0x5e4380) and
// upper-tile 0xc9..0xcc (+8) doors.ani sequence selector for objectId == 0x32 markers.
std::optional<std::uint32_t> pe32SelectQuickBattleDoorWallAnimSequence(
    const std::array<bool, 4>& wallPairsPresent,
    const std::array<std::uint16_t, 4>& upperTileIds);

// Exact Chaos.exe 0x005d994c..0x005d9a18 25-entry 5x5 spiral XY offset table used by
// ArtifactManager::FindDropCell (0x004694e0).
inline constexpr std::array<std::pair<int, int>, 25> kPe32ArtifactDropSpiralOffsets{{
    { 0,  0},
    { 0, -1}, { 1, -1}, { 1,  0}, { 1,  1}, { 0,  1}, {-1,  1}, {-1,  0}, {-1, -1},
    { 0, -2}, { 1, -2}, { 2, -2}, { 2, -1}, { 2,  0}, { 2,  1}, { 2,  2}, { 1,  2},
    { 0,  2}, {-1,  2}, {-2,  2}, {-2,  1}, {-2,  0}, {-2, -1}, {-2, -2}, {-1, -2},
}};

inline constexpr std::uint32_t kPe32PedestalObjectType = 0x32u;      // 50 (pedestal / chest)
inline constexpr std::uint32_t kPe32PlaceOfPowerObjectType = 0x3du;  // 61 (Place of Power)
inline constexpr std::uint32_t kPe32ScrollObjectTypeMin = 0x35u;     // 53 (Scroll #1)
inline constexpr std::uint32_t kPe32ScrollObjectTypeMax = 0x38u;     // 56 (Scroll #4)
inline constexpr std::uint16_t kPe32PedestalUpperTileMin = 0xd9u;    // 217
inline constexpr std::uint16_t kPe32PedestalUpperTileMax = 0xdcu;    // 220

struct Pe32ArtifactDropCellProbe {
    bool isVoid = true;                    // (cell.flags_b3 & 0x40) != 0
    bool hasObject = false;                // word ptr [cell + 0x6] != 0xffff
    std::uint32_t objectType = 0;          // worldObj + 0x2a (only when hasObject)
    std::uint16_t terrainId = 0;           // word ptr [cell]
    std::int32_t classification94 = 0;     // TerrainDef[terrainId] + 0x94
    std::uint8_t flagsB0 = 0;              // TerrainDef[terrainId] + 0xb0
    std::uint16_t belowTerrainId = 0;      // word ptr [below]
    std::int32_t belowClassification94 = 0; // TerrainDef[belowTerrainId] + 0x94
    std::uint8_t belowFlagsB0 = 0;         // TerrainDef[belowTerrainId] + 0xb0
};

// Exact Chaos.exe 0x004694e0..0x004696b5 ArtifactManager::FindDropCell:
// Searches kPe32ArtifactDropSpiralOffsets across 5 Z levels (z+2 down to z-2,
// 1 <= cz < mapLayers) with toroidal XY wrap for a non-void cell containing no
// WorldObject (or type 0x3d Place of Power) that is either:
//   - air (terrainId == 0) above a non-air full-height standable block
//     (belowClassification94 == 0x10 && (belowFlagsB0 & 0x08)), or
//   - a non-air partial-height standable block
//     (classification94 != 0x10 && (flagsB0 & 0x08)).
// On success updates (x, y, z) and returns true; on failure leaves (x, y, z) unchanged.
bool pe32FindArtifactDropCell(
    int& x,
    int& y,
    int& z,
    int mapWidth,
    int mapHeight,
    int mapLayers,
    const std::function<Pe32ArtifactDropCellProbe(int cx, int cy, int cz)>& probeCell,
    bool wrapToroidal = true);

struct Pe32PedestalNeighborProbe {
    std::uint8_t wallFlagsB0 = 0;      // TerrainDef[neighbor(x+dx,y+dy,z).kind] + 0xb0
    std::uint16_t upperTileId = 0;     // cell(x+dx,y+dy,z+1).kind
    bool upperAlreadyAnimated = false; // (cell(x+dx,y+dy,z+1).flags_b2 & 0x08) != 0
};

struct Pe32SpawnWorldObjectRequest {
    std::uint32_t itemType = 0;
    int x = 0;
    int y = 0;
    int z = 0;
    std::uint32_t data6a = 0; // WorldObject + 0x6a (Data1)
    std::uint32_t data6e = 0; // WorldObject + 0x6e (Data2)
    std::uint32_t data72 = 0; // WorldObject + 0x72 (Data3)
    std::uint32_t data76 = 0; // WorldObject + 0x76 (Data4 / charges)
    bool checkPedestalFlag = false;
};

struct Pe32SpawnWorldObjectDecision {
    bool triggeredPedestal = false;
    // Valid when triggeredPedestal == true:
    std::uint32_t pedestalDirection = 0;     // 0..3 into kPe32DoorWallCardinalOffsets
    int upperCellX = 0;
    int upperCellY = 0;
    int upperCellZ = 0;
    std::uint32_t doorsAniSequence = 0;      // dir + 4 + (upperTileId in 0xd9..0xdc ? 8 : 0)
    bool attachDoorsAnim = false;            // !upperAlreadyAnimated (0x004f2f54)
    std::uint32_t pedestalStoredItemType = 0; // Written to pedestal WorldObject + 0x6a
    // Valid when triggeredPedestal == false (allocate new WorldObject):
    std::uint32_t spawnData6a = 0;
    std::uint32_t spawnData6e = 0;
    std::uint32_t spawnData72 = 0;
    std::uint32_t spawnData76 = 0;           // Forced to 1 when itemType in 0x35..0x38
};

// Exact Chaos.exe 0x00469170..0x00469300 ArtifactManager::SpawnWorldObjectOrTriggerPedestal:
// When checkPedestalFlag != 0 and (x,y,z) holds WorldObject type 0x32 (pedestal),
// scans the 4 cardinal neighbors (0x005d992c..0x005d994c) for wallFlagsB0 & 0x10;
// on first match selects doors.ani sequence (dir + 4 + (upperTileId in 0xd9..0xdc ? 8 : 0))
// for (x+dx, y+dy, z+1) (via 0x004f2f20) and stores itemType at pedestal + 0x6a.
// Otherwise spawns a new WorldObject and forces +0x76 = 1 for object types 0x35..0x38.
Pe32SpawnWorldObjectDecision pe32EvaluateSpawnWorldObjectOrTriggerPedestal(
    const Pe32SpawnWorldObjectRequest& req,
    bool cellHasPedestal0x32,
    const std::array<Pe32PedestalNeighborProbe, 4>& cardinalNeighbors) noexcept;

} // namespace mnm::game
