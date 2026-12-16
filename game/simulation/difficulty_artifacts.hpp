#pragma once
#include "../../assets/encrypted_cfg_catalog.hpp"
#include "campaign_progression.hpp"
#include "pe32_progression_rules.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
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

struct ArtifactRuleSpec {
    std::uint32_t objectId = 0; // 0..122 matching CFG/Encrypted/objects.cfg
    std::string name;
    ArtifactCategory category = ArtifactCategory::other;
    bool usableByWizard = false;
    bool usableByCreature = false;
    bool carriedAcrossCampaign = false; // >= 21 persistent artifacts & quest relics

    // Instant & timed gameplay modifiers derived from objects.cfg Data1..Data4 + native rules.
    std::int32_t healthRestore = 0;
    std::int32_t manaRestore = 0;
    std::uint32_t durationTicks = 0;
    std::int32_t meleeBonusPct = 0;
    std::int32_t speedBonusPct = 0;
    std::int32_t magicResistBonus = 0;
    std::int32_t viewRangeBonus = 0;
    std::int32_t directDamage = 0;
    std::int32_t effectRadius = 0;
    std::int32_t reflectedDamage = 0;
    bool grantsInvisibility = false;
    bool grantsFireImmunity = false;
    bool damagesUndeadOnly = false;
    std::int32_t animNum = 0;
    std::int32_t weighting = 0;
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
    std::int32_t speedPct = 100;
    std::int32_t bonusMagicResist = 0;
    std::int32_t bonusViewRange = 0;
    std::int32_t reflectedDamage = 0;
    bool invisible = false;
    bool fireImmune = false;
};

struct ArtifactActivationResult {
    bool applied = false;
    std::int32_t healthDelta = 0;
    std::int32_t manaDelta = 0;
    std::int32_t areaDamage = 0;
    std::int32_t areaRadius = 0;
    bool damagesUndeadOnly = false;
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

} // namespace mnm::game
