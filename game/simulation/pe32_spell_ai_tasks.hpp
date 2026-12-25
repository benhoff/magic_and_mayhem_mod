#pragma once

#include "pe32_ai_tactical.hpp"
#include "pe32_spell_ai_support.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace mnm::game {

// PE32 Brain1 Spying Eye, Group Haste, Graveyard Cache, Totem Count,
// Caster Route, Task Deadlines/Prepare Gates, Roam/PoP/Step helpers,
// and AI Task Execution & Army micro-rules.

// ---------------------------------------------------------------------------
// 11. PE32 Brain1 Kind 16 Spying Eye (owner_campaign_scout_raise.cpp / 0x00442860)
// ---------------------------------------------------------------------------
bool pe32AiSpyingEyeAdmits(std::int32_t usedCap,
                           std::int32_t limitCap,
                           std::int32_t existingEyes,
                           std::int32_t otherOwnedUnits) noexcept;

struct Pe32AiSpyingEyeInput {
    std::int32_t aimZ = 0;               // Candidate placement elevation Z
    bool elevated = false;               // True when placed atop a solid upper ledge
    std::int32_t visibleSightSamples = 0;// Unobstructed sight samples around aim (0.05 each)
    std::int32_t restrictedDirs = 0;     // Ground-level restricted directions (0..18, -0.08 each)
    std::vector<Pe32AiCreatureMetrics> ownedGroup;
    std::vector<Pe32AiCreatureMetrics> enemyGroup;
    Pe32AiGroupEvalContext ctx{};
    Pe32AiSpellCastCommon cast{};
};

Pe32AiSpellEvalResult pe32AiScoreSpyingEye(
    const Pe32AiSpyingEyeInput& in, const Pe32AiSlotTable& table) noexcept;

// ---------------------------------------------------------------------------
// 12. PE32 Brain1 Kind 54 Group Haste (owner_campaign_group_haste.cpp)
// ---------------------------------------------------------------------------
struct Pe32AiGroupHasteInput {
    std::int32_t alreadyHurried = 0;     // Moving squad members already hasted
    std::int32_t unhurriedCount = 0;     // Moving squad members eligible for Haste
    bool includesCaster = false;         // True if wizard itself is among unhurriedCount
    std::int32_t totalTravelMetric = 0;  // Sum of distance_metric(2*dx, 2*dy, dz) across unhurried
    std::int32_t maxRange = 0;           // Max spell/attack range threshold subtracted from travel
    std::vector<Pe32AiCreatureMetrics> groupMembers;
    std::vector<Pe32AiCreatureMetrics> enemyGroup;
    Pe32AiGroupEvalContext ctx{};
    Pe32AiSpellCastCommon cast{};        // castCount is overridden to unhurriedCount
};

Pe32AiSpellEvalResult pe32AiScoreGroupHaste(
    const Pe32AiGroupHasteInput& in, const Pe32AiSlotTable& table) noexcept;

// ---------------------------------------------------------------------------
// 13. Raise Dead Graveyard Tile Cache (0x00448E60 / 0x00448F70)
// ---------------------------------------------------------------------------
constexpr std::size_t kPe32GraveyardCacheCapacity = 100u; // 0x64 entries
constexpr std::uint32_t kPe32TerrainFlagGraveyard = 0x04u; // flags_b0 & 0x04

using Pe32AiGraveyardTilePredicate =
    std::function<bool(std::int32_t x, std::int32_t y, std::int32_t z)>;

std::vector<Pe32AiGridCell> pe32AiBuildGraveyardCache(
    Pe32AiGridCell mapDims,
    const Pe32AiGraveyardTilePredicate& isGraveyardTile);

bool pe32AiHasGraveyardInRange(
    const std::vector<Pe32AiGridCell>& cache,
    Pe32AiGridCell origin,
    std::int32_t rangeTiles,
    Pe32AiGridCell mapDims,
    bool wrapToroidal,
    const Pe32AiGraveyardTilePredicate& isGraveyardTile,
    Pe32AiGridCell* outNearest = nullptr);

// ---------------------------------------------------------------------------
// 14. Totem Count / Fallback Targeting (0x00414BC0)
// ---------------------------------------------------------------------------
struct Pe32AiTotemEffectEntry {
    std::uint32_t spellId = 0; // 69 (0x45 Totem of Life) or 70 (0x46 Guardian)
    bool alliedToQueryOwner = false;
    Pe32AiGridCell position{};
};

std::int32_t pe32AiCountTotemsInRange(
    const std::vector<Pe32AiTotemEffectEntry>& effects,
    Pe32AiGridCell aimCell,
    std::int32_t rangeTiles,
    bool wantHostile,
    Pe32AiGridCell mapDims,
    bool wrapToroidal = true) noexcept;

// ---------------------------------------------------------------------------
// 15. Route-Aware Caster-in-Effect Predicate (0x00414CC0)
// ---------------------------------------------------------------------------
struct Pe32AiCasterRouteState {
    Pe32AiGridCell position{};
    Pe32AiGridCell destination{};
    std::uint32_t behavior = 1u; // 1 = idle
    bool hasRegionalRoute = false;
    std::size_t routeCursor = 0u;
    std::vector<Pe32AiGridCell> routeWaypoints; // up to 50 (0x32) entries
};

bool pe32AiCasterWillEnterEffect(
    const Pe32AiCasterRouteState& caster,
    Pe32AiGridCell effectCenter,
    std::int32_t effectRadius,
    Pe32AiGridCell mapDims,
    bool wrapToroidal = true) noexcept;

// ---------------------------------------------------------------------------
// 16. Kinds 6-14 Deadlines (0x0040EFF0) & Kind 10 Prepare Gates (0x004378D0)
// ---------------------------------------------------------------------------
std::int32_t pe32AiTaskEvaluationDeadline(
    std::uint32_t taskKind,
    std::int32_t baseTick,
    std::int32_t groupMemberCount) noexcept;

bool pe32AiWizardIsCriticalLowHealthAndDanger(
    bool isWizard,
    bool blocked7c,
    std::int32_t health,
    std::int32_t maxHealth,
    std::int32_t dangerNumerator,
    std::int32_t dangerDenominator) noexcept;

struct Pe32AiKind10PrepareInput {
    std::int32_t evadeDetectionWeight = 0;   // 0x40eed0(kind=10) > 0
    bool groupInvalid = false;               // source[0] != 0
    bool groupFlag39 = false;                // source[0x39] != 0
    bool allMembersHaveValidRegion = true;   // 0x40aa40
    bool allMembersOffSpecialCells = true;   // 0x40aa90
    bool singleUnblockedWizardWithMana = false; // 0x40aae0
    bool groupHasUnblockedWizard = true;     // 0x40ab60
    bool ownerHasLivingWizard = true;        // 0x466870 != null
    bool ownerWizardCritical = false;        // 0x52a3a0 == 0 required
    std::int32_t visibleHostileCount = 0;    // 0x40fb30 -> 0x4078a0 > 0
    std::int32_t currentTick = 0;
    std::int32_t groupMemberCount = 1;
};

struct Pe32AiKind10PrepareResult {
    bool admitted = false;
    std::int32_t deadlineTick = 0;
};

Pe32AiKind10PrepareResult pe32AiCanPrepareKind10EvadeDetection(
    const Pe32AiKind10PrepareInput& in) noexcept;

// ---------------------------------------------------------------------------
// 17. Roam Support Predicate (0x00415300)
// ---------------------------------------------------------------------------
bool pe32AiRoamCellSupported(
    Pe32AiGridCell candidate,
    Pe32AiGridCell anchor,
    Pe32AiGridCell avoidOrigin,
    std::int32_t maxRadius,
    std::int32_t ownerRange,
    std::uint32_t roamMode,
    std::int32_t waterLevel,
    std::int32_t creatureHeight,
    Pe32AiGridCell mapDims,
    bool wrapToroidal,
    const std::function<bool(Pe32AiGridCell)>& canStandFn);

// ---------------------------------------------------------------------------
// 18. Teleport Regional Danger (0x00523360)
// ---------------------------------------------------------------------------
constexpr std::int32_t kPe32TeleportNoRegionDangerSentinel = 50; // 0x32

std::int32_t pe32AiTeleportDestinationDanger(
    std::int32_t regionIdx,
    std::int32_t regionCount,
    const std::function<std::int32_t(std::int32_t)>& evalRegionDanger);

// ---------------------------------------------------------------------------
// 19. Place-of-Power Allied Occupation Check (0x00414eb0)
// ---------------------------------------------------------------------------
// Disassembly-verified Chaos.exe 0x00414eb0..0x00414fea:
// Resolves PoP popIdx via 0x004f3840 and iterates living creatures (0x412aa0).
// Returns true iff any living creature stationed on a Place of Power (0x522690)
// with creature.owner != ownerIdx and allied byte [army[owner] + cOwner + 0x18] != 0
// satisfies 0x004e1380(popPos, creaturePos, radius = 3).
// Callers: Kind 8 OccupyPoP candidate/execution (0x43480e, 0x435b31) and
// Kind 12 Retreat region filter (0x43a647).
constexpr std::int32_t kPe32AiPlaceOfPowerAllyRadius = 3;

struct Pe32AiPopAllyProbeCreature {
    bool alive = false;                   // 0x412aa0: health != 0
    bool stationedOnPlaceOfPower = false; // 0x522690: occupies (pop.x, pop.y, pop.z+1)
    std::int32_t owner = -1;              // creature + 0x174
    Pe32AiGridCell position{};            // creature + 0x08 / +0x0c / +0x10
};

bool pe32AiPlaceOfPowerOccupiedByAlly(
    std::int32_t ownerIdx,
    std::int32_t popIdx,
    const std::vector<Pe32AiGridCell>& powerPoints,
    const std::vector<Pe32AiPopAllyProbeCreature>& creatures,
    const std::function<bool(std::int32_t ownerA, std::int32_t ownerB)>& isAlliedFn,
    Pe32AiGridCell mapDims,
    bool wrapToroidal = true);

// ---------------------------------------------------------------------------
// 20. Toroidal Single-Cell Step Toward Creature (0x00417350)
// ---------------------------------------------------------------------------
// Disassembly-verified Chaos.exe 0x00417350..0x0041748e:
// Steps (pos.x, pos.y) by +/-1 along the shortest toroidal delta toward target,
// then scans z-1, z, z+1 (1 <= z < mapDims.z) for a non-void (!(b3 & 0x40)),
// non-full-block (classification_94 != 0x10), unoccupied (cell+4 == 0xffff),
// air (terrainId == 0) cell.
// Callers: Kind 15 Wizard Summon aim-cell search (0x442827, 0x442adf, 0x442db0).
struct Pe32AiStepCellProbe {
    bool isVoid = true;              // (cell.flags_b3 & 0x40) != 0
    std::uint16_t terrainId = 0;     // word ptr [cell]
    std::int32_t classification94 = 0; // TerrainDef[terrainId] + 0x94
    bool unoccupied = false;         // word ptr [cell + 0x4] == 0xffff
};

bool pe32AiStepOneCellTowardTarget(
    Pe32AiGridCell& pos,
    Pe32AiGridCell target,
    Pe32AiGridCell mapDims,
    const std::function<Pe32AiStepCellProbe(std::int32_t x, std::int32_t y, std::int32_t z)>&
        probeCell,
    bool wrapToroidal = true);

// ---------------------------------------------------------------------------
// 21. AI Task Queue & Execution Micro-Rules (100-249 B Band)
//     (0x0040A600, 0x0043EF20, 0x0043FED0 + 0x0040B3F0, 0x0040A860)
// ---------------------------------------------------------------------------
inline constexpr double kPe32AiAbandonEpsilon = 0.001;          // [0x005c5378] binary64
inline constexpr float kPe32AiAbandonThreshold = 0.001f;        // [0x005d8658] float32 (0x3a83126f)
inline constexpr float kPe32AiExpUniformScale = 4.656612873077392578125e-10f; // [0x005c5398] 2^-31 (0x30000000)
inline constexpr std::int32_t kPe32AiAttackExecDelayBase = 50;  // 0x32
inline constexpr std::int32_t kPe32AiAttackExecDelaySpan = 100; // 0x64

// Exact 0x0040A600 (164 B, called by 0x00423590 @ 0x00424A66):
// Evaluates pow((((taskSuccesses+1)/(taskAttempts+1)) * (taskBaseline + 0.001))
//               / ((hasOwnerWizard ? wizardNumerator/(wizardDenominator+1) : 0.0) + 0.001),
//               (nowTick - startTick) / (endTick - startTick)) < 0.001f.
struct Pe32AiTaskAbandonInput {
    bool hasOwnerWizard = false;       // 0x00466870(owner) != nullptr
    std::int32_t wizardNumerator = 0;  // wiz[+0x922]
    std::int32_t wizardDenominator = 0;// wiz[+0x926]
    float taskBaseline = 0.0f;         // task[+0x2b]
    std::int32_t taskSuccesses = 0;    // task[+0x2f]
    std::int32_t taskAttempts = 0;     // task[+0x33]
    std::int32_t startTick = 0;        // task[+0x0c]
    std::int32_t endTick = 1;          // task[+0x10]
    std::int32_t nowTick = 0;          // arg1 ([esp+0x4])
};

double pe32AiTaskAbandonProbability(const Pe32AiTaskAbandonInput& in) noexcept;
bool pe32AiTaskShouldAbandon(const Pe32AiTaskAbandonInput& in) noexcept;

// Exact 0x0043EF20 (123 B, vtable 0x005C5918+0x10 @ 0x005C5928):
// Checks group creature, hostility (0x0051E4A0), owner in [0, 7], visibility
// [target + owner*4 + 0x24] != 0, and alive [target + 0xe4] != 0; calls
// 0x0050AD10 if eligible; ALWAYS draws from AI PRNG 0x006A29D8 (not sim PRNG
// 0x006E1AC8) and returns 50 + ((aiRngRaw & 0x7fffffff) % 100).
struct Pe32AiAttackTaskExecInput {
    bool hasCreature = false;
    bool sameActor = false;
    std::int32_t attackerOwner = -1; // [creature + 0x174]
    std::int32_t targetOwner = -1;   // [target + 0x174]
    bool ownersAllied = false;       // ArmyRelation[attackerOwner][targetOwner] != 0
    bool targetVisibleToOwner = false; // [target + attackerOwner*4 + 0x24] != 0
    std::int32_t targetHealth = 0;   // [target + 0xe4]
    std::uint32_t aiRngRaw = 0u;     // Raw word from AI R250 (0x006A29D8)
};

struct Pe32AiAttackTaskExecResult {
    bool issuedAttackOrder = false;
    std::int32_t nextDelayTicks = kPe32AiAttackExecDelayBase;
};

Pe32AiAttackTaskExecResult pe32AiExecuteAttackTask(
    const Pe32AiAttackTaskExecInput& in) noexcept;

// Exact 0x0040B3F0 exponential delay helper using AI R250 (0x006A29D8):
//   u = (aiRngRaw & 0x7fffffff) * 2^-31; returns -mean * ln(u).
double pe32AiExponentialDelay(float mean, std::uint32_t aiRngRaw) noexcept;

// Exact 0x0043FED0 (120 B, vtable 0x005C5950+0x10 @ 0x005C5960):
// If group has a creature and 0x0051E470 (busy: +0x664 || +0x668 || +0x164) == 0,
// issues move (0x0050FAE0), draws once from AI PRNG 0x006A29D8 via 0x0040B3F0
// using CreatureDef.WanderDelay (0x006A6505 + species * 1481), and returns
// trunc(baseDelay + expDelay). Otherwise returns baseDelay without drawing RNG.
struct Pe32AiMoveTaskExecInput {
    bool hasCreature = false;
    bool creatureBusy = false;           // 0x0051E470 != 0
    std::int32_t baseDelay = 0;          // [task + 0x16b]
    std::int32_t speciesWanderDelay = 0; // [species * 1481 + 0x006A6505]
    Pe32AiGridCell destination{};        // [task + 0x15f..0x167]
};

struct Pe32AiMoveTaskExecResult {
    bool issuedMoveOrder = false;
    bool consumedAiRng = false;
    Pe32AiGridCell destination{};
    std::int32_t nextDelayTicks = 0;
};

Pe32AiMoveTaskExecResult pe32AiExecuteMoveTask(
    const Pe32AiMoveTaskExecInput& in,
    const std::function<std::uint32_t()>& aiRngNext);

// Exact 0x0040A860 (110 B, called by 0x0043C610 @ 0x0043C66C Protect Wizard):
// Returns true iff the observation group has exactly 1 member and its species
// ID is a wizard archetype in {0, 24 (0x18), 25 (0x19), 26 (0x1a)}.
bool pe32AiGroupIsSoleWizard(const std::vector<std::uint32_t>& memberSpecies) noexcept;

// ---------------------------------------------------------------------------
// 22. Priority-1 < 100 B Band AI, Army & PoP Micro-Rules
//     (0x0043F180, 0x004F3930, 0x0052A0F0, 0x0052A410, 0x00466980)
// ---------------------------------------------------------------------------

inline constexpr std::uint32_t kPe32SpeciesDragon = 18u; // 0x12 (CREATURE_18)
inline constexpr std::size_t kPe32ArmySlotCount = 8u;

// Exact 0x0043F180 (82 B, vtable 0x005C5934+0x10 @ 0x005C5944):
// Fetches first creature in task group [esi+0x8]; if non-null, issues
// IssueMoveOrder (0x0050FAE0) to (+0x15a, +0x15e, +0x162). ALWAYS draws from
// AI PRNG 0x006A29D8 (never sim PRNG 0x006E1AC8) and returns
// 50 + ((aiRngRaw & 0x7fffffff) % 100).
struct Pe32AiSimpleMoveTaskInput {
    bool hasCreature = false;
    Pe32AiGridCell destination{}; // [task + 0x15a / +0x15e / +0x162]
    std::uint32_t aiRngRaw = 0u;  // Raw word from AI R250 (0x006A29D8)
};

struct Pe32AiSimpleMoveTaskResult {
    bool issuedMoveOrder = false;
    Pe32AiGridCell destination{};
    std::int32_t nextDelayTicks = kPe32AiAttackExecDelayBase;
};

Pe32AiSimpleMoveTaskResult pe32AiExecuteSimpleMoveTask(
    const Pe32AiSimpleMoveTaskInput& in) noexcept;

// Exact 0x004F3930 (95 B, callers 0x005076B0, 0x005076F0 ApplyHealthChange):
// Loops over [map + 0x7f4] Places of Power (occupancy matrix at dword index 0x6c,
// stride 8 dwords per PoP). Increments count once per PoP where any active
// army (Army[esi].active != 0, esi != ownerIdx, esi in 0..7) has occupancy != -1.
std::int32_t pe32MapCountHostileOccupiedPoPs(
    std::int32_t ownerIdx,
    const std::array<bool, kPe32ArmySlotCount>& armyActive,
    const std::vector<std::array<std::int32_t, kPe32ArmySlotCount>>& popOccupancy) noexcept;

// Exact 0x0052A0F0 (92 B, caller 0x00431CE0):
// Resolves owner wizard via 0x00466870; returns 0.0f ([0x005C5BB0]) when null
// or wizard == this; else returns float(supportScore - baselineSupport92a) /
// float(denominator922 + 1), where supportScore is 0x00529E40(arg, owner).
float pe32AiComputeSupportDeltaRatioVsWizard(
    bool hasOwnerWizard,
    bool isOwnerWizard,
    std::int32_t supportScore,
    std::int32_t baselineSupport92a,
    std::int32_t denominator922) noexcept;

// Exact 0x0052A410 (28 B, callers 0x00432900 Kind 6, 0x00433CD0 Kind 7):
// Returns true iff creature melee power ([+0x90e]) > 0 and species ([+0xa8]) != 18 (Dragon).
bool pe32AiCreatureHasMeleePowerAndNotDragon(
    std::int32_t meleePower90e,
    std::uint32_t speciesId) noexcept;

// Exact 0x00466980 (62 B, caller 0x00423590 OwnerBrain::Replan @ 0x00423A18):
// Scans Army[0..7] (stride 0x154): returns true iff any army has [+0] != 0 &&
// [+4] != 0 && byte[+0x18 + ownerIdx] == 0 (hostile; non-zero means allied per 0x0051E4A0).
struct Pe32ArmyHostilityEntry {
    bool active = false;                                    // Army + 0x00 != 0
    bool initialized4 = false;                              // Army + 0x04 != 0
    std::array<bool, kPe32ArmySlotCount> alliedWith{};      // Army + 0x18 + other != 0
};

bool pe32ArmyManagerHasActiveHostileArmy(
    std::int32_t ownerIdx,
    const std::array<Pe32ArmyHostilityEntry, kPe32ArmySlotCount>& armies) noexcept;

} // namespace mnm::game
