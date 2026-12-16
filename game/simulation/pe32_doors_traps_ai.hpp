#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace mnm::game {

// Pure-native static PE32 rules for Doors (CFG/doors.cfg, 0x00487570, 0x004F35D0,
// 0x0050F850), Scenario Traps (EventType = 5, 0x0055AC15, 0x00569C80..0x0056A897),
// and Empirical AI Utility Fusion (CFG/Encrypted/ai.cfg, 0x00407F60..0x0040EE61)
// recovered from No-CD Chaos.exe (40209ca7).
//
// Authoritative references:
//   - research/runtime/pe32-doors-traps-ai-formulas.md
//   - tools/verify-pe32-doors-traps-ai-formulas.py
//
// Scope boundary: static PE32 formula implementation only (zero Qt, Wine, or PE32
// hook dependencies). Live runtime equivalence (live_equivalence) and
// live_replacement remain separate unpromoted milestones.

// ===========================================================================
// 1. PE32 Doors & Gates (0x00487570, 0x004F35D0, 0x0050F850)
// ===========================================================================
inline constexpr std::int32_t kPe32DoorMaxCount = 500;           // 0x1F4
inline constexpr std::int32_t kPe32DoorMaxHeight = 10;           // 0x0A
inline constexpr std::int32_t kPe32DoorMaxU16Cap = 9999;         // 0x270F
inline constexpr std::uint16_t kPe32DoorTileFlagUnlocked = 0x0080u;
inline constexpr std::uint16_t kPe32DoorTileFlagLocked = 0x0100u;
inline constexpr std::uint16_t kPe32DoorTileFlagClearMask = 0xFE7Fu;
inline constexpr std::int32_t kPe32DoorHardcodedSoundId = 813;   // 0x032D
inline constexpr std::int32_t kPe32DoorKeySingleUseObjectId = 51; // 0x33 (Door Key)
inline constexpr std::int32_t kPe32DoorKeyMultiUseObjectId = 16;  // 0x10 (Hand of Glory)

inline constexpr std::array<std::int32_t, 4> kPe32DoorWizardSpeciesIds{{0, 24, 25, 26}};

inline constexpr std::array<std::pair<std::int32_t, std::int32_t>, 4>
    kPe32DoorOrthogonalNeighbors{{{0, -1}, {1, 0}, {0, 1}, {-1, 0}}};

inline constexpr std::array<std::pair<std::int32_t, std::int32_t>, 4>
    kPe32DoorProximity1x1Offsets{{{0, -1}, {1, 0}, {0, 1}, {-1, 0}}};

inline constexpr std::array<std::pair<std::int32_t, std::int32_t>, 4>
    kPe32DoorProximity2x2Offsets{{{0, -1}, {2, 0}, {1, 2}, {-1, 2}}};

struct Pe32DoorInventorySlot {
    std::int32_t objectId = -1;
    bool active = false;
};

struct Pe32DoorOpenCheck {
    bool canOpen = false;
    std::optional<std::size_t> matchedInventorySlot;
};

// Exact loader clamps (0x00487667..0x00487966).
std::int32_t pe32DoorClampCount(std::int32_t rawCount) noexcept;
std::int32_t pe32DoorClampHeight(std::int32_t rawHeight) noexcept;
std::int32_t pe32DoorClampU16Cap(std::int32_t rawValue) noexcept;

// Exact 0x004F36EA..0x004F3711 vertical span multiplier (1, 2, or 4).
std::int32_t pe32DoorSpanMultiplier(std::int32_t tileA,
                                    std::int32_t tileB,
                                    std::int32_t tileC) noexcept;

// Total vertical slices cleared by OpenDoor (Height * spanMultiplier).
std::int32_t pe32DoorClearSliceCount(std::int32_t height,
                                     std::int32_t tileA,
                                     std::int32_t tileB,
                                     std::int32_t tileC) noexcept;

bool pe32DoorIsWizardSpecies(std::int32_t speciesId) noexcept;
bool pe32DoorIsKeyObject(std::int32_t objectId) noexcept;

// Post-load tile pass (0x0048797D..0x004879E4): sets 0x0080 when terrain has a
// valid doorDef index and DoorDef.ObjectNum == -1 (NONE).
std::uint16_t pe32DoorPostLoadTileFlags(std::uint16_t existingFlags,
                                        bool hasDoorDef,
                                        std::int32_t doorObjectNum) noexcept;

// OpenDoor flag clearing (0x004F3766): clears both 0x0080 and 0x0100.
constexpr std::uint16_t pe32DoorClearTileFlags(std::uint16_t tileFlags) noexcept {
    return static_cast<std::uint16_t>(tileFlags & kPe32DoorTileFlagClearMask);
}

// Exact 0x0050F8DE..0x0050FA7A proximity door-open & wizard-only key unlock check.
Pe32DoorOpenCheck pe32DoorCanOpenTile(
    std::uint16_t tileFlags,
    std::int32_t speciesId,
    const std::vector<Pe32DoorInventorySlot>& inventory,
    bool cheatOverride = false) noexcept;

// ===========================================================================
// 2. PE32 Scenario Traps (EventType = 5, 0x0055AC15, 0x00569C80..0x0056A897)
// ===========================================================================
inline constexpr std::int32_t kPe32TrapSpellTeleport = 55;     // 0x37
inline constexpr std::int32_t kPe32TrapSpellUnsummon = 60;     // 0x3C
inline constexpr std::int32_t kPe32TrapUnsummonSoundId = 728;  // 0x02D8
inline constexpr std::int32_t kPe32TrapDefaultCaster = -1;
inline constexpr std::int32_t kPe32TrapDefaultPower = 4;

enum class Pe32TrapTarget : std::uint8_t {
    None = 0,
    Character = 1,
    Location = 2,
    Triggering = 6,
    Active = 7,
};

enum class Pe32TrapTerrainEvent : std::uint8_t {
    None = 0,
    Destruction = 1,
    Collapse = 2,
    Creation = 3,
};

enum class Pe32TrapPromotion : std::uint8_t {
    Common = 0,
    Lord = 1,
    King = 2,
};

enum class Pe32TrapSpellDispatch : std::uint8_t {
    None = 0,
    TeleportSwap = 1,    // Spell 55 (0x0056A093): swap source & target, power=4, caster=-1
    DirectUnsummon = 2,  // Spell 60 (0x00569F97): direct unsummon + sound 728
    GenericSpellCast = 3 // All other spells (0x00569EF8): cast with caster=-1, power=4
};

struct Pe32PixelCoord3D {
    std::int32_t x = 0;
    std::int32_t y = 0;
    std::int32_t z = 0;
};

Pe32TrapTarget pe32TrapParseTarget(std::string_view token) noexcept;
Pe32TrapTerrainEvent pe32TrapParseTerrainEvent(std::string_view token) noexcept;
Pe32TrapPromotion pe32TrapParsePromotion(std::string_view token) noexcept;
Pe32TrapSpellDispatch pe32TrapClassifySpell(std::int32_t trapSpell) noexcept;

// Exact 0x00569EE0 tile-to-pixel center: (x*32 + 16, y*32 + 16, z*16).
constexpr Pe32PixelCoord3D pe32TrapTileToPixelCenter(std::int32_t tileX,
                                                     std::int32_t tileY,
                                                     std::int32_t tileZ) noexcept {
    return {tileX * 32 + 16, tileY * 32 + 16, tileZ * 16};
}

// Exact 0x0056A8B4 orientation-specific CREATION tile variant lookup
// (0 -> +0x84, 1 -> +0x90, 2 -> +0x8C, 3 -> +0x88).
std::int32_t pe32TrapCreationTileVariant(std::int32_t orientation,
                                         std::int32_t tile84,
                                         std::int32_t tile90,
                                         std::int32_t tile8c,
                                         std::int32_t tile88) noexcept;

// Exact 0x0056A7AF..0x0056A85F TRAP Promotion XP grant sequence.
// Skips wizard archetypes ({0, 24, 25, 26}).
std::vector<std::int32_t> pe32TrapPromotionXpGrants(std::int32_t speciesId,
                                                    std::int32_t currentRank,
                                                    Pe32TrapPromotion mode,
                                                    std::int32_t lordThresholdXp,
                                                    std::int32_t kingThresholdXp);

// ===========================================================================
// 3. PE32 Empirical AI Utility Fusion (CFG/Encrypted/ai.cfg, 0x00407F60..0x0040EE61)
// ===========================================================================
inline constexpr std::size_t kPe32AiSlotCount = 130u;
inline constexpr std::int32_t kPe32AiSpellCastMaxRange = 200; // 0xC8

inline constexpr std::int32_t kPe32AiSlotScManaRemaining = 125;
inline constexpr std::int32_t kPe32AiSlotScManaDelay = 126;
inline constexpr std::int32_t kPe32AiSlotScSpellCost = 127;
inline constexpr std::int32_t kPe32AiSlotScRangeUsed = 128;
inline constexpr std::int32_t kPe32AiSlotScDHealth = 129;
inline constexpr std::int32_t kPe32AiSlotScChance = 130;

// 1-based [1..130] center/spread arrays mirroring Chaos.exe BSS globals
// g_aiCenter (0x005F8260 + 4*slot) and g_aiSpread (0x005F87F0 + 4*slot).
struct Pe32AiSlotTable {
    std::array<float, kPe32AiSlotCount + 1u> center{};
    std::array<float, kPe32AiSlotCount + 1u> spread{};
    std::array<bool, kPe32AiSlotCount + 1u> populated{};

    void setSlot(std::size_t slot, float c, float s) noexcept;
    bool hasSlot(std::size_t slot) const noexcept;
};

// Map an ai.cfg key name (case-insensitive; tolerates shipped CFG typo/colon
// variants such as OG_INVISIBILTY / OG_POTENTIAL_MANA:) to its 1-based PE32 slot.
std::optional<std::size_t> pe32AiSlotForKey(std::string_view key) noexcept;

// Canonical installed 58 populated (center, spread) entries across slots 1..130.
Pe32AiSlotTable pe32CanonicalAiSlotTable() noexcept;

// Exact 0x0040EA00..0x0040EA74 rational hyperbolic normalization into (-1, 1):
//   c = int32(center), s = int32(spread), diff = value - c
//   x = sign * diff / (s + |diff|)   (returns 0.0 safely when s + |diff| == 0)
double pe32AiNormalizeFactor(std::int32_t value,
                             float center,
                             float spread,
                             bool invert = false) noexcept;

// Overload accepting floating-point domain values with identical hyperbolic shape
// (used by continuous native metrics while matching integer values bit-for-bit).
double pe32AiNormalizeContinuous(double value,
                                 double center,
                                 double spread,
                                 bool invert = false) noexcept;

// Exact 0x0040EA74..0x0040EB24 odds-ratio power transform:
//   ((1 + v)^exp - (1 - v)^exp) / ((1 + v)^exp + (1 - v)^exp)
double pe32AiScaleOddsTanh(double val, double exponent) noexcept;

// Exact 0x0040EA74..0x0040EB6E relativistic / hyperbolic velocity addition:
//   W_new = W + w, A_new = (a' + x') / (1 + a'*x')  (0.0 if 1 + a'*x' <= 0).
void pe32AiCombineNormalized(double norm,
                             double weight,
                             double& totalWeight,
                             double& accumulator) noexcept;

// Exact 0x0040EA00 AiCombineFactor using a 1-based signedSlot (+/- 1..130).
void pe32AiCombineFactor(std::int32_t signedSlot,
                         std::int32_t value,
                         double weight,
                         double& totalWeight,
                         double& accumulator,
                         const Pe32AiSlotTable& table) noexcept;

// Exact 0x0040ED0E..0x0040ED41 Möbius / Bayes prior scaling:
//   ((p + 1) * s + (p - 1)) / ((p - 1) * s + (p + 1))
double pe32AiBayesPriorTransform(double score, double priorP) noexcept;

struct Pe32AiSpellCastInput {
    std::int32_t manaFp8 = 0;
    std::int32_t castRange = 0;
    std::int32_t spellManaCost = 0;
    std::int32_t castCount = 1;
    double spellPriorP = 1.0;
    std::uint32_t rngRaw = 50u; // 50 yields 0.000 deterministic jitter
    double initialTotalWeight = 1.0;
    double initialScore = 0.0;
    bool applyJitter = true;
};

// Exact 0x0040EC70..0x0040ED96 AiScoreSpellCast evaluation.
double pe32AiScoreSpellCast(const Pe32AiSpellCastInput& input,
                            const Pe32AiSlotTable& table) noexcept;

// Exact 0x0040EE3C..0x0040EE89 wizard personality bias scaling:
//   pref == 100 ? score : clamp((score + 1.0) * pref * 0.01 - 1.0, -1.0, 0.999)
double pe32AiApplyPersonalityBias(double score, std::int32_t preferencePct) noexcept;

} // namespace mnm::game
