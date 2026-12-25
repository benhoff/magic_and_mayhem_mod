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

} // namespace mnm::game
