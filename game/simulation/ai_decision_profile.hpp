#pragma once
#include "../../assets/encrypted_cfg_catalog.hpp"
#include "../../assets/multiplayer_catalog.hpp"
#include "difficulty_artifacts.hpp"
#include "pe32_doors_traps_ai.hpp"
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mnm::game {

// ---------------------------------------------------------------------------
// 1. Empirical normalization curves from CFG/Encrypted/ai.cfg
// ---------------------------------------------------------------------------
struct AiFeatureCurve {
    std::int32_t threshold = 0;
    std::int32_t scale = 1;

    // Exact PE32 0x0040EA00 rational hyperbolic normalization into (-1.0, 1.0):
    //   (value - threshold) / (scale + |value - threshold|).
    double normalize(double value) const;
};

struct AiDecisionProfile {
    std::map<std::string, AiFeatureCurve> curves; // Keyed by lowercase ai.cfg key
    Pe32AiSlotTable pe32Slots = pe32CanonicalAiSlotTable();
    DifficultyModifiers difficulty = difficultyModifiers(CampaignDifficulty::apprentice);
    std::optional<assets::SkirmishTuningOverrides> trainingTuning;

    const AiFeatureCurve* findCurve(std::string_view key) const;
    double normalize(std::string_view key, double value, double fallback = 0.0) const;
    std::size_t populatedCurveCount() const { return curves.size(); }

    // Exact PE32 0x0040EC70 AiScoreSpellCast & 0x0040EDB0 AiApplyWizardPersonalityBias.
    double scorePe32SpellCast(const Pe32AiSpellCastInput& input) const noexcept;
    double applyPe32PersonalityBias(double score, std::int32_t preferencePct) const noexcept;

    // Scales a base AI decision interval in ticks using difficulty.enemyAiCadencePct
    // (higher cadence % => shorter tick interval, clamped >= 1).
    std::uint32_t effectiveCadenceTicks(std::uint32_t baseCadenceTicks) const;
};

// Build an AiDecisionProfile directly from decoded CFG/Encrypted/ai.cfg +
// CampaignDifficulty + optional Realms/Multiplayer/Training.cfg overrides.
AiDecisionProfile buildAiDecisionProfile(
    const assets::AiDecisionCatalog& catalog,
    CampaignDifficulty difficulty = CampaignDifficulty::apprentice,
    std::optional<assets::SkirmishTuningOverrides> trainingTuning = std::nullopt);

// Canonical built-in profile embedding all 58 populated (threshold, scale)
// curves from installed CFG/Encrypted/ai.cfg so headless game/ tests need no media.
AiDecisionProfile canonicalInstalledAiDecisionProfile(
    CampaignDifficulty difficulty = CampaignDifficulty::apprentice,
    std::optional<assets::SkirmishTuningOverrides> trainingTuning = std::nullopt);

// ---------------------------------------------------------------------------
// 2. Structured tactical inputs (1:1 with OG_*, EG_*, WA_*, SC_* sections)
// ---------------------------------------------------------------------------
struct AiGroupSnapshot {
    double creatures = 0.0;
    double averageHealth = 0.0;
    double averageMaxSpeed = 0.0;
    double generalHthStrength = 0.0;
    double generalLrcStrength = 0.0;
    double specificHthStrength = 0.0;
    double specificLrcStrength = 0.0;
    double averageMagicResistance = 0.0;
    double mana = 0.0;
    double maxMana = 0.0;
    double manaGain = 0.0;
    double averageIntelligence = 0.0;
    double averageHthDuration = 0.0;
    double averageLrcDuration = 0.0;
    double undeadCount = 0.0;
    double antiUndeadStrength = 0.0;
    double flierCount = 0.0;
    double wizardCount = 0.0;
    double averageBravery = 0.0;
    double averageDanger = 0.0;     // Populated for OG_*
    double percentIllusions = 0.0;  // Populated for OG_*
};

struct AiWizardArmySnapshot {
    double creatures = 0.0;
    double scouts = 0.0;
    double attackers = 0.0;
    double defenders = 0.0;
    double averageMagicResistance = 0.0;
    double mana = 0.0;
    double maxMana = 0.0;
    double manaGain = 0.0;
    double wizardHealth = 0.0;
    double wizardMaxHealth = 100.0;
    double averageDanger = 0.0;
    double wizardDanger = 0.0;

    // Optional strategic battlefield context for PoP / pickup / summon weighting.
    std::uint32_t controlledPowerPoints = 0;
    std::uint32_t totalPowerPoints = 0;
    std::uint32_t availableMapItems = 0;
    std::uint32_t summonSlotsFree = 0;
};

struct AiSpellCastCandidate {
    std::uint32_t spellId = 0;
    double manaRemainingAfterCast = 0.0;
    double manaDelayTicks = 0.0;
    double spellCost = 0.0;
    double rangeUsed = 0.0;
    double expectedDeltaHealth = 0.0;
    double successChancePct = 100.0;
    bool isDefensive = false;
    bool isSummon = false;
    double spellPriorP = 1.0;               // PE32 0x0040ED0E Möbius Bayes prior (1.0 = neutral)
    std::int32_t personalityPreferencePct = 100; // PE32 0x0040EE3C personality scale (100 = neutral)
};

// ---------------------------------------------------------------------------
// 3. Deterministic tactical & strategic evaluation outputs
// ---------------------------------------------------------------------------
enum class AiEngagementStance : std::uint8_t {
    retreat = 0,
    defensiveHold = 1,
    cautiousSkirmish = 2,
    favorableEngage = 3,
    overwhelmingAttack = 4,
};

const char* aiEngagementStanceName(AiEngagementStance stance);

struct AiEngagementEvaluation {
    double ownStrength = 0.0;
    double enemyStrength = 0.0;
    double dangerPenalty = 0.0;
    double difficultyBias = 0.0;
    double forceAdvantage = 0.0; // Signed advantage score in [-2.0, 2.0]
    AiEngagementStance stance = AiEngagementStance::cautiousSkirmish;
};

enum class AiStrategicDirective : std::uint8_t {
    attack = 0,
    defendWizard = 1,
    retreatWizard = 2,
    summon = 3,
    scout = 4,
    capturePowerPoint = 5,
    collectManaItems = 6,
};

const char* aiStrategicDirectiveName(AiStrategicDirective directive);

struct AiStrategicPriorityReport {
    double attackPriority = 0.0;
    double defendWizardPriority = 0.0;
    double retreatWizardPriority = 0.0;
    double summonPriority = 0.0;
    double scoutPriority = 0.0;
    double capturePowerPointPriority = 0.0;
    double collectManaItemsPriority = 0.0;
    AiStrategicDirective topDirective = AiStrategicDirective::scout;
};

struct AiSpellCastScore {
    std::uint32_t spellId = 0;
    bool admissible = false;
    double totalScore = 0.0;
    double economyScore = 0.0;
    double impactScore = 0.0;
    double reliabilityScore = 0.0;
    double urgencyBonus = 0.0;
};

struct AiNormalizedFeature {
    std::string key;
    double value = 0.0; // Clamped to [-1.0, 1.0]
};

// Evaluate group-vs-group engagement stance using OG_* and EG_* ai.cfg curves.
AiEngagementEvaluation evaluateGroupEngagement(const AiDecisionProfile& profile,
                                               const AiGroupSnapshot& ownGroup,
                                               const AiGroupSnapshot& enemyGroup);

// Evaluate wizard army strategic priorities using WA_* curves + Training.cfg + difficulty.
AiStrategicPriorityReport evaluateStrategicPriorities(const AiDecisionProfile& profile,
                                                      const AiWizardArmySnapshot& army);

// Score a single spell-cast candidate using SC_* curves + wizard survival pressure.
AiSpellCastScore evaluateSpellCast(const AiDecisionProfile& profile,
                                   const AiSpellCastCandidate& candidate,
                                   const AiWizardArmySnapshot& army);

// Select the highest-scoring admissible spell candidate (deterministic tie-break on spellId).
std::optional<AiSpellCastScore> selectBestSpellCast(
    const AiDecisionProfile& profile,
    const std::vector<AiSpellCastCandidate>& candidates,
    const AiWizardArmySnapshot& army);

// Extract all 58 normalized ai.cfg features in canonical sorted key order (suitable for
// telemetry or neural-net input feature preparation).
std::vector<AiNormalizedFeature> extractNormalizedFeatureVector(
    const AiDecisionProfile& profile,
    const AiGroupSnapshot& ownGroup,
    const AiGroupSnapshot& enemyGroup,
    const AiWizardArmySnapshot& army,
    const AiSpellCastCandidate& spell);

} // namespace mnm::game
