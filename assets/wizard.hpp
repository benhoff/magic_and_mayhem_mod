#pragma once
#include "persistence.hpp"

namespace mnm::assets {
struct WizardStats {
    std::string name;
    std::optional<std::string> animationFile;
    std::optional<std::int32_t> maxHealth, maxMana, intelligence, magicResistance,
        controlLimit, combatModifier, difficultyModifier;
    std::optional<std::int32_t> aggressiveAttack, cautiousAttack, occupyPowerPoint,
        collectMana, evadeDetection, scout, retreat, collectFood, protectWizard;
    std::optional<std::int32_t> startTalismansLaw, startTalismansNeutral, startTalismansChaos;
};
struct WizardItem {
    std::optional<bool> hasIt, researched;
};
struct WizardAction {
    std::optional<bool> valid;
    std::optional<bool> interrupt;
    std::optional<std::int32_t> beginTime, endTime, dependency, waitingTime, rating,
        numberOfActions, health, mana, sectionId, spellType, spellTargetId,
        xPosition, yPosition, zPosition, xTargetPosition, yTargetPosition, zTargetPosition;
    std::optional<std::string> nodeType, targetNodeType, destination, spellTarget;
};
// Exact Chaos.exe 0x00590c10 (Wizard::Load) runtime normalization contract.
inline constexpr std::size_t kPe32WizardMaxStartObjects = 42u;
inline constexpr std::size_t kPe32WizardMaxKnownMagicItems = 25u;
inline constexpr std::size_t kPe32WizardMaxActions = 10u;
inline constexpr std::int32_t kPe32WizardSpellIdMaxExclusive = 104; // 0x68

struct Pe32LoadedWizardAction {
    std::uint32_t slot = 0; // 1..10
    bool valid = false;
    bool interrupt = false;
    std::int32_t beginTime = 0, endTime = 0, dependency = 0;
    std::int32_t waitingTimeTicks = 0; // raw * 17 (0x00591e9c)
    std::int32_t numberOfActions = 0;  // "Infinite" -> -1 (0x00591f6b)
    std::int32_t rating = 0;           // (raw - 50) / 50 (0x00592052)
    std::int32_t spellType = -1;       // <= 0 || >= 104 -> -1 (0x00591a68)
    std::int32_t health = 0, mana = 0, sectionId = 0, spellTargetId = 0;
    std::int32_t xPosition = 0, yPosition = 0, zPosition = 0;
    std::int32_t xTargetPosition = 0, yTargetPosition = 0, zTargetPosition = 0;
};
struct Pe32LoadedWizard {
    std::string name;
    std::int32_t maxHealth = 100, maxMana = 100, intelligence = 50,
                 magicResistance = 0, controlLimit = 0,
                 combatModifier = 0, difficultyModifier = 0;
    std::array<std::int32_t, kPe32WizardMaxKnownMagicItems> magicItems{};
    std::vector<std::uint32_t> startObjects; // capped at 42 (0x2a at 0x0059156e)
    std::vector<Pe32LoadedWizardAction> actions; // ACTION_01..10 with Valid=TRUE
};
struct WizardDefinition {
    WizardStats stats;
    std::optional<bool> validWizardFile;
    std::map<std::uint32_t, WizardItem> items;
    // Absence and explicit false remain distinct. These are IDs, not asset paths.
    std::map<std::uint32_t, bool> startSpells, startObjects, startMagicItems;
    std::map<std::uint32_t, WizardAction> actions;
    Config config; // Comment-normalized properties, including unknown sections/keys.
    Bytes source; // Exact original bytes; owned independently of input/file.
};
struct WizardLimits {
    std::uint32_t inputBytes=256*1024, lines=8192, entries=4096,
        maximumIndex=65535, stringBytes=1024;
};
using WizardResult = PersistenceResult<WizardDefinition>;
// INTENTIONAL NATIVE FIX (RBF-09, see docs/retail-bug-fixes.md):
// When strictPe32V1000Data=false (native default), unpatched v1.000
// Wizards/Medieval164.wzd (Dinas Emrys) has its Name normalized from "Lucan"
// to official UK SP1's "UndeadLucan". Pass strictPe32V1000Data=true for
// raw v1.000 oracle parity.
WizardResult decodeWizard(const Bytes&, const WizardLimits& = {},
                          bool strictPe32V1000Data = false);
WizardResult loadWizard(AssetFile&, const WizardLimits& = {},
                        bool strictPe32V1000Data = false);
// Normalize a decoded WizardDefinition with exact Chaos.exe 0x00590c10 guards:
// non-zero stat overwrites, optional demo allowlist, 25-slot deduped magic items,
// 42-slot START_OBJECTS cap, ACTION_01..10 Valid=TRUE gating, *17 wait ticks,
// "Infinite" -> -1, (rating - 50) / 50, Interrupt, and SpellType clamp to -1.
Pe32LoadedWizard normalizePe32WizardLoad(const WizardDefinition&,
                                         bool demoMode = false);
}
