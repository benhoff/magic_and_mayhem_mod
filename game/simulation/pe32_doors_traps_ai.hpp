#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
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

inline constexpr std::int32_t kPe32DoorKeyMultiUseCharges = 3; // Hand of Glory (0x10) default uses

struct Pe32DoorInventorySlot {
    std::int32_t objectId = -1;
    bool active = false;
    std::int32_t usesLeft = 1; // +0x10 in Chaos.exe (1 for Key 51/52, 3 for Hand of Glory 16)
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

// Exact 0x004F3721..0x004F37C4 cleared vertical slice count: Chaos.exe computes
// limit = Height * spanMultiplier AND increments acc += spanMultiplier per iteration
// (stepping z += 1), clearing exactly Height vertical slices.
std::int32_t pe32DoorClearSliceCount(std::int32_t height,
                                     std::int32_t tileA,
                                     std::int32_t tileB,
                                     std::int32_t tileC) noexcept;

bool pe32DoorIsWizardSpecies(std::int32_t speciesId) noexcept;
bool pe32DoorIsKeyObject(std::int32_t objectId) noexcept;

// Exact 0x0050F9B2..0x0050F9C5: decrements slot.usesLeft (+0x10) and deactivates
// the slot only when usesLeft reaches 0 (preserving 3-use Hand of Glory 0x10 across
// 3 doors). Returns true iff the slot was depleted and deactivated.
bool pe32DoorConsumeKeyUse(Pe32DoorInventorySlot& slot) noexcept;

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
    // Exact Chaos.exe 0x0055fc73 parser token is "CREATURE_TYPE" -> 6 (0x00569dfb shares
    // handler with Active = 7, using the triggering actor). Keep Triggering = 6 as alias.
    CreatureType = 6,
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

// Exact 0x004F2EB0..0x004F2F14 Map::RemoveAnimatedTile(MapCell* cell, uint32_t terrainId).
// Called by EventManager::ExecuteTrap (0x00569C80) at 0x0056A385 (CREATION) and
// 0x0056A542 (DESTRUCTION) whenever (cell->flags_a & 0x0008) != 0:
//   1. Searches circular doubly-linked animated-tile list [map+0x7e8] for cell.
//   2. If absent, returns without modifying cell or calling 0x004EB710.
//   3. If present, clears animated bit 0x0008 (flags &= 0xfff7), applies
//      MapCell::SetTerrain(cell, replacementTerrainId) (0x004EB710), unlinks/frees
//      the node, and decrements active count [map+0x7ec].
inline constexpr std::uint16_t kPe32MapCellFlagAnimated = 0x0008u;

struct Pe32RemoveAnimatedTileResult {
    bool foundAndRemoved = false;
    std::uint16_t newFlags = 0u;
    std::uint16_t newTerrainId = 0u;
    std::size_t remainingCount = 0u;
};

Pe32RemoveAnimatedTileResult pe32MapRemoveAnimatedTile(
    std::vector<std::uint32_t>& animatedCellIndices,
    std::uint32_t cellIndex,
    std::uint16_t& cellFlags,
    std::uint16_t& cellTerrainId,
    std::uint16_t replacementTerrainId = 0u) noexcept;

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

// ===========================================================================
// 4. PE32 Creature/Species Profile Scorer (0x0040F1B0, 0x0044220F, 0x005244F0,
//    0x0040E2D0, 0x0040E460, 0x00520620)
// ===========================================================================
// Exact Chaos.exe Creature::ComputeGeneralStrength (0x005244F0) /
// AiScoreCreatureProfile (0x0040F1B0) inputs for Summon (Kind 15),
// Raise Dead (Kind 26), Subversion (Kind 27), and Illusion (Kind 57).
inline constexpr std::uint32_t kPe32AiSpeciesHellHound = 8u;
inline constexpr std::uint32_t kPe32AiSpeciesChampOfLaw = 20u;
inline constexpr std::int32_t kPe32AiSpecialLrcRating = 10;

struct Pe32AiCreatureMetrics {
    std::uint32_t species = 0u;
    std::int32_t health = 0;          // +0xE4
    std::int32_t maxSpeed = 0;        // CreatureDef+0x589 (before haste/slow 0x520620)
    std::int32_t magicResist = 0;     // +0x84
    std::int32_t intelligence = 0;    // +0x88
    std::int32_t bravery = 0;         // CreatureDef+0x5C5
    bool isUndead = false;            // +0xF8
    bool canFly = false;              // +0x104
    bool isWizard = false;            // 0x411E50
    bool stunnedOrBlocked = false;    // +0x7C (halves OG strength contributions)
    bool isIllusion = false;          // +0x7C illusion flag (OG_PERCENT_ILLUSIONS / excludes NWIZARDS)
    bool onPowerPoint = false;        // +0xFC producing mana on Place of Power (OG/EG/WA_MANA_GAIN)
    bool ironSkin = false;            // +0x90
    bool bloodlust = false;           // +0x94
    bool hasted = false;              // +0x778 > 0 (0x520620 doubles speed)
    bool slowed = false;              // +0x77C > 0 (0x520620 halves speed)
    std::int32_t giantPct = 0;        // +0x8ED
    std::int32_t rank = 0;            // +0x124 (0=common, 1=Lord, 2=King)
    bool hasExcalibur = false;        // +0x7CD == 1
    bool hasScythianBow = false;      // +0x7CD == 2
    std::array<std::int32_t, 28> hthRow{}; // CreatureDef+0x1A0 (HTH_Matrix[species][0..27])
    std::array<std::int32_t, 28> lrcRow{}; // CreatureDef+0x280 (LRC_Matrix[species][0..27])
};

struct Pe32AiStrengthModifiers {
    std::int32_t lordBonusPct = 50;   // [0x5E1910] (chaos.cfg LordDamageBonus)
    std::int32_t kingBonusPct = 100;  // [0x5E1914] (chaos.cfg KingDamageBonus)
    std::int32_t ironSkinPct = 50;    // [0x6BE2DE] (IronSkin mitigation %)
    std::int32_t excaliburBonus = 0;  // [0x6BFD88]
    std::int32_t scythianBowBonus = 0; // [0x6C27C7]
};

// Observed spell-counter flags for one active hostile enemy wizard
// (exact 13 checks at 0x0040F498..0x0040F73F reading spells[sp]+0x17D).
struct Pe32AiEnemySpellCounters {
    bool gooeyBlob = false;    // SPELL_33 -> +18 (w=1.0)
    bool tangleVine = false;   // SPELL_35 -> +18 (w=1.0)
    bool bury = false;         // SPELL_38 -> if undead: -16 (w=2.0), +8 (w=1.0)
    bool earthbind = false;    // SPELL_44 -> -18 (w=1.0)
    bool gorgonStare = false;  // SPELL_46 -> +8 (w=1.0)
    bool subversion = false;   // SPELL_54 -> +8 (w=4.0)
    bool judgement = false;    // SPELL_81 -> +8 (w=4.0)
    bool lure = false;         // SPELL_50 -> +13 (w=1.0)
    bool terror = false;       // SPELL_76 -> +27 (w=1.0)
    bool magicMist = false;    // SPELL_77 -> +13 (w=1.0)
    bool totemOfFear = false;  // SPELL_91 -> +27 (w=1.0)
    bool lorelei = false;      // SPELL_92 -> +13 (w=1.0)
    bool pestilence = false;   // SPELL_65 -> +16 (w=1.0)
};

// Exact 0x00520620 effective speed (doubles on haste, halves on slow).
std::int32_t pe32AiEffectiveSpeed(const Pe32AiCreatureMetrics& creature) noexcept;

// Exact 0x00524CE0 + 0x0040E2D0 + 0x0040B5FA specific HTH rating vs target.
std::int32_t pe32AiSpecificHthVs(const Pe32AiCreatureMetrics& attacker,
                                 std::uint32_t targetSpecies,
                                 bool targetIsUndead,
                                 bool targetIronSkin,
                                 const Pe32AiStrengthModifiers& mods = {}) noexcept;

// Exact 0x00524D80 + 0x0040E460 + 0x0040B681 specific LRC rating vs target
// (returns base 10 for species 8 Hell Hound and 20 Champ of Law).
std::int32_t pe32AiSpecificLrcVs(const Pe32AiCreatureMetrics& attacker,
                                 std::uint32_t targetSpecies,
                                 bool targetIsUndead,
                                 bool targetIronSkin,
                                 const Pe32AiStrengthModifiers& mods = {}) noexcept;

// Exact 0x005244F0 general HTH/LRC strength (+0x90A / +0x90E):
//   (sum_{sp=0..27} ratingVs(sp, speciesIsUndead[sp]) / 28) * health
// Halved when applyStunHalf && stunnedOrBlocked (0x0040B570 / 0x0040B594).
std::int32_t pe32AiGeneralHthStrength(const Pe32AiCreatureMetrics& creature,
                                      std::uint32_t undeadSpeciesMask,
                                      bool applyStunHalf = false,
                                      const Pe32AiStrengthModifiers& mods = {}) noexcept;

std::int32_t pe32AiGeneralLrcStrength(const Pe32AiCreatureMetrics& creature,
                                      std::uint32_t undeadSpeciesMask,
                                      bool applyStunHalf = false,
                                      const Pe32AiStrengthModifiers& mods = {}) noexcept;

// Exact 0x0044220F..0x00442269 Kind-15 PrepareSummon base score:
//   (-1, w=4), (-4, w=2), (-5, w=2), (+59, w=4), (+62, w=2), (+63, w=2).
double pe32AiComputeSummonBaseScore(const std::vector<Pe32AiCreatureMetrics>& friendlyGroup,
                                    const std::vector<Pe32AiCreatureMetrics>& enemyGroup,
                                    std::uint32_t undeadSpeciesMask,
                                    const Pe32AiSlotTable& table,
                                    const Pe32AiStrengthModifiers& mods = {}) noexcept;

struct Pe32AiCreatureProfileInput {
    Pe32AiCreatureMetrics candidate;
    std::vector<Pe32AiCreatureMetrics> friendlyGroup;
    std::vector<Pe32AiCreatureMetrics> enemyGroup;
    // Active attackers targeting friendlyGroup (0x0040FC40 in Kind 15) or
    // visible enemies in scope for specific HTH/LRC matchup evaluation.
    std::vector<Pe32AiCreatureMetrics> threatGroup;
    std::int32_t casterDanger = 0; // 0x00523240(caster, 0)
    double baseScore = 0.0;        // arg5 ([esi+0x251] from 0x0044220F in Kind 15)
    std::uint32_t undeadSpeciesMask = 0u;
    std::vector<Pe32AiEnemySpellCounters> hostileEnemySpells;
    Pe32AiStrengthModifiers mods{};
};

struct Pe32AiCreatureProfileBreakdown {
    double utilityScore = 0.0; // Role 1: scout / fast utility (esp+0x20)
    double meleeScore = 0.0;   // Role 2: fast striker / low-danger counter (esp+0x1C)
    double tankScore = -1.0;   // Role 3: high-danger tank (-1.0 for species 8) (esp+0x18)
    double finalScore = 0.0;   // max(utility, melee, tank) + enemy spell counters (w=50)
};

// Exact 0x0040F1B0..0x0040F78E AiScoreCreatureProfile evaluation.
Pe32AiCreatureProfileBreakdown pe32AiScoreCreatureProfile(
    const Pe32AiCreatureProfileInput& input,
    const Pe32AiSlotTable& table) noexcept;

// ===========================================================================
// 5. PE32 Task Kind 7 Cautious Attack Execution (0x00433CD0..0x0043435F)
// ===========================================================================
// Exact Chaos.exe vtable slot 0x005C599C (Kind 7: Cautious Attack):
//   - Danger & wizard-danger abort checks (0x52A430, 0x52A3A0)
//   - Formation cohesion bands: cohesionMidSq, wizardStandOffSq (+3 tiles),
//     and meleeHoldSq
//   - Coordinated threat-spread target allocation (assignedThreat[slot],
//     priority = ((threatVal - assignedThreat) * 1000) / (hp * hp),
//     undead /2, enemy wizard *4 (*8 ranged), defend-wizard *4, peel-ranged *2)
struct Pe32AiKind7Member {
    std::uint32_t slot = 0u;
    std::uint32_t species = 0u;
    bool isWizard = false;
    bool isUndead = false;
    bool isMeleeUnit = true;      // true when FireRange == 0 (or Dragon melee flag)
    bool hasRangedAttack = false; // 0x00505CF0 > 0
    bool isBusy = false;          // non-wizard 0x0051E470 != 0
    bool dirty = false;           // +0x932 != 0
    bool exceedsDanger = false;   // 0x0052A430 != 0
    std::int32_t x = 0;
    std::int32_t y = 0;
    std::int32_t z = 0;
    std::int32_t combatValue = 0; // +0x91E
};

struct Pe32AiKind7Enemy {
    std::uint32_t slot = 0u;
    std::uint32_t species = 0u;
    bool isWizard = false;
    bool isUndead = false;
    std::int32_t health = 1;      // +0xE4
    std::int32_t combatValue = 0; // +0x91E
    bool targetOwnedByUs = false; // 0x0052A310(enemy)->owner == ourOwner
    bool targetIsWizard = false;
    bool targetIsRanged = false;
};

struct Pe32AiKind7Input {
    std::vector<Pe32AiKind7Member> members;
    std::vector<Pe32AiKind7Enemy> enemies;
    std::int32_t targetCenterX = 0;
    std::int32_t targetCenterY = 0;
    std::int32_t targetCenterZ = 0;
    bool wizardInDanger = false; // 0x0052A3A0(ownerWizard) != 0
};

enum class Pe32AiKind7ActionKind : std::uint8_t {
    none = 0,
    stop = 1,
    attack = 2,
    advance = 3,
};

struct Pe32AiKind7Action {
    std::uint32_t memberSlot = 0u;
    Pe32AiKind7ActionKind kind = Pe32AiKind7ActionKind::none;
    std::uint32_t targetEnemySlot = 0u;
};

struct Pe32AiKind7Result {
    bool continued = false;
    bool abortedByDanger = false;
    bool abortedByWizardDanger = false;
    bool abortedByArrival = false;
    std::int32_t cohesionMidSq = 0;
    std::int32_t wizardStandOffSq = 0;
    std::int32_t meleeHoldSq = 0;
    std::vector<Pe32AiKind7Action> actions;
};

Pe32AiKind7Result pe32AiExecuteKind7CautiousAttack(const Pe32AiKind7Input& input);

// ===========================================================================
// 6. PE32 Brain1 Tactical Spell-Aiming Helpers (0x00414180, 0x00413940, 0x00412630)
// ===========================================================================
struct Pe32AiGridCell {
    std::int32_t x = 0;
    std::int32_t y = 0;
    std::int32_t z = 0;
};

// 0x00414180 (called by 0x00443FD0 Gooey Blob 33 & 0x0044EC8C Tangle Vine 35):
// Scans perpendicular corridor cross-sections along an approach path and returns
// the narrowest traversable chokepoint at least minDistFromAnchor away from anchor.
struct Pe32AiChokepointResult {
    bool found = false;
    Pe32AiGridCell cell{};
    std::int32_t corridorWidth = 0;
};

using Pe32AiStepPassableFn = std::function<bool(
    std::int32_t fromX, std::int32_t fromY, std::int32_t fromZ,
    std::int32_t toX, std::int32_t toY, std::int32_t toZ)>;

Pe32AiChokepointResult pe32AiFindChokepointAlongPath(
    const std::vector<Pe32AiGridCell>& path,
    Pe32AiGridCell anchor,
    std::int32_t minDistFromAnchor,
    std::int32_t maxSearchWidth,
    const Pe32AiStepPassableFn& stepPassable,
    std::int32_t mapWidthTiles = 0,
    std::int32_t mapHeightTiles = 0);

// 0x00413940 (called by 0x0045E677 Guardian 70, 0x0045F1C2 Totem of Life 69,
// 0x0045FEA7 Totem of Fear 91 / Lorelei 92):
// Exact agglomerative spatial clustering of same-canFly units merging the closest
// pair minimizing metric = distSq(A, B) + (A.spread + B.spread) / 2 while <= 100.
inline constexpr std::int32_t kPe32AiClusterMaxMetric = 100; // 0x64

struct Pe32AiClusterUnit {
    std::uint32_t slot = 0u;
    std::int32_t x = 0;
    std::int32_t y = 0;
    std::int32_t z = 0;
    bool canFly = false;
    std::int32_t weight = 1;
    std::int32_t region = -1; // Exact 0x00413c6e regional node ID (-1 => line fallback)
};

struct Pe32AiUnitCluster {
    Pe32AiGridCell centroid{};
    std::int32_t spread = 0;
    bool canFly = false;
    std::int32_t totalWeight = 0;
    std::int32_t region = -1;
    std::vector<std::uint32_t> members;
};

using Pe32AiPairReachableFn =
    std::function<bool(Pe32AiGridCell a, Pe32AiGridCell b, bool canFly)>;
// Exact 0x00542810 RegionalGraph::FindMidpoint(regA, regB): returns >= 0 midpoint region
// when connected, or -1 if unreachable.
using Pe32AiRegionMidpointFn =
    std::function<std::int32_t(std::int32_t regA, std::int32_t regB)>;

// Exact 0x00413940 Owner::ClusterOwnedUnits (GAP-1K-15):
//  - When mapWidthTiles/mapHeightTiles > 0, uses exact 0x0040a6b0 toroidal
//    dx^2 + dy^2 + (dz^2 / 4) metric (default 0 preserves legacy flat metric).
//  - G05 (0x00413c6e): when both clusters have region != -1 and regionMidpoint
//    is provided, queries 0x542810 and stores midpoint region on merge; when
//    either region == -1, falls back to pairReachable (0x4f4ba0 Map::Line).
std::vector<Pe32AiUnitCluster> pe32AiClusterOwnerUnits(
    const std::vector<Pe32AiClusterUnit>& units,
    const Pe32AiPairReachableFn& pairReachable = {},
    std::int32_t mapWidthTiles = 0,
    std::int32_t mapHeightTiles = 0,
    const Pe32AiRegionMidpointFn& regionMidpoint = {});

// 0x004EACC0 8-way compass direction (0..7) matching 0x005D85D0 / 0x005D8610 tables.
std::int32_t pe32AiCompassDirection8(std::int32_t dx, std::int32_t dy) noexcept;

// 0x00412630 (called by 0x0045B069 Sloth 68):
// Collects un-slowed candidate targets inside the exact +-60 deg 3D forward cone
// from (aim - dirVec) opening along dirVec within radius tiles.
struct Pe32AiSlothCandidate {
    std::uint32_t slot = 0u;
    std::int32_t x = 0;
    std::int32_t y = 0;
    std::int32_t z = 0;
    bool alreadySlowed = false; // +0x77C in PE32 (status778 in pure-native)
};

std::vector<std::uint32_t> pe32AiCollectSlothConeTargets(
    Pe32AiGridCell casterPos,
    Pe32AiGridCell aimPos,
    std::int32_t radiusTiles,
    const std::vector<Pe32AiSlothCandidate>& candidates,
    std::int32_t mapWidthTiles = 0,
    std::int32_t mapHeightTiles = 0);

// ===========================================================================
// 7. PE32 AI Wizard Talisman/Spellbook Loadout Scorer & Trial Optimizer
//    (0x00579D30, 0x00579F70 / 0x00579F86, CreatureDef +0x595 @ 0x005047F1)
// ===========================================================================
inline constexpr std::uint32_t kPe32AiCreatureRoleScout = 0x1u;
inline constexpr std::uint32_t kPe32AiCreatureRoleAttacker = 0x2u;
inline constexpr std::uint32_t kPe32AiCreatureRoleDefender = 0x4u;
inline constexpr std::size_t kPe32AiLoadoutMaxOwnedItems = 25u; // 0x19

// Exact 0x005047F1..0x005048CE creatures.cfg AI_CreatureCategory parser:
// comma-separated tokens trimmed of optional '=...' suffix and leading spaces
// matching SCOUT (0x1), ATTACKER (0x2), DEFENDER (0x4).
std::uint32_t pe32ParseAiCreatureCategory(std::string_view value) noexcept;

struct Pe32AiLoadoutSpellInfo {
    std::uint32_t manaCost = 0u;     // SpellDef +0x08 (0x006B1270)
    std::uint32_t damage = 0u;       // SpellDef +0x15D (0x006B13C5)
    bool aiOffensivePowerUp = false; // SpellDef +0x295 != 0
    bool aiDefensivePowerUp = false; // SpellDef +0x299 != 0
};

struct Pe32AiLoadoutCreatureInfo {
    bool canFly = false;           // CreatureDef +0x3C != 0 (0x006A5FBC)
    bool hasRanged = false;        // CreatureDef +0x58 != 0 (0x006A5FD8)
    std::uint32_t roleFlags = 0u;  // CreatureDef +0x595 (0x006A6515)
};

struct Pe32AiLoadoutCatalog {
    std::array<Pe32AiLoadoutSpellInfo, 104> spells{};
    std::array<Pe32AiLoadoutCreatureInfo, 28> creatures{};
    // Exact 0x006B9577 (SPELL[46] Gorgon Stare Data1): minimum direct-attack
    // spell Damage that satisfies the Gorgon Stare shatter synergy (+20).
    std::uint32_t gorgonShatterDamageThreshold = 10u;
    // Exact 0x006F4C08 mitems.cfg recipe[ingredientId][align] (0=Law,1=Neu,2=Chaos).
    std::array<std::array<std::uint8_t, 3>, 21> recipes{};
};

// Exact Chaos.exe 0x00579F70 (body 0x00579F86): scores a candidate spell list
// against owned ingredients, maxMana, spell/creature metadata, and one R250
// draw ((rngNext() & 0x7FFFFFFF) % 50; 0 if rngNext is empty).
std::int32_t pe32ScoreAiWizardLoadout(
    const std::vector<std::uint8_t>& spells,
    const std::vector<std::int32_t>& ownedItems,
    std::uint32_t maxMana,
    const Pe32AiLoadoutCatalog& catalog,
    const std::function<std::uint32_t()>& rngNext = {});

struct Pe32AiLoadoutTrialResult {
    std::int32_t score = 0;
    std::vector<std::uint8_t> spells;
    std::vector<std::pair<std::int32_t, std::uint8_t>> pairings;
};

// Exact Chaos.exe 0x00579D30 single trial for one AI wizard:
// copies up to 25 ownedItems, shuffles them in-place with R250, builds and
// shuffles the [Law, Neutral, Chaos] alignment array with R250, pairs
// min(numItems, totalTalismans) via catalog.recipes, and scores via 0x00579F70.
Pe32AiLoadoutTrialResult pe32RunAiWizardLoadoutTrial(
    const std::vector<std::int32_t>& ownedItems,
    std::array<std::uint32_t, 3> talismanCounts,
    std::uint32_t maxMana,
    const Pe32AiLoadoutCatalog& catalog,
    const std::function<std::uint32_t()>& rngNext);

// Runs `trials` independent 0x00579D30 trials keeping the strictly highest
// scoring loadout (0x00579EF5: cmp eax, bestScore; jle skip).
Pe32AiLoadoutTrialResult pe32OptimizeAiWizardLoadout(
    const std::vector<std::int32_t>& ownedItems,
    std::array<std::uint32_t, 3> talismanCounts,
    std::uint32_t maxMana,
    const Pe32AiLoadoutCatalog& catalog,
    std::uint32_t trials,
    const std::function<std::uint32_t()>& rngNext);

// ===========================================================================
// 8. PE32 Map::GetWizardStartPos (0x004F09E0, GAP-1K-08)
// ===========================================================================
struct Pe32WizardStartAnchor {
    std::int32_t x = 0;
    std::int32_t y = 0;
    std::int32_t z = 0;
    std::int32_t mode = 1;    // 1=friendly, 2=enemy, 3=multiplayer
    std::int32_t chance = 0;  // 100 => immediate pick with 0 RNG draws
    std::int32_t owner = -1;  // entry +0x18 (used when mode == 2)
    bool occupied = false;    // cell occupant != 0xffff (0x004f0af2)
};

struct Pe32WizardStartSelection {
    bool found = false;
    bool usedRelaxedPass = false;
    std::size_t anchorIndex = 0u;
    std::int32_t x = 0;
    std::int32_t y = 0;
    std::int32_t z = 0;
    std::uint32_t rngDraws = 0u;
};

// Exact Chaos.exe 0x004F09E0 Map::GetWizardStartPos:
//  - G01 (0x004f0af2): skip occupied anchors (occupant != 0xffff)
//  - G02 (0x004f0b1c): match mode (1=friendly, 2=enemy, 3=multiplayer)
//  - G03 (0x004f0b3b): mode==2 requires owner==argOwner or argOwner==-1;
//    non-enemy requires argOwner==-1
//  - G04 (0x004f0b6b): pass-1 non-enemy excludes anchors within
//    abs(dx) < mapWidth/2 && abs(dy) < mapHeight/2 of any active wizard
//  - G05 (0x004f0cbf): 0 candidates in pass-1 retries with relaxedPass=true
//  - G06 (0x004f0d58): chance==100 picks immediately (0 RNG draws); else
//    draws r = (rngNext() & 0x7fffffff) % totalWeight and picks r < cumWeight
Pe32WizardStartSelection pe32SelectWizardStartPos(
    const std::vector<Pe32WizardStartAnchor>& anchors,
    std::int32_t requestedMode,
    std::int32_t argOwner,
    const std::vector<Pe32AiGridCell>& activeWizards,
    std::int32_t mapWidthTiles,
    std::int32_t mapHeightTiles,
    const std::function<std::uint32_t()>& rngNext);

// ===========================================================================
// 9. PE32 World::DeployBattleWizards Policy Plan (0x00470500, GAP-1K-18)
// ===========================================================================
struct Pe32BattleWizardDeployInput {
    std::int32_t gameMode = 1;           // ds:0x689920 (1=campaign, 2=QB/MP, 4=tutorial)
    std::int32_t demoOrStressMode = 0;   // ds:0x6e1f0c (1=demo duel, >1=10k mana stress)
    std::int32_t configuredQbMana = 100; // ds:0x6c375c
    std::int32_t mapPoPCount = 0;        // 0x4f7670()
    std::int32_t qbPlacesOfPower = 0;    // ds:0x6c3780
    std::string loadedWizardName;        // wizard+0x104
    std::string overrideWizardName = "Cornelius"; // ds:0x5da100
    // 8 army slots (0x643a80): active flag & controlCode (-1 == unassigned campaign army)
    std::array<bool, 8> armyActive{};
    std::array<std::int32_t, 8> armyControlCode{};
};

struct Pe32BattleWizardDeployPlan {
    bool isDemoAiDuel = false;                 // G06 (0x004706fe): Cornelius + CelticWizard @ 200 mana
    std::string demoWizardA;
    std::string demoWizardB;
    std::int32_t effectiveQbMana = 100;        // G08 (0x004708dd): 10000 when demoOrStressMode > 1
    std::string effectiveWizardName;           // G04 (0x00470613): mode==4 override if len < 0x46
    std::int32_t firstUnassignedArmyIndex = -1; // G05 (0x004706ac): first active army with control==-1
    std::int32_t activeArmyCount = 0;
    std::int32_t effectivePopCap = 0;          // G07 (0x0047089d): min(mapPoPCount, qbPlacesOfPower)
    bool withinPopCap = false;                 // G07: activeArmyCount <= effectivePopCap
};

Pe32BattleWizardDeployPlan pe32PlanBattleWizardDeployment(
    const Pe32BattleWizardDeployInput& in);

// ===========================================================================
// 10. PE32 Effect::SpawnScriptedWizard (0x0048F930, EffectType 0x40, GAP-512B-36)
// ===========================================================================
enum class Pe32ScriptedWizardFailure : std::uint8_t {
    None = 0,
    InvalidEventIndex = 1,   // G01 (0x0048f977): idx < 0 || idx >= eventCount || !event
    WizardSlotNotFound = 2,  // G03 (0x0048fa75): no GENERAL/Name match in slots 1..9
    WizardLoadFailed = 3,    // G04 (0x0048faca): Wizard::Load (0x590c10) returned 0
    OwnerNotFound = 4,       // G05 (0x0048faf9): OwnerTable::FindByName (0x466900) returned null
    OutOfMapBounds = 5,      // G06 (0x0048fb51): target tile (x>>5,y>>5,z>>4) OOB
};

struct Pe32ScriptedWizardInput {
    std::int32_t eventIndex = -1;      // effect+0x58
    std::int32_t scriptEventCount = 0; // [0x6f3a74]
    std::int32_t regionId = 0;         // [0x656620]
    std::string wizardPrefix;          // [0x6dde58]
    std::int32_t targetSubX = 0;       // effect+0x38
    std::int32_t targetSubY = 0;       // effect+0x3c
    std::int32_t targetSubZ = 0;       // effect+0x40
    std::int32_t mapWidthTiles = 0;    // [0x6c5494]
    std::int32_t mapHeightTiles = 0;   // [0x6c5498]
    std::int32_t mapDepthTiles = 0;    // [0x6c549c]
    std::uint32_t creatureCount = 0u;  // [0x6def5c]
};

struct Pe32ScriptedWizardCallbacks {
    // Resolve script event+0x2cc characterName for eventIndex (std::nullopt => null event).
    std::function<std::optional<std::string>(std::int32_t eventIndex)> resolveEventCharacterName;
    // Read [GENERAL] Name from wizards/<prefix><regionId><slot>.wzd for slot in 1..9.
    std::function<std::string(std::int32_t slot, std::string_view wzdPath)> readWizardName;
    // Invoke Wizard::Load(wzdPath, 1, -1) (0x00590c10).
    std::function<bool(std::int32_t slot, std::string_view wzdPath)> loadWizardProfile;
    // Invoke OwnerTable::FindByName(characterName) (0x00466900); returns owner index or -1.
    std::function<std::int32_t(std::string_view characterName)> findOwnerByName;
    // Invoke Wizard::Spawn(ownerIndex, tx, ty, tz) (0x00592780); returns spawned creature slot or -1.
    std::function<std::int32_t(std::int32_t ownerIndex,
                               std::int32_t tx,
                               std::int32_t ty,
                               std::int32_t tz)> spawnWizard;
    // Invoke ScriptManager::ApplyDeploymentProperties(creatureSlot, eventIndex) (0x00568be0).
    std::function<void(std::int32_t creatureSlot, std::int32_t eventIndex)> applyDeploymentProperties;
};

struct Pe32ScriptedWizardResult {
    bool spawned = false;
    Pe32ScriptedWizardFailure failure = Pe32ScriptedWizardFailure::None;
    std::int32_t matchedWzdSlot = 0;       // 1..9 when matched, 10 if exhausted
    std::string matchedWzdPath;            // formatted "<prefix><regionId><slot>.wzd"
    std::int32_t ownerIndex = -1;
    std::int32_t spawnTileX = 0;
    std::int32_t spawnTileY = 0;
    std::int32_t spawnTileZ = 0;
    std::int32_t spawnedCreatureSlot = -1; // [owner+0xc]
    bool clearedOwnerSecondarySlot = false; // [owner+0x10] = -1 (0x0048fb9f)
    bool appliedDeploymentProperties = false; // G07 (0x0048fba2..0x0048fbc6)
    std::uint32_t slotsProbed = 0u;
};

// Exact Chaos.exe 0x0048F930 Effect::SpawnScriptedWizard (EffectType 0x40).
Pe32ScriptedWizardResult pe32SpawnScriptedWizard(
    const Pe32ScriptedWizardInput& in,
    const Pe32ScriptedWizardCallbacks& cb);

} // namespace mnm::game
