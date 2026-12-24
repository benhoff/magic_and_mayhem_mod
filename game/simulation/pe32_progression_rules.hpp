#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mnm::game {

// Exact static PE32 progression, difficulty, rating, Character Screen upgrade,
// wizard level, creature rank booster, and death mana refund formulas recovered
// from No-CD Chaos.exe (SHA-256 40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168).
// See research/runtime/pe32-difficulty-research-upgrade-formulas.md.
//
// Note: These rules implement exact static PE32 disassembly formulas in pure native C++17
// without Wine/Qt/PE32 hooks. Live runtime equivalence claims remain separate verification gates.

// Exact C / x86 idiv signed 32-bit integer division truncating toward zero.
// Throws std::invalid_argument on denominator == 0.
std::int32_t pe32DivTrunc(std::int32_t numerator, std::int32_t denominator);

// 7 contiguous int32_t[4] arrays loaded from CFG/Encrypted/chaos.cfg [DIFFICULTY]
// at 0x004e7622..0x004e7c50 (0x006e1fac..0x006e2018).
struct Pe32DifficultyTable {
    std::array<std::int32_t, 4> healthModify{-5, 0, 25, 55};
    std::array<std::int32_t, 4> manaModify{-25, 0, 25, 50};
    std::array<std::int32_t, 4> controlModify{-25, 0, 10, 20};
    std::array<std::int32_t, 4> magicResistModify{-20, 0, 25, 50};
    std::array<std::int32_t, 4> intelligenceModify{-20, 0, 25, 50};
    std::array<std::int32_t, 4> combatModify{-50, 0, 50, 100};
    std::array<std::int32_t, 4> aiRandomness{60, 15, 0, 0};
};

// Canonical table matching installed working/game-nocd/CFG/Encrypted/chaos.cfg.
Pe32DifficultyTable canonicalPe32DifficultyTable();

// Parses [DIFFICULTY] keys from decoded chaos.cfg INI text, falling back to
// canonical defaults for any omitted key.
Pe32DifficultyTable parsePe32DifficultyTableFromChaosCfg(std::string_view iniText);

// The 6 wizard fields modified at 0x005929ae..0x00592b33 (+0x40, +0x3c, +0x44, +0x48, +0x4c, +0x50).
struct Pe32WizardStats {
    std::int32_t health = 200;
    std::int32_t mana = 50;
    std::int32_t controlLimit = 15;
    std::int32_t magicResist = 45;
    std::int32_t intelligence = 45;
    std::int32_t combatRating = 0;

    bool operator==(const Pe32WizardStats& other) const {
        return health == other.health && mana == other.mana &&
               controlLimit == other.controlLimit && magicResist == other.magicResist &&
               intelligence == other.intelligence && combatRating == other.combatRating;
    }
    bool operator!=(const Pe32WizardStats& other) const { return !(*this == other); }
};

// Exact 0x005929ae..0x00592b33 single-stat scaling formula:
//   if wizardDifficultyModifier == 0 || gameMode != 0: return baseStat
//   effPct = trunc((tablePct * wizardDifficultyModifier) / 100)
//   delta  = trunc((baseStat * effPct) / 100)
//   return baseStat + delta
// Typical installed .wzd DifficultyModifier values:
//   0 = player/fixed wizard, +100 = enemy AI wizard, -50 = allied AI wizard (24 installed files).
std::int32_t applyPe32DifficultyStat(std::int32_t baseStat,
                                     std::int32_t tablePct,
                                     std::int32_t wizardDifficultyModifier,
                                     std::int32_t gameMode = 0);

Pe32WizardStats applyPe32DifficultyStats(
    const Pe32WizardStats& base,
    std::uint32_t difficulty,
    std::int32_t wizardDifficultyModifier,
    std::int32_t gameMode = 0,
    const Pe32DifficultyTable& table = canonicalPe32DifficultyTable());

// Exact 0x00423a21..0x00423a5c AIRandomness lookup and roll:
//   ((rawPrngValue & 0x7fffffff) % 100) < table.aiRandomness[difficulty]
std::int32_t pe32AiRandomnessPct(
    std::uint32_t difficulty,
    const Pe32DifficultyTable& table = canonicalPe32DifficultyTable());

bool pe32ShouldUseRandomAiDecision(
    std::uint32_t rawPrngValue,
    std::uint32_t difficulty,
    const Pe32DifficultyTable& table = canonicalPe32DifficultyTable());

// Exact scenario script inclusive difficulty gate (0x0046bd10..0x0046bd8f, 0x00565606, 0x0056c741).
// minDifficulty == -1 or maxDifficulty == -1 means unbounded on that side.
bool pe32ScenarioDifficultyAllows(std::uint32_t difficulty,
                                  std::int32_t minDifficulty,
                                  std::int32_t maxDifficulty);

// Exact Campaign Rating accumulator & 4-tier formatter (0x00474571..0x0047459a, 0x00474b60..0x00474c56).
// Globals 0x006e2034 (ratingMax) and 0x006e2038 (ratingEarned):
//   On victory:
//     ratingMax    += 4 * maxRegionXp
//     ratingEarned += (difficulty + 1) * earnedMissionXp
//   Formatter:
//     quarter = ratingMax / 4
//     tier 0 (Initiate):   score <= quarter     -> (score * 100) / quarter
//     tier 1 (Apprentice): score <= 2 * quarter -> (score * 100) / (2 * quarter)
//     tier 2 (Adept):      score <= 3 * quarter -> (score * 100) / (3 * quarter)
//     tier 3 (Wizard):     score >  3 * quarter -> (score * 100) / ratingMax
struct Pe32CampaignRatingSummary {
    std::uint32_t tierIndex = 0; // 0=Initiate, 1=Apprentice, 2=Adept, 3=Wizard
    const char* tierName = "Initiate";
    std::int32_t percent = 0;
    std::string formattedLabel = "Rating: Initiate (0%)";
};

struct Pe32CampaignRating {
    std::int32_t ratingMax = 0;    // 0x006e2034
    std::int32_t ratingEarned = 0; // 0x006e2038

    void reset() {
        ratingMax = 0;
        ratingEarned = 0;
    }

    void recordVictory(std::int32_t maxRegionXp,
                       std::int32_t earnedMissionXp,
                       std::uint32_t difficulty);

    Pe32CampaignRatingSummary evaluate() const;

    bool operator==(const Pe32CampaignRating& other) const {
        return ratingMax == other.ratingMax && ratingEarned == other.ratingEarned;
    }
    bool operator!=(const Pe32CampaignRating& other) const { return !(*this == other); }
};

// Exact Character Screen upgrade curve (0x004b5d10 + Interface/CharacterScreen/screen (Character Screen).cfg).
// Note: Magic Resistance and Intelligence are NOT purchasable on the original Character Screen.
enum class Pe32CharacterStat {
    mana,
    health,
    controlLimit,
    talismanLaw,
    talismanNeutral,
    talismanChaos,
};

struct Pe32CharacterUpgradeSpec {
    std::int32_t minimum = 0;
    std::int32_t maximum = 0;
    std::int32_t increment = 1;
    double initial = 0.0;
    double linear = 0.0;
    double exponential = 1.0;
};

Pe32CharacterUpgradeSpec canonicalPe32CharacterUpgradeSpec(Pe32CharacterStat stat);

// Exact 0x004b5d10 formula:
//   index = pe32DivTrunc(currentValue, spec.increment) + (isIncrease ? 1 : 0)
//   price = trunc(spec.initial + pow(double(index) * spec.linear, spec.exponential))
std::int32_t pe32CharacterUpgradePrice(std::int32_t currentValue,
                                       const Pe32CharacterUpgradeSpec& spec,
                                       bool isIncrease = true);

// Exact [MANA_SYSTEM] & [WIZARD_LEVEL] runtime constants from CFG/Encrypted/chaos.cfg
// (0x004e59c0..0x004e5fe5, clamped to [1, 100] for scalar fields).
// Note: HealthReduction (0x005e190c), DamagePoints (0x005e1918), and MPUpgradeLevel (0x006e000c)
// are write-only in Chaos.exe with zero runtime readers and are omitted from active rules.
struct Pe32ManaSystemRules {
    std::int32_t manaGeneration = 20;    // 0x005e1900 (% of cast cost refunded on creature death)
    std::int32_t manaRecoveryDelay = 30; // 0x005e1904 (frames between mana recovery ticks)
    std::int32_t manaRecovery = 1;       // 0x005e1908 (base mana recovered per tick)
    std::int32_t lordBooster = 50;       // 0x005e1910 (+% stat bonus at rank 1 Lord)
    std::int32_t kingBooster = 100;      // 0x005e1914 (+% stat bonus at rank 2 King)
    std::array<std::int32_t, 5> spUpgradeLevels{4, 8, 14, 20, 28}; // 0x006c4764..0x006c4774
};

Pe32ManaSystemRules canonicalPe32ManaSystemRules();
Pe32ManaSystemRules parsePe32ManaSystemRulesFromChaosCfg(std::string_view iniText);

// Exact 0x00593a90..0x00593aff Wizard Level progression from regions conquered (Levels 1..6).
std::uint32_t pe32WizardLevelForRegions(
    std::size_t regionsConquered,
    const Pe32ManaSystemRules& rules = canonicalPe32ManaSystemRules());

// Exact 0x00507661..0x005076a8 Lord (rank == 1) / King (rank == 2) creature stat booster:
//   stat + (stat * booster) / 100 (for non-negative stats; rank 0 returns baseStat unchanged).
std::int32_t pe32ApplyCreatureRankBooster(
    std::int32_t baseStat,
    std::uint32_t creatureRank,
    const Pe32ManaSystemRules& rules = canonicalPe32ManaSystemRules());

// Exact 0x0050799f..0x005079b7 creature death mana refund:
//   ((castingCost * manaGeneration) / 100) << 8 in 24.8 fixed-point mana units.
std::int32_t pe32DeathManaRefundWhole(
    std::int32_t castingCost,
    const Pe32ManaSystemRules& rules = canonicalPe32ManaSystemRules());

std::int32_t pe32DeathManaRefundFp8(
    std::int32_t castingCost,
    const Pe32ManaSystemRules& rules = canonicalPe32ManaSystemRules());

// ---------------------------------------------------------------------------
// Batch 7 < 100 B Band WizardPool 80-Slot Scans, Voice<->Species Switches,
// WorldObjQueue (32x16 B) & WizardSpellSlots/Campaign Helpers (22 funcs, 912 B)
// ---------------------------------------------------------------------------

inline constexpr std::size_t kPe32WizardPoolCapacity = 80u;            // 0x50 (stride 0x93a)
inline constexpr std::size_t kPe32WizardKnownItemSlots = 25u;          // 0x19 (+0x8c)
inline constexpr std::size_t kPe32WizardTalismanAssignSlots = 63u;     // 0x3f (3*21 at +0xb4)
inline constexpr std::size_t kPe32WorldObjQueueCapacity = 32u;         // 0x20 x 16 B = 0x200

// Exact 0x00505b40 (44 B): maps wizard voice {0,1,2,3} -> species {0,24,25,26};
// values > 3 pass through unchanged.
constexpr std::uint32_t pe32WizardVoiceToSpecies(std::uint32_t voice) noexcept {
    switch (voice) {
    case 0u: return 0u;
    case 1u: return 24u;
    case 2u: return 25u;
    case 3u: return 26u;
    default: return voice;
    }
}

// Exact 0x00505b80 (52 B): maps wizard species {0,24,25,26} -> voice {0,1,2,3};
// all other species IDs pass through unchanged.
constexpr std::uint32_t pe32WizardSpeciesToVoice(std::uint32_t species) noexcept {
    switch (species) {
    case 0u: return 0u;
    case 24u: return 1u;
    case 25u: return 2u;
    case 26u: return 3u;
    default: return species;
    }
}

// Exact 0x00590bd0 (61 B): deduplicated insert into 25-slot (+0x8c) known-item array
// (-1 denotes empty slot). Returns true if already present or inserted, false if full.
bool pe32WizardAddKnownItem25(std::array<std::int32_t, kPe32WizardKnownItemSlots>& slots,
                               std::int32_t itemId) noexcept;

// Exact 0x005755d0 (53 B): resets 63 talisman assignment slots (+0xb4) and 25 known-item
// slots (+0x1b0) to -1, and zeroes 3 alignment talisman counts (+0x84/+0x88/+0x8c).
struct Pe32WizardSpellSlotsDefaults {
    std::array<std::int32_t, kPe32WizardTalismanAssignSlots> talismanAssign{};
    std::array<std::int32_t, kPe32WizardKnownItemSlots> knownItems{};
    std::array<std::int32_t, 3> alignmentCounts{};
};

void pe32ResetWizardSpellSlotsDefaults(Pe32WizardSpellSlotsDefaults& out) noexcept;

// Exact 0x00593ba0 / 0x00593ff0 / 0x00594050 / 0x00594200 / 0x00594230 / 0x00594260:
// 80-slot WizardPool record summary & exact scan helpers.
struct Pe32WizardPoolSlot {
    bool active = false;        // +0x00 != 0
    bool flag08 = false;        // +0x08 != 0
    std::string name;           // +0x0c
    std::int32_t field38 = 0;   // +0x38
    std::int32_t id88 = -1;     // +0x88
};

std::int32_t pe32WizardPoolFindFirstFree(
    const std::array<Pe32WizardPoolSlot, kPe32WizardPoolCapacity>& pool) noexcept;
std::optional<std::size_t> pe32WizardPoolFindAliveByName(
    const std::array<Pe32WizardPoolSlot, kPe32WizardPoolCapacity>& pool,
    std::string_view name) noexcept;
std::optional<std::size_t> pe32WizardPoolFindAnyByName(
    const std::array<Pe32WizardPoolSlot, kPe32WizardPoolCapacity>& pool,
    std::string_view name) noexcept;
std::int32_t pe32WizardPoolCountActiveByField38(
    const std::array<Pe32WizardPoolSlot, kPe32WizardPoolCapacity>& pool,
    std::int32_t value) noexcept;
std::int32_t pe32WizardPoolCountActiveFlag08ByField38(
    const std::array<Pe32WizardPoolSlot, kPe32WizardPoolCapacity>& pool,
    std::int32_t value) noexcept;
std::optional<std::size_t> pe32WizardPoolFindActiveById88(
    const std::array<Pe32WizardPoolSlot, kPe32WizardPoolCapacity>& pool,
    std::int32_t id88) noexcept;

// Exact 0x004c1d40 / 0x004c1d70 / 0x004c1d80 / 0x004c1e10: 32 x 16 B WorldObjQueue.
struct Pe32WorldObjQueueEntry {
    std::uint32_t w0 = 0u;
    std::uint32_t w1 = 0u;
    std::uint32_t w2 = 0u;
    std::uint32_t w3 = 0u;

    bool operator==(const Pe32WorldObjQueueEntry& o) const noexcept {
        return w0 == o.w0 && w1 == o.w1 && w2 == o.w2 && w3 == o.w3;
    }
    bool operator!=(const Pe32WorldObjQueueEntry& o) const noexcept { return !(*this == o); }
};

struct Pe32WorldObjQueue {
    std::array<Pe32WorldObjQueueEntry, kPe32WorldObjQueueCapacity> entries{};
    std::int32_t count = 0;  // +0x04
    std::int32_t cursor = 0; // +0x08

    void clear() noexcept;                                        // 0x004c1d70
    bool peekFirst(Pe32WorldObjQueueEntry& out) noexcept;         // 0x004c1d80
    bool push(const Pe32WorldObjQueueEntry& entry) noexcept;      // 0x004c1e10
};

// ---------------------------------------------------------------------------
// Exact QuickBattle mitems.cfg spell-ID clamp (0x00574c70), SelectionWeight
// clamp (0x00574f50), and weighted without-replacement sampler (0x005751b0)
// ---------------------------------------------------------------------------

inline constexpr std::size_t kPe32QuickBattleMitemCount = 21u;   // 0x15 (Item_0..Item_20)
inline constexpr std::uint32_t kPe32MitemNoSpellSentinel = 92u;  // 0x5c
inline constexpr std::int32_t kPe32MitemWeightMax = 100;         // 0x64

// Exact 0x00574dcd..0x00574ddc: valid spell IDs are [0, 91]; negative or >= 92 -> 92.
constexpr std::uint32_t pe32ClampMitemSpellId(std::int32_t rawSpellId) noexcept {
    if (rawSpellId <= -1 || rawSpellId >= static_cast<std::int32_t>(kPe32MitemNoSpellSentinel))
        return kPe32MitemNoSpellSentinel;
    return static_cast<std::uint32_t>(rawSpellId);
}

// Exact 0x00574ff6..0x00575010: SelectionWeight clamped to [0, 100].
constexpr std::int32_t pe32ClampMitemSelectionWeight(std::int32_t rawWeight) noexcept {
    if (rawWeight <= 0)
        return 0;
    if (rawWeight >= kPe32MitemWeightMax)
        return kPe32MitemWeightMax;
    return rawWeight;
}

struct Pe32QuickBattleMitemEntry {
    std::int32_t selectionWeight = 0;            // raw or clamped SelectionWeight
    std::array<std::uint32_t, 3> spellIds{       // {Law, Neutral, Chaos}
        kPe32MitemNoSpellSentinel,
        kPe32MitemNoSpellSentinel,
        kPe32MitemNoSpellSentinel,
    };
    std::array<std::uint32_t, 3> spellManaCosts{0u, 0u, 0u}; // ManaCost for each slot
};

struct Pe32QuickBattleMitemSampleResult {
    std::vector<std::uint32_t> pickedIds;
    std::int32_t clampedCount = 0;
    std::int32_t eligibleCount = 0;
    std::int32_t eligibleTotalWeight = 0;
};

// Canonical 21-item mitems.cfg table with exact installed Law/Neutral/Chaos spell IDs,
// raw SelectionWeights (sum = 1,690; clamped sum = 1,490), and zero default mana costs
// (callers with loaded spells.cfg populate spellManaCosts per entry).
std::array<Pe32QuickBattleMitemEntry, kPe32QuickBattleMitemCount>
canonicalPe32QuickBattleMitemTable() noexcept;

// Exact 0x005751b0..0x005753d6 QuickBattle weighted magic-item sampler:
//   1. Clamp requestedCount to [0, 21] (0x005751f8..0x00575212).
//   2. Filter Item_0..Item_20: clamped SelectionWeight > 0 and all 3 spell ManaCosts
//      <= manaLimit (unsigned comparison `ja` at 0x0057529c..0x005752d5).
//   3. Draw up to clampedCount distinct item indices without replacement using
//      roll = (nextRngRaw() & 0x7fffffff) % remainingTotalWeight (0x00575334..0x00575394).
Pe32QuickBattleMitemSampleResult pe32SampleQuickBattleMagicItems(
    const std::array<Pe32QuickBattleMitemEntry, kPe32QuickBattleMitemCount>& items,
    std::int32_t requestedCount,
    std::uint32_t manaLimit,
    const std::function<std::uint32_t()>& nextRngRaw);

// ---------------------------------------------------------------------------
// Exact 0x0046bcb0 World::AutoHarvestRegionRewards (949 B) 4-Pass Harvester
// ---------------------------------------------------------------------------

inline constexpr std::int32_t kPe32HarvestChestObjectId = 50;        // 0x32
inline constexpr std::int32_t kPe32HarvestPlaceOfPowerObjectId = 61; // 0x3d
inline constexpr std::int32_t kPe32HarvestRelicThresholdId = 97;     // 0x61
inline constexpr std::size_t kPe32HarvestCreatureInventorySlots = 42u; // 0x2a

// Exact exclusion predicate repeated at 0x0046bde2..0x0046bdf1, 0x0046bef0..0x0046beff,
// 0x0046bfa2..0x0046bfb1, and 0x0046c017..0x0046c038:
// Always excludes food (<= 6), Mana Sprite (19 = 0x13), and scrolls (53..56 = 0x35..0x38).
// In Pass 4 (worldGroundPass == true), additionally excludes relics (>= 97),
// Chest (50 = 0x32), and Place of Power (61 = 0x3d).
constexpr bool pe32IsAutoHarvestExcludedItemId(
    std::int32_t objectId,
    bool worldGroundPass = false) noexcept {
    if (objectId <= 6 || objectId == 19 || (objectId >= 53 && objectId <= 56))
        return true;
    if (worldGroundPass &&
        (objectId >= kPe32HarvestRelicThresholdId ||
         objectId == kPe32HarvestChestObjectId ||
         objectId == kPe32HarvestPlaceOfPowerObjectId)) {
        return true;
    }
    return false;
}

struct Pe32AutoHarvestEvtEvent {
    std::int32_t eventType = 0;         // 8 = EXPERIENCE, 3 = DEPLOYMENT
    std::int32_t state = 0;             // 2 = already completed/skipped
    std::int32_t minDifficulty = -1;    // +0x6c (-1 = unbounded)
    std::int32_t maxDifficulty = -1;    // +0x70 (-1 = unbounded)
    std::int32_t xpAmount = 0;          // +0x2c8 (for type 8)
    std::string xpMessage;              // +0x2cc (for type 8)
    std::int32_t rawItemGained = -1;    // +0x3cc (-1 or >= 97 -> rawItemGained - 97)
    std::string deployCharacter;        // +0x2c8 (empty => standalone object at +0x30c)
    std::array<std::int32_t, 3> deployHeldItems{-1, -1, -1}; // +0x39c[0..2]
    std::int32_t deployStandaloneObjectId = -1; // +0x30c
};

struct Pe32AutoHarvestWorldObject {
    std::int32_t objectType = 0;            // +0x2a
    std::array<std::int32_t, 4> data{};     // +0x6a..+0x76 (data[0] = chest payload for type 50)
};

struct Pe32AutoHarvestInventorySlot {
    std::int32_t objectId = 0;              // slot + 0x00
    std::array<std::int32_t, 4> data{};     // slot + 0x04..+0x10
    bool active = false;                    // slot + 0x14 != 0
};

struct Pe32AutoHarvestCreature {
    std::int32_t creatureId = 0;
    bool active = true;                     // +0x04 != 0
    bool alive = true;                      // +0xe4 != 0
    bool hasInventory = false;              // +0x178 != 0
    std::vector<Pe32AutoHarvestInventorySlot> inventorySlots;
};

struct Pe32AutoHarvestInput {
    bool localPlayerWizardPresent = true;   // 0x00466870([0x644520]) != nullptr
    std::uint32_t difficulty = 1u;          // [0x689924]
    std::int32_t localPlayerCreatureId = 0; // skipped in Pass 3 (0x0046bf80)
    std::vector<Pe32AutoHarvestEvtEvent> events;
    std::vector<Pe32AutoHarvestWorldObject> worldObjects;
    std::vector<Pe32AutoHarvestCreature> creatures;
    std::function<std::array<std::int32_t, 4>(std::int32_t)> lookupObjectSpecData;
};

struct Pe32AutoHarvestXpReward {
    std::int32_t xpAmount = 0;
    std::string message;
    std::int32_t itemGainedId = -1; // rawItemGained == -1 ? -1 : rawItemGained - 97
};

struct Pe32AutoHarvestItemGrant {
    std::int32_t objectId = 0;
    std::array<std::int32_t, 4> data{};
    bool notify = true; // true in Passes 1..3, false in Pass 4
    std::uint8_t pass = 1u;
};

struct Pe32AutoHarvestResult {
    std::vector<Pe32AutoHarvestXpReward> xpRewards;
    std::vector<Pe32AutoHarvestItemGrant> itemGrants;
};

Pe32AutoHarvestResult pe32AutoHarvestRegionRewards(const Pe32AutoHarvestInput& input);

// ---------------------------------------------------------------------------
// Exact 0x00550e10 RealmView::ApplyBattleOutcome (689 B)
// ---------------------------------------------------------------------------

inline constexpr std::int32_t kPe32RealmCelticIndex = 1;
inline constexpr std::int32_t kPe32GrimoireChapterCount = 10;       // 0x0a
inline constexpr std::int32_t kPe32GrimoireSectionCount = 124;      // 0x7c
inline constexpr std::size_t kPe32GrimoirePopupQueueCap = 20u;      // 0x14

struct Pe32RealmWizardState {
    bool eligible = true;                   // +0x1795 / [0x65ab9d]
    bool moving = false;                    // +0xc5d != 0
    std::int32_t affiliation = 0;           // +0x1a15
    bool criticalInCeltic = false;          // [4*w + 0x65ae1d] == 1
    std::int32_t priorDestination = -1;     // [20*w + 0x65a05d]
    std::int32_t currentDestination = -1;   // [4*w + 0x65af5d]
};

struct Pe32RealmGrimoireState {
    std::vector<std::uint8_t> discovered;   // flat [chapter * 124 + section]
    std::vector<std::pair<std::int32_t, std::int32_t>> popupQueue; // capped at 20
};

struct Pe32RealmBattleOutcomeState {
    std::int32_t realmIndex = 0;            // 0x4bfb10 (1 = Celtic)
    std::int32_t battleOutcome = 0;         // +0xa27 (1 = victory)
    std::int32_t winnerWizardIndex = 0;     // +0xb49
    bool playerGrimoireActive = true;       // [0x65bb86] != 0
    std::vector<Pe32RealmWizardState> wizards;
    std::vector<std::int32_t> regionOwners; // [0x65b1dd]
    std::vector<std::vector<bool>> regionAdjacency; // N x N matrix
    Pe32RealmGrimoireState grimoire;
    std::int32_t lastWinnerGlobal = -1;     // [0x6f2d10]
    bool celticCriticalDefeatLatched = false; // [0x659e3f]
    bool realmSessionActive = true;         // [0x659e50]
};

struct Pe32RealmBattleOutcomeResult {
    bool victory = false;
    std::vector<std::int32_t> eliminatedWizards;
    std::vector<std::int32_t> transferredRegions;
    std::vector<std::pair<std::int32_t, std::int32_t>> newlyUnlockedGrimoireEntries;
    bool latchedCelticDefeat = false;
    bool restoredPriorDestination = false;
    std::int32_t restoredDestinationRegion = -1;
};

Pe32RealmBattleOutcomeResult pe32ApplyRealmBattleOutcome(
    Pe32RealmBattleOutcomeState& state);

// ---------------------------------------------------------------------------
// Exact 0x004ea5a0 SaveSystem::WriteNamedSave (996 B) .sav Envelope Codec
// ---------------------------------------------------------------------------

inline constexpr std::uint32_t kPe32NamedSaveVersion = 0x14u; // 20 (0x004ea6e9)
inline constexpr std::size_t kPe32NamedSaveHeaderBytes = 12u; // "SAV\0" + version + totalSize
inline constexpr std::size_t kPe32NamedSaveMetaBytes = 0x200u; // 512 B (0x004ea705)
inline constexpr std::size_t kPe32NamedSaveGlobalBlockBytes = 0x18u; // 24 B (0x004ea767)
inline constexpr std::size_t kPe32NamedSaveBattleHeaderBytes = 0x18u; // 24 B (0x004ea808)
inline constexpr std::uint32_t kPe32NamedSaveBattlePresentTag = 0x17u; // 23 (0x004ea7df)

// Exact 0x004ea5c1..0x004ea64c: builds "Save\\<name>.sav".
std::string pe32BuildNamedSavePath(std::string_view saveName);

struct Pe32NamedSaveEnvelope {
    std::array<std::uint8_t, kPe32NamedSaveMetaBytes> metadata{}; // 0x200 B [0x6ddd58]
    std::vector<std::uint8_t> wizardPayload;                      // 0x594290
    std::vector<std::uint8_t> realmPayload;                       // 0x54e750
    std::vector<std::uint8_t> grimoirePayload;                    // 0x577580
    std::array<std::uint8_t, kPe32NamedSaveGlobalBlockBytes> globalBlock{}; // 0x18 B [0x689910]
    std::vector<std::uint8_t> scriptPayload;                      // 0x56d200
    std::int32_t ratingMax = 0;                                   // [0x6e2034]
    std::int32_t ratingEarned = 0;                                // [0x6e2038]
    bool hasBattleWorld = false;                                  // [0x6c54dc] != 0 -> tag 0x17
    std::array<std::uint8_t, kPe32NamedSaveBattleHeaderBytes> battleHeader{}; // 0x18 B [0x656620]
    std::vector<std::uint8_t> battleWorldPayload;                 // 0x4713a0
};

struct Pe32NamedSaveWriteResult {
    std::int32_t statusCode = 0; // 1 = ok, 2 = exists & !allowOverwrite, 0 = error
    std::uint32_t totalBytes = 0u;
    std::vector<std::uint8_t> encodedBytes;
};

// Exact 0x004ea5a0 WriteNamedSave binary layout encoder + overwrite guard.
Pe32NamedSaveWriteResult pe32EncodeNamedSaveEnvelope(
    const Pe32NamedSaveEnvelope& env,
    bool fileAlreadyExists,
    bool allowOverwrite);

// Companion structural decoder verifying header magic "SAV\0", version 0x14,
// backpatched total size, rating fields, and optional battle tag (0x17 vs 0x00).
bool pe32DecodeNamedSaveEnvelopeHeader(const std::vector<std::uint8_t>& bytes,
                                       std::uint32_t& outVersion,
                                       std::uint32_t& outTotalSize) noexcept;

} // namespace mnm::game
