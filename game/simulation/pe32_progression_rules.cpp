#include "pe32_progression_rules.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace mnm::game {
namespace {

constexpr std::array<const char*, 4> kRatingTierNames{
    "Initiate",
    "Apprentice",
    "Adept",
    "Wizard",
};

std::uint32_t clampDifficultyIndex(std::uint32_t raw) {
    return raw >= 3u ? 3u : raw;
}

std::string trimAscii(std::string_view sv) {
    std::size_t b = 0;
    while (b < sv.size() && std::isspace(static_cast<unsigned char>(sv[b])))
        ++b;
    std::size_t e = sv.size();
    while (e > b && std::isspace(static_cast<unsigned char>(sv[e - 1])))
        --e;
    return std::string(sv.substr(b, e - b));
}

std::string toUpperAscii(std::string s) {
    for (char& ch : s)
        ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    return s;
}

using IniSections = std::map<std::string, std::map<std::string, std::string>>;

IniSections parseIniText(std::string_view text) {
    IniSections sections;
    std::string current;
    std::size_t pos = 0;
    while (pos < text.size()) {
        const std::size_t nl = text.find('\n', pos);
        const std::size_t end = (nl == std::string_view::npos) ? text.size() : nl;
        std::string_view line = text.substr(pos, end - pos);
        pos = (nl == std::string_view::npos) ? text.size() : nl + 1;

        if (const std::size_t semi = line.find(';'); semi != std::string_view::npos)
            line = line.substr(0, semi);
        const std::string trimmed = trimAscii(line);
        if (trimmed.empty())
            continue;
        if (trimmed.front() == '[' && trimmed.back() == ']') {
            current = toUpperAscii(trimAscii(std::string_view(trimmed).substr(1, trimmed.size() - 2)));
            continue;
        }
        if (const std::size_t eq = trimmed.find('='); eq != std::string::npos) {
            const std::string key = toUpperAscii(trimAscii(std::string_view(trimmed).substr(0, eq)));
            const std::string val = trimAscii(std::string_view(trimmed).substr(eq + 1));
            if (!key.empty())
                sections[current][key] = val;
        }
    }
    return sections;
}

std::optional<std::int32_t> tryParseInt32(const std::string& s) {
    if (s.empty())
        return std::nullopt;
    try {
        std::size_t consumed = 0;
        const long long v = std::stoll(s, &consumed, 10);
        if (consumed == 0 || v < std::numeric_limits<std::int32_t>::min() ||
            v > std::numeric_limits<std::int32_t>::max()) {
            return std::nullopt;
        }
        return static_cast<std::int32_t>(v);
    } catch (...) {
        return std::nullopt;
    }
}

std::int32_t clampManaScalar(std::int32_t v) {
    // Exact [1, 100] clamp at 0x004e59e8..0x004e5fe5.
    return std::clamp<std::int32_t>(v, 1, 100);
}

} // namespace

std::int32_t pe32DivTrunc(std::int32_t numerator, std::int32_t denominator) {
    if (denominator == 0)
        throw std::invalid_argument("pe32DivTrunc: division by zero");
    if (numerator == std::numeric_limits<std::int32_t>::min() && denominator == -1)
        return std::numeric_limits<std::int32_t>::max();
    // C++17 guarantees signed integer division truncates toward zero (matches x86 idiv).
    return numerator / denominator;
}

Pe32DifficultyTable canonicalPe32DifficultyTable() {
    return Pe32DifficultyTable{};
}

Pe32DifficultyTable parsePe32DifficultyTableFromChaosCfg(std::string_view iniText) {
    Pe32DifficultyTable table = canonicalPe32DifficultyTable();
    const IniSections sections = parseIniText(iniText);
    const auto secIt = sections.find("DIFFICULTY");
    if (secIt == sections.end())
        return table;
    const auto& sec = secIt->second;

    auto readArray = [&](const char* prefix, std::array<std::int32_t, 4>& dst) {
        const std::string upperPrefix = toUpperAscii(prefix);
        for (std::size_t i = 0; i < 4u; ++i) {
            const std::string key = upperPrefix + std::to_string(i);
            if (const auto it = sec.find(key); it != sec.end()) {
                if (const auto parsed = tryParseInt32(it->second))
                    dst[i] = *parsed;
            }
        }
    };

    readArray("HealthModify", table.healthModify);
    readArray("ManaModify", table.manaModify);
    readArray("ControlModify", table.controlModify);
    readArray("MagicResistModify", table.magicResistModify);
    readArray("IntelligenceModify", table.intelligenceModify);
    readArray("CombatModify", table.combatModify);
    readArray("AIRandomness", table.aiRandomness);
    return table;
}

std::int32_t applyPe32DifficultyStat(std::int32_t baseStat,
                                     std::int32_t tablePct,
                                     std::int32_t wizardDifficultyModifier,
                                     std::int32_t gameMode) {
    if (wizardDifficultyModifier == 0 || gameMode != 0)
        return baseStat;
    auto clampI32 = [](std::int64_t v) noexcept -> std::int32_t {
        return static_cast<std::int32_t>(std::clamp<std::int64_t>(
            v, std::numeric_limits<std::int32_t>::min(),
            std::numeric_limits<std::int32_t>::max()));
    };
    const std::int64_t effNumerator =
        static_cast<std::int64_t>(tablePct) * static_cast<std::int64_t>(wizardDifficultyModifier);
    const std::int64_t effPct = clampI32(effNumerator / 100);
    const std::int64_t deltaNumerator =
        static_cast<std::int64_t>(baseStat) * effPct;
    const std::int64_t delta = deltaNumerator / 100;
    return clampI32(static_cast<std::int64_t>(baseStat) + delta);
}

Pe32WizardStats applyPe32DifficultyStats(const Pe32WizardStats& base,
                                         std::uint32_t difficulty,
                                         std::int32_t wizardDifficultyModifier,
                                         std::int32_t gameMode,
                                         const Pe32DifficultyTable& table) {
    const std::size_t d = clampDifficultyIndex(difficulty);
    Pe32WizardStats out;
    out.health =
        applyPe32DifficultyStat(base.health, table.healthModify[d], wizardDifficultyModifier, gameMode);
    out.mana =
        applyPe32DifficultyStat(base.mana, table.manaModify[d], wizardDifficultyModifier, gameMode);
    out.controlLimit = applyPe32DifficultyStat(
        base.controlLimit, table.controlModify[d], wizardDifficultyModifier, gameMode);
    out.magicResist = applyPe32DifficultyStat(
        base.magicResist, table.magicResistModify[d], wizardDifficultyModifier, gameMode);
    out.intelligence = applyPe32DifficultyStat(
        base.intelligence, table.intelligenceModify[d], wizardDifficultyModifier, gameMode);
    out.combatRating = applyPe32DifficultyStat(
        base.combatRating, table.combatModify[d], wizardDifficultyModifier, gameMode);
    return out;
}

std::int32_t pe32AiRandomnessPct(std::uint32_t difficulty, const Pe32DifficultyTable& table) {
    return table.aiRandomness[clampDifficultyIndex(difficulty)];
}

bool pe32ShouldUseRandomAiDecision(std::uint32_t rawPrngValue,
                                   std::uint32_t difficulty,
                                   const Pe32DifficultyTable& table) {
    const std::int32_t roll = static_cast<std::int32_t>((rawPrngValue & 0x7fffffffu) % 100u);
    return roll < pe32AiRandomnessPct(difficulty, table);
}

bool pe32ScenarioDifficultyAllows(std::uint32_t difficulty,
                                  std::int32_t minDifficulty,
                                  std::int32_t maxDifficulty) {
    const std::int32_t d = static_cast<std::int32_t>(clampDifficultyIndex(difficulty));
    if (minDifficulty != -1 && d < minDifficulty)
        return false;
    if (maxDifficulty != -1 && d > maxDifficulty)
        return false;
    return true;
}

void Pe32CampaignRating::recordVictory(std::int32_t maxRegionXp,
                                       std::int32_t earnedMissionXp,
                                       std::uint32_t difficulty) {
    const std::int64_t mult = static_cast<std::int64_t>(clampDifficultyIndex(difficulty)) + 1;
    const std::int64_t nextMax =
        static_cast<std::int64_t>(ratingMax) + 4ll * static_cast<std::int64_t>(std::max<std::int32_t>(0, maxRegionXp));
    const std::int64_t nextEarned =
        static_cast<std::int64_t>(ratingEarned) + mult * static_cast<std::int64_t>(std::max<std::int32_t>(0, earnedMissionXp));
    ratingMax = static_cast<std::int32_t>(
        std::clamp<std::int64_t>(nextMax, 0, std::numeric_limits<std::int32_t>::max()));
    ratingEarned = static_cast<std::int32_t>(
        std::clamp<std::int64_t>(nextEarned, 0, std::numeric_limits<std::int32_t>::max()));
}

Pe32CampaignRatingSummary Pe32CampaignRating::evaluate() const {
    Pe32CampaignRatingSummary summary;
    const std::int32_t quarter = pe32DivTrunc(ratingMax, 4);
    std::uint32_t tierIndex = 0;
    std::int32_t pct = 0;

    if (ratingMax > 0 && quarter > 0) {
        const std::int64_t q64 = static_cast<std::int64_t>(quarter);
        const std::int64_t score100 = static_cast<std::int64_t>(ratingEarned) * 100ll;
        std::int64_t pct64 = 0;
        if (ratingEarned <= quarter) {
            tierIndex = 0;
            pct64 = score100 / q64;
        } else if (ratingEarned <= 2ll * q64) {
            tierIndex = 1;
            pct64 = score100 / (2ll * q64);
        } else if (ratingEarned <= 3ll * q64) {
            tierIndex = 2;
            pct64 = score100 / (3ll * q64);
        } else {
            tierIndex = 3;
            pct64 = score100 / ratingMax;
        }
        pct = static_cast<std::int32_t>(std::clamp<std::int64_t>(
            pct64, std::numeric_limits<std::int32_t>::min(),
            std::numeric_limits<std::int32_t>::max()));
    }

    summary.tierIndex = tierIndex;
    summary.tierName = kRatingTierNames[tierIndex];
    summary.percent = pct;
    summary.formattedLabel =
        std::string("Rating: ") + summary.tierName + " (" + std::to_string(pct) + "%)";
    return summary;
}

Pe32CharacterUpgradeSpec canonicalPe32CharacterUpgradeSpec(Pe32CharacterStat stat) {
    switch (stat) {
    case Pe32CharacterStat::mana:
        return {0, 200, 5, 0.0, 0.6, 1.3};
    case Pe32CharacterStat::health:
        return {0, 800, 20, 0.0, 0.6, 1.3};
    case Pe32CharacterStat::controlLimit:
        return {0, 40, 1, 0.0, 0.5, 1.4};
    case Pe32CharacterStat::talismanLaw:
    case Pe32CharacterStat::talismanNeutral:
    case Pe32CharacterStat::talismanChaos:
        return {0, 7, 1, 0.0, 22.0, 1.1};
    }
    throw std::invalid_argument("unknown Pe32CharacterStat");
}

std::int32_t pe32CharacterUpgradePrice(std::int32_t currentValue,
                                       const Pe32CharacterUpgradeSpec& spec,
                                       bool isIncrease) {
    if (spec.increment <= 0)
        throw std::invalid_argument("pe32CharacterUpgradePrice: increment must be > 0");
    auto truncSafeI32 = [](double v) noexcept -> std::int32_t {
        if (!std::isfinite(v))
            return v > 0.0 ? std::numeric_limits<std::int32_t>::max() : 0;
        const double t = std::trunc(v);
        if (t <= static_cast<double>(std::numeric_limits<std::int32_t>::min()))
            return std::numeric_limits<std::int32_t>::min();
        if (t >= static_cast<double>(std::numeric_limits<std::int32_t>::max()))
            return std::numeric_limits<std::int32_t>::max();
        return static_cast<std::int32_t>(t);
    };
    std::int64_t index = pe32DivTrunc(currentValue, spec.increment);
    if (isIncrease)
        index += 1;
    if (index <= 0)
        return truncSafeI32(spec.initial);
    const double base = static_cast<double>(index) * spec.linear;
    const double raw = spec.initial + std::pow(base, spec.exponential);
    return truncSafeI32(raw);
}

Pe32ManaSystemRules canonicalPe32ManaSystemRules() {
    return Pe32ManaSystemRules{};
}

Pe32ManaSystemRules parsePe32ManaSystemRulesFromChaosCfg(std::string_view iniText) {
    Pe32ManaSystemRules rules = canonicalPe32ManaSystemRules();
    const IniSections sections = parseIniText(iniText);

    if (const auto secIt = sections.find("MANA_SYSTEM"); secIt != sections.end()) {
        const auto& sec = secIt->second;
        auto readScalar = [&](const char* key, std::int32_t& dst) {
            const std::string k = toUpperAscii(key);
            if (const auto it = sec.find(k); it != sec.end()) {
                if (const auto parsed = tryParseInt32(it->second))
                    dst = clampManaScalar(*parsed);
            }
        };
        readScalar("ManaGeneration", rules.manaGeneration);
        readScalar("ManaRecoveryDelay", rules.manaRecoveryDelay);
        readScalar("ManaRecovery", rules.manaRecovery);
        readScalar("LordBooster", rules.lordBooster);
        readScalar("KingBooster", rules.kingBooster);
    }

    if (const auto secIt = sections.find("WIZARD_LEVEL"); secIt != sections.end()) {
        if (const auto it = secIt->second.find("SPUPGRADELEVEL"); it != secIt->second.end()) {
            std::vector<std::int32_t> vals;
            std::size_t pos = 0;
            const std::string& raw = it->second;
            while (pos < raw.size() && vals.size() < 5u) {
                const std::size_t comma = raw.find(',', pos);
                const std::size_t end = (comma == std::string::npos) ? raw.size() : comma;
                const std::string tok = trimAscii(std::string_view(raw).substr(pos, end - pos));
                if (const auto parsed = tryParseInt32(tok))
                    vals.push_back(*parsed);
                pos = (comma == std::string::npos) ? raw.size() : comma + 1;
            }
            if (vals.size() == 5u) {
                for (std::size_t i = 0; i < 5u; ++i)
                    rules.spUpgradeLevels[i] = vals[i];
            }
        }
    }

    return rules;
}

std::uint32_t pe32WizardLevelForRegions(std::size_t regionsConquered,
                                        const Pe32ManaSystemRules& rules) {
    std::uint32_t level = 1;
    for (std::size_t i = 0; i < rules.spUpgradeLevels.size(); ++i) {
        const std::int32_t threshold = rules.spUpgradeLevels[i];
        if (threshold >= 0 && regionsConquered >= static_cast<std::size_t>(threshold))
            level = static_cast<std::uint32_t>(2u + i);
    }
    return level;
}

std::int32_t pe32ApplyCreatureRankBooster(std::int32_t baseStat,
                                          std::uint32_t creatureRank,
                                          const Pe32ManaSystemRules& rules) {
    if (baseStat <= 0)
        return baseStat;
    std::int32_t booster = 0;
    if (creatureRank == 1u)
        booster = rules.lordBooster;
    else if (creatureRank == 2u)
        booster = rules.kingBooster;
    else
        return baseStat;
    const std::int64_t bonus =
        (static_cast<std::int64_t>(baseStat) * static_cast<std::int64_t>(booster)) / 100ll;
    return static_cast<std::int32_t>(std::clamp<std::int64_t>(
        static_cast<std::int64_t>(baseStat) + bonus,
        std::numeric_limits<std::int32_t>::min(),
        std::numeric_limits<std::int32_t>::max()));
}

std::int32_t pe32DeathManaRefundWhole(std::int32_t castingCost,
                                      const Pe32ManaSystemRules& rules) {
    if (castingCost <= 0 || rules.manaGeneration <= 0)
        return 0;
    const std::int64_t refund =
        (static_cast<std::int64_t>(castingCost) * static_cast<std::int64_t>(rules.manaGeneration)) /
        100ll;
    return static_cast<std::int32_t>(std::min<std::int64_t>(
        refund, std::numeric_limits<std::int32_t>::max()));
}

std::int32_t pe32DeathManaRefundFp8(std::int32_t castingCost,
                                    const Pe32ManaSystemRules& rules) {
    const std::int64_t fp8 = static_cast<std::int64_t>(pe32DeathManaRefundWhole(castingCost, rules)) * 256;
    return static_cast<std::int32_t>(std::min<std::int64_t>(
        fp8, std::numeric_limits<std::int32_t>::max()));
}

bool pe32WizardAddKnownItem25(std::array<std::int32_t, kPe32WizardKnownItemSlots>& slots,
                               std::int32_t itemId) noexcept {
    // Exact 0x00590bd0..0x00590c0a: scan 25 slots (+0x8c) for existing itemId or first -1.
    for (std::size_t i = 0u; i < kPe32WizardKnownItemSlots; ++i) {
        if (slots[i] == itemId)
            return true;
        if (slots[i] == -1) {
            slots[i] = itemId;
            return true;
        }
    }
    return false;
}

void pe32ResetWizardSpellSlotsDefaults(Pe32WizardSpellSlotsDefaults& out) noexcept {
    // Exact 0x005755d0..0x00575604: fill 63 (+0xb4) & 25 (+0x1b0) with -1, zero 3 (+0x84..+0x8c).
    out.talismanAssign.fill(-1);
    out.knownItems.fill(-1);
    out.alignmentCounts.fill(0);
}

std::int32_t pe32WizardPoolFindFirstFree(
    const std::array<Pe32WizardPoolSlot, kPe32WizardPoolCapacity>& pool) noexcept {
    // Exact 0x00593ba0..0x00593bbb: first index in [0, 80) with active == 0, else -1.
    for (std::size_t i = 0u; i < kPe32WizardPoolCapacity; ++i) {
        if (!pool[i].active)
            return static_cast<std::int32_t>(i);
    }
    return -1;
}

std::optional<std::size_t> pe32WizardPoolFindAliveByName(
    const std::array<Pe32WizardPoolSlot, kPe32WizardPoolCapacity>& pool,
    std::string_view name) noexcept {
    // Exact 0x00593ff0..0x0059404c: first slot with flag08 == 0 and name == target.
    for (std::size_t i = 0u; i < kPe32WizardPoolCapacity; ++i) {
        if (!pool[i].flag08 && pool[i].name == name)
            return i;
    }
    return std::nullopt;
}

std::optional<std::size_t> pe32WizardPoolFindAnyByName(
    const std::array<Pe32WizardPoolSlot, kPe32WizardPoolCapacity>& pool,
    std::string_view name) noexcept {
    // Exact 0x00594050..0x005940a5: first slot with name == target.
    for (std::size_t i = 0u; i < kPe32WizardPoolCapacity; ++i) {
        if (pool[i].name == name)
            return i;
    }
    return std::nullopt;
}

std::int32_t pe32WizardPoolCountActiveByField38(
    const std::array<Pe32WizardPoolSlot, kPe32WizardPoolCapacity>& pool,
    std::int32_t value) noexcept {
    // Exact 0x00594200..0x00594221: count slots with active != 0 && field38 == value.
    std::int32_t count = 0;
    for (const auto& slot : pool) {
        if (slot.active && slot.field38 == value)
            ++count;
    }
    return count;
}

std::int32_t pe32WizardPoolCountActiveFlag08ByField38(
    const std::array<Pe32WizardPoolSlot, kPe32WizardPoolCapacity>& pool,
    std::int32_t value) noexcept {
    // Exact 0x00594230..0x0059425d: count slots with active != 0 && field38 == value && flag08 != 0.
    std::int32_t count = 0;
    for (const auto& slot : pool) {
        if (slot.active && slot.field38 == value && slot.flag08)
            ++count;
    }
    return count;
}

std::optional<std::size_t> pe32WizardPoolFindActiveById88(
    const std::array<Pe32WizardPoolSlot, kPe32WizardPoolCapacity>& pool,
    std::int32_t id88) noexcept {
    // Exact 0x00594260..0x0059428b: nullopt if id88 < 0, else first active slot with id88 match.
    if (id88 < 0)
        return std::nullopt;
    for (std::size_t i = 0u; i < kPe32WizardPoolCapacity; ++i) {
        if (pool[i].active && pool[i].id88 == id88)
            return i;
    }
    return std::nullopt;
}

void Pe32WorldObjQueue::clear() noexcept {
    count = 0;
    cursor = 0;
}

bool Pe32WorldObjQueue::peekFirst(Pe32WorldObjQueueEntry& out) noexcept {
    if (count <= 0)
        return false;
    out = entries[0];
    cursor = 1;
    return true;
}

bool Pe32WorldObjQueue::push(const Pe32WorldObjQueueEntry& entry) noexcept {
    if (count < 0 || static_cast<std::size_t>(count) >= kPe32WorldObjQueueCapacity)
        return false;
    entries[static_cast<std::size_t>(count)] = entry;
    ++count;
    return true;
}

std::array<Pe32QuickBattleMitemEntry, kPe32QuickBattleMitemCount>
canonicalPe32QuickBattleMitemTable() noexcept {
    // Exact installed CFG/Encrypted/mitems.cfg table (Item_0..Item_20):
    // {RawSelectionWeight, {LawSpell, NeutralSpell, ChaosSpell}, {0, 0, 0}}.
    // Note Items 1 (150), 3 (200), 4 (150) clamp to 100 in 0x00574f50 (total 1,490).
    return {{
        {100, {6u, 17u, 8u}, {0u, 0u, 0u}},
        {150, {41u, 71u, 52u}, {0u, 0u, 0u}},
        {50, {74u, 73u, 46u}, {0u, 0u, 0u}},
        {200, {1u, 15u, 10u}, {0u, 0u, 0u}},
        {150, {3u, 19u, 14u}, {0u, 0u, 0u}},
        {50, {83u, 34u, 35u}, {0u, 0u, 0u}},
        {50, {54u, 82u, 79u}, {0u, 0u, 0u}},
        {50, {69u, 72u, 65u}, {0u, 0u, 0u}},
        {50, {68u, 80u, 75u}, {0u, 0u, 0u}},
        {100, {7u, 16u, 11u}, {0u, 0u, 0u}},
        {100, {2u, 22u, 13u}, {0u, 0u, 0u}},
        {100, {4u, 21u, 9u}, {0u, 0u, 0u}},
        {50, {43u, 85u, 86u}, {0u, 0u, 0u}},
        {50, {50u, 44u, 42u}, {0u, 0u, 0u}},
        {50, {84u, 88u, 58u}, {0u, 0u, 0u}},
        {50, {92u, 70u, 91u}, {0u, 0u, 0u}},
        {40, {81u, 55u, 62u}, {0u, 0u, 0u}},
        {50, {78u, 87u, 33u}, {0u, 0u, 0u}},
        {50, {38u, 77u, 76u}, {0u, 0u, 0u}},
        {100, {5u, 60u, 12u}, {0u, 0u, 0u}},
        {100, {20u, 18u, 23u}, {0u, 0u, 0u}},
    }};
}

Pe32QuickBattleMitemSampleResult pe32SampleQuickBattleMagicItems(
    const std::array<Pe32QuickBattleMitemEntry, kPe32QuickBattleMitemCount>& items,
    std::int32_t requestedCount,
    std::uint32_t manaLimit,
    const std::function<std::uint32_t()>& nextRngRaw) {
    Pe32QuickBattleMitemSampleResult out;
    // Exact 0x005751f8..0x00575212: clamp requestedCount to [0, 21].
    if (requestedCount <= 0)
        out.clampedCount = 0;
    else if (requestedCount >= static_cast<std::int32_t>(kPe32QuickBattleMitemCount))
        out.clampedCount = static_cast<std::int32_t>(kPe32QuickBattleMitemCount);
    else
        out.clampedCount = requestedCount;

    // Exact 0x0057526f..0x00575309: build eligible {itemId, clampedWeight} pool.
    struct PoolSlot {
        std::int32_t itemId = -1;
        std::int32_t weight = 0;
    };
    std::array<PoolSlot, kPe32QuickBattleMitemCount> pool{};
    std::int32_t eligibleCount = 0;
    std::int32_t totalWeight = 0;
    for (std::size_t idx = 0u; idx < kPe32QuickBattleMitemCount; ++idx) {
        const std::int32_t w = pe32ClampMitemSelectionWeight(items[idx].selectionWeight);
        if (w <= 0)
            continue;
        // Exact 0x0057529c..0x005752d5: unsigned ManaCost <= manaLimit for all 3 spells.
        const auto& costs = items[idx].spellManaCosts;
        if (costs[0] > manaLimit || costs[1] > manaLimit || costs[2] > manaLimit)
            continue;
        pool[static_cast<std::size_t>(eligibleCount)] = {static_cast<std::int32_t>(idx), w};
        ++eligibleCount;
        totalWeight += w;
    }

    out.eligibleCount = eligibleCount;
    out.eligibleTotalWeight = totalWeight;
    if (out.clampedCount <= 0 || eligibleCount <= 0 || totalWeight <= 0)
        return out;

    // Exact 0x0057531d..0x005753b1: weighted without-replacement draw.
    out.pickedIds.reserve(static_cast<std::size_t>(std::min(out.clampedCount, eligibleCount)));
    std::int32_t remaining = eligibleCount;
    for (std::int32_t drawn = 0; drawn < out.clampedCount; ++drawn) {
        if (remaining <= 0 || totalWeight <= 0)
            break;
        const std::uint32_t rawRng = nextRngRaw ? nextRngRaw() : 0u;
        const std::int32_t roll = static_cast<std::int32_t>(
            (rawRng & 0x7fffffffu) % static_cast<std::uint32_t>(totalWeight));
        std::int32_t cum = 0;
        std::int32_t chosenSlot = 0;
        for (std::int32_t s = 0; s < eligibleCount; ++s) {
            if (pool[static_cast<std::size_t>(s)].itemId == -1)
                continue;
            cum += pool[static_cast<std::size_t>(s)].weight;
            if (roll < cum) {
                chosenSlot = s;
                break;
            }
        }
        auto& picked = pool[static_cast<std::size_t>(chosenSlot)];
        if (picked.itemId < 0)
            break;
        out.pickedIds.push_back(static_cast<std::uint32_t>(picked.itemId));
        picked.itemId = -1;
        totalWeight -= picked.weight;
        --remaining;
    }
    return out;
}

// ---------------------------------------------------------------------------
// Exact 0x0046bcb0 World::AutoHarvestRegionRewards (949 B)
// ---------------------------------------------------------------------------

Pe32AutoHarvestResult pe32AutoHarvestRegionRewards(const Pe32AutoHarvestInput& input) {
    Pe32AutoHarvestResult out{};
    // Exact 0x0046bcca: return immediately if local player wizard is absent/dead.
    if (!input.localPlayerWizardPresent)
        return out;

    auto lookupSpecData = [&](std::int32_t objectId) -> std::array<std::int32_t, 4> {
        if (input.lookupObjectSpecData)
            return input.lookupObjectSpecData(objectId);
        return {0, 0, 0, 0};
    };

    // Pass 1 (0x0046bcfc..0x0046be92): uncompleted difficulty-eligible EXPERIENCE (8)
    // and DEPLOYMENT (3) EVT events.
    for (const auto& ev : input.events) {
        if (ev.eventType == 8 && ev.state != 2) {
            if (!pe32ScenarioDifficultyAllows(input.difficulty, ev.minDifficulty, ev.maxDifficulty))
                continue;
            const std::int32_t itemGained =
                (ev.rawItemGained == -1)
                    ? -1
                    : static_cast<std::int32_t>(std::clamp<std::int64_t>(
                          static_cast<std::int64_t>(ev.rawItemGained) - kPe32HarvestRelicThresholdId,
                          std::numeric_limits<std::int32_t>::min(),
                          std::numeric_limits<std::int32_t>::max()));
            out.xpRewards.push_back({ev.xpAmount, ev.xpMessage, itemGained});
        }
        if (ev.eventType == 3 && ev.state != 2) {
            if (!pe32ScenarioDifficultyAllows(input.difficulty, ev.minDifficulty, ev.maxDifficulty))
                continue;
            if (!ev.deployCharacter.empty()) {
                // Exact 0x0046bdcd..0x0046be2b: 3 held-item slots at +0x39c.
                for (const std::int32_t itemId : ev.deployHeldItems) {
                    if (itemId == -1 || pe32IsAutoHarvestExcludedItemId(itemId))
                        continue;
                    out.itemGrants.push_back({itemId, lookupSpecData(itemId), true, 1u});
                }
            } else {
                // Exact 0x0046be33..0x0046be7f: standalone deployed object at +0x30c.
                const std::int32_t itemId = ev.deployStandaloneObjectId;
                if (itemId != -1 && !pe32IsAutoHarvestExcludedItemId(itemId)) {
                    out.itemGrants.push_back({itemId, lookupSpecData(itemId), true, 1u});
                }
            }
        }
    }

    // Pass 2 (0x0046be98..0x0046bf41): world relics/ingredients (>= 0x61 = 97)
    // and unopened chest payloads (type == 0x32 = 50).
    for (const auto& obj : input.worldObjects) {
        if (obj.objectType >= kPe32HarvestRelicThresholdId) {
            out.itemGrants.push_back({obj.objectType, obj.data, true, 2u});
        }
        if (obj.objectType == kPe32HarvestChestObjectId) {
            const std::int32_t payload = obj.data[0];
            if (!pe32IsAutoHarvestExcludedItemId(payload)) {
                out.itemGrants.push_back({payload, lookupSpecData(payload), true, 2u});
            }
        }
    }

    // Pass 3 (0x0046bf47..0x0046bfe7): other living creatures' 42-slot inventories.
    for (const auto& creature : input.creatures) {
        if (!creature.active || !creature.alive ||
            creature.creatureId == input.localPlayerCreatureId ||
            !creature.hasInventory) {
            continue;
        }
        const std::size_t slotLimit =
            std::min(creature.inventorySlots.size(), kPe32HarvestCreatureInventorySlots);
        for (std::size_t s = 0u; s < slotLimit; ++s) {
            const auto& slot = creature.inventorySlots[s];
            if (!slot.active || pe32IsAutoHarvestExcludedItemId(slot.objectId))
                continue;
            out.itemGrants.push_back({slot.objectId, slot.data, true, 3u});
        }
    }

    // Pass 4 (0x0046bfed..0x0046c060): remaining world ground artefacts (< 97,
    // excluding food <= 6, Mana Sprite 19, Chest 50, Scrolls 53..56, PoP 61), notify = false.
    for (const auto& obj : input.worldObjects) {
        if (pe32IsAutoHarvestExcludedItemId(obj.objectType, /*worldGroundPass=*/true))
            continue;
        out.itemGrants.push_back({obj.objectType, obj.data, false, 4u});
    }

    return out;
}

// ---------------------------------------------------------------------------
// Exact 0x00550e10 RealmView::ApplyBattleOutcome (689 B)
// ---------------------------------------------------------------------------

Pe32RealmBattleOutcomeResult pe32ApplyRealmBattleOutcome(
    Pe32RealmBattleOutcomeState& state) {
    Pe32RealmBattleOutcomeResult out{};
    const std::int32_t winner = state.winnerWizardIndex;
    const bool winnerValid =
        winner >= 0 && static_cast<std::size_t>(winner) < state.wizards.size();

    // Exact 0x00550e1c..0x00550e22: victory (+0xa27 == 1) vs non-victory split.
    if (state.battleOutcome == 1) {
        out.victory = true;
        state.lastWinnerGlobal = winner;

        const std::size_t requiredDiscoveredSize =
            static_cast<std::size_t>(kPe32GrimoireChapterCount * kPe32GrimoireSectionCount);
        if (state.grimoire.discovered.size() < requiredDiscoveredSize)
            state.grimoire.discovered.resize(requiredDiscoveredSize, 0u);

        const std::int32_t winnerAffil =
            winnerValid ? state.wizards[static_cast<std::size_t>(winner)].affiliation : 0;

        // Exact 0x00550e65..0x0055102c: scan wizards for stationary eligible rivals
        // sharing affiliation with winner.
        for (std::size_t i = 0u; i < state.wizards.size(); ++i) {
            if (static_cast<std::int32_t>(i) == winner)
                continue;
            auto& rival = state.wizards[i];
            if (!rival.eligible || rival.moving || rival.affiliation != winnerAffil)
                continue;

            rival.eligible = false;
            out.eliminatedWizards.push_back(static_cast<std::int32_t>(i));

            // Exact 0x00550ea0..0x00550ff8: transfer all regions owned by rival i to winner.
            for (std::size_t r = 0u; r < state.regionOwners.size(); ++r) {
                if (state.regionOwners[r] != static_cast<std::int32_t>(i))
                    continue;
                state.regionOwners[r] = winner;
                out.transferredRegions.push_back(static_cast<std::int32_t>(r));

                if (!state.playerGrimoireActive || state.regionOwners.empty())
                    continue;

                // Exact 0x00550f19..0x00550fbf: unlock Grimoire entries for adjacent regions.
                for (std::size_t j = 0u; j < state.regionOwners.size(); ++j) {
                    if (j == r)
                        continue;
                    const bool isAdj =
                        r < state.regionAdjacency.size() &&
                        j < state.regionAdjacency[r].size() &&
                        state.regionAdjacency[r][j];
                    if (!isAdj)
                        continue;

                    const std::int32_t chapter = state.realmIndex;
                    const std::int32_t section = static_cast<std::int32_t>(j) + 1;
                    if (chapter < 0 || chapter >= kPe32GrimoireChapterCount ||
                        section < 0 || section >= kPe32GrimoireSectionCount) {
                        continue;
                    }
                    const std::size_t flatIdx =
                        static_cast<std::size_t>(chapter * kPe32GrimoireSectionCount + section);
                    if (state.grimoire.discovered[flatIdx] >= 1u)
                        continue;
                    state.grimoire.discovered[flatIdx] = 1u;
                    out.newlyUnlockedGrimoireEntries.push_back({chapter, section});
                    if (state.grimoire.popupQueue.size() < kPe32GrimoirePopupQueueCap) {
                        state.grimoire.popupQueue.push_back({chapter, section});
                    }
                }
            }
        }
        return out;
    }

    // Exact 0x00551064..0x00551091: non-victory Celtic critical-wizard defeat latch.
    if (state.realmIndex == kPe32RealmCelticIndex && winnerValid &&
        state.wizards[static_cast<std::size_t>(winner)].criticalInCeltic) {
        state.celticCriticalDefeatLatched = true; // [0x659e3f] = 1
        state.realmSessionActive = false;         // [0x659e50] = 0
        out.latchedCelticDefeat = true;
        return out;
    }

    // Exact 0x00551092..0x005510c0: restore prior destination (0x65a05d -> 0x65af5d).
    state.lastWinnerGlobal = winner;
    if (winnerValid) {
        auto& w = state.wizards[static_cast<std::size_t>(winner)];
        w.currentDestination = w.priorDestination;
        out.restoredPriorDestination = true;
        out.restoredDestinationRegion = w.currentDestination;
    }
    return out;
}

// ---------------------------------------------------------------------------
// Exact 0x004ea5a0 SaveSystem::WriteNamedSave (996 B) .sav Envelope Codec
// ---------------------------------------------------------------------------

std::string pe32BuildNamedSavePath(std::string_view saveName) {
    // Exact 0x004ea5c1..0x004ea64c: "Save\\" + saveName + ".sav".
    std::string path("Save\\");
    path.append(saveName);
    path.append(".sav");
    return path;
}

Pe32NamedSaveWriteResult pe32EncodeNamedSaveEnvelope(
    const Pe32NamedSaveEnvelope& env,
    bool fileAlreadyExists,
    bool allowOverwrite) {
    Pe32NamedSaveWriteResult out{};
    // Exact 0x004ea64a..0x004ea679: return status 2 if file exists and !allowOverwrite.
    if (!allowOverwrite && fileAlreadyExists) {
        out.statusCode = 2;
        return out;
    }

    std::vector<std::uint8_t> buf;
    auto appendU32 = [&](std::uint32_t v) {
        buf.push_back(static_cast<std::uint8_t>(v & 0xffu));
        buf.push_back(static_cast<std::uint8_t>((v >> 8u) & 0xffu));
        buf.push_back(static_cast<std::uint8_t>((v >> 16u) & 0xffu));
        buf.push_back(static_cast<std::uint8_t>((v >> 24u) & 0xffu));
    };
    auto appendBytes = [&](const std::uint8_t* data, std::size_t n) {
        buf.insert(buf.end(), data, data + n);
    };

    // 1. 12-byte header (0x004ea6ba..0x004ea6f2): "SAV\0", version 0x14, totalSize placeholder.
    buf.push_back('S');
    buf.push_back('A');
    buf.push_back('V');
    buf.push_back('\0');
    appendU32(kPe32NamedSaveVersion);
    appendU32(0u); // backpatched at 0x004ea836..0x004ea84c

    // 2. 0x200 B metadata block (0x004ea703).
    appendBytes(env.metadata.data(), env.metadata.size());
    // 3. Wizard, realm, grimoire payloads (0x004ea720..0x004ea756).
    appendBytes(env.wizardPayload.data(), env.wizardPayload.size());
    appendBytes(env.realmPayload.data(), env.realmPayload.size());
    appendBytes(env.grimoirePayload.data(), env.grimoirePayload.size());
    // 4. 0x18 B global block (0x004ea764) + script payload (0x004ea781).
    appendBytes(env.globalBlock.data(), env.globalBlock.size());
    appendBytes(env.scriptPayload.data(), env.scriptPayload.size());
    // 5. Rating globals 0x6e2034 (ratingMax) & 0x6e2038 (ratingEarned) (0x004ea79a..0x004ea7be).
    appendU32(static_cast<std::uint32_t>(env.ratingMax));
    appendU32(static_cast<std::uint32_t>(env.ratingEarned));
    // 6. Battle-present marker: 0x17 if hasBattleWorld else 0x00 (0x004ea7cf..0x004ea7ed).
    appendU32(env.hasBattleWorld ? kPe32NamedSaveBattlePresentTag : 0u);
    if (env.hasBattleWorld) {
        // 7. Optional 0x18 B battle header (0x004ea805) + battle world payload (0x004ea81c).
        appendBytes(env.battleHeader.data(), env.battleHeader.size());
        appendBytes(env.battleWorldPayload.data(), env.battleWorldPayload.size());
    }

    // 8. Backpatch total size into header offset +8 (0x004ea836..0x004ea84c).
    const auto totalSize = static_cast<std::uint32_t>(buf.size());
    buf[8] = static_cast<std::uint8_t>(totalSize & 0xffu);
    buf[9] = static_cast<std::uint8_t>((totalSize >> 8u) & 0xffu);
    buf[10] = static_cast<std::uint8_t>((totalSize >> 16u) & 0xffu);
    buf[11] = static_cast<std::uint8_t>((totalSize >> 24u) & 0xffu);

    out.statusCode = 1;
    out.totalBytes = totalSize;
    out.encodedBytes = std::move(buf);
    return out;
}

bool pe32DecodeNamedSaveEnvelopeHeader(const std::vector<std::uint8_t>& bytes,
                                       std::uint32_t& outVersion,
                                       std::uint32_t& outTotalSize) noexcept {
    if (bytes.size() < kPe32NamedSaveHeaderBytes)
        return false;
    if (bytes[0] != 'S' || bytes[1] != 'A' || bytes[2] != 'V' || bytes[3] != '\0')
        return false;
    auto readU32 = [&](std::size_t off) -> std::uint32_t {
        return static_cast<std::uint32_t>(bytes[off]) |
               (static_cast<std::uint32_t>(bytes[off + 1u]) << 8u) |
               (static_cast<std::uint32_t>(bytes[off + 2u]) << 16u) |
               (static_cast<std::uint32_t>(bytes[off + 3u]) << 24u);
    };
    outVersion = readU32(4u);
    outTotalSize = readU32(8u);
    return outVersion == kPe32NamedSaveVersion && outTotalSize == bytes.size();
}

} // namespace mnm::game
