#pragma once
#include "pe32_progression_rules.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace mnm::game {

// Exact static PE32 combat damage, armour mitigation, hyperbolic spell resistance,
// creature XP/Lord/King promotion, mana economy, AI behavioral matrix, and core
// spell family formulas recovered from No-CD Chaos.exe (40209ca7).
//
// References:
//   - research/runtime/pe32-combat-spell-rank-formulas.md
//   - research/runtime/pe32-ai-mana-formulas.md
//   - research/runtime/pe32-spell-effect-families.md
//
// Scope: pure-native C++17 static formula library with zero Qt, Wine, or PE32
// hook dependencies. Live runtime equivalence claims remain separate gates.

// ---------------------------------------------------------------------------
// 1. [COMBAT_MODIFIERS] Fixed-Point Loader & Melee / Ranged Combat Formulas
// ---------------------------------------------------------------------------

// Exact 0x004e57c2..0x004e5979 clamp [0, 500] and (val * 5) / 2 conversion to 1/256th fp.
std::int32_t pe32ScaleCombatModifierFp256(std::int32_t percent);

struct Pe32CombatModifiers {
    std::array<std::int32_t, 8> relativeFacingFp{0, 0, 25, 62, 125, 62, 25, 0};
    std::int32_t relativeHeightFp = 62;
    std::int32_t impetusFp = 125;

    bool operator==(const Pe32CombatModifiers& o) const {
        return relativeFacingFp == o.relativeFacingFp &&
               relativeHeightFp == o.relativeHeightFp &&
               impetusFp == o.impetusFp;
    }
    bool operator!=(const Pe32CombatModifiers& o) const { return !(*this == o); }
};

Pe32CombatModifiers canonicalPe32CombatModifiers();
Pe32CombatModifiers parsePe32CombatModifiersFromChaosCfg(std::string_view iniText);

// Exact 0x0050c50a..0x0050c5b6 4-tier piecewise-linear charge impetus modifier.
std::int32_t pe32ChargeImpetusFp256(std::int32_t chargeSpeed,
                                    std::int32_t impetusFp256 = 125);

struct Pe32MeleeDamageInput {
    std::int32_t baseHth = 0;
    // Exact Chaos.exe Creature+0xf8 (CreatureDef+0x58 IsUndead; 0x0050c439..0x0050c46e):
    // living attacker (0) hitting undead defender (!= 0) divides base HTH by 3.
    bool attackerUndead = false;
    bool defenderUndead = false;
    std::int32_t meleeBonusPct = 0;
    bool berserk = false;
    std::int32_t heightCmp = 0; // >0 attacker higher, <0 lower, 0 equal
    std::uint32_t facingSector = 0; // 0..7
    bool charging = false;
    std::int32_t chargeSpeed = 0;
    bool targetVulnerable = false;
    std::uint32_t attackerRank = 0; // 0=normal, 1=Lord, 2=King
    bool attackerGiant = false;
};

// Exact 0x0050c439..0x0050c693 melee hit damage formula.
// roll0To256 is ((prng & 0x7fffffff) % 257).
std::int32_t pe32ComputeMeleeDamage(
    const Pe32MeleeDamageInput& input,
    std::int32_t roll0To256,
    const Pe32CombatModifiers& modifiers = canonicalPe32CombatModifiers(),
    const Pe32ManaSystemRules& rankRules = canonicalPe32ManaSystemRules());

std::int32_t pe32ComputeMeleeDamageFromPrng(
    const Pe32MeleeDamageInput& input,
    std::uint32_t rawPrngWord,
    const Pe32CombatModifiers& modifiers = canonicalPe32CombatModifiers(),
    const Pe32ManaSystemRules& rankRules = canonicalPe32ManaSystemRules());

struct Pe32MeleeStunResult {
    bool triggered = false;
    std::int32_t margin = 0; // roll - stunChance
    std::uint32_t durationFrames = 0; // 20..39 when triggered
};

// Exact 0x0050c77e..0x0050c832 melee stun check (roll <= stunChance, duration 20 + roll%20).
Pe32MeleeStunResult pe32EvaluateMeleeStun(std::int32_t stunChance,
                                          std::uint32_t stunRollPrngWord,
                                          std::uint32_t durationPrngWord);

struct Pe32RangedDamageInput {
    std::int32_t baseLrc = 0;
    // Chaos.exe 0x00515cff..0x00515d36: tests Creature+0xf8 (IsUndead).
    // Living attacker (!attackerUndead) vs Undead defender (defenderUndead) divides LRC by 3.
    bool attackerUndead = false;
    bool defenderUndead = false;
    std::uint32_t attackerRank = 0; // 0=normal, 1=Lord, 2=King
};

// Exact 0x00515d05..0x00515dc0 ranged (LRC) damage formula.
std::int32_t pe32ComputeRangedDamage(
    const Pe32RangedDamageInput& input,
    std::uint32_t roll0To256,
    const Pe32ManaSystemRules& rankRules = canonicalPe32ManaSystemRules());

std::int32_t pe32ComputeRangedDamageFromPrng(
    const Pe32RangedDamageInput& input,
    std::uint32_t rawPrngWord,
    const Pe32ManaSystemRules& rankRules = canonicalPe32ManaSystemRules());

// Exact 0x00515ae9 / 0x00515c42 ranged illusion disbelief check:
// disbelieved iff ((rawPrngWord & 0x7fffffff) % 100) + (fineDist3D / 4) < (100 * IT) / (IT + illusionStrength).
bool pe32EvaluateRangedIllusionDisbelief(
    std::uint32_t rawPrngWord,
    std::int32_t fineDist3D,
    std::int32_t observerIntelligence,
    std::int32_t illusionSpellStrength);

// ---------------------------------------------------------------------------
// 2. ApplyDamage Mitigation (Iron Skin + Giant Growth) & Hyperbolic Resist
// ---------------------------------------------------------------------------

struct Pe32DamageMitigationResult {
    std::int32_t finalDamage = 0;
    std::int32_t ironSkinAbsorbed = 0;
};

// Exact 0x00514860..0x005148de ApplyDamage mitigation:
//   - Invulnerable or damage <= 0 -> {0, 0}
//   - Iron Skin (SPELL_74, default SpellStrength = 66):
//       remaining = (damage * (100 - strength)) / 100  (unsigned trunc; 0 returns no HP loss)
//   - Giant Growth:
//       damage = pe32DivTrunc(damage, 4)
Pe32DamageMitigationResult pe32ApplyDamageMitigation(
    std::int32_t damage,
    bool ironSkinActive,
    std::int32_t ironSkinStrength = 66,
    bool defenderGiant = false,
    bool invulnerable = false);

// Exact 0x0048bac8..0x0048bad8 hyperbolic resistance chance: floor((S * 100) / (S + R)).
std::uint32_t pe32SpellResistChancePct(std::uint32_t spellStrength,
                                       std::uint32_t targetResistance);

// Exact 0x0048ba74..0x0048bada spell resistance check:
//   - If none of doMR/doIT/doBR is set -> unconditional true
//   - Else roll = (rawPrngWord & 0x7fffffff) % 100; lands iff roll < chancePct.
bool pe32SpellLands(std::uint32_t roll0To99,
                    std::uint32_t spellStrength,
                    std::uint32_t targetResistance,
                    bool doMRCheck = true,
                    bool doITCheck = false,
                    bool doBRCheck = false);

bool pe32SpellLandsFromPrng(std::uint32_t rawPrngWord,
                            std::uint32_t spellStrength,
                            std::uint32_t targetResistance,
                            bool doMRCheck = true,
                            bool doITCheck = false,
                            bool doBRCheck = false);

// ---------------------------------------------------------------------------
// 3. Creature XP & Lord / King Promotion (0x00514e40..0x00515087)
// ---------------------------------------------------------------------------

struct Pe32SpeciesRankThresholds {
    std::int32_t lordXp = 0; // atoi-truncated LordExperienceLevel from creature.cfg
    std::int32_t kingXp = 0; // atoi-truncated KingExperienceLevel from creature.cfg
};

// Parses CREATURE_0..CREATURE_27 LordExperienceLevel/KingExperienceLevel using
// exact atoi integer truncation (e.g. "176.5" -> 176).
std::array<Pe32SpeciesRankThresholds, 28>
parsePe32SpeciesRankThresholdsFromCreatureCfg(std::string_view iniText);

// Exact 0x00514e45..0x00514fb8 creature rank promotion check (strict >, unique King per species).
bool pe32IsRankEligibleSpecies(std::uint32_t speciesId);

std::uint32_t pe32PromoteCreatureRank(
    std::uint32_t currentRank,
    std::int32_t newXp,
    std::int32_t lordXpThreshold,
    std::int32_t kingXpThreshold,
    bool speciesKingAlreadyExists = false,
    std::uint32_t speciesId = 1u,
    bool alive = true);

// ---------------------------------------------------------------------------
// 4. Mana Economy, World Balance & AI Behavioral Matrices
// ---------------------------------------------------------------------------

constexpr std::uint32_t kPe32ManaSpriteObjectId = 19u; // 0x13

// Exact 0x00507f00..0x00507f3a 24.8 fixed-point AddMana clamp to [0, maxManaWhole << 8].
std::uint32_t pe32AddManaFp8(std::int32_t currentFp8,
                             std::int32_t deltaFp8,
                             std::uint32_t maxManaWhole);

// Exact 0x005080e9..0x0050812d per-frame AI perceived-enemy-mana step: (ManaRecovery << 8) / ManaRecoveryDelay.
// In Chaos.exe (0x00508040..0x0050824a) this updates this->0xe2b[other] for rival wizards observed
// on a Place of Power (skipping self); real wizard mana (+0xe8) has no passive per-frame regen.
std::int32_t pe32SmoothManaRegenStepFp8(
    const Pe32ManaSystemRules& rules = canonicalPe32ManaSystemRules());

// Exact 0x00509fb0..0x0050a035 Place of Power periodic pulse per occupied site: ManaRecovery << 8.
std::uint32_t pe32PowerPointPulseFp8(
    const Pe32ManaSystemRules& rules = canonicalPe32ManaSystemRules());

struct Pe32ManaInventorySlot {
    std::uint32_t objectId = 0;
    std::uint32_t amount = 0;
    bool active = false;
};

// Exact 0x0050812f..0x0050815a effective mana including active Mana Sprite (0x13) slots (max 42).
std::uint32_t pe32EffectiveManaWithSpritesFp8(
    std::uint32_t baseManaFp8,
    const std::vector<Pe32ManaInventorySlot>& inventorySlots);

// Exact 0x00509dd0 (114 B, called by 0x005097b0 @ 0x005097bd):
// Wizard::CountUniqueActiveSpellsPlusBase deduplicates active spell IDs across
// all 42 (0x2a) spellbook slots (+0x17c, stride 0x18, +0x00=spellId, +0x14=active),
// adds baseCount ([+0x56c]), and caps unsigned at 26 (0x1a).
constexpr std::size_t kPe32WizardSpellbookSlotCount = 42u;
constexpr std::uint32_t kPe32WizardMaxUniqueSpellCount = 26u;

struct Pe32WizardSpellbookSlot {
    std::uint32_t spellId = 0u; // slot + 0x00
    bool active = false;        // slot + 0x14 != 0
};

std::uint32_t pe32WizardCountUniqueActiveSpellsPlusBase(
    const std::vector<Pe32WizardSpellbookSlot>& slots,
    std::uint32_t baseCount = 0u) noexcept;

// Exact 0x00509911..0x00509a9c (Creature::AddInventoryItem Grimoire chapter 6/7
// routing & 20-entry notification queue):
// - objectId < 97 (0x61): chapter 7, with switch 0x5099f8 remapping grouped IDs
//   (0..4 -> 1, 28..49 -> 28, 51..52 -> 51, 53..56 -> 53, 62..84 -> 62).
// - objectId in {120..122} (0x78..0x7a): chapter 7, section = objectId.
// - objectId in [97..119]: chapter 6, section = objectId - 96 (0x60).
// Valid iff 0 <= chapter < 10 && 0 <= section < 124 (0x7c).
constexpr std::size_t kPe32GrimoireDiscoveryQueueCap = 20u; // 0x14
constexpr std::uint32_t kPe32SoundInventoryPickup = 0x322u; // 802

struct Pe32GrimoireDiscoveryEntry {
    std::uint32_t chapter = 0u;
    std::uint32_t section = 0u;
    bool valid = false;
};

Pe32GrimoireDiscoveryEntry pe32GrimoireDiscoveryForObjectId(
    std::uint32_t objectId) noexcept;

// Exact 0x00509b60 (88 B, called by 0x00592780 @ 0x00592dda Wizard::Init):
// Wizard::AddBaseSpell ignores excluded IDs {0, 24 (0x18), 25 (0x19), 26 (0x1a)},
// appends up to 30 (0x1e) base spell IDs into [+0x570 + 4*count] incrementing
// [+0x56c], and marks SpellDef[spellId].ownerKnown[owner][owner] = 1 at
// 0x006b13ed + spellId * 0x2d1 + owner * 36.
constexpr std::size_t kPe32WizardMaxBaseSpells = 30u; // 0x1e
constexpr std::uint32_t kPe32SpellDefStrideBytes = 0x2d1u; // 721
constexpr std::uint32_t kPe32SpellDefOwnerKnownDiagStride = 36u; // 9 * 4

struct Pe32WizardAddBaseSpellResult {
    bool added = false;
    std::size_t newBaseSpellCount = 0u;
    bool markedOwnerKnownDiagonal = false;
    std::uint32_t spellDefKnownByteOffset = 0u;
};

Pe32WizardAddBaseSpellResult pe32WizardAddBaseSpell(
    std::vector<std::uint32_t>& baseSpells,
    std::uint32_t spellId,
    std::uint32_t ownerIdx = 0u);

// Exact 0x0051e5c0..0x0051e6bd AI ceiling-period frames-to-afford estimator.
// Returns INT32_MAX when occupiedPowerPoints == 0 and deficitFp8 > 0.
std::int32_t pe32EstimateManaAffordFrames(
    std::int32_t deficitFp8,
    std::uint32_t occupiedPowerPoints,
    const Pe32ManaSystemRules& rules = canonicalPe32ManaSystemRules());

// Exact 0x0057bd11..0x0057bd48 g_worldBalance update (0=LAW subtracts, 1=NEUTRAL, 2=CHAOS adds).
// Note: write-only in Chaos.exe (40209ca7); no runtime reader alters cast chance/cost/strength.
std::int32_t pe32UpdateWorldBalance(std::int32_t currentBalance,
                                    std::uint32_t spellAlignment,
                                    std::int32_t balanceAmount);

// Exact [PERSONALITY] defaults (0x005e18c4..0x005e18e4, copied at 0x005923b8).
struct Pe32PersonalityDefaults {
    std::int32_t aggressiveAttack = 100;
    std::int32_t cautiousAttack = 0;
    std::int32_t occupyPowerPoint = 120;
    std::int32_t collectMana = 120;
    std::int32_t evadeDetection = 0;
    std::int32_t scout = 90;
    std::int32_t retreat = 100;
    std::int32_t collectFood = 90;
    std::int32_t protectWizard = 90;

    bool operator==(const Pe32PersonalityDefaults& o) const {
        return aggressiveAttack == o.aggressiveAttack &&
               cautiousAttack == o.cautiousAttack &&
               occupyPowerPoint == o.occupyPowerPoint &&
               collectMana == o.collectMana &&
               evadeDetection == o.evadeDetection &&
               scout == o.scout &&
               retreat == o.retreat &&
               collectFood == o.collectFood &&
               protectWizard == o.protectWizard;
    }
    bool operator!=(const Pe32PersonalityDefaults& o) const { return !(*this == o); }
};

Pe32PersonalityDefaults canonicalPe32PersonalityDefaults();
Pe32PersonalityDefaults parsePe32PersonalityDefaultsFromChaosCfg(std::string_view iniText);

// Exact 0x00592170 WizardProfile::InitDefault (734 B):
// Validates non-null name, sets maxHealth = 400 (0x190), maxMana, id84 = -1,
// flag08, active = 1, splits spells [0..91] (excluding {0, 24, 25, 26} and
// manaCost == 0) into creature (< 28) vs non-creature (>= 28) pools, re-seeds
// a local PE32 R250 (0x54e170 / 0x54e200) with `seed`, drafts `numSpells` via
// 50/50 parity pool selection + swap-pop without replacement, raises maxMana
// per 0x00592385..0x0059239d, and copies the 9 [PERSONALITY] defaults.
inline constexpr std::size_t kPe32DefaultWizardSpellCount = 92u; // 0x5c
inline constexpr std::uint32_t kPe32DefaultWizardCreatureSplit = 28u; // 0x1c
inline constexpr std::int32_t kPe32DefaultWizardInitialHealth = 400; // 0x190

struct Pe32DefaultWizardProfile {
    bool active = false;            // +0x00
    std::int32_t flag08 = 0;        // +0x08
    std::string name;               // +0x0c
    std::uint32_t maxMana = 0u;     // +0x3c
    std::int32_t maxHealth = 0;     // +0x40 (400 on init)
    std::int32_t id84 = -1;         // +0x84
    Pe32PersonalityDefaults personality{}; // +0x60..+0x80
    std::vector<std::uint32_t> draftedSpells; // appended via +0x926 (0x590310)
};

// INTENTIONAL NATIVE FIX (RBF-03, see docs/retail-bug-fixes.md):
// When strictPe32SwapPopBug=false (native default), raises maxMana monotonically
// against the actually drafted spell's mana cost rather than the post-swap-pop
// tail element (0x00592385..0x0059239d bug).
bool pe32InitDefaultWizardProfile(
    const char* name,
    std::int32_t flag08,
    std::uint32_t initialMaxMana,
    std::int32_t numSpells,
    std::uint32_t seed,
    const std::array<std::uint32_t, kPe32DefaultWizardSpellCount>& spellManaCosts,
    Pe32DefaultWizardProfile& outProfile,
    const Pe32PersonalityDefaults& personality = canonicalPe32PersonalityDefaults(),
    bool strictPe32SwapPopBug = false);

// ---------------------------------------------------------------------------
// 6. Wave 5 & >= 2 KB Training Feedback Ratio & Install/Debug Config
//    - 0x00428b40 G08 OwnerBrain::StepActiveTasks 0x477040 training ratio (#056)
//    - 0x004e4270 G01/G02/G07 Install Type.cfg & [DEBUG] AI_timesystem parser (>=2KB #02)
// ---------------------------------------------------------------------------

// Exact 0x00428c54..0x00428cf7 OwnerBrain::StepActiveTasks 0x477040 training bucket:
//   ratio = (((ownProgress + 1) / (ownTotal + 1)) * (baseWeight + 0.001)) / (wizardRatio + 0.001)
//   Buckets against [0x5c5348] = {0.58f, 1.71f}:
//     ratio <= 0.58f -> 0, ratio <= 1.71f -> 1, else -> 2.
struct Pe32OwnerTaskTrainingFeedback {
    bool emitFeedback = false;
    float ratio = 0.0f;
    std::int32_t bucket = 0; // 0, 1, or 2
};

Pe32OwnerTaskTrainingFeedback pe32ComputeOwnerTaskTrainingBucket(
    bool sourceHasTrainingFlag,
    std::int32_t trainingModelId,
    bool wizardFound,
    std::int32_t wizardNum,
    std::int32_t wizardDenom,
    std::int32_t ownProgress,
    std::int32_t ownTotal,
    float baseWeight) noexcept;

// Exact 0x004e454d..0x004e4563 Install Type.cfg & 0x004e5590 [DEBUG] AI_timesystem loaders.
struct Pe32InstallTypeConfig {
    bool hasInstallTypeKey = false;
    bool fullInstall = false;
    std::string rawInstallType;
};

Pe32InstallTypeConfig parsePe32InstallTypeConfig(std::string_view iniText);

enum class Pe32AiTimeSystem : std::uint8_t {
    NotionalTime = 0, // [0x6e1f64] = 0 (count-based deterministic budget)
    RealTime = 1,     // [0x6e1f64] = 1 (rdtsc wall-clock budget)
};

struct Pe32AiDebugConfig {
    Pe32AiTimeSystem timeSystem = Pe32AiTimeSystem::NotionalTime;
    std::int32_t aiTimeLimit = 0;
    std::int32_t aiDivPlan = 1;
    std::int32_t aiDivExec = 1;
};

Pe32AiDebugConfig parsePe32AiDebugConfigFromChaosCfg(std::string_view iniText);

// Exact 0x005168ae..0x005168c5 27-case species switch: returns false for
// species {0, 15, 17, 22, 24, 25, 26} and out-of-range (> 26).
bool pe32AiCanSpeciesTaunt(std::uint32_t speciesId);

// Exact 0x005168a5 upfront idle-gesture taunt gate: ((prng & 0x7fffffff) % 100) <= 10 (11%).
bool pe32AiRollTauntGate(std::uint32_t rawPrngWord);

// Exact 0x00516a10..0x00516a69 Taunt_Matrix distance & candidate maximization score:
// Returns -1 when distance > 2 * tauntVal; otherwise returns 4 * tauntVal + ((prng & 0x7fffffff) % 50).
// Chaos.exe initializes bestScore = -1 (0x0051681a) and picks strictly score > bestScore.
std::int32_t pe32AiTauntCandidateScore(std::int32_t distance,
                                       std::int32_t tauntVal,
                                       std::uint32_t rawPrngWord);

// Convenience predicate matching 0x00516a10..0x00516a69: true iff candidate score > -1.
bool pe32AiShouldTaunt(std::int32_t distance,
                       std::int32_t tauntVal,
                       std::uint32_t rawPrngWord);

// Exact 0x00518914..0x0051895f Assist_Matrix + FearHate_Matrix distance threshold.
std::int32_t pe32AiAssistDistanceThreshold(std::int32_t assistVal,
                                           std::int32_t fearHateVal,
                                           std::int32_t currentHp,
                                           std::int32_t maxHp,
                                           bool berserk = false);

enum class Pe32LrcResponseMode : std::uint8_t {
    ignore = 0,
    engage = 1,
    flee = 2,
};

// Exact 0x005194e6..0x0051953e ResponsetoLRC_Matrix HP decile & flee/engage response.
Pe32LrcResponseMode pe32AiLrcResponseMode(std::int32_t responseVal,
                                          std::uint32_t currentHp,
                                          std::uint32_t maxHp,
                                          bool canEngage = true);

// Exact 0x0051751b..0x00517525 Evasion_Matrix check (roll <= evasionVal).
bool pe32AiEvasionSucceeds(std::int32_t roll, std::int32_t evasionVal);

// ---------------------------------------------------------------------------
// 5. Core Spell Family Formulas (pe32-spell-effect-families.md)
// ---------------------------------------------------------------------------

constexpr std::uint32_t kPe32IllusionSpellId = 86u;
constexpr std::uint32_t kPe32DefaultIllusionManaCost = 12u;
constexpr std::uint32_t kPe32DefaultCureStrength = 100u;
constexpr std::uint32_t kPe32DefaultDisenchantStrength = 11u;
constexpr std::uint32_t kPe32DefaultStormLightningStrength = 7u;
constexpr std::uint32_t kPe32DefaultInvisibilityDuration = 600u;
constexpr std::uint32_t kPe32DefaultIronSkinDuration = 800u;
constexpr std::uint32_t kPe32DefaultBloodLustDuration = 600u;
constexpr std::uint32_t kPe32DefaultHasteDuration = 700u;
constexpr std::uint32_t kPe32DefaultStormLightningDuration = 560u;

// Exact 0x0048c589..0x0048c5dd Unsummon proportional HP mana refund in 24.8 fixed-point.
// Uses illusionManaCost (SPELL_86 = 12) when target is an illusion.
std::uint32_t pe32UnsummonManaRefundFp8(
    std::uint32_t speciesSummonCost,
    std::uint32_t currentHp,
    std::uint32_t maxHp,
    bool isIllusion = false,
    std::uint32_t illusionManaCost = kPe32DefaultIllusionManaCost);

// Exact 0x0048dde1..0x0048de22 Storm Lightning per-tick strike probability roll.
bool pe32StormLightningStrikes(std::uint32_t roll0To99,
                               std::uint32_t stormSpellStrength = kPe32DefaultStormLightningStrength);

bool pe32StormLightningStrikesFromPrng(
    std::uint32_t rawPrngWord,
    std::uint32_t stormSpellStrength = kPe32DefaultStormLightningStrength);

// Exact 0x0048b5c2..0x0048b5d8 Cure heal clamped to maxHp (living targets only).
std::uint32_t pe32CureHealHp(std::uint32_t currentHp,
                             std::uint32_t maxHp,
                             std::uint32_t cureSpellStrength = kPe32DefaultCureStrength);

// Exact 0x0048b6d6 Invisibility illusion guard (refused on illusions).
bool pe32CanApplyInvisibility(bool targetIsIllusion);

// Exact 0x0048ba74..0x0048bb67 Disenchant hyperbolic MR resist roll.
bool pe32DisenchantStripsTarget(
    std::uint32_t rawPrngWord,
    std::uint32_t targetMagicResist,
    std::uint32_t disenchantStrength = kPe32DefaultDisenchantStrength);

// ---------------------------------------------------------------------------
// 6. Standalone Owner Table, PoP Perceived Mana & Brain Feedback (GAP-512B-60)
// ---------------------------------------------------------------------------

// Exact 0x004661c0 OwnerTable::InitCampaignOrNetOwners (603 B):
// Resets 8 owner slots, clears localOwner = -1 / count = 0, then either:
//  - singlePlayer == true ([0x6e1f0c] == 1): claims slot 0 ("Cornelius", tag150=1)
//    and slot 1 ("secondAI", tag150=2) with diagonal self-alliance only.
//  - singlePlayer == false: validates 1 <= netPlayerCount < 8 and
//    0 <= localPlayerIndex < netPlayerCount, formats "net%d" for 0..count-1,
//    clears symmetric non-self hostility across 0..7, and binds localOwner.
struct Pe32OwnerTableSlot {
    bool active = false;                    // +0x00
    std::uint32_t flags08 = 0u;             // +0x08
    std::string name;                       // +0x0c
    std::array<std::uint8_t, 8> allied{};   // +0x18 (self=1, others=0)
    std::int32_t tag150 = 0;                // +0x150
};

struct Pe32OwnerTable {
    std::array<Pe32OwnerTableSlot, 8> slots{};
    std::int32_t localOwner = -1;           // +0xaa0
    std::uint32_t activeCount = 0u;         // +0xaa4
};

bool pe32InitCampaignOrNetOwners(
    Pe32OwnerTable& outTable,
    bool singlePlayer,
    std::int32_t netPlayerCount = 0,
    std::int32_t localPlayerIndex = 0);

// Exact 0x00508040 Wizard::UpdatePerceivedManaSnapshots (523 B):
// Guards wizard species {0, 24, 25, 26} and non-empty PoP list ([0x6c5c84] > 0),
// loops each Place of Power and owner 0..7, and when popHolderOwner == wizardOwner
// updates perceivedManaFp8[owner] clamped at maxManaFp8 and records (after/256, delta/256)
// credits matching the 0x00416d80 call at 0x00508128..0x00508214.
struct Pe32PopHolderEntry {
    std::int32_t holderOwner = -1; // [0x6c5640 + ...]
    std::int32_t manaGainFp8 = 0;  // per-pulse PoP gain in 24.8 fixed-point
};

struct Pe32WizardManaSnapshotCredit {
    std::uint32_t speciesId = 0u;
    std::uint32_t ownerIndex = 0u;
    std::int32_t afterMana = 0;  // clampedAfterFp8 / 256
    std::int32_t deltaMana = 0;  // (clampedAfterFp8 - beforeFp8) / 256
};

std::vector<Pe32WizardManaSnapshotCredit> pe32UpdateWizardPerceivedManaSnapshots(
    std::uint32_t speciesId,
    std::int32_t wizardOwner,
    const std::vector<Pe32PopHolderEntry>& placesOfPower,
    std::array<std::int32_t, 8>& perceivedManaFp8,
    const std::array<std::int32_t, 8>& maxManaFp8);

// Exact 0x00428cb0..0x00428cf7 OwnerBrain::StepActiveTasks 3-bucket quantization:
// Compares progressRatio against {0.58f, 1.71f} (<= 0.58f -> 0, <= 1.71f -> 1, > 1.71f -> 2).
constexpr std::array<float, 2> kPe32BrainFeedbackThresholds{{0.58f, 1.71f}};
std::uint32_t pe32QuantizeBrainFeedbackBucket(float progressRatio) noexcept;

// Exact 0x004db080 ScrollViewer::OpenScroll (1,020 B, 512B-1KB #01 G01/G02):
// - G01 (0x004db169): if backdropHandle != -1 reuse existing surface; else lazily
//   allocate 520x364 scroll backdrop surface via allocateBackdrop(520, 364).
// - G02 (0x004db1a0): null-guard scroll sprite animation allocation (0x56d4e0);
//   when non-null construct animation and emit 3D pan sound 0x32d (813).
inline constexpr std::int32_t kPe32ScrollBackdropWidth = 520;
inline constexpr std::int32_t kPe32ScrollBackdropHeight = 364;
inline constexpr std::uint32_t kPe32ScrollOpenSoundId = 0x32du; // 813

struct Pe32ScrollViewerState {
    std::int32_t backdropHandle = -1; // [ebp+0x4]
    bool animAllocated = false;       // [ebp+0x20f] != nullptr
    std::uint32_t openCount = 0u;
    std::uint32_t lastScrollId = 0u;
    std::uint32_t lastSoundId = 0u;
};

struct Pe32ScrollViewerOpenOutcome {
    bool reusedBackdrop = false;
    bool allocatedBackdrop = false;
    bool animConstructed = false;
    std::uint32_t soundId = 0u;
};

Pe32ScrollViewerOpenOutcome pe32OpenScrollViewer(
    Pe32ScrollViewerState& state,
    std::uint32_t scrollId,
    const std::function<std::int32_t(std::int32_t, std::int32_t)>& allocateBackdrop,
    const std::function<bool(std::uint32_t)>& allocateAnimation);

// Exact 0x00470950 World::LoadBattleLevel G05 (0x00470b0c..0x00470b20, 512B-1KB #03):
// Enables battle countdown timer ([esi+0x10317]=1) iff gameMode in {1=QuickBattle, 2=MP}
// and gameTimeMinutes ([0x6c3778]) > 0; leaves timer disabled for campaign (0) or <= 0.
struct Pe32BattleTimeLimitState {
    bool enabled = false;           // [esi+0x10317]
    std::uint32_t totalTicks = 0u;  // minutes * 60 * 20 Hz
    std::uint32_t remainingTicks = 0u;
    bool expired = false;
};

Pe32BattleTimeLimitState pe32InitBattleTimeLimit(std::int32_t gameMode,
                                                 std::int32_t gameTimeMinutes) noexcept;
bool pe32StepBattleTimeLimit(Pe32BattleTimeLimitState& state) noexcept;

} // namespace mnm::game
