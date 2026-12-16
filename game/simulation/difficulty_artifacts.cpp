#include "difficulty_artifacts.hpp"
#include "grimoire_research.hpp"
#include <algorithm>
#include <cmath>

namespace mnm::game {
namespace {

struct NamedArtifactMeta {
    std::uint32_t id;
    const char* name;
    ArtifactCategory category;
};

constexpr std::array<NamedArtifactMeta, 29> kKnownArtifacts{{
    {0,   "Apple",                 ArtifactCategory::foodAndDrink},
    {1,   "Bread",                 ArtifactCategory::foodAndDrink},
    {2,   "Cheese",                ArtifactCategory::foodAndDrink},
    {3,   "Ale",                   ArtifactCategory::foodAndDrink},
    {4,   "Roast Meat",            ArtifactCategory::foodAndDrink},
    {5,   "Berries",               ArtifactCategory::foodAndDrink},
    {6,   "Banquet Feast",         ArtifactCategory::foodAndDrink},
    {7,   "Gauntlet of Might",     ArtifactCategory::combatBuff},
    {8,   "Cloak of Invisibility", ArtifactCategory::utilityBuff},
    {9,   "Shifting Sands",        ArtifactCategory::areaEffect},
    {10,  "Thor's Hammer",         ArtifactCategory::areaEffect},
    {11,  "Campaniform Bell",      ArtifactCategory::areaEffect},
    {12,  "Dragon's Teeth",        ArtifactCategory::areaEffect},
    {13,  "Drum of Convocation",   ArtifactCategory::utilityBuff},
    {15,  "Glasses of Vision",     ArtifactCategory::utilityBuff},
    {18,  "Holy Water",            ArtifactCategory::areaEffect},
    {19,  "Mana Sprite",           ArtifactCategory::manaPickup},
    {21,  "Amulet of Protection",  ArtifactCategory::combatBuff},
    {22,  "Talisman of Spite",     ArtifactCategory::combatBuff},
    {24,  "Salamander's Skin",     ArtifactCategory::combatBuff},
    {26,  "Seven League Boots",    ArtifactCategory::utilityBuff},
    {27,  "Syrinx Pipes",          ArtifactCategory::areaEffect},
    {28,  "Summoning Statue",      ArtifactCategory::summoningStatue},
    {50,  "Treasure Chest",        ArtifactCategory::chest},
    {53,  "Spell Scroll",          ArtifactCategory::scroll},
    {62,  "Effigy",                ArtifactCategory::effigy},
    {120, "The Grail",             ArtifactCategory::questRelic},
    {121, "The Golden Fleece",     ArtifactCategory::questRelic},
    {122, "The Emerald Tablet",    ArtifactCategory::questRelic},
}};

const NamedArtifactMeta* findKnownMeta(std::uint32_t objectId) {
    for (const auto& m : kKnownArtifacts) {
        if (m.id == objectId)
            return &m;
    }
    return nullptr;
}

std::int32_t roundToInt(double v) {
    return static_cast<std::int32_t>(std::llround(v));
}

ArtifactRuleSpec buildRuleFromObjectSpec(const assets::ObjectSpec& obj) {
    ArtifactRuleSpec r;
    r.objectId = obj.id;
    r.animNum = obj.animNum;
    r.weighting = obj.weighting;
    r.usableByWizard = (obj.usedBy == assets::ObjectUser::wizard ||
                        obj.usedBy == assets::ObjectUser::creature);
    r.usableByCreature = (obj.usedBy == assets::ObjectUser::creature);
    r.carriedAcrossCampaign = (obj.id >= 21u);

    if (const auto* meta = findKnownMeta(obj.id)) {
        r.name = meta->name;
        r.category = meta->category;
    } else if (obj.id >= 28u && obj.id <= 49u) {
        r.name = "Summoning Statue #" + std::to_string(obj.id - 27u);
        r.category = ArtifactCategory::summoningStatue;
    } else if (obj.id >= 53u && obj.id <= 61u) {
        r.name = "Spell Scroll #" + std::to_string(obj.id - 52u);
        r.category = ArtifactCategory::scroll;
    } else if (obj.id >= 62u && obj.id <= 119u) {
        r.name = "Effigy #" + std::to_string(obj.id - 61u);
        r.category = ArtifactCategory::effigy;
    } else {
        r.name = "Artifact #" + std::to_string(obj.id);
        r.category = ArtifactCategory::other;
    }

    const std::int32_t d1 = roundToInt(obj.data[0]);
    const std::int32_t d2 = roundToInt(obj.data[1]);

    // Map recovered objects.cfg Data1..Data4 fields onto deterministic native rule fields.
    if (obj.id <= 6u) {
        r.healthRestore = std::max(0, d1);
    } else if (obj.id == 7u) { // Gauntlet of Might
        r.durationTicks = static_cast<std::uint32_t>(std::max(0, d1));
        r.meleeBonusPct = 50;
    } else if (obj.id == 8u) { // Cloak of Invisibility
        r.durationTicks = static_cast<std::uint32_t>(std::max(0, d1));
        r.grantsInvisibility = true;
    } else if (obj.id == 9u) { // Shifting Sands
        r.effectRadius = std::max(0, d1);
    } else if (obj.id == 10u) { // Thor's Hammer
        r.directDamage = std::max(0, d1);
        r.effectRadius = std::max(0, d2);
    } else if (obj.id == 11u) { // Campaniform Bell
        r.effectRadius = std::max(0, d1);
        r.durationTicks = static_cast<std::uint32_t>(std::max(0, d2));
    } else if (obj.id == 12u) { // Dragon's Teeth
        r.directDamage = std::max(0, d1);
    } else if (obj.id == 15u) { // Glasses of Vision
        r.viewRangeBonus = std::max(0, d1);
        r.durationTicks = static_cast<std::uint32_t>(std::max(0, d2));
    } else if (obj.id == 18u) { // Holy Water
        r.directDamage = std::max(0, d1);
        r.damagesUndeadOnly = true;
    } else if (obj.id == 19u) { // Mana Sprite
        r.manaRestore = std::max(0, d1);
        r.usableByWizard = true;
        r.usableByCreature = false;
    } else if (obj.id == 21u) { // Amulet of Protection
        r.durationTicks = static_cast<std::uint32_t>(std::max(0, d1));
        r.magicResistBonus = 30;
    } else if (obj.id == 22u) { // Talisman of Spite
        r.reflectedDamage = std::max(0, d1);
        r.durationTicks = 600u;
    } else if (obj.id == 24u) { // Salamander's Skin
        r.durationTicks = static_cast<std::uint32_t>(std::max(0, d1));
        r.grantsFireImmunity = true;
        r.magicResistBonus = 25;
    } else if (obj.id == 26u) { // Seven League Boots
        r.durationTicks = static_cast<std::uint32_t>(std::max(0, d1));
        r.speedBonusPct = 50;
    } else if (obj.id == 27u) { // Syrinx Pipes
        r.effectRadius = std::max(0, d1);
        r.durationTicks = static_cast<std::uint32_t>(std::max(0, d2));
    }

    return r;
}

} // namespace

CampaignDifficulty clampCampaignDifficulty(std::uint32_t raw) {
    if (raw >= 3u)
        return CampaignDifficulty::wizard;
    return static_cast<CampaignDifficulty>(raw);
}

const char* campaignDifficultyName(CampaignDifficulty difficulty) {
    switch (difficulty) {
    case CampaignDifficulty::initiate:   return "Initiate";
    case CampaignDifficulty::apprentice: return "Apprentice";
    case CampaignDifficulty::adept:      return "Adept";
    case CampaignDifficulty::wizard:     return "Wizard";
    }
    return "Apprentice";
}

DifficultyModifiers difficultyModifiers(CampaignDifficulty difficulty) {
    switch (difficulty) {
    case CampaignDifficulty::initiate:
        return {CampaignDifficulty::initiate, "Initiate", 80, 85, 75, 80, 100, -10};
    case CampaignDifficulty::apprentice:
        return {CampaignDifficulty::apprentice, "Apprentice", 100, 100, 100, 100, 125, 0};
    case CampaignDifficulty::adept:
        return {CampaignDifficulty::adept, "Adept", 120, 115, 125, 120, 150, 10};
    case CampaignDifficulty::wizard:
        return {CampaignDifficulty::wizard, "Wizard", 140, 130, 150, 140, 200, 20};
    }
    return difficultyModifiers(CampaignDifficulty::apprentice);
}

DifficultyModifiers difficultyModifiers(std::uint32_t rawDifficulty) {
    return difficultyModifiers(clampCampaignDifficulty(rawDifficulty));
}

std::int32_t scaleByPercent(std::int32_t baseValue, std::int32_t percent) {
    if (baseValue <= 0 || percent <= 0)
        return 0;
    const std::int64_t scaled =
        (static_cast<std::int64_t>(baseValue) * static_cast<std::int64_t>(percent) + 50) / 100;
    return static_cast<std::int32_t>(std::max<std::int64_t>(0, scaled));
}

std::uint64_t scaleExperienceReward(std::uint64_t baseXp, CampaignDifficulty difficulty) {
    const auto mods = difficultyModifiers(difficulty);
    return (baseXp * static_cast<std::uint64_t>(mods.playerXpMultiplierPct) + 50ull) / 100ull;
}

Pe32WizardStats applyPe32WizardDifficulty(const Pe32WizardStats& base,
                                          CampaignDifficulty difficulty,
                                          std::int32_t wizardDifficultyModifier,
                                          std::int32_t gameMode,
                                          const Pe32DifficultyTable& table) {
    return applyPe32DifficultyStats(
        base, static_cast<std::uint32_t>(difficulty), wizardDifficultyModifier, gameMode, table);
}

std::int32_t pe32DifficultyAiRandomnessPct(CampaignDifficulty difficulty,
                                            const Pe32DifficultyTable& table) {
    return pe32AiRandomnessPct(static_cast<std::uint32_t>(difficulty), table);
}

std::uint64_t pe32SpendableExperienceReward(std::uint64_t baseXp) {
    // Chaos.exe 0x00474571 awards spendable XP unscaled; difficulty only scales Campaign Rating.
    return baseXp;
}

const char* artifactCategoryName(ArtifactCategory category) {
    switch (category) {
    case ArtifactCategory::foodAndDrink:    return "Food & Drink";
    case ArtifactCategory::manaPickup:      return "Mana Pickup";
    case ArtifactCategory::combatBuff:      return "Combat Buff";
    case ArtifactCategory::utilityBuff:     return "Utility Buff";
    case ArtifactCategory::areaEffect:      return "Area Effect";
    case ArtifactCategory::summoningStatue: return "Summoning Statue";
    case ArtifactCategory::chest:           return "Chest";
    case ArtifactCategory::scroll:          return "Scroll";
    case ArtifactCategory::effigy:          return "Effigy";
    case ArtifactCategory::questRelic:      return "Quest Relic";
    case ArtifactCategory::other:           return "Other";
    }
    return "Other";
}

const ArtifactRuleSpec* ArtifactCatalog::find(std::uint32_t objectId) const {
    const auto it = std::lower_bound(
        artifacts.begin(), artifacts.end(), objectId,
        [](const ArtifactRuleSpec& a, std::uint32_t id) { return a.objectId < id; });
    return (it != artifacts.end() && it->objectId == objectId) ? &*it : nullptr;
}

std::vector<const ArtifactRuleSpec*> ArtifactCatalog::byCategory(ArtifactCategory category) const {
    std::vector<const ArtifactRuleSpec*> out;
    for (const auto& spec : artifacts) {
        if (spec.category == category)
            out.push_back(&spec);
    }
    return out;
}

ArtifactCatalog buildArtifactCatalog(const assets::ObjectCatalog& objects) {
    ArtifactCatalog out;
    out.artifacts.reserve(objects.objects.size());
    for (const auto& obj : objects.objects)
        out.artifacts.push_back(buildRuleFromObjectSpec(obj));
    std::sort(out.artifacts.begin(), out.artifacts.end(),
              [](const ArtifactRuleSpec& a, const ArtifactRuleSpec& b) {
                  return a.objectId < b.objectId;
              });
    return out;
}

ArtifactCatalog canonicalInstalledArtifactCatalog() {
    assets::ObjectCatalog raw;
    raw.declaredCount = 123u;
    raw.objects.reserve(123u);
    for (std::uint32_t id = 0; id < 123u; ++id) {
        assets::ObjectSpec spec;
        spec.id = id;
        spec.occurrence = 1;
        spec.usedBy = (id == 19u || id == 50u) ? assets::ObjectUser::wizard
                                               : assets::ObjectUser::creature;
        spec.animNum = static_cast<std::int32_t>(102u + id);
        raw.objects.push_back(spec);
    }

    auto setD = [&](std::uint32_t id, double d1, double d2 = 0.0, double d3 = 0.0, double d4 = 1.0,
                    std::int32_t weight = 67) {
        raw.objects[id].data = {d1, d2, d3, d4};
        raw.objects[id].weighting = weight;
    };
    setD(0, 25, 0, 0, 1, 500);
    setD(1, 15, 0, 0, 1, 500);
    setD(2, 10, 0, 0, 1, 500);
    setD(3, 20, 0, 0, 1, 500);
    setD(4, 30, 0, 0, 1, 500);
    setD(5, 5, 0, 0, 1, 0);
    setD(6, 50, 0, 0, 1, 500);
    setD(7, 1200, 0, 0, 3, 67);
    setD(8, 1200, 0, 0, 3, 67);
    setD(9, 20, 0, 0, 6, 67);
    setD(10, 29, 20, 10, 1, 67);
    setD(11, 20, 200, 0, 6, 67);
    setD(12, 100, 0, 0, 6, 67);
    setD(13, 0, 0, 0, 3, 67);
    setD(15, 20, 200, 0, 6, 0);
    setD(18, 100, 0, 0, 6, 67);
    setD(19, 30, 0, 0, 1, 67);
    setD(21, 1200, 0, 0, 3, 0);
    setD(22, 8, 0, 0, 6, 67);
    setD(24, 1200, 0, 0, 6, 67);
    setD(26, 1200, 0, 0, 3, 67);
    setD(27, 5, 80, 0, 3, 67);
    setD(50, -1, 0, 0, 1, 0);
    setD(120, 0, 0, 0, 0, 0);
    setD(121, 0, 0, 0, 0, 0);
    setD(122, 0, 0, 0, 0, 0);

    return buildArtifactCatalog(raw);
}

ArtifactActivationResult activateArtifact(const ArtifactRuleSpec& spec,
                                          bool isWizard,
                                          std::vector<ActiveArtifactEffect>& activeEffects,
                                          CampaignProgression* progression) {
    ArtifactActivationResult result;
    if (isWizard ? !spec.usableByWizard : !spec.usableByCreature)
        return result;

    result.applied = true;
    result.healthDelta = spec.healthRestore;
    result.manaDelta = spec.manaRestore;
    result.areaDamage = spec.directDamage;
    result.areaRadius = spec.effectRadius;
    result.damagesUndeadOnly = spec.damagesUndeadOnly;

    if (spec.durationTicks > 0u) {
        const ActiveArtifactEffect eff{spec.objectId, spec.durationTicks};
        result.timedEffect = eff;
        bool updated = false;
        for (auto& existing : activeEffects) {
            if (existing.objectId == spec.objectId) {
                existing.remainingTicks = std::max(existing.remainingTicks, spec.durationTicks);
                updated = true;
                break;
            }
        }
        if (!updated)
            activeEffects.push_back(eff);
    }

    if (progression != nullptr && spec.objectId >= 1u && spec.objectId <= 122u) {
        if (const auto flat = grimoireArtifactIndex(spec.objectId)) {
            result.unlockedGrimoire = progression->unlockGrimoireFlat(*flat, 1u);
        }
    }

    return result;
}

std::size_t tickActiveArtifactEffects(std::vector<ActiveArtifactEffect>& activeEffects,
                                      std::uint32_t ticks) {
    if (ticks == 0u)
        return 0;
    std::size_t expired = 0;
    auto writeIt = activeEffects.begin();
    for (auto it = activeEffects.begin(); it != activeEffects.end(); ++it) {
        if (it->remainingTicks <= ticks) {
            ++expired;
        } else {
            it->remainingTicks -= ticks;
            if (writeIt != it)
                *writeIt = *it;
            ++writeIt;
        }
    }
    activeEffects.erase(writeIt, activeEffects.end());
    return expired;
}

EffectiveUnitModifiers evaluateUnitModifiers(const std::vector<ActiveArtifactEffect>& activeEffects,
                                             const ArtifactCatalog& catalog,
                                             CampaignDifficulty difficulty,
                                             bool isEnemy) {
    EffectiveUnitModifiers out;
    if (isEnemy) {
        out.meleeDamagePct = difficultyModifiers(difficulty).enemyDamagePct;
    }

    for (const auto& eff : activeEffects) {
        if (eff.remainingTicks == 0u)
            continue;
        const auto* spec = catalog.find(eff.objectId);
        if (!spec)
            continue;
        out.meleeDamagePct += spec->meleeBonusPct;
        out.speedPct += spec->speedBonusPct;
        out.bonusMagicResist += spec->magicResistBonus;
        out.bonusViewRange += spec->viewRangeBonus;
        out.reflectedDamage += spec->reflectedDamage;
        out.invisible = out.invisible || spec->grantsInvisibility;
        out.fireImmune = out.fireImmune || spec->grantsFireImmunity;
    }
    return out;
}

CampaignArtifactSummary summarizeCampaignArtifacts(const CampaignProgression& progression,
                                                   const ArtifactCatalog& catalog) {
    CampaignArtifactSummary summary;
    for (std::uint32_t itemId : progression.spellbook().otherInventory) {
        summary.ownedArtifacts.push_back(itemId);
        if (itemId == 120u) summary.hasGrail = true;
        if (itemId == 121u) summary.hasGoldenFleece = true;
        if (itemId == 122u) summary.hasEmeraldTablet = true;
    }
    for (const auto& entry : progression.spellbook().grimoire) {
        if (entry.level == 0)
            continue;
        const std::uint32_t ch = entry.index / assets::kGrimoireSectionStride;
        const std::uint32_t sec = entry.index % assets::kGrimoireSectionStride;
        if (ch == 7u && sec > 0u && catalog.find(sec) != nullptr)
            ++summary.grimoireChapter7Discovered;
    }
    return summary;
}

} // namespace mnm::game
