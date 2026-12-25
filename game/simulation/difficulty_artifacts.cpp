#include "difficulty_artifacts.hpp"
#include "grimoire_research.hpp"
#include <algorithm>
#include <cmath>
#include <limits>

namespace mnm::game {
namespace {

struct NamedArtifactMeta {
    std::uint32_t id;
    const char* name;
    ArtifactCategory category;
    Pe32ObjectDispatchKind dispatchKind;
};

// Canonical names aligned with installed CFG/battletooltip.cfg (STR_98..STR_181)
// and exact Chaos.exe (40209ca7) dispatch tables (research/runtime/pe32-artifact-object-dispatch.md).
constexpr std::array<NamedArtifactMeta, 39> kKnownArtifacts{{
    {0,   "Meat",                     ArtifactCategory::foodAndDrink,    Pe32ObjectDispatchKind::food},
    {1,   "Bread",                    ArtifactCategory::foodAndDrink,    Pe32ObjectDispatchKind::food},
    {2,   "Fruit",                    ArtifactCategory::foodAndDrink,    Pe32ObjectDispatchKind::food},
    {3,   "Fish",                     ArtifactCategory::foodAndDrink,    Pe32ObjectDispatchKind::food},
    {4,   "Wine",                     ArtifactCategory::foodAndDrink,    Pe32ObjectDispatchKind::food},
    {5,   "Unused",                   ArtifactCategory::other,           Pe32ObjectDispatchKind::noOp},
    {6,   "Pie",                      ArtifactCategory::foodAndDrink,    Pe32ObjectDispatchKind::food},
    {7,   "Gauntlet of Might",        ArtifactCategory::combatBuff,      Pe32ObjectDispatchKind::gauntletOfMight},
    {8,   "Cloak of Invisibility",    ArtifactCategory::utilityBuff,     Pe32ObjectDispatchKind::cloakOfInvisibility},
    {9,   "Shifting Sands",           ArtifactCategory::areaEffect,      Pe32ObjectDispatchKind::shiftingSands},
    {10,  "Thor's Hammer",            ArtifactCategory::areaEffect,      Pe32ObjectDispatchKind::thorsHammer},
    {11,  "Campaniform Bell",         ArtifactCategory::areaEffect,      Pe32ObjectDispatchKind::campaniformBell},
    {12,  "Dragon's Teeth",           ArtifactCategory::areaEffect,      Pe32ObjectDispatchKind::dragonsTeeth},
    {13,  "Drum of Convocation",      ArtifactCategory::utilityBuff,     Pe32ObjectDispatchKind::drumOfConvocation},
    {14,  "Skull of Baaal",           ArtifactCategory::other,           Pe32ObjectDispatchKind::errorBuzzer},
    {15,  "Glasses of Vision",        ArtifactCategory::utilityBuff,     Pe32ObjectDispatchKind::glassesOfVision},
    {16,  "Hand of Glory",            ArtifactCategory::other,           Pe32ObjectDispatchKind::keyUnlock},
    {17,  "Hex Pendant",              ArtifactCategory::combatBuff,      Pe32ObjectDispatchKind::hexPendant},
    {18,  "Holy Water",               ArtifactCategory::areaEffect,      Pe32ObjectDispatchKind::holyWater},
    {19,  "Mana Sprite",              ArtifactCategory::manaPickup,      Pe32ObjectDispatchKind::manaSprite},
    {20,  "Golden Wishbone",          ArtifactCategory::other,           Pe32ObjectDispatchKind::errorBuzzer},
    {21,  "Amulet of Protection",     ArtifactCategory::combatBuff,      Pe32ObjectDispatchKind::amuletOfProtection},
    {22,  "Talisman of Spite",        ArtifactCategory::areaEffect,      Pe32ObjectDispatchKind::talismanOfSpite},
    {23,  "Runes of Law",             ArtifactCategory::other,           Pe32ObjectDispatchKind::noOp},
    {24,  "Salamander Skin",          ArtifactCategory::combatBuff,      Pe32ObjectDispatchKind::salamanderSkin},
    {25,  "Runes of Chaos",           ArtifactCategory::other,           Pe32ObjectDispatchKind::noOp},
    {26,  "Seven League Boots",       ArtifactCategory::utilityBuff,     Pe32ObjectDispatchKind::sevenLeagueBoots},
    {27,  "Syrinx Pipes",             ArtifactCategory::areaEffect,      Pe32ObjectDispatchKind::syrinxPipes},
    {50,  "Chest",                    ArtifactCategory::chest,           Pe32ObjectDispatchKind::chest},
    {51,  "Door Key",                 ArtifactCategory::other,           Pe32ObjectDispatchKind::keyUnlock},
    {52,  "Chest Key",                ArtifactCategory::other,           Pe32ObjectDispatchKind::keyUnlock},
    {57,  "Unused",                   ArtifactCategory::other,           Pe32ObjectDispatchKind::noOp},
    {58,  "Summon Champion of Chaos", ArtifactCategory::summoningStatue, Pe32ObjectDispatchKind::summoningStatue},
    {59,  "Unused",                   ArtifactCategory::other,           Pe32ObjectDispatchKind::noOp},
    {60,  "Tangle Seed",              ArtifactCategory::areaEffect,      Pe32ObjectDispatchKind::tangleSeed},
    {61,  "Unused",                   ArtifactCategory::other,           Pe32ObjectDispatchKind::noOp},
    {120, "The Grail",                ArtifactCategory::questRelic,      Pe32ObjectDispatchKind::campaignRelic},
    {121, "The Golden Fleece",        ArtifactCategory::questRelic,      Pe32ObjectDispatchKind::campaignRelic},
    {122, "The Emerald Tablet",       ArtifactCategory::questRelic,      Pe32ObjectDispatchKind::campaignRelic},
}};

// Playable creature species 1..23 matching CFG/battletooltip.cfg (STR_06..STR_28).
constexpr std::array<const char*, 23> kSpeciesNames{{
    "Brownie",
    "Centaur",
    "Elf",
    "Griffin",
    "Knight",
    "Phoenix",
    "Unicorn",
    "Hellhound",
    "Manticore",
    "Redcap",
    "Skeleton",
    "Vampire",
    "Wraith",
    "Zombie",
    "Bat",
    "Basilisk",
    "Crocodile",
    "Dragon",
    "Faun",
    "Champion of Law",
    "Troll",
    "Spying Eye",
    "Champion of Chaos",
}};

const NamedArtifactMeta* findKnownMeta(std::uint32_t objectId) {
    for (const auto& m : kKnownArtifacts) {
        if (m.id == objectId)
            return &m;
    }
    return nullptr;
}

std::int32_t truncateToInt(double v) {
    if (!std::isfinite(v))
        return v > 0.0 ? std::numeric_limits<std::int32_t>::max()
                       : (v < 0.0 ? std::numeric_limits<std::int32_t>::min() : 0);
    const double t = std::trunc(v);
    if (t <= static_cast<double>(std::numeric_limits<std::int32_t>::min()))
        return std::numeric_limits<std::int32_t>::min();
    if (t >= static_cast<double>(std::numeric_limits<std::int32_t>::max()))
        return std::numeric_limits<std::int32_t>::max();
    return static_cast<std::int32_t>(t);
}

ArtifactRuleSpec buildRuleFromObjectSpec(const assets::ObjectSpec& obj) {
    ArtifactRuleSpec r;
    r.objectId = obj.id;
    r.data1 = clampPe32ObjectData1(obj.data[0]);
    r.data2 = clampPe32ObjectData2(obj.data[1]);
    r.data3 = clampPe32ObjectData3(obj.data[2]);
    r.initialCharges = clampPe32ObjectData4(obj.data[3]);
    r.occurrence = clampPe32ObjectOccurrence(obj.occurrence);
    r.animNum = clampPe32ObjectAnimNum(obj.animNum);
    r.weighting = clampPe32ObjectWeighting(obj.weighting);

    r.usableByWizard = (obj.usedBy == assets::ObjectUser::wizard ||
                        obj.usedBy == assets::ObjectUser::creature);
    r.usableByCreature = (obj.usedBy == assets::ObjectUser::creature);
    r.carriedAcrossCampaign = (obj.id >= 21u);
    r.isWizardRelicPickup = (obj.id >= 97u && obj.id <= 122u);
    r.supportsDirectTrigger = pe32DirectTriggerSupported(obj.id);
    r.unlocksLockedChest = pe32UnlocksLockedChest(obj.id);

    if (const auto* meta = findKnownMeta(obj.id)) {
        r.name = meta->name;
        r.category = meta->category;
        r.dispatchKind = meta->dispatchKind;
    } else if (const auto statueSpecies = pe32SummonStatueSpeciesId(obj.id)) {
        r.name = std::string("Summon ") + kSpeciesNames[*statueSpecies - 1u];
        r.category = ArtifactCategory::summoningStatue;
        r.dispatchKind = Pe32ObjectDispatchKind::summoningStatue;
    } else if (obj.id >= 53u && obj.id <= 56u) {
        r.name = "Scroll #" + std::to_string(obj.id - 52u);
        r.category = ArtifactCategory::scroll;
        r.dispatchKind = Pe32ObjectDispatchKind::scroll;
    } else if (const auto effigySpecies = pe32EffigyTargetSpeciesId(obj.id)) {
        r.name = std::string(kSpeciesNames[*effigySpecies - 1u]) + " Effigy";
        r.category = ArtifactCategory::effigy;
        r.dispatchKind = Pe32ObjectDispatchKind::creatureEffigy;
    } else if (obj.id >= 97u && obj.id <= 119u) {
        r.name = "Campaign Relic #" + std::to_string(obj.id);
        r.category = ArtifactCategory::other;
        r.dispatchKind = Pe32ObjectDispatchKind::campaignRelic;
    } else {
        r.name = "Artifact #" + std::to_string(obj.id);
        r.category = ArtifactCategory::other;
        r.dispatchKind = Pe32ObjectDispatchKind::noOp;
    }

    // Map exact Chaos.exe (40209ca7) dispatch semantics using clamped loader fields.
    switch (r.dispatchKind) {
    case Pe32ObjectDispatchKind::food:
        // Switch 1 (0x004686d2) & Switch 2 (0x0046877f): heals Data1 * 4 HP.
        r.healthRestore = pe32FoodPickupHealHp(obj.id, r.data1);
        break;
    case Pe32ObjectDispatchKind::gauntletOfMight:
        // 0x00468df7 -> 0x00522200 (+0x81d = clamped Data1 = 1000 ticks): 4x melee, /4 incoming.
        r.durationTicks = static_cast<std::uint32_t>(r.data1);
        r.meleeBonusPct = 300;
        r.incomingDamageDivisor = 4;
        r.grantsGiantGrowth = true;
        break;
    case Pe32ObjectDispatchKind::cloakOfInvisibility:
        // 0x00468d0e -> 0x00518080 (+0x8c = clamped Data1 = 1000 ticks).
        r.durationTicks = static_cast<std::uint32_t>(r.data1);
        r.grantsInvisibility = true;
        break;
    case Pe32ObjectDispatchKind::shiftingSands:
        // 0x00468d1e -> 0x00466d70 (random teleport within +/-Data1 = 20 tiles).
        r.effectRadius = r.data1;
        break;
    case Pe32ObjectDispatchKind::thorsHammer:
        // 0x00468f0e -> 0x00466f40(actor, Data2=20 tiles + LOS), effect 0x39 with Data3=10.
        r.directDamage = r.data1; // Preserved for native fallback callers
        r.effectRadius = r.data2;
        r.effectParam = r.data3;
        break;
    case Pe32ObjectDispatchKind::campaniformBell:
        // 0x00468d4a -> 0x004671c0(actor, radius=Data1=20, stunTicks=Data2=200).
        r.effectRadius = r.data1;
        r.stunDurationTicks = static_cast<std::uint32_t>(r.data2);
        break;
    case Pe32ObjectDispatchKind::dragonsTeeth:
        // 0x00468c33 -> 0x004672c0: summons Skeleton (species 11 = 0xb) via effect 0x29.
        r.summonSpeciesId = 11u;
        break;
    case Pe32ObjectDispatchKind::drumOfConvocation:
        // 0x00468c4d: recalls all living friendly non-wizard creatures via 0x0051e850.
        break;
    case Pe32ObjectDispatchKind::glassesOfVision:
        // 0x00468d2d: actor+0x819 = Data1 (20); Data2 is unused by UseItem.
        r.viewRangeBonus = r.data1;
        r.durationTicks = static_cast<std::uint32_t>(r.data1);
        break;
    case Pe32ObjectDispatchKind::hexPendant:
        // 0x00468de7 -> 0x00522210 (+0x821 = clamped Data1 = 1000 ticks -> IsMagicImmune).
        r.durationTicks = static_cast<std::uint32_t>(r.data1);
        r.grantsMagicImmunity = true;
        break;
    case Pe32ObjectDispatchKind::holyWater:
        // 0x00468e48: spawns effect 0x0b param 0x26 at caster tile.
        r.directDamage = r.data1; // Preserved for native encounter fallback
        r.damagesUndeadOnly = true;
        break;
    case Pe32ObjectDispatchKind::manaSprite:
        // 0x00468597 & 0x00468bfa: wizard-only +Data1 mana (Data1 << 8 fp8).
        r.manaRestore = r.data1;
        r.usableByWizard = true;
        r.usableByCreature = false;
        break;
    case Pe32ObjectDispatchKind::amuletOfProtection:
        // 0x00468e28 -> 0x00522a50 (+0x8c5 = clamped Data1 = 1000 ticks -> ApplyDamage 0).
        r.durationTicks = static_cast<std::uint32_t>(r.data1);
        r.grantsDamageImmunity = true;
        break;
    case Pe32ObjectDispatchKind::talismanOfSpite:
        // 0x00468f02 -> 0x00467610(actor, range=Data1=8 tiles + LOS): up to 8 SPELL_71 Fireballs.
        r.effectRadius = r.data1;
        r.castSpellId = 71u;
        r.maxProjectileTargets = 8u;
        break;
    case Pe32ObjectDispatchKind::salamanderSkin:
        // 0x00468e38 -> 0x00522a90 (+0x8c9 = clamped Data1 = 1000 ticks -> IsFireImmune).
        r.durationTicks = static_cast<std::uint32_t>(r.data1);
        r.grantsFireImmunity = true;
        break;
    case Pe32ObjectDispatchKind::sevenLeagueBoots:
        // 0x00468cfe -> 0x0051fb10 (+0x778 = clamped Data1 = 1000 ticks Haste).
        r.durationTicks = static_cast<std::uint32_t>(r.data1);
        r.speedBonusPct = 50;
        break;
    case Pe32ObjectDispatchKind::syrinxPipes:
        // 0x00468ceb -> 0x004677f0(actor, radius=Data1=5, charmStrength=Data2=80).
        r.effectRadius = r.data1;
        r.charmStrength = r.data2;
        break;
    case Pe32ObjectDispatchKind::summoningStatue:
        // 0x00468c3f -> 0x00467b60: 28..49 -> species 1..22, 58 -> species 23.
        r.summonSpeciesId = pe32SummonStatueSpeciesId(obj.id);
        break;
    case Pe32ObjectDispatchKind::tangleSeed:
        // 0x00468d3b -> 0x00467ce0: Tangle Vine trap behind caster, duration = Data1 (100).
        r.trapDurationTicks = static_cast<std::uint32_t>(r.data1);
        break;
    case Pe32ObjectDispatchKind::creatureEffigy:
        // 0x00468d6b: damages all living actors of species (id - 61) by clamped atoi(Data1).
        r.effigySpeciesId = pe32EffigyTargetSpeciesId(obj.id);
        r.directDamage = r.data1;
        break;
    case Pe32ObjectDispatchKind::keyUnlock:
    case Pe32ObjectDispatchKind::chest:
    case Pe32ObjectDispatchKind::scroll:
    case Pe32ObjectDispatchKind::campaignRelic:
    case Pe32ObjectDispatchKind::errorBuzzer:
    case Pe32ObjectDispatchKind::noOp:
        break;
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
    return static_cast<std::int32_t>(std::clamp<std::int64_t>(
        scaled, 0, std::numeric_limits<std::int32_t>::max()));
}

std::uint64_t scaleExperienceReward(std::uint64_t baseXp, CampaignDifficulty difficulty) {
    const auto mods = difficultyModifiers(difficulty);
    const std::uint64_t mult = static_cast<std::uint64_t>(std::max<std::int32_t>(0, mods.playerXpMultiplierPct));
    if (mult == 0ull)
        return 0ull;
    const std::uint64_t maxBeforeAdd = (std::numeric_limits<std::uint64_t>::max() - 50ull) / mult;
    if (baseXp > maxBeforeAdd) {
        const std::uint64_t q = baseXp / 100ull;
        const std::uint64_t r = baseXp % 100ull;
        const std::uint64_t add = (r * mult + 50ull) / 100ull;
        if (q > (std::numeric_limits<std::uint64_t>::max() - add) / mult)
            return std::numeric_limits<std::uint64_t>::max();
        return q * mult + add;
    }
    return (baseXp * mult + 50ull) / 100ull;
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

std::int32_t clampPe32ObjectData1(double raw) {
    return std::clamp<std::int32_t>(truncateToInt(raw), 0, 1000);
}

std::int32_t clampPe32ObjectData2(double raw) {
    return std::clamp<std::int32_t>(truncateToInt(raw), 0, 1000);
}

std::int32_t clampPe32ObjectData3(double raw) {
    return std::clamp<std::int32_t>(truncateToInt(raw), 0, 100);
}

std::uint32_t clampPe32ObjectData4(double raw) {
    return static_cast<std::uint32_t>(std::clamp<std::int32_t>(truncateToInt(raw), 1, 6));
}

std::int32_t clampPe32ObjectOccurrence(std::int32_t raw) {
    return std::clamp<std::int32_t>(raw, 1, 100);
}

std::int32_t clampPe32ObjectCount(std::int32_t raw) {
    return std::clamp<std::int32_t>(raw, 0, 500);
}

std::int32_t clampPe32ObjectAnimNum(std::int32_t raw) {
    return std::clamp<std::int32_t>(raw, 1, 999);
}

std::int32_t clampPe32ObjectWeighting(std::int32_t raw) {
    return std::clamp<std::int32_t>(raw, 0, 999);
}

std::int32_t pe32FoodPickupHealHp(std::uint32_t objectId, std::int32_t clampedData1) {
    if (objectId > 6u || objectId == 5u)
        return 0;
    const std::int64_t heal = static_cast<std::int64_t>(std::max<std::int32_t>(0, clampedData1)) * 4;
    return static_cast<std::int32_t>(std::min<std::int64_t>(
        heal, std::numeric_limits<std::int32_t>::max()));
}

std::optional<std::uint32_t> pe32SummonStatueSpeciesId(std::uint32_t objectId) {
    if (objectId == 58u)
        return 23u;
    if (objectId >= 28u && objectId <= 49u)
        return objectId - 27u;
    return std::nullopt;
}

std::optional<std::uint32_t> pe32EffigyTargetSpeciesId(std::uint32_t objectId) {
    if (objectId >= 62u && objectId <= 84u)
        return objectId - 61u;
    return std::nullopt;
}

std::int32_t pe32SyrinxPipesCharmChancePct(std::int32_t data2Strength, std::int32_t actorStat0x84) {
    const std::int64_t denom =
        static_cast<std::int64_t>(data2Strength) + static_cast<std::int64_t>(actorStat0x84);
    if (data2Strength <= 0 || denom <= 0)
        return 0;
    const std::int64_t pct = (static_cast<std::int64_t>(data2Strength) * 100) / denom;
    return static_cast<std::int32_t>(std::clamp<std::int64_t>(
        pct, 0, std::numeric_limits<std::int32_t>::max()));
}

std::int32_t pe32ApplyArtifactOutgoingMelee(std::int32_t baseDamage, bool gauntletActive) {
    if (baseDamage <= 0)
        return 0;
    if (!gauntletActive)
        return baseDamage;
    const std::int64_t scaled = static_cast<std::int64_t>(baseDamage) * 4;
    return static_cast<std::int32_t>(std::min<std::int64_t>(
        scaled, std::numeric_limits<std::int32_t>::max()));
}

std::int32_t pe32ApplyArtifactIncomingDamage(std::int32_t rawDamage,
                                             bool amuletActive,
                                             bool gauntletActive) {
    if (rawDamage <= 0 || amuletActive)
        return 0;
    return gauntletActive ? (rawDamage / 4) : rawDamage;
}

bool pe32UnlocksLockedChest(std::uint32_t objectId) {
    return objectId == 16u || objectId == 52u;
}

bool pe32DirectTriggerSupported(std::uint32_t objectId) {
    switch (objectId) {
    case 8u:
    case 9u:
    case 11u:
    case 12u:
    case 26u:
    case 27u:
    case 60u:
        return true;
    default:
        return false;
    }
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
    // Exact Chaos.exe 0x005447a1 (ObjectTable::LoadObjectsCfg G01): clamp object count to [0, 500].
    const std::size_t clampedCount = static_cast<std::size_t>(
        clampPe32ObjectCount(static_cast<std::int32_t>(
            std::min<std::size_t>(objects.objects.size(), 1000000u))));
    out.artifacts.reserve(clampedCount);
    for (std::size_t i = 0u; i < clampedCount; ++i)
        out.artifacts.push_back(buildRuleFromObjectSpec(objects.objects[i]));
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
        if (id == 57u || id == 61u) {
            spec.usedBy = assets::ObjectUser::none;
        } else if (id == 19u || id == 50u) {
            spec.usedBy = assets::ObjectUser::wizard;
        } else {
            spec.usedBy = assets::ObjectUser::creature;
        }
        if (id <= 56u) {
            spec.animNum = static_cast<std::int32_t>(102u + id);
        } else if (id == 58u) {
            spec.animNum = 159;
        } else if (id == 60u) {
            spec.animNum = 183;
        } else if (id >= 62u && id <= 84u) {
            spec.animNum = static_cast<std::int32_t>(98u + id); // 160..182
        } else if (id >= 97u && id <= 122u) {
            spec.animNum = static_cast<std::int32_t>(99u + id); // 196..221
        } else {
            spec.animNum = 0; // Clamped to 1 by loader
        }
        spec.data = {0.0, 0.0, 0.0, (id >= 85u) ? 0.0 : 1.0};
        spec.weighting = 0;
        raw.objects.push_back(spec);
    }

    auto setD = [&](std::uint32_t id, double d1, double d2 = 0.0, double d3 = 0.0, double d4 = 1.0,
                    std::int32_t weight = 0) {
        raw.objects[id].data = {d1, d2, d3, d4};
        raw.objects[id].weighting = weight;
    };

    // Exact installed CFG/Encrypted/objects.cfg entries 0..27
    setD(0,  25,   0,  0, 1, 500);
    setD(1,  15,   0,  0, 1, 500);
    setD(2,  10,   0,  0, 1, 500);
    setD(3,  20,   0,  0, 1, 500);
    setD(4,  30,   0,  0, 1, 500);
    setD(5,  5,    0,  0, 1, 0);
    setD(6,  50,   0,  0, 1, 500);
    setD(7,  1200, 0,  0, 3, 67);
    setD(8,  1200, 0,  0, 3, 67);
    setD(9,  20,   0,  0, 6, 67);
    setD(10, 29,   20, 10, 1, 67);
    setD(11, 20,   200, 0, 6, 67);
    setD(12, 100,  0,  0, 6, 67);
    setD(13, 0,    0,  0, 3, 67);
    setD(14, 100,  0,  0, 1, 0);
    setD(15, 20,   200, 0, 6, 0);
    setD(16, 100,  0,  0, 3, 0);
    setD(17, 1200, 0,  0, 6, 0);
    setD(18, 100,  0,  0, 6, 67);
    setD(19, 30,   0,  0, 1, 67);
    setD(20, 0,    0,  0, 1, 0);
    setD(21, 1200, 0,  0, 3, 0);
    setD(22, 8,    0,  0, 6, 67);
    setD(23, 100,  0,  0, 1, 0);
    setD(24, 1200, 0,  0, 6, 67);
    setD(25, 1,    0,  0, 1, 0);
    setD(26, 1200, 0,  0, 3, 67);
    setD(27, 5,    80, 0, 3, 67);

    // Summoning Statues 28..49 and 58
    for (std::uint32_t id = 28u; id <= 49u; ++id) {
        const std::int32_t wt = (id == 47u || id == 49u) ? 0 : 24;
        setD(id, 1, 0, 0, 1, wt);
    }
    setD(50, -1, 0, 0, 1, 0);
    setD(58, 1, 0, 0, 1, 0);
    setD(60, 100, 0, 0, 6, 0);

    // 23 Creature Effigies 62..84 (exact floating-point Data1 values from objects.cfg)
    constexpr std::array<double, 23> kEffigyData1{{
        15.6666666666667,  // 62 Brownie
        79.0,              // 63 Centaur
        27.3333333333333,  // 64 Elf
        145.666666666667,  // 65 Griffin
        99.0,              // 66 Knight
        25.6666666666667,  // 67 Phoenix
        65.6666666666667,  // 68 Unicorn
        72.3333333333333,  // 69 Hellhound
        115.666666666667,  // 70 Manticore
        35.6666666666667,  // 71 Redcap
        9.0,               // 72 Skeleton
        52.3333333333333,  // 73 Vampire
        24.0,              // 74 Wraith
        29.0,              // 75 Zombie
        12.3333333333333,  // 76 Bat
        6.0,               // 77 Basilisk
        119.0,             // 78 Crocodile
        165.666666666667,  // 79 Dragon
        29.0,              // 80 Faun
        175.666666666667,  // 81 Champion of Law
        139.0,             // 82 Troll
        40.6666666666667,  // 83 Spying Eye
        120.666666666667,  // 84 Champion of Chaos
    }};
    for (std::uint32_t i = 0; i < 23u; ++i) {
        const std::uint32_t id = 62u + i;
        const std::int32_t wt = (id == 81u || id == 83u || id == 84u) ? 0 : 24;
        setD(id, kEffigyData1[i], 0, 0, 3, wt);
    }

    return buildArtifactCatalog(raw);
}

ArtifactActivationResult activateArtifact(const ArtifactRuleSpec& spec,
                                          bool isWizard,
                                          std::vector<ActiveArtifactEffect>& activeEffects,
                                          CampaignProgression* progression) {
    ArtifactActivationResult result;
    if (isWizard ? !spec.usableByWizard : !spec.usableByCreature)
        return result;
    if (spec.dispatchKind == Pe32ObjectDispatchKind::noOp)
        return result;
    if (spec.dispatchKind == Pe32ObjectDispatchKind::errorBuzzer) {
        result.playedErrorBuzzer = true;
        return result;
    }

    result.applied = true;
    result.recalledFriendlies = (spec.dispatchKind == Pe32ObjectDispatchKind::drumOfConvocation);
    result.healthDelta = spec.healthRestore;
    result.manaDelta = spec.manaRestore;
    result.areaDamage = spec.directDamage;
    result.areaRadius = spec.effectRadius;
    result.damagesUndeadOnly = spec.damagesUndeadOnly;
    result.stunDurationTicks = spec.stunDurationTicks;
    result.charmStrength = spec.charmStrength;
    result.trapDurationTicks = spec.trapDurationTicks;
    result.summonSpeciesId = spec.summonSpeciesId;
    result.effigySpeciesId = spec.effigySpeciesId;
    result.castSpellId = spec.castSpellId;
    result.maxProjectileTargets = spec.maxProjectileTargets;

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

    bool giantGrowth = false;
    for (const auto& eff : activeEffects) {
        if (eff.remainingTicks == 0u)
            continue;
        const auto* spec = catalog.find(eff.objectId);
        if (!spec)
            continue;
        if (spec->grantsGiantGrowth) {
            giantGrowth = true;
            out.incomingDamageDivisor = std::max(out.incomingDamageDivisor, spec->incomingDamageDivisor);
        } else {
            out.meleeDamagePct += spec->meleeBonusPct;
        }
        out.speedPct += spec->speedBonusPct;
        out.bonusMagicResist += spec->magicResistBonus;
        out.bonusViewRange += spec->viewRangeBonus;
        out.reflectedDamage += spec->reflectedDamage;
        out.invisible = out.invisible || spec->grantsInvisibility;
        out.fireImmune = out.fireImmune || spec->grantsFireImmunity;
        out.magicImmune = out.magicImmune || spec->grantsMagicImmunity;
        out.damageImmune = out.damageImmune || spec->grantsDamageImmunity;
    }

    // Chaos.exe 0x0050c67e: Gauntlet of Might (+0x81d) multiplies outgoing melee damage by 4x.
    if (giantGrowth) {
        out.meleeDamagePct *= 4;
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

Pe32QuickBattleDeployResult pe32DeployQuickBattleArtefacts(
    const ArtifactCatalog& catalog,
    std::size_t candidateCount,
    std::uint32_t targetArtefacts,
    std::uint32_t maxManaSprites,
    const std::function<std::uint32_t()>& nextRngRaw) {
    Pe32QuickBattleDeployResult result;
    if (!nextRngRaw)
        return result;

    // 1. Exact 0x004eff4c..0x004eff72: sum ObjectSpec::Weighting (+0x1c) for IDs 0..96 (< 0x61).
    std::array<std::int32_t, kPe32QuickBattleWeightedObjectLimit> weights{};
    std::int32_t totalWeight = 0;
    for (std::uint32_t id = 0u; id < kPe32QuickBattleWeightedObjectLimit; ++id) {
        if (const auto* spec = catalog.find(id)) {
            const std::int32_t w = std::max<std::int32_t>(0, spec->weighting);
            weights[id] = w;
            totalWeight += w;
        }
    }
    result.totalWeight = totalWeight;
    if (candidateCount == 0u)
        return result;

    std::vector<bool> occupied(candidateCount, false);
    const std::size_t toPlace = std::min<std::size_t>(targetArtefacts, candidateCount);
    result.placements.reserve(std::min(candidateCount, toPlace + std::size_t(maxManaSprites)));

    // 2. Exact 0x004f01ad..0x004f02aa: weighted R250 draw across objects 0..96,
    //    retrying up to 2 * candidateCount times to find an unoccupied candidate marker.
    if (totalWeight > 0) {
        for (std::size_t step = 0u; step < toPlace; ++step) {
            const std::int32_t roll = static_cast<std::int32_t>(
                (nextRngRaw() & 0x7fffffffu) % static_cast<std::uint32_t>(totalWeight));
            std::uint32_t chosenId = kPe32QuickBattleWeightedObjectLimit;
            std::int32_t accum = 0;
            for (std::uint32_t id = 0u; id < kPe32QuickBattleWeightedObjectLimit; ++id) {
                if (weights[id] == 0)
                    continue;
                accum += weights[id];
                if (roll < accum) {
                    chosenId = id;
                    break;
                }
            }
            if (chosenId >= kPe32QuickBattleWeightedObjectLimit)
                break;

            std::size_t pickedIdx = 0u;
            std::size_t retries = candidateCount * 2u;
            while (true) {
                pickedIdx = static_cast<std::size_t>(
                    (nextRngRaw() & 0x7fffffffu) % static_cast<std::uint32_t>(candidateCount));
                if (!occupied[pickedIdx] || retries == 0u)
                    break;
                --retries;
            }
            if (occupied[pickedIdx])
                continue;
            occupied[pickedIdx] = true;
            if (chosenId == 19u)
                ++result.manaSpritesPlaced;
            result.placements.push_back({pickedIdx, chosenId, false});
        }
    }

    // 3. Exact 0x004f02b0..0x004f02e9: while popCount (+0x7f8) < MaxManaSprites (0x006a2890),
    //    backfill Mana Sprites (object 0x13 = 19) onto remaining unoccupied markers.
    std::size_t remainingBudget = candidateCount;
    while (result.manaSpritesPlaced < maxManaSprites && remainingBudget > 0u) {
        std::size_t pickedIdx = candidateCount;
        const std::size_t startIdx = static_cast<std::size_t>(
            (nextRngRaw() & 0x7fffffffu) % static_cast<std::uint32_t>(candidateCount));
        if (!occupied[startIdx]) {
            pickedIdx = startIdx;
        } else {
            for (std::size_t off = 1u; off < candidateCount; ++off) {
                const std::size_t probe = (startIdx + off) % candidateCount;
                if (!occupied[probe]) {
                    pickedIdx = probe;
                    break;
                }
            }
        }
        if (pickedIdx >= candidateCount)
            break;
        occupied[pickedIdx] = true;
        ++result.manaSpritesPlaced;
        --remainingBudget;
        result.placements.push_back({pickedIdx, 19u, true});
    }

    return result;
}

std::optional<std::uint32_t> pe32SelectQuickBattleDoorWallAnimSequence(
    const std::array<bool, 4>& wallPairsPresent,
    const std::array<std::uint16_t, 4>& upperTileIds) {
    for (std::uint32_t dir = 0u; dir < 4u; ++dir) {
        if (!wallPairsPresent[dir])
            continue;
        const std::uint16_t upper = upperTileIds[dir];
        const std::uint32_t offset = (upper >= 0xc9u && upper <= 0xccu) ? 8u : 0u;
        return dir + offset;
    }
    return std::nullopt;
}

bool pe32FindArtifactDropCell(
    int& x,
    int& y,
    int& z,
    int mapWidth,
    int mapHeight,
    int mapLayers,
    const std::function<Pe32ArtifactDropCellProbe(int cx, int cy, int cz)>& probeCell,
    bool wrapToroidal) {
    if (!probeCell || mapWidth <= 0 || mapHeight <= 0 || mapLayers <= 1)
        return false;
    const std::int64_t origX = x;
    const std::int64_t origY = y;
    const std::int64_t startZ = static_cast<std::int64_t>(z) + 2;
    const std::int64_t mapW = mapWidth;
    const std::int64_t mapH = mapHeight;
    const std::int64_t mapL = mapLayers;
    for (const auto& [dx, dy] : kPe32ArtifactDropSpiralOffsets) {
        std::int64_t cx = origX + dx;
        std::int64_t cy = origY + dy;
        std::int64_t cz = startZ;
        for (int zi = 0; zi < 5; ++zi, --cz) {
            if (cz < 1 || cz >= mapL)
                continue;
            if (wrapToroidal) {
                if (cx < 0)
                    cx += mapW;
                if (cx >= mapW)
                    cx -= mapW;
                if (cy < 0)
                    cy += mapH;
                if (cy >= mapH)
                    cy -= mapH;
            }
            if (cx < 0 || cx >= mapW || cy < 0 || cy >= mapH)
                continue;
            const auto probe = probeCell(static_cast<int>(cx), static_cast<int>(cy), static_cast<int>(cz));
            if (probe.isVoid)
                continue;
            if (probe.hasObject && probe.objectType != kPe32PlaceOfPowerObjectType)
                continue;
            bool standable = false;
            if (probe.terrainId == 0u) {
                standable = (probe.belowTerrainId != 0u &&
                             probe.belowClassification94 == 0x10 &&
                             (probe.belowFlagsB0 & 0x08u) != 0u);
            } else {
                standable = (probe.classification94 != 0x10 &&
                             (probe.flagsB0 & 0x08u) != 0u);
            }
            if (standable) {
                x = static_cast<int>(cx);
                y = static_cast<int>(cy);
                z = static_cast<int>(cz);
                return true;
            }
        }
    }
    return false;
}

Pe32SpawnWorldObjectDecision pe32EvaluateSpawnWorldObjectOrTriggerPedestal(
    const Pe32SpawnWorldObjectRequest& req,
    bool cellHasPedestal0x32,
    const std::array<Pe32PedestalNeighborProbe, 4>& cardinalNeighbors) noexcept {
    auto clampInt = [](std::int64_t v) noexcept -> int {
        return static_cast<int>(std::clamp<std::int64_t>(
            v, std::numeric_limits<int>::min(), std::numeric_limits<int>::max()));
    };
    Pe32SpawnWorldObjectDecision out;
    if (req.checkPedestalFlag && cellHasPedestal0x32) {
        for (std::uint32_t dir = 0u; dir < 4u; ++dir) {
            const auto& nb = cardinalNeighbors[dir];
            if ((nb.wallFlagsB0 & 0x10u) == 0u)
                continue;
            out.triggeredPedestal = true;
            out.pedestalDirection = dir;
            out.upperCellX = clampInt(static_cast<std::int64_t>(req.x) + kPe32DoorWallCardinalOffsets[dir].first);
            out.upperCellY = clampInt(static_cast<std::int64_t>(req.y) + kPe32DoorWallCardinalOffsets[dir].second);
            out.upperCellZ = clampInt(static_cast<std::int64_t>(req.z) + 1);
            std::uint32_t seq = dir;
            if (nb.upperTileId >= kPe32PedestalUpperTileMin &&
                nb.upperTileId <= kPe32PedestalUpperTileMax) {
                seq += 8u;
            }
            seq += 4u;
            out.doorsAniSequence = seq;
            out.attachDoorsAnim = !nb.upperAlreadyAnimated;
            out.pedestalStoredItemType = req.itemType;
            return out;
        }
    }
    out.triggeredPedestal = false;
    out.spawnData6a = req.data6a;
    out.spawnData6e = req.data6e;
    out.spawnData72 = req.data72;
    if (req.itemType >= kPe32ScrollObjectTypeMin &&
        req.itemType <= kPe32ScrollObjectTypeMax) {
        out.spawnData76 = 1u;
    } else {
        out.spawnData76 = req.data76;
    }
    return out;
}

} // namespace mnm::game
