#pragma once

#include "pe32_doors_traps_ai.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <limits>
#include <queue>
#include <unordered_map>
#include <vector>

namespace mnm::game {

// Pure-native static PE32 Brain1 spellbook AI scoring formulas recovered from
// No-CD Chaos.exe (40209ca7) and reconstruction/creature-ai/owner_campaign_*.cpp:
//   - AiComputeFactors (0x0040B420) group-metric evaluator
//   - AiCombineBatch   (0x0040EBA0) hyperbolic odds-ratio batch combiner
//   - All remaining brain1 tactical spell evaluators:
//       Cure (41), Iron Skin (74), Invisibility (85), Blood Lust (42),
//       Scythian Bow (78), Ornithopter (84), Excalibur (83), Haste (82),
//       Teleport (55), Gorgon Stare (46), Subversion (54), Earthbind (44),
//       Levitate (80), Lure (50), Fireball (71), Chain Lightning (87),
//       Lightning (72), Magic Sphere (73), Fire (58), Super Fireball (62/89),
//       Meteor Shower (34), Storm Lightning (88), Pestilence (65),
//       Judgement (81), Bury (38), Disenchant (43), Terror (76),
//       Magic Mist (77), Sloth (68), Tornado (75), Gooey Blob (33),
//       Tangle Vine (35), Totem of Life (69), Guardian (70),
//       Totem of Fear (91), Lorelei (92), Lucifer's Farewell (79),
//       Unsummon (60), Illusion (86).
//
// Scope boundary: static PE32 formula implementation only (zero Qt, Wine, or PE32
// hook dependencies). Live runtime equivalence (live_equivalence) and
// live_replacement remain separate unpromoted milestones.

struct Pe32AiFactorSpec {
    std::int32_t signedSlot = 0; // +/- 1..124
    double weight = 0.0;
};

struct Pe32AiGroupEvalContext {
    std::uint32_t undeadSpeciesMask = 0u;
    std::int32_t waCreatureCount = 0;   // slot 113 WA_NCREATURES
    std::int32_t waMana = 0;            // slot 118 WA_MANA (manaFp8 >> 8)
    std::int32_t waMaxMana = 0;         // slot 119 WA_MAXMANA
    std::int32_t waManaGain = 0;        // slot 120 WA_MANA_GAIN
    std::int32_t waWizardDanger = 0;    // slot 122 WA_WIZARD_DANGER
    std::int32_t waWizardHealth = 0;    // slot 123 WA_WIZARD_HEALTH
    std::int32_t waWizardMaxHealth = 0; // slot 124 WA_WIZARD_MAXHEALTH
    std::int32_t manaGainPerPop = 33;   // 0x0040B7C4: 1000 * ManaRecovery / ManaRecoveryDelay
    Pe32AiStrengthModifiers mods{};
};

// Exact 0x0040B420 metric evaluation for any OG/EG/WA slot used by brain1 evaluators.
std::int32_t pe32AiEvalGroupMetric(
    std::size_t slot,
    const std::vector<Pe32AiCreatureMetrics>& ownGroup,
    const std::vector<Pe32AiCreatureMetrics>& enemyGroup,
    const Pe32AiGroupEvalContext& ctx) noexcept;

// Exact 0x0040EBA0 variadic batch combiner folding (signedSlot, weight) pairs
// through pe32AiEvalGroupMetric + pe32AiCombineFactor.
void pe32AiCombineGroupFactors(
    const std::vector<Pe32AiCreatureMetrics>& ownGroup,
    const std::vector<Pe32AiCreatureMetrics>& enemyGroup,
    std::initializer_list<Pe32AiFactorSpec> factors,
    double& totalWeight,
    double& accumulator,
    const Pe32AiSlotTable& table,
    const Pe32AiGroupEvalContext& ctx) noexcept;

// Unified result produced by every PE32 brain1 spell evaluator before/after 0x0040EC70.
struct Pe32AiSpellEvalResult {
    bool admissible = false;
    bool instantMaxScore = false; // Exact PE32 early return 1.0f (e.g. affordable wizard kill)
    double rawScore = 0.0;        // Pre-0x0040EC70 hyperbolic accumulator [-1, 1]
    double totalWeight = 0.0;     // Pre-0x0040EC70 accumulated factor weight
    double finalScore = -1.0;     // Post-0x0040EC70 final score [-1, 1]
};

struct Pe32AiSpellCastCommon {
    std::int32_t manaFp8 = 0;
    std::int32_t castRange = 0;
    std::int32_t spellManaCost = 0;
    std::int32_t castCount = 1;
    double spellPriorP = 1.0;
};

// Finalizes raw (score, weight) through exact 0x0040EC70 (applyJitter = false),
// honoring instantMaxScore early return when set.
Pe32AiSpellEvalResult pe32AiFinalizeSpellEval(
    bool admissible,
    bool instantMaxScore,
    double rawScore,
    double totalWeight,
    const Pe32AiSpellCastCommon& cast,
    const Pe32AiSlotTable& table) noexcept;

// ---------------------------------------------------------------------------
// 1. Ally Healing & Protection / Buffs (41, 74, 85, 42, 78, 84, 83, 82, 55)
// ---------------------------------------------------------------------------
struct Pe32AiCureInput {
    Pe32AiCreatureMetrics target;
    std::int32_t maxHealth = 1;
    std::int32_t healing = 100;
    std::int32_t recentDamage = 0;
    bool curePriority = false; // Poison / Gorgon / urgent status
    std::vector<Pe32AiCreatureMetrics> threats;
    Pe32AiGroupEvalContext ctx{};
    Pe32AiSpellCastCommon cast{};
};
Pe32AiSpellEvalResult pe32AiScoreCure(
    const Pe32AiCureInput& in, const Pe32AiSlotTable& table) noexcept;

struct Pe32AiAllyBuffInput {
    Pe32AiCreatureMetrics target;
    bool targetIsCaster = false;
    std::int32_t regionalDanger = 0;
    std::vector<Pe32AiCreatureMetrics> threats;
    std::vector<Pe32AiCreatureMetrics> areaAllies;
    std::vector<Pe32AiCreatureMetrics> areaEnemies;
    // Blood Lust (42) optional active-buff decay terms & attack-stance flag:
    double defenseRemainingRatio = 0.0; // [0, 1]
    double secondaryRemainingRatio = 0.0;
    bool attackTaskActive = true;
    Pe32AiGroupEvalContext ctx{};
    Pe32AiSpellCastCommon cast{};
};

Pe32AiSpellEvalResult pe32AiScoreIronSkin(
    const Pe32AiAllyBuffInput& in, const Pe32AiSlotTable& table) noexcept;
Pe32AiSpellEvalResult pe32AiScoreInvisibility(
    const Pe32AiAllyBuffInput& in, const Pe32AiSlotTable& table) noexcept;
Pe32AiSpellEvalResult pe32AiScoreBloodLust(
    const Pe32AiAllyBuffInput& in, const Pe32AiSlotTable& table) noexcept;
Pe32AiSpellEvalResult pe32AiScoreScythianBow(
    const Pe32AiAllyBuffInput& in, const Pe32AiSlotTable& table) noexcept;
Pe32AiSpellEvalResult pe32AiScoreOrnithopter(
    const Pe32AiAllyBuffInput& in, const Pe32AiSlotTable& table) noexcept;
Pe32AiSpellEvalResult pe32AiScoreExcalibur(
    const Pe32AiAllyBuffInput& in, const Pe32AiSlotTable& table) noexcept;

struct Pe32AiHasteInput {
    bool isSelfMoveHaste = false; // owner_campaign_movement_spells.cpp vs group_haste.cpp
    std::int32_t travelDistance = 0;
    std::int32_t bonusCount = 0;  // 0..3 (retreating / distressed / attacking)
    std::vector<Pe32AiCreatureMetrics> targetGroup;
    std::vector<Pe32AiCreatureMetrics> enemyGroup;
    Pe32AiGroupEvalContext ctx{};
    Pe32AiSpellCastCommon cast{};
};
Pe32AiSpellEvalResult pe32AiScoreHaste(
    const Pe32AiHasteInput& in, const Pe32AiSlotTable& table) noexcept;

struct Pe32AiTeleportInput {
    std::optional<Pe32AiCreatureMetrics> caster; // Exact 0x004512a7 direct-threat friendly subject
    std::int32_t casterHealth = 1;
    std::int32_t casterMaxHealth = 1;
    std::int32_t travelDistance = 0;
    std::int32_t departureDanger = 0;
    std::int32_t destinationDanger = 0;
    std::int32_t bonusCount = 0; // retreat / distressed / attack order bonuses
    std::vector<Pe32AiCreatureMetrics> directThreats;
    std::vector<Pe32AiCreatureMetrics> areaAllies;
    std::vector<Pe32AiCreatureMetrics> areaEnemies;
    Pe32AiGroupEvalContext ctx{};
    Pe32AiSpellCastCommon cast{};
};
Pe32AiSpellEvalResult pe32AiScoreTeleport(
    const Pe32AiTeleportInput& in, const Pe32AiSlotTable& table) noexcept;

// ---------------------------------------------------------------------------
// 2. Enemy Control & Debuffs (46, 54, 44, 80, 50)
// ---------------------------------------------------------------------------
struct Pe32AiTargetDebuffInput {
    Pe32AiCreatureMetrics caster;
    Pe32AiCreatureMetrics target;
    std::int32_t distance = 0;
    std::int32_t expectedDamage = 0; // Gorgon damage / drop damage / Subversion benefit
    bool pressured = false;
    bool targetAirborne = false;     // Earthbind (44)
    std::vector<Pe32AiCreatureMetrics> areaAllies;
    std::vector<Pe32AiCreatureMetrics> areaEnemies;
    // Subversion (54) specific:
    double creatureProfileScore = 0.0;
    std::int32_t spellStrength = 10;
    std::int32_t statusBonusValue = 0;
    std::int32_t maxMana = 100;
    Pe32AiGroupEvalContext ctx{};
    Pe32AiSpellCastCommon cast{};
};

Pe32AiSpellEvalResult pe32AiScoreGorgonStare(
    const Pe32AiTargetDebuffInput& in, const Pe32AiSlotTable& table) noexcept;
Pe32AiSpellEvalResult pe32AiScoreSubversion(
    const Pe32AiTargetDebuffInput& in, const Pe32AiSlotTable& table) noexcept;
Pe32AiSpellEvalResult pe32AiScoreEarthbind(
    const Pe32AiTargetDebuffInput& in, const Pe32AiSlotTable& table) noexcept;
Pe32AiSpellEvalResult pe32AiScoreLevitate(
    const Pe32AiTargetDebuffInput& in, const Pe32AiSlotTable& table) noexcept;
Pe32AiSpellEvalResult pe32AiScoreLure(
    const Pe32AiTargetDebuffInput& in, const Pe32AiSlotTable& table) noexcept;

// ---------------------------------------------------------------------------
// 3. Direct Projectiles & Lightning (71, 87, 72, 73)
// ---------------------------------------------------------------------------
struct Pe32AiBoltInput {
    Pe32AiCreatureMetrics caster;
    Pe32AiCreatureMetrics target;
    std::int32_t baseDamage = 0;
    std::int32_t netDamage = 0;       // Chain Lightning / Magic Sphere predicted net damage
    std::int32_t wizardHits = 0;      // Enemy wizards hit
    std::int32_t affordableHits = 0;  // Enemy wizards killable with current mana
    std::int32_t protectionPct = 50;  // IronSkin mitigation %
    bool targetProtected = false;
    bool targetPetrified = false;     // Exact 0x00445085 (+0xa0 == 1) shatter/zero gate
    std::int32_t petrifiedThreshold = 80; // SpellDef[46].Damage (0x006B9577)
    std::vector<Pe32AiCreatureMetrics> contextAllies;
    std::vector<Pe32AiCreatureMetrics> contextEnemies;
    Pe32AiGroupEvalContext ctx{};
    Pe32AiSpellCastCommon cast{};
};

Pe32AiSpellEvalResult pe32AiScoreFireball(
    const Pe32AiBoltInput& in, const Pe32AiSlotTable& table) noexcept;
Pe32AiSpellEvalResult pe32AiScoreChainLightning(
    const Pe32AiBoltInput& in, const Pe32AiSlotTable& table) noexcept;
Pe32AiSpellEvalResult pe32AiScoreLightning(
    const Pe32AiBoltInput& in, const Pe32AiSlotTable& table) noexcept;
// Exact Chaos.exe 0x00444d2a (owner_campaign_lightning.cpp::effectScore):
// scores Lightning (72) against a hostile Totem of Life (69) or Guardian (70).
Pe32AiSpellEvalResult pe32AiScoreLightningTotemEffect(
    bool isTotemOfLife,
    std::int32_t baseDamage,
    const std::vector<Pe32AiCreatureMetrics>& areaAllies,
    const std::vector<Pe32AiCreatureMetrics>& areaEnemies,
    const Pe32AiGroupEvalContext& ctx,
    const Pe32AiSpellCastCommon& cast,
    const Pe32AiSlotTable& table) noexcept;
Pe32AiSpellEvalResult pe32AiScoreMagicSphere(
    const Pe32AiBoltInput& in, const Pe32AiSlotTable& table) noexcept;

// ---------------------------------------------------------------------------
// 4. Fire / Bombardment / Area Damage / Terrain / Hazards (58,62/89,34,88,65,81,38,43,76,77,68,75,33,35)
// ---------------------------------------------------------------------------
struct Pe32AiAreaSpellInput {
    Pe32AiCreatureMetrics caster;
    std::optional<Pe32AiCreatureMetrics> primaryTarget;
    std::int32_t netImpact = 0;      // Exact PE32 forecast net damage/benefit
    std::int32_t wizardHits = 0;
    bool affordableWizardKill = false;
    std::int32_t distance = 0;
    bool pressured = false;
    bool knowsCure = false;          // Pestilence (65) +0.1 bonus
    std::int32_t maxMana = 100;
    std::vector<Pe32AiCreatureMetrics> affectedAllies;
    std::vector<Pe32AiCreatureMetrics> affectedEnemies;
    std::vector<Pe32AiCreatureMetrics> contextAllies;
    std::vector<Pe32AiCreatureMetrics> contextEnemies;
    Pe32AiGroupEvalContext ctx{};
    Pe32AiSpellCastCommon cast{};
};

Pe32AiSpellEvalResult pe32AiScoreFire(
    const Pe32AiAreaSpellInput& in, const Pe32AiSlotTable& table) noexcept;
Pe32AiSpellEvalResult pe32AiScoreSuperFireball(
    const Pe32AiAreaSpellInput& in, const Pe32AiSlotTable& table) noexcept;
Pe32AiSpellEvalResult pe32AiScoreBombardment(
    bool isMeteorShower, const Pe32AiAreaSpellInput& in, const Pe32AiSlotTable& table) noexcept;
Pe32AiSpellEvalResult pe32AiScorePestilence(
    const Pe32AiAreaSpellInput& in, const Pe32AiSlotTable& table) noexcept;
Pe32AiSpellEvalResult pe32AiScoreJudgement(
    const Pe32AiAreaSpellInput& in, const Pe32AiSlotTable& table) noexcept;
Pe32AiSpellEvalResult pe32AiScoreTerrainSpell(
    bool isBury, const Pe32AiAreaSpellInput& in, const Pe32AiSlotTable& table) noexcept;
Pe32AiSpellEvalResult pe32AiScoreMagicMist(
    const Pe32AiAreaSpellInput& in, const Pe32AiSlotTable& table) noexcept;
Pe32AiSpellEvalResult pe32AiScoreTerror(
    const Pe32AiAreaSpellInput& in, const Pe32AiSlotTable& table) noexcept;
Pe32AiSpellEvalResult pe32AiScoreSloth(
    const Pe32AiAreaSpellInput& in, const Pe32AiSlotTable& table) noexcept;
Pe32AiSpellEvalResult pe32AiScoreTornado(
    const Pe32AiAreaSpellInput& in, const Pe32AiSlotTable& table) noexcept;
Pe32AiSpellEvalResult pe32AiScoreEntangling(
    const Pe32AiAreaSpellInput& in, const Pe32AiSlotTable& table) noexcept;

// ---------------------------------------------------------------------------
// 5. Summoned Effects / Totems (69, 70, 91, 92)
// ---------------------------------------------------------------------------
enum class Pe32AiTotemSpellKind : std::uint8_t {
    totemOfLife = 69,
    guardian = 70,
    totemOfFear = 91,
    lorelei = 92,
};

struct Pe32AiTotemInput {
    Pe32AiTotemSpellKind kind = Pe32AiTotemSpellKind::guardian;
    bool regionalPlacement = true; // true = enemy cluster, false = owned cluster
    std::int32_t casterDanger = 0;
    std::int32_t totemHealingBenefit = 0; // Totem of Life (69) missing-HP/status sum
    std::int32_t maxMana = 100;
    bool overlapLorelei = false;
    bool overlapAlliedGuardian = false;
    bool overlapEnemyGuardian = false;
    bool overlapPestilence = false;
    bool hasFollowupSpell = false; // Lorelei knows 34/58/62/75/88
    bool pressured = false;
    std::vector<Pe32AiCreatureMetrics> affectedAllies;
    std::vector<Pe32AiCreatureMetrics> affectedEnemies;
    Pe32AiGroupEvalContext ctx{};
    Pe32AiSpellCastCommon cast{};
};
Pe32AiSpellEvalResult pe32AiScoreTotemEffect(
    const Pe32AiTotemInput& in, const Pe32AiSlotTable& table) noexcept;

// ---------------------------------------------------------------------------
// 6. Sacrifice & Illusion (79 Lucifer's Farewell, 60 Unsummon, 86 Illusion)
// ---------------------------------------------------------------------------
struct Pe32AiLucifersFarewellInput {
    Pe32AiCreatureMetrics target;
    std::int32_t baseDamage = 50;
    std::int32_t healthScale = 1; // target.health * healthScale added up to cap 150
    std::int32_t ironSkinPct = 50;
    std::vector<Pe32AiCreatureMetrics> collateralEnemies;
    std::vector<Pe32AiCreatureMetrics> collateralAllies;
    std::vector<Pe32AiCreatureMetrics> threats;
    Pe32AiGroupEvalContext ctx{};
    Pe32AiSpellCastCommon cast{};
};
Pe32AiSpellEvalResult pe32AiScoreLucifersFarewell(
    const Pe32AiLucifersFarewellInput& in, const Pe32AiSlotTable& table) noexcept;

struct Pe32AiUnsummonInput {
    std::int32_t maxMana = 100;
    std::int32_t casterDanger = 0;
    std::int32_t targetDistance = 0;
    bool targetHoldingOrIdle = false;
    std::vector<Pe32AiCreatureMetrics> ownedGroup;
    std::vector<Pe32AiCreatureMetrics> enemyGroup;
    Pe32AiGroupEvalContext ctx{};
    Pe32AiSpellCastCommon cast{};
};
Pe32AiSpellEvalResult pe32AiScoreUnsummon(
    const Pe32AiUnsummonInput& in, const Pe32AiSlotTable& table) noexcept;

struct Pe32AiIllusionInput {
    double creatureProfileScore = 0.0; // From 0x0040F1B0
    std::int32_t disenchantHostileCount = 0; // Hostile owners observed with SPELL_43 (0x0045E363)
    std::vector<Pe32AiCreatureMetrics> ownedGroup;
    std::vector<Pe32AiCreatureMetrics> enemyGroup;
    Pe32AiGroupEvalContext ctx{};
    Pe32AiSpellCastCommon cast{};
};
Pe32AiSpellEvalResult pe32AiScoreIllusion(
    const Pe32AiIllusionInput& in, const Pe32AiSlotTable& table) noexcept;

// ---------------------------------------------------------------------------
// 7. PE32 Brain1 Bounded Dijkstra Stand-Search (0x0042ED60, 0x0040B130, 0x0040B280)
// ---------------------------------------------------------------------------
// Finds the lowest-travel-cost walkable stand cell from which a wizard can cast
// a spell (range + LOS/clear-shot check), matching Chaos.exe 0x0042ED60's
// expansion-budgeted Dijkstra search with deterministic tie-breaking.
struct Pe32AiStandNeighbor {
    Pe32AiGridCell cell{};
    std::int32_t stepCost = 10; // 10 orthogonal, 14 diagonal (matching 0x0042ED60)
};

struct Pe32AiStandSearchInput {
    Pe32AiGridCell start{};
    std::int32_t mapWidth = 0;
    std::int32_t mapHeight = 0;
    std::int32_t mapDepth = 0;
    std::int32_t maxExpansions = 50;  // PE32 standGrant: 25 (Sphere), 50 (default), 100 (Fireball/Lure)
    std::int32_t maxRadiusTiles = 6;  // Bounded local search envelope around start
    std::int32_t motionSpeed = 720;   // Creature movement speed for travel-tick conversion
    bool wrapXY = true;
};

struct Pe32AiStandOpenNode {
    std::int32_t cost = 0;
    std::uint64_t seq = 0u;
    std::uint64_t key = 0u;
    Pe32AiGridCell cell{};
    bool operator>(const Pe32AiStandOpenNode& o) const noexcept {
        if (cost != o.cost)
            return cost > o.cost;
        return seq > o.seq;
    }
};

struct Pe32AiStandNodeRecord {
    std::int32_t cost = std::numeric_limits<std::int32_t>::max();
    Pe32AiGridCell cell{};
    std::uint64_t predecessor = 0u;
    bool hasPredecessor = false;
};

// Exact Chaos.exe 0x0042ED60 multi-tick resumable stand-search context.
struct Pe32AiStandSearchState {
    bool initialized = false;
    Pe32AiGridCell start{};
    std::uint64_t startKey = 0u;
    std::int32_t mapWidth = 0;
    std::int32_t mapHeight = 0;
    std::int32_t mapDepth = 0;
    std::int32_t maxRadiusTiles = 6;
    std::int32_t motionSpeed = 720;
    bool wrapXY = true;
    std::priority_queue<Pe32AiStandOpenNode, std::vector<Pe32AiStandOpenNode>,
                        std::greater<Pe32AiStandOpenNode>>
        open;
    std::unordered_map<std::uint64_t, Pe32AiStandNodeRecord> records;
    std::uint64_t nextSeq = 0u;
    bool hasBest = false;
    std::int32_t bestCost = std::numeric_limits<std::int32_t>::max();
    std::uint64_t bestKey = 0u;
    Pe32AiGridCell bestCell{};
    std::int32_t totalExpanded = 0;

    void reset() noexcept {
        initialized = false;
        start = {};
        startKey = 0u;
        while (!open.empty())
            open.pop();
        records.clear();
        nextSeq = 0u;
        hasBest = false;
        bestCost = std::numeric_limits<std::int32_t>::max();
        bestKey = 0u;
        bestCell = {};
        totalExpanded = 0;
    }
};

struct Pe32AiStandSearchResult {
    bool found = false;
    bool paused = false; // Exact 0x0042EF50 -> 0x0042F1B4 budget pause without popping top
    Pe32AiGridCell stand{};
    std::int32_t travelCost = 0;
    std::int32_t travelTicks = 0;
    std::int32_t expanded = 0;
    std::vector<Pe32AiGridCell> path; // Reconstructed path start -> stand (0x0042F127..0x0042F1B2)
};

using Pe32AiStandCanCastFn = std::function<bool(Pe32AiGridCell stand)>;
using Pe32AiStandNeighborsFn =
    std::function<void(Pe32AiGridCell from, std::vector<Pe32AiStandNeighbor>& out)>;
using Pe32AiStandRandomFn = std::function<std::uint32_t()>;

// Exact Chaos.exe 0x0042ED60 (SpellStandSearch::Advance):
//   - G01 (0x0042ED70): init vs resume via state.initialized
//   - G02 (0x0042EE59): start-cell fast castable check (bestCost = 0)
//   - G03 (0x0042EE8C): open.top().cost < bestCost optimality bound
//   - G04 (0x0042EF50): budget <= 0 after expand pauses WITHOUT popping open.top()
//   - G05 (0x0042EF77): R250 (rng() & 0x7fffffff) % n swap-pop neighbor shuffle
//   - G06 (0x0042F01B): strict < Dijkstra relaxation with predecessor tracking
//   - G07 (0x0042F077): relaxation-time canCastFrom + predecessor path reconstruction
Pe32AiStandSearchResult pe32AiAdvanceSpellCastStand(
    Pe32AiStandSearchState& state,
    const Pe32AiStandSearchInput& in,
    std::int32_t& budget,
    const Pe32AiStandCanCastFn& canCastFrom,
    const Pe32AiStandNeighborsFn& expandNeighbors,
    const Pe32AiStandRandomFn& nextRandom = {});

Pe32AiStandSearchResult pe32AiFindSpellCastStand(
    const Pe32AiStandSearchInput& in,
    const Pe32AiStandCanCastFn& canCastFrom,
    const Pe32AiStandNeighborsFn& expandNeighbors,
    const Pe32AiStandRandomFn& nextRandom = {});

// ---------------------------------------------------------------------------
// 8. PE32 Brain1 Kind 59 Mana Reserve (vtable 0x005C550C, factory[52]:
//    Prepare=0x0044A0A0, Next=0x0044A160, Save=0x0044A3B0,
//    Lifetime=0x0044A3C0 [40], Execute=0x0044A3D0 [return 1])
// ---------------------------------------------------------------------------
// Competes as a "conserve mana" baseline score against brain1 spell candidates.
struct Pe32AiManaReserveInput {
    std::int32_t manaFp8 = 0;            // Current fixed-point (<< 8) wizard mana
    std::int32_t manaSpritesReserve = 0; // Sum of available inventory kind-0x13 magnitudes
    std::int32_t maximumMana = 0;        // Wizard maximum mana (whole units)
    std::int32_t activeProducers = 0;    // Active PoP/mana producers for caster's owner
    std::int32_t producerRate = 1;       // Regeneration rate per producer
    bool pressured = false;              // True when wizard is under direct threat
    std::int32_t summonCount = 0;        // Current owned combat creatures
    std::int32_t summonLimit = 0;        // Wizard ControlLimit
    std::int32_t dangerTotal = 0;        // Regional danger numerator (penaltyNumerator)
    std::int32_t deductionTotal = 0;     // Regional danger denominator (penaltySamples)
};

double pe32AiScoreManaReserve(const Pe32AiManaReserveInput& in) noexcept;

// ---------------------------------------------------------------------------
// 9. PE32 Brain1 27-Offset 3D Totem/Hazard Cell Finder (0x00412FC0)
// ---------------------------------------------------------------------------
// Called by Tasks 32 (Pestilence), 34 (Totem of Life), 35 (Guardian),
// 55 (Totem of Fear), and 56 (Lorelei). Steps 1 tile toward caster with
// toroidal wrap, chooses spell headroom (6 or 7), and probes up to 27 (0x1b)
// 3D offsets from 0x005E1780 for an unoccupied, placeable cell with clear headroom.
inline constexpr std::uint8_t kPe32AiTotemPlaceableFlag = 0x08u; // TTD+0xb0 bit 3

// Exact 0x00413067..0x00413094 switch (0x004132B0/0x004132BC):
//   65 (Pestilence), 70 (Guardian), 92 (Lorelei) -> 7
//   69 (Totem of Life), 91 (Totem of Fear)       -> 6
std::int32_t pe32AiTotemHazardHeadroom(std::uint32_t spellId) noexcept;

struct Pe32AiTotemCellInfo {
    std::uint16_t tileId = 0;
    std::uint16_t creatureOccupant = 0xffffu; // cell+0x4
    std::uint16_t itemOccupant = 0xffffu;     // cell+0x6
    std::uint8_t flagsB0 = 0;                 // TTD+0xb0
    std::int32_t classification94 = 0;        // TTD+0x94
};

struct Pe32AiTotemCellResult {
    bool found = false;
    Pe32AiGridCell baseCell{};
    std::int32_t topZ = 0;           // Exact 0x0041328d: baseZ + headroom - 1
    std::uint32_t offsetIndex = 0;   // 0..26 (0 = stepped target, 1..26 = 0x005E1780[i])
};

using Pe32AiTotemCellProbe =
    std::function<Pe32AiTotemCellInfo(std::int32_t x, std::int32_t y, std::int32_t z)>;

Pe32AiTotemCellResult pe32AiFindTotemHazardCell(
    Pe32AiGridCell casterCell,
    Pe32AiGridCell targetCell,
    std::uint32_t spellId,
    Pe32AiGridCell mapDims,
    bool wrapToroidal,
    const Pe32AiTotemCellProbe& probeCell);

// ---------------------------------------------------------------------------
// 10. PE32 Brain1 Tactical AI Observation-Group Collectors
//     (0x00419920 + 0x00410500, 0x00411E70, 0x00410860, 0x004121C0,
//      0x00410BC0, 0x00411790, 0x00412CC0)
// ---------------------------------------------------------------------------
// Exact 0x00419920 -> 0x0040A6B0 toroidal 3D squared distance check:
//   (((dx<<5)^2 + (dy<<5)^2 + (dz<<4)^2) >> 10) <= rangeTiles^2.
bool pe32AiWithinTileDistance3D(Pe32AiGridCell a,
                                Pe32AiGridCell b,
                                std::int32_t rangeTiles,
                                std::int32_t mapWidth,
                                std::int32_t mapHeight,
                                bool wrapToroidal = true) noexcept;

enum class Pe32AiObsZMode : std::uint8_t {
    baseZ = 0,       // z (0x00410500 Lure, 0x00410860 Magic Mist)
    halfHeightZ = 1, // z + height/2 (0x00410BC0 Terror)
    topHeadZ = 2,    // z + height - 1 (0x00411790 Guardian / Totem of Life)
};

struct Pe32AiObsGroupFilter {
    bool wantAllies = false;
    bool strictOwnedOnly = false;   // 0x411ab0/411be0/411d20/412500/411e70/4121c0/412cc0: +0x174 == queryOwner
    bool requireVisibleWhenStrictOwned = false; // 0x411e70/4121c0/412cc0 check visible[owner] != 0 AND owner == queryOwner
    bool ignoreDistance = false;    // 0x40f9e0: global scan without 3D distance cutoff
    bool excludeWizards = false;
    bool excludeHermes = false;     // 0x40f9e0: +0xa8 != 0x1b (27)
    bool excludeTargetSelf = false;
    bool excludeBehavior6 = false;  // +0x5ec == 6 (Lure)
    bool excludeFlag784 = false;    // +0x784 != 0 (Lure)
    bool excludeFlag798 = false;    // +0x798 != 0 (Lure, Terror, 0x410220 non-levitating)
    bool excludeFlagDE3 = false;    // +0xde3 != 0 (Terror)
    bool requireOpenSky = false;    // 0x4100b0/411be0 -> 0x00522610 (Lightning/Meteor/Hail)
    bool requireUndead = false;     // 0x410ea0/412500: +0xf8 != 0 (Bury)
    bool excludeUndead = false;     // 0x410390/411d20: +0xf8 == 0 (Pestilence)
    bool requireLos = false;        // 0x004E3660 == 0 (Lure, Magic Mist, Guardian/TotemOfLife)
    bool elevateAimLosZ = false;    // Magic Mist: min(aim.z + 1, mapZ - 1)
    std::int32_t aimLosZOffset = 0; // Lure (0x410500/0x411e70): target head offset (target.height - 1)
    bool useCandidateViewRangeLos = false; // Lure: CreatureDef[cand.species].VIEW_RANGE << 5
    Pe32AiObsZMode distanceZMode = Pe32AiObsZMode::baseZ;
};

// Exact preset filters matching the 7 Section-B + 10 Group-4 PE32 observation-group collectors:
Pe32AiObsGroupFilter pe32AiObsFilterForLure(bool wantAllies) noexcept;       // 0x410500 / 0x411e70
Pe32AiObsGroupFilter pe32AiObsFilterForMagicMist(bool wantAllies) noexcept;  // 0x410860 / 0x4121c0
Pe32AiObsGroupFilter pe32AiObsFilterForTerror() noexcept;                    // 0x410bc0
Pe32AiObsGroupFilter pe32AiObsFilterForTotem(bool wantAllies) noexcept;      // 0x411790 / 0x412cc0
Pe32AiObsGroupFilter pe32AiObsFilterForHostilesExcludingHermes() noexcept;   // 0x40f9e0
Pe32AiObsGroupFilter pe32AiObsFilterForHostilesIn3DRange() noexcept;         // 0x40ff50
Pe32AiObsGroupFilter pe32AiObsFilterForOpenSky(bool strictOwned) noexcept;   // 0x4100b0 / 0x411be0
Pe32AiObsGroupFilter pe32AiObsFilterForNonLevitatingHostiles() noexcept;     // 0x410220
Pe32AiObsGroupFilter pe32AiObsFilterForPestilence(bool strictOwned) noexcept;// 0x410390 / 0x411d20
Pe32AiObsGroupFilter pe32AiObsFilterForBury(bool strictOwned) noexcept;      // 0x410ea0 / 0x412500
Pe32AiObsGroupFilter pe32AiObsFilterForStrictOwnedIn3DRange() noexcept;      // 0x411ab0

struct Pe32AiObsCandidateState {
    bool alive = false;
    bool visibleToOwner = false;
    bool isAlliedToOwner = false;
    bool isStrictOwnedByOwner = false;
    bool isSameAsTarget = false;
    bool isWizard = false;
    bool isHermes = false;
    bool isUndead = false;
    bool hasOpenSky = true;
    bool hasBehavior6 = false;
    bool hasFlag784 = false;
    bool hasFlag798 = false;
    bool hasFlagDE3 = false;
    std::int32_t creatureHeight = 1;
    Pe32AiGridCell position{};
};

// Exact 0x00522610 open-sky predicate used by 0x004100b0 / 0x00411be0:
// verifies every cell above head [pos.z + height .. mapDepth - 1] has
// tileId == 0 && creatureOccupant == 0xFFFF.
bool pe32AiHasOpenSky(
    Pe32AiGridCell position,
    std::int32_t creatureHeight,
    std::int32_t mapDepth,
    const Pe32AiTotemCellProbe& probeCell);

// Returns true iff candidate passes all filters of the matching PE32 collector,
// invoking hasClearLos(originLosCell, candHeadCell) only when requireLos is true.
bool pe32AiMatchesObsGroupFilter(
    const Pe32AiObsGroupFilter& filter,
    const Pe32AiObsCandidateState& cand,
    Pe32AiGridCell aimCell,
    std::int32_t rangeTiles,
    Pe32AiGridCell mapDims,
    bool wrapToroidal,
    const std::function<bool(Pe32AiGridCell fromCell, Pe32AiGridCell toCell)>& hasClearLos = {});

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
