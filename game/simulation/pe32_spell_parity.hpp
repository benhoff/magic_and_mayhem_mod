#pragma once

#include "pe32_spell_effects.hpp"
#include "pe32_spell_types.hpp"
#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

namespace mnm::game {

// Slice 1A/1E & Wave 5 Effect Parity Rules:
// ET 42 Totem of Life poison-cure roll, ET 45 3D blast/ignite, ET 57 thrown artifact,
// shared waterline/landing, ET 64 failure refund, ET 10/71 PRNG rolls,
// Totem placement & warmup pillar growth, Tornado spinup, Spell journal discovery,
// Explosion task credit pair, Guardian scan batch, and Syrinx charm particles.

// ET 42 (0x2a) Totem of Life Poison-Cure Roll (0x00498b73..0x00498be7):
inline constexpr std::int32_t kPe32PestilenceDefaultStrength = 15;

struct Pe32TotemOfLifePoisonCureOutcome {
    bool checked = false;
    bool cured = false;                   // Exact 0x00498be3: rollPct > resistThresholdPct
    std::uint32_t rollPct = 0u;           // (rawPrng & 0x7fffffff) % 100 from SIM PRNG 0x006e1ac8
    std::uint32_t resistThresholdPct = 0u; // (100 * pestilenceStrength) / (pestilenceStrength + MR)
};

Pe32TotemOfLifePoisonCureOutcome pe32EvaluateTotemOfLifePoisonCure(
    bool targetPoisoned,
    std::uint32_t rawPrng,
    std::int32_t targetMagicResist,
    std::int32_t pestilenceStrength = kPe32PestilenceDefaultStrength);

// ET 45 (0x2d) 3-Mode Explosion / 27-Cell Ignite / Terrain-Burn / Blast (0x0049871a..0x00498a97):
inline constexpr std::array<Pe32TileCoord3, 26> kPe32Blast3DNeighborOffsets{{
    {0, -1, 0},  {1, -1, 0},  {1, 0, 0},   {1, 1, 0},   {0, 1, 0},   {-1, 1, 0},
    {-1, 0, 0},  {-1, -1, 0}, {0, 0, 1},   {0, -1, 1},  {1, -1, 1},  {1, 0, 1},
    {1, 1, 1},   {0, 1, 1},   {-1, 1, 1},  {-1, 0, 1},  {-1, -1, 1}, {0, 0, -1},
    {0, -1, -1}, {1, -1, -1}, {1, 0, -1},  {1, 1, -1},  {0, 1, -1},  {-1, 1, -1},
    {-1, 0, -1}, {-1, -1, -1},
}};
inline constexpr std::uint32_t kPe32EffectTypeFireActive = 0x0eu; // 14
inline constexpr std::int32_t kPe32ExplosionRetaliationTimer = 100; // 0x64 at 0x004989d2

enum class Pe32Explosion45Mode : std::uint8_t {
    blastDamageAndBurn = 0, // +0x64 == 0 (0x00498897)
    igniteAndFire = 1,      // +0x64 == 1 (0x00498779)
    spellDispatch = 2,      // +0x64 == 2 (0x0049876d -> 0x0048b0f0)
};

std::vector<Pe32TileCoord3> pe32Blast3DNeighborhoodCells(Pe32TileCoord3 origin,
                                                         Pe32TileCoord3 mapDims,
                                                         bool wrapToroidal = true);

bool pe32Explosion45Mode0CreatureHeightMatches(std::int32_t creatureZ,
                                               std::uint32_t creatureDefHeight,
                                               std::int32_t effectZ);

struct Pe32Explosion45BlobDrainOutcome {
    bool hitBlob = false;
    std::int32_t newRemainingLifetime = 0; // If (rem - dmg) <= 10, subtracts an extra 10
    bool resetAnimation = false;           // Only when (rem - dmg) > 10 (0x00498a54..0x00498a8b)
};

Pe32Explosion45BlobDrainOutcome pe32EvaluateExplosion45GooeyBlobDrain(
    std::uint16_t cellFlagsA,
    std::uint32_t headEffectType,
    std::int32_t blobRemainingLifetime,
    std::int32_t blastDamage);

struct Pe32Explosion45CellOccupant {
    bool hasCreature = false;
    std::uint32_t creatureSlot = 0u;
    Pe32TileCoord3 creaturePos{};
    std::uint32_t creatureDefHeight = 0u; // CreatureDef+0xc
};

struct Pe32Explosion45Outcome {
    bool dispatchSpell = false;
    bool burnCenterTerrain = false;
    bool transitionToFire14 = false;
    bool destroyEffect = false;
    std::vector<std::uint32_t> ignitedCreatureSlots;
    std::optional<std::uint32_t> damagedCreatureSlot;
    std::int32_t retaliationTimer = 0;       // 100 when casterId >= 0
    std::int32_t retaliationAttackerId = -1; // casterId + 1 when casterId >= 0
    Pe32Explosion45BlobDrainOutcome blobDrain{};
};

using Pe32Explosion45CellProbe =
    std::function<Pe32Explosion45CellOccupant(Pe32TileCoord3 cell)>;

Pe32Explosion45Outcome pe32EvaluateExplosion45Tick(
    Pe32Explosion45Mode mode,
    Pe32TileCoord3 origin,
    Pe32TileCoord3 mapDims,
    std::uint16_t centerTileId,
    std::uint16_t centerCellFlagsA,
    std::uint32_t centerHeadEffectType,
    std::int32_t centerBlobLifetime,
    std::int32_t blastDamage,
    std::int32_t casterId,
    const Pe32Explosion45CellProbe& probeCell,
    bool wrapToroidal = true);

// ET 57 (0x39) Thrown/Bouncing Artifact Projectile (0x00499082..0x00499320):
inline constexpr std::uint32_t kPe32ThrownArtifactObjectType = 0x0au; // 10 (0x0049930f)
inline constexpr std::uint32_t kPe32SoundThrownArtifactLoop = 0x2c6u; // 710 (0x00499208)

enum class Pe32ThrownArtifactImpactKind : std::uint8_t {
    inFlight = 0,
    hitCreature = 1,        // 0x004883f0 == 0
    hitTerrainOrBound = 2,  // 0x004883f0 in {1, 2, 3}
};

struct Pe32ThrownArtifactOutcome {
    Pe32ThrownArtifactImpactKind impact = Pe32ThrownArtifactImpactKind::inFlight;
    bool applyCreatureImpact = false;      // Calls 0x0048ecf0(artifactTable[10])
    bool spawnDroppedArtifact = false;     // Calls 0x00468ad0(10, x, y, z) when FindDropCell succeeds
    std::uint32_t droppedObjectType = 0u;
    bool destroyEffect = false;
    bool updateOrPlayLoopSound = false;
    std::uint32_t loopSoundId = 0u;
};

Pe32ThrownArtifactOutcome pe32EvaluateThrownArtifactTick(std::int32_t flightStepResult,
                                                         bool hitCreatureValid,
                                                         bool dropCellFound);

// Shared Falling / Waterline Landing Tick (0x00499d75..0x00499e23):
inline constexpr std::uint32_t kPe32SoundWaterSplash = 0x417u; // 1047 (0x00499de2)

enum class Pe32FallingLandingDispatch : std::uint8_t {
    none = 0,
    surfaceLanding49a240 = 1, // gravityStepResult == 0 (0x00499e18)
    impactLanding49a0b0 = 2,  // gravityStepResult == 1 (0x00499e0c)
    cleanup4995ae = 3,        // gravityStepResult in {2, 4}
};

struct Pe32FallingLandingOutcome {
    bool ranGravity = false;
    bool extinguishedFire = false;   // z in [water-2, water) && prevZ >= water && type == 14
    bool playSplashSound = false;    // z in [water-2, water-1) && prevZ >= water-1 -> 0x417
    std::uint32_t splashSoundId = 0u;
    Pe32FallingLandingDispatch landingDispatch = Pe32FallingLandingDispatch::none;
};

Pe32FallingLandingOutcome pe32EvaluateFallingEffectWaterlineAndLanding(
    bool hasGravity,
    bool active,
    std::uint32_t effectType,
    std::int32_t currentZ,
    std::uint32_t prevFineZ,
    std::int32_t waterLevel,
    std::uint32_t gravityStepResult);

// ET 64 (0x40) EVT/Artifact Spell-Cast Failure & Wizard Mana Refund (0x00495aac..0x00495b58):
struct Pe32Effect64Outcome {
    bool succeeded = false;
    bool playFailSound = false;
    std::uint32_t soundId = 0u;
    std::uint32_t manaRefundFp8 = 0u;
    bool destroyEffect = false;
};

Pe32Effect64Outcome pe32EvaluateEffect64CastFailure(bool prepSucceeded,
                                                    bool castSucceeded,
                                                    bool casterValid,
                                                    std::uint32_t flag5c,
                                                    std::int32_t casterSpeciesId,
                                                    std::int32_t spellManaCost);

// ET 10 (0x0a) & ET 71 (0x47) Simulation PRNG (0x006e1ac8) Setup Rolls:
std::uint32_t pe32RollEffect10AnimAdvanceSteps(std::uint32_t rawPrng);

struct Pe32Effect71Variant {
    std::uint32_t variantIndex = 0u;     // 0, 1, or 2 ((rawPrng & 0x7fffffff) % 3)
    std::uint32_t spriteTableOffset = 0u; // {0x14, 0x15, 0x0d} << 4
};

Pe32Effect71Variant pe32RollEffect71VisualVariant(std::uint32_t rawPrng);

// Totem Placement Validator (0x004906f0) & Warmup Pillar Growth (0x0048fdd0):
inline constexpr std::uint16_t kPe32TotemTileMin = 0x14du;
inline constexpr std::uint16_t kPe32TotemTileMax = 0x16eu;
inline constexpr std::uint32_t kPe32SoundTotemRise = 0x2d7u; // 727

struct Pe32TotemPillarSpec {
    bool valid = false;
    std::uint16_t baseTileId = 0u;      // 0x0048fdd0: 91->0x14d, 69->0x153, 70->0x159, 92->0x160, 65->0x167
    std::int32_t pillarHeight = 0;      // 0x0048fdd0: 6 for {69, 91}, 7 for {65, 70, 92}
    std::int32_t placementHeadroom = 0; // 0x004906f0: 6 for 91, 7 for {65, 92}, 8 for {69, 70}
};

Pe32TotemPillarSpec pe32TotemPillarSpec(std::uint32_t spellId) noexcept;
bool pe32IsTotemTile(std::uint16_t tileId) noexcept;
bool pe32IsTotemBaseTile(std::uint16_t tileId) noexcept;

using Pe32TileIdProbe =
    std::function<std::uint16_t(std::int32_t x, std::int32_t y, std::int32_t z)>;

bool pe32CanPlaceTotem(Pe32TileCoord3 pos,
                       Pe32TileCoord3 mapDims,
                       bool canPlace1x1,
                       const Pe32TileIdProbe& tileIdAt,
                       bool wrapToroidal = true);

struct Pe32TotemPlacementCheck {
    bool valid = false;
    bool stackedOnExistingTotem = false; // [edi+0x1da] = 1 when cellBelow.terrain in [0x14d..0x16e]
    std::int32_t initialSlice = 0;       // 1 if stacked, 0 otherwise
    std::int32_t checkedHeadroom = 0;    // edx after optional stacking decrement
};

Pe32TotemPlacementCheck pe32ValidateTotemPlacement(
    std::uint32_t spellId,
    std::int32_t baseZ,
    std::int32_t mapZ,
    bool baseCellHasCreature,
    std::uint16_t baseTerrainKind,
    std::uint16_t cellBelowTerrainKind,
    const std::function<bool(std::int32_t z)>& isClearAirAtZ);

struct Pe32TotemWarmupSliceResult {
    bool aborted = false;             // true -> return 0 (triggers 0x49a4a0 disruption/refund)
    bool completed = false;           // true when nextSlice >= pillarHeight
    bool playRiseSound = false;       // true when sliceIndex == 1 (sound 0x2d7 = 727)
    bool cancelFireAndBlob = false;   // cancels overlapping ET 14 (Fire) / ET 25-26 (Gooey Blob)
    std::uint32_t soundId = 0u;
    std::uint16_t writtenTileId = 0u; // baseTileId + sliceIndex
    std::int32_t nextSlice = 0;
};

Pe32TotemWarmupSliceResult pe32StepTotemWarmupSlice(
    std::uint32_t spellId,
    std::int32_t sliceIndex,
    bool cellHasItem,
    bool cellHasCreature,
    bool cellHasFireOrBlob) noexcept;

struct Pe32TotemWarmupRelinkResult {
    Pe32TotemWarmupSliceResult slice{};
    Pe32StepUpOneZOutcome relink{};
};

Pe32TotemWarmupRelinkResult pe32StepTotemWarmupSliceWithRelink(
    std::uint32_t spellId,
    std::int32_t sliceIndex,
    Pe32TileCoord3 currentCell,
    std::int32_t mapZ,
    bool cellHasItem,
    bool cellHasCreature,
    bool cellHasFireOrBlob,
    std::uint16_t effectId,
    Pe32EffectMapCellLinkState& currentCellLink,
    Pe32EffectMapCellLinkState& nextCellLink,
    std::uint16_t nextCellTileId,
    std::vector<Pe32EffectLinkNode>& pool);

// Effect::SpinupTornado (0x00492b40):
inline constexpr std::array<std::pair<std::int32_t, std::int32_t>, 4>
    kPe32TornadoSpinupQuadOffsets{{{-1, -1}, {-1, 1}, {1, 1}, {1, -1}}};

struct Pe32TornadoSpinupQuadSpawn {
    Pe32WorldSubcellPoint subPos{};
    std::int32_t spriteIndex = 2; // 2..5 from rotated table 0x5dfb38..0x5dfce8
    std::int32_t childSlot = 0;
    std::int32_t quadIndex = 0;
    std::int32_t level = 0;
};

struct Pe32TornadoSpinupState {
    Pe32TileCoord3 originTile{};     // [esi+0x08/+0x0c/+0x10]
    std::int32_t level = 0;          // [esi+0x50]
    std::int32_t spawnedCount = 0;   // [esi+0x58]
    std::int32_t maxQuads = 36;      // [esi+0x1d6]
    std::int32_t quadIndex = 0;      // [esi+0x1da] (0..3)
    std::int32_t groundClass94 = 0;  // [tileDef+0x94] used when level == 0
    std::uint32_t cameraRotation = 0u; // [0x5fed78] (0..3)
};

struct Pe32TornadoSpinupTickResult {
    bool cappedByCeilingOrPool = false;
    std::vector<Pe32TornadoSpinupQuadSpawn> spawns;
};

Pe32TornadoSpinupTickResult pe32SpinupTornadoTick(
    Pe32TornadoSpinupState& state,
    Pe32TileCoord3 mapDims,
    const std::function<std::optional<std::int32_t>()>& allocateChildSlot);

// Player spell-journal discovery + 20-entry cap (0x004908a0 G08):
bool pe32RecordAuraSpellJournalDiscovery(Pe32SpellJournalState& journal,
                                         std::uint32_t spellId,
                                         bool isLocalPlayerTarget) noexcept;

// Explosion +0x678 parent-chain 2-slot credit pair (0x00520100 G07):
struct Pe32TaskCreditNode {
    std::int32_t taskSlot = -1;
    std::int32_t parentCreatureId = -1; // +0x678
};

std::array<std::int32_t, 2> pe32ResolveExplosionTaskCreditPair(
    std::int32_t creatureId,
    const std::function<Pe32TaskCreditNode(std::int32_t)>& lookupNode);

// Effect::TickGuardianTotem G03 incremental creature scan batch (0x00490f8a):
inline constexpr std::uint32_t kPe32GuardianScanPoolCap = 125u; // 0x7d

struct Pe32GuardianScanBatch {
    std::uint32_t startSlot = 0u;
    std::uint32_t endSlot = 0u;
    std::uint32_t nextCursor = 0u;
    bool wrapped = false;
};

Pe32GuardianScanBatch pe32ComputeGuardianScanBatch(
    std::uint32_t cursor,
    std::int32_t spellData1,
    std::uint32_t poolCap = kPe32GuardianScanPoolCap) noexcept;

// Artifact::UseSyrinxPipes G08 charm particles (0x00467a2f):
inline constexpr std::uint32_t kPe32SyrinxCharmParticleType = 0x19u; // 25

std::uint32_t pe32SyrinxCharmParticleCount(bool visibleToLocalPlayer,
                                           std::uint32_t creatureWidth,
                                           std::uint32_t creatureHeight) noexcept;

} // namespace mnm::game
