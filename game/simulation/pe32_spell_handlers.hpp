#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

namespace mnm::game {

// Exact static PE32 formulas, target guards, resist checks, mana refunds, and
// dispatch contracts for the 24 remaining special, hazard, totem, equipment,
// and debuff spell handlers recovered from No-CD Chaos.exe
// (SHA-256 40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168).
// See research/runtime/pe32-spell-handlers-complete.md.
//
// Scope boundary: Pure native C++17 static PE32 rules with zero Qt/Wine/PE32
// hook dependencies. Live runtime equivalence claims remain separate gates.

inline constexpr std::uint32_t kPe32SoundSpellFail = 0x3f3u;
inline constexpr std::uint32_t kPe32SoundEarthbind = 0x2deu;
inline constexpr std::uint32_t kPe32SoundLevitate = 0x2ccu;
inline constexpr std::uint32_t kPe32SoundLure = 0x2dau;
inline constexpr std::uint32_t kPe32SoundBury = 0x2dbu;
inline constexpr std::uint32_t kPe32SoundTangleVine = 0x2c0u;
inline constexpr std::uint32_t kPe32SoundExcalibur = 0x2ecu;
inline constexpr std::uint32_t kPe32SoundScythianBow = 0x2efu;
inline constexpr std::uint32_t kPe32SoundLucifersFarewell = 0x2cfu;

inline constexpr std::uint32_t kPe32StateGorgonStare = 0x43u;
inline constexpr std::uint32_t kPe32StateJudgementArea = 0x45u;
inline constexpr std::uint32_t kPe32StateLucifersFarewell = 0x49u;
inline constexpr std::uint32_t kPe32StateEarthbindExpire = 0x4au;
inline constexpr std::uint32_t kPe32StateSlothField = 0x4bu;
inline constexpr std::uint32_t kPe32StateTangleVine = 0x38u;
inline constexpr std::uint32_t kPe32StateScythianBow = 0x34u;
inline constexpr std::uint32_t kPe32StateTornadoActive = 0x09u;
inline constexpr std::uint32_t kPe32StateTotemWarmup = 0x20u;
inline constexpr std::uint32_t kPe32StateTotemActive = 0x21u;

inline constexpr std::uint32_t kPe32SpeciesSkeleton = 11u; // 0x0b
inline constexpr std::uint32_t kPe32SpeciesWraith = 13u;   // 0x0d
inline constexpr std::uint32_t kPe32SpeciesZombie = 14u;   // 0x0e

inline constexpr std::uint32_t kPe32TornadoPhaseThreshold = 36u; // 0x24
inline constexpr std::uint32_t kPe32GooeyBlobBlockedTerrainType = 0x10u;
inline constexpr std::uint32_t kPe32MagicMistTileFlag = 0x40u;
inline constexpr std::uint32_t kPe32MagicMistBurstCount = 5u;

// Wizard species excluded by Subversion (54), Bury (38), and Judgement (81):
// species 0, 24 (0x18), 25 (0x19), 26 (0x1a).
bool pe32IsWizardSpecies(std::int32_t speciesId);

// Exact 24.8 fixed-point mana refund added via AddMana (0x00507f00): ManaCost << 8.
std::uint32_t pe32ManaRefundFp8(std::int32_t manaCost);

// Exact unsigned integer hyperbolic resist percentage (0x0048ec9b..0x0048ecba):
//   floor((100 * S) / (S + R))
// Returns 0 when S <= 0; returns 100 when S > 0 and R <= 0.
std::uint32_t pe32CheckResistChancePct(std::int32_t strength, std::int32_t resist);

// Exact Spell::CheckResist(int strength, int resist) at 0x0048ec30:
//   - If all three check flags (doMR, doIT, doBR) are false: succeeds immediately.
//   - Otherwise rolls (rawPrng & 0x7fffffff) % 100 and succeeds iff roll < chancePct.
bool pe32CheckSpellResist(std::uint32_t rawPrng,
                          std::int32_t strength,
                          std::int32_t resist,
                          bool doMRCheck,
                          bool doITCheck,
                          bool doBRCheck);

// 3.1 Earthbind (SPELL_44, 0x0048b722..0x0048b8c6):
//   duration_frames = SPELL[44].Duration / target->magicResist (12000 / MR).
// Guards targetMagicResist <= 0 by clamping divisor to 1.
std::uint32_t pe32EarthbindDurationFrames(std::int32_t spellDuration,
                                          std::int32_t targetMagicResist);

// 3.2 Levitate (SPELL_80, 0x0048bcd6..0x0048be83):
struct Pe32LevitateTargetState {
    bool alive = false;
    bool alreadyLevitatingOrAirborne = false; // target->0x110 != 0
    bool immobileOrLocked = false;            // target->0xa0 != 0
    bool hasVisualAttachment = false;         // target->0x798 != 0
};

struct Pe32LevitateOutcome {
    bool applied = false;
    bool spawnVisual = false;
    std::uint32_t soundId = kPe32SoundSpellFail;
    std::uint32_t manaRefundFp8 = 0;
};

Pe32LevitateOutcome pe32EvaluateLevitateCast(const Pe32LevitateTargetState& target,
                                             std::int32_t manaCost = 12,
                                             bool isWizardCaster = true);

// 3.3 Subversion (SPELL_54, 0x0048be83..0x0048c225):
struct Pe32SubversionOutcome {
    bool succeeded = false;
    bool rejectedWizardSpecies = false;
    std::uint32_t chancePct = 0;
    std::int32_t hostilityBoost = 0; // 100 on success
};

Pe32SubversionOutcome pe32EvaluateSubversionCast(std::uint32_t rawPrng,
                                                 std::int32_t spellStrength,
                                                 std::int32_t targetSpecies,
                                                 std::int32_t targetMagicResist,
                                                 bool doMRCheck = true);

// 3.5 Lure (SPELL_50, 0x0048d033..0x0048d198):
struct Pe32LureOutcome {
    bool applied = false;
    std::uint32_t lureTimerFrames = 0;
    std::int32_t hostilityBoost = 0;
    std::uint32_t soundId = kPe32SoundSpellFail;
    std::uint32_t manaRefundFp8 = 0;
};

Pe32LureOutcome pe32EvaluateLureCast(bool targetValidAndAlive,
                                     std::int32_t spellDuration = 200,
                                     std::int32_t manaCost = 25,
                                     bool isWizardCaster = true);

// 3.7 Terror (SPELL_76, 0x0048e5ff..0x0048e8f3) & Totem of Fear (SPELL_91):
struct Pe32BraveryResistOutcome {
    bool feared = false;
    std::uint32_t chancePct = 0;
};

Pe32BraveryResistOutcome pe32EvaluateTerrorResist(std::uint32_t rawPrng,
                                                  std::int32_t spellStrength,
                                                  std::int32_t targetBravery,
                                                  bool doBRCheck = true);

// 4.1 Raise Dead (SPELL_52, 0x0048c67f..0x0048ca26):
// Uniform 1-in-3 roll ((rawPrng & 0x7fffffff) % 3):
//   0 -> Skeleton (11), 1 -> Zombie (14), 2 -> Wraith (13).
std::uint32_t pe32RollRaiseDeadSpecies(std::uint32_t rawPrng);

struct Pe32SpecialSummonOutcome {
    bool spawned = false;
    bool isIllusion = false;
    std::uint32_t speciesId = 0;
    std::uint32_t soundId = 0;
    std::uint32_t manaRefundFp8 = 0;
};

Pe32SpecialSummonOutcome pe32EvaluateRaiseDeadCast(std::uint32_t rawPrng,
                                                   bool spawnSucceeded,
                                                   std::int32_t manaCost = 25,
                                                   bool isWizardCaster = true);

// 4.2 Illusion (SPELL_86, 0x0048cba9..0x0048cd60):
Pe32SpecialSummonOutcome pe32EvaluateIllusionCast(bool targetValidAndAlive,
                                                  std::uint32_t targetSpecies,
                                                  bool placementSucceeded,
                                                  std::int32_t manaCost = 12,
                                                  bool isWizardCaster = true);

// 4.3 Bury (SPELL_38, 0x0048d198..0x0048d49e):
struct Pe32BuryTargetOutcome {
    bool buried = false;
    bool rejectedWizardSpecies = false;
    std::uint32_t chancePct = 0;
    std::uint32_t soundId = 0;
};

Pe32BuryTargetOutcome pe32EvaluateBuryTarget(std::uint32_t rawPrng,
                                             std::int32_t runtimeStrength,
                                             std::int32_t targetSpecies,
                                             std::int32_t targetMagicResist,
                                             bool doMRCheck = true);

// 4.4 Judgement (SPELL_81, 0x0048d49e..0x0048d679):
// Uses SPELL[81].Damage (75) as the hyperbolic resist numerator (not SpellStrength = 0).
struct Pe32JudgementOutcome {
    bool banished = false;
    bool rejectedWizardSpecies = false;
    std::uint32_t chancePct = 0;
    std::int32_t banishArg = 20; // 0x00520100(0, 20)
};

Pe32JudgementOutcome pe32EvaluateJudgementTarget(std::uint32_t rawPrng,
                                                 std::int32_t spellDamageAsStrength,
                                                 std::int32_t targetSpecies,
                                                 std::int32_t targetMagicResist,
                                                 bool doMRCheck = true);

// 4.7 Fire (SPELL_58, 0x0048db4c..0x0048dc89):
// Uses CreatureDef.FireDamage (BurnDamage) instead of flat SPELL[58].Damage (10)
// when the species is not fire-immune; falls back to spellFallbackDamage only
// if speciesFireDamage <= 0.
std::int32_t pe32ResolveFireTileDamage(std::int32_t speciesFireDamage,
                                       bool targetFireImmune,
                                       std::int32_t spellFallbackDamage = 10);

// 4.8 Meteor Shower (SPELL_34, 0x0048e014..0x0048e25f):
// Per-tick roll: ((rawPrng & 0x7fffffff) % 100) < SPELL[34].SpellStrength (15%).
bool pe32ShouldSpawnMeteor(std::uint32_t rawPrng, std::int32_t spellStrength = 15);

// 4.10 Tornado (SPELL_75, 0x0048e8f3..0x0048e986):
enum class Pe32TornadoPhase : std::uint8_t {
    initialSpinup = 0, // timer < 36 (0x00492b40)
    fullVortex = 1,    // timer >= 36 (0x00492de0)
};

Pe32TornadoPhase pe32TornadoPhaseForElapsed(std::uint32_t elapsedTicks);
std::uint32_t pe32RollTornadoDirection(std::uint32_t rawPrng);

// 5.1 Shared Totem & Aura Dispatcher (0x0048d85b..0x0048d92f):
enum class Pe32TotemHandlerKind : std::uint8_t {
    none = 0,
    guardian = 1,       // SPELL_70 -> 0x00490ed0
    totemOfLife = 2,    // SPELL_69 -> 0x004912d0
    sharedAura = 3,     // SPELL_65 (Pestilence), SPELL_91 (Totem of Fear), SPELL_92 (Lorelei) -> 0x004908a0
};

Pe32TotemHandlerKind pe32ClassifyTotemHandler(std::uint32_t spellId);

struct Pe32WorldSubcellPoint {
    std::int32_t x = 0;
    std::int32_t y = 0;
    std::int32_t z = 0;
};

// Snaps tile coordinates to exact totem placement center: (x*32+16, y*32+16, z*16).
Pe32WorldSubcellPoint pe32SnapTotemTileCenter(std::int32_t tileX,
                                              std::int32_t tileY,
                                              std::int32_t tileZ);

// 5.2 Wizard Equipment Transformations (Creature::EquipWizardMode at 0x0051ff00):
enum class Pe32WizardEquipMode : std::uint8_t {
    none = 0,
    excalibur = 1,   // SPELL_83 -> mode 1, sound 0x2ec
    scythianBow = 2, // SPELL_78 -> mode 2, state 0x34, sound 0x2ef
    ornithopter = 3, // SPELL_84 -> mode 3
};

struct Pe32WizardEquipOutcome {
    bool equipped = false;
    Pe32WizardEquipMode resultingMode = Pe32WizardEquipMode::none;
    std::uint32_t soundId = 0;
    std::uint32_t transitionState = 0;
    std::uint32_t manaRefundFp8 = 0;
};

Pe32WizardEquipMode pe32WizardEquipModeForSpell(std::uint32_t spellId);

Pe32WizardEquipOutcome pe32EvaluateWizardEquip(Pe32WizardEquipMode requestedMode,
                                               bool targetEligibleAndAlive,
                                               bool targetIsFlyingSpecies,
                                               Pe32WizardEquipMode currentMode,
                                               std::int32_t manaCost,
                                               bool isWizardCaster = true);

// 5.3 Lucifer's Farewell (SPELL_79, 0x0048e2f3..0x0048e37d + 0x00520690):
struct Pe32LucifersFarewellOutcome {
    bool armed = false;
    std::int32_t armedPayloadHp = 0; // target->0x78c = target->hp
    std::uint32_t detonateTick = 0;  // target->0x790 = currentTick + SPELL[79].Duration (1)
    std::uint32_t soundId = 0;       // 0x2cf if !alreadyPlayedArmSound
    std::uint32_t manaRefundFp8 = 0;
};

Pe32LucifersFarewellOutcome pe32EvaluateLucifersFarewellArm(bool targetValidAndAlive,
                                                            bool alreadyArmed,
                                                            std::int32_t targetHp,
                                                            std::uint32_t currentTick,
                                                            std::int32_t spellDuration = 1,
                                                            std::int32_t manaCost = 10,
                                                            bool isWizardCaster = true,
                                                            bool alreadyPlayedArmSound = false);

// 5.4 Unused Projectile/Debuff Slot (SPELL_102, 0x0048b3ee..0x0048b449):
enum class Pe32Spell102Branch : std::uint8_t {
    areaDamageTail = 0,   // targetId == -1 -> shared Magic Arrow area-damage tail (Damage = 20)
    targetedCreature = 1, // valid target -> 0x00515f70
};

struct Pe32Spell102Outcome {
    Pe32Spell102Branch branch = Pe32Spell102Branch::areaDamageTail;
    std::int32_t areaDamage = 0;
};

Pe32Spell102Outcome pe32ResolveSpell102(bool hasValidTarget, std::int32_t spellDamage = 20);

// ---------------------------------------------------------------------------
// 6. Group A Effect State-Machine Sub-Handlers (0x0048a540, 0x0048ad20,
//    0x00492090, 0x00493530, 0x00493a20)
// ---------------------------------------------------------------------------

struct Pe32TileCoord3 {
    std::int32_t x = 0;
    std::int32_t y = 0;
    std::int32_t z = 0;

    bool operator==(const Pe32TileCoord3& o) const { return x == o.x && y == o.y && z == o.z; }
    bool operator!=(const Pe32TileCoord3& o) const { return !(*this == o); }
};

// 6.1 Fire tile flammability spread (0x0048a540, TickEffect case 14 / 0x0e):
// Exact 4-way cardinal offset table at 0x005dda08: (0,-1), (1,0), (0,1), (-1,0).
inline constexpr std::array<std::pair<std::int32_t, std::int32_t>, 4>
    kPe32FireSpreadCardinalOffsets{{
        {0, -1},
        {1, 0},
        {0, 1},
        {-1, 0},
    }};
inline constexpr std::uint16_t kPe32FireBlockedCellFlag = 0x10u;

struct Pe32FireSpreadCellInfo {
    std::uint16_t tileId = 0;
    std::uint16_t flags = 0;        // cell+0xa flags (bit 0x10 = water/blocked/already burning)
    std::uint32_t flammability = 0; // TileDef+0xa0 (0..100)
};

struct Pe32FireSpreadOutcome {
    bool spread = false;
    bool searchedNeighbor = false;
    Pe32TileCoord3 targetCell{};
    std::uint32_t roll1To99 = 0;
    std::uint32_t tileFlammability = 0;
};

using Pe32FireCellProbe =
    std::function<Pe32FireSpreadCellInfo(std::int32_t x, std::int32_t y, std::int32_t z)>;

// Exact 0x0048a540: if current cell (x,y,z) has tileId==0 or (flags & 0x10)!=0,
// picks neighbor (dirPrng & 3) from kPe32FireSpreadCardinalOffsets with toroidal X/Y
// wrap and scans z+1, z, z-1 (requiring z < mapZ && z+1 < mapZ) for first cell with
// tileId != 0 && (flags & 0x10) == 0. Rolls ((rollPrng & 0x7fffffff) % 99 + 1) < flammability.
Pe32FireSpreadOutcome pe32EvaluateFireSpread(Pe32TileCoord3 origin,
                                             Pe32TileCoord3 mapDims,
                                             std::uint32_t dirPrng,
                                             std::uint32_t rollPrng,
                                             const Pe32FireCellProbe& probeCell);

// Exact 0x0048a540 conditional PRNG-draw variant: probes (origin.x, origin.y, origin.z + 1)
// first; draws dirPrng only when upward cell is air or blocked (0x10), and draws rollPrng
// only when a valid candidate cell is found (preserving exact 0x006e1ac8 SIM PRNG cadence).
Pe32FireSpreadOutcome pe32EvaluateFireSpreadLazy(Pe32TileCoord3 origin,
                                                 Pe32TileCoord3 mapDims,
                                                 const std::function<std::uint32_t()>& nextPrng,
                                                 const Pe32FireCellProbe& probeCell);

// 6.2 Gooey Blob 2x2 creature footprint wrap (0x0048ad20, InitEffect case 25 / 0x19):
inline constexpr std::uint32_t kPe32GooeyBlob2x2SiblingCount = 3u;
inline constexpr std::array<std::pair<std::int32_t, std::int32_t>, 3>
    kPe32GooeyBlob2x2SiblingOffsets{{
        {1, 0},
        {0, 1},
        {1, 1},
    }};

struct Pe32GooeyBlobWrapOutcome {
    bool expanded = false;
    bool relocatedParent = false; // Exact 0x0048adbf (G02): true when creature mid-move (+0x618 != 0)
    std::array<Pe32TileCoord3, 4> coveredCells{}; // [0]=root, [1..3]=(+1,0),(0,+1),(+1,+1)
    std::int32_t childStrength = 0;
};

// Exact 0x00495514..0x00495527 -> 0x0048ad20: expands Gooey Blob across all 4 tiles
// of a 2x2 footprint creature (footprintWidth == 2 && existingChildCount != 3),
// decrementing sibling strength by SPELL[33].SpellStrength. When creatureMoving (+0x618 != 0),
// relocates parent to activeRouteStep (creature->route[+0x977]) per 0x0048adbf/0x0048addb.
Pe32GooeyBlobWrapOutcome pe32EvaluateGooeyBlob2x2Wrap(Pe32TileCoord3 creatureRoot,
                                                      std::uint32_t footprintWidth,
                                                      std::uint32_t existingChildCount,
                                                      std::int32_t currentStrength,
                                                      std::int32_t spellStrength,
                                                      Pe32TileCoord3 mapDims,
                                                      bool wrapToroidal = true,
                                                      bool creatureMoving = false,
                                                      Pe32TileCoord3 activeRouteStep = {});

// 6.2b Gooey Blob neighbor-tile spread (0x0048aa50, TickEffect 0x0048d99d, SPELL_33):
// Exact 8-way clockwise offset table at 0x005dda28:
// (0,-1), (1,-1), (1,0), (1,1), (0,1), (-1,1), (-1,0), (-1,-1).
inline constexpr std::array<std::pair<std::int32_t, std::int32_t>, 8>
    kPe32GooeyBlobSpreadOffsets{{
        {0, -1},
        {1, -1},
        {1, 0},
        {1, 1},
        {0, 1},
        {-1, 1},
        {-1, 0},
        {-1, -1},
    }};
inline constexpr std::uint8_t kPe32GooeyBlobWalkableFlag = 0x08u;      // TileDef+0xb0 bit 3
inline constexpr std::int32_t kPe32GooeyBlobFullBlockHeight = 0x10;    // TileDef+0x94 == 16

struct Pe32GooeyBlobSpreadCellInfo {
    std::uint16_t tileId = 0;
    std::uint8_t flagsB0 = 0;         // TileDef+0xb0 (bit 0x08 = walkable/placeable)
    std::int32_t classification94 = 0; // TileDef+0x94 (0x10 = full-height solid block)
};

struct Pe32GooeyBlobSpreadOutcome {
    bool spread = false;
    std::uint32_t candidateCount = 0;
    std::uint32_t chosenIndex = 0;
    Pe32TileCoord3 targetCell{};
    std::int32_t childDuration = 0; // parentInitialDuration (+0x50) - SpellStrength
};

using Pe32GooeyBlobCellProbe =
    std::function<Pe32GooeyBlobSpreadCellInfo(std::int32_t x, std::int32_t y, std::int32_t z)>;

// Exact 0x0048aa50: gates on remainingTicks (+0x1d2) >= spellStrength (0x6b1274),
// scans the 8 clockwise neighbors (0x005dda28) across z+1, z, z-1 (1 <= z < mapZ)
// for either (here.tileId == 0 && below.tileId != 0 && below.classification94 == 0x10 &&
// (below.flagsB0 & 8) != 0) or (here.tileId != 0 && here.classification94 != 0x10 &&
// (here.flagsB0 & 8) != 0). Selects (prngWord & 0x7fffffff) % candidateCount and sets
// childDuration = parentInitialDuration - spellStrength.
Pe32GooeyBlobSpreadOutcome pe32EvaluateGooeyBlobSpread(Pe32TileCoord3 origin,
                                                       Pe32TileCoord3 mapDims,
                                                       std::uint32_t remainingTicks,
                                                       std::int32_t parentInitialDuration,
                                                       std::uint32_t spellStrength,
                                                       std::uint32_t prngWord,
                                                       const Pe32GooeyBlobCellProbe& probeCell,
                                                       bool wrapToroidal = true);

// Exact 0x0048aa50 conditional PRNG-draw variant: invokes nextPrng only when
// remainingTicks >= spellStrength (0x0048aa91) AND candidateCount > 0 (0x0048abf8).
Pe32GooeyBlobSpreadOutcome pe32EvaluateGooeyBlobSpreadLazy(
    Pe32TileCoord3 origin,
    Pe32TileCoord3 mapDims,
    std::uint32_t remainingTicks,
    std::int32_t parentInitialDuration,
    std::uint32_t spellStrength,
    const std::function<std::uint32_t()>& nextPrng,
    const Pe32GooeyBlobCellProbe& probeCell,
    bool wrapToroidal = true);

// 6.3 Raise Dead graveyard column collapse & depletion (0x00492090, case 24 / 0x18):
inline constexpr std::uint32_t kPe32GraveyardSinkStepInterval = 3u; // 0x498efc
inline constexpr std::uint32_t kPe32GraveyardSinkTotalSteps = 3u;   // 0x4961a1
inline constexpr std::uint32_t kPe32GraveyardReplacementTileIndex = 466u; // 0x288ac / 0x164
inline constexpr std::uint8_t kPe32GraveyardTileFlag = 0x04u;       // TileDef+0xb0 bit 2

struct Pe32GraveyardColumnEdit {
    std::int32_t z = 0;
    std::uint16_t newTileId = 0;
};

struct Pe32GraveyardSinkOutcome {
    bool collapsed = false;
    std::int32_t baseZ = 0;
    std::int32_t graveDepth = 0;
    std::uint16_t finalBaseTileId = 0;
    std::array<Pe32GraveyardColumnEdit, 3> finalEdits{};
    std::uint32_t editCount = 0;
};

using Pe32GraveyardLayerFlagProbe = std::function<bool(std::int32_t z)>;

// Exact 0x00492090: counts consecutive layers downward with (TileDef.flags_b0 & 4) != 0,
// computes baseZ = startZ + 1 - depth, and emits the post-3-step column collapse edits
// (z+2 -> 0, z+1 -> 0, baseZ -> tile466ReplacementKind) clearing the graveyard tile.
Pe32GraveyardSinkOutcome pe32ComputeGraveyardColumnSink(
    std::int32_t startZ,
    std::int32_t mapZ,
    std::uint16_t tile466ReplacementKind,
    const Pe32GraveyardLayerFlagProbe& hasGraveyardFlag);

// Exact 0x00492090 stateful staggered EffectType 0x18 stepper:
//   - firstStep == true  (G01 F / G03): walks downward counting graveyard depth,
//     computes baseZ = startZ + 1 - depth, signals cell link (G02 0x4000 check) and
//     0x4eb040(0xff) blast at baseZ, clears firstStep, and executes step 3 -> 2.
//   - step == 3 -> 2     (G06 F): shifts tile(baseZ+2) -> baseZ+1, clears baseZ+2 to 0.
//   - step == 2 -> 1     (G05 T): shifts tile(baseZ+1) -> baseZ, clears baseZ+1 to 0.
//   - step == 1 -> 0     (G04 T): replaces baseZ with tile466ReplacementKind and finishes.
//   - step == 0 || > 3   (G06 T): returns without modifying cells.
struct Pe32GraveyardCollapseStepState {
    bool firstStep = true;
    std::uint32_t stepCounter = kPe32GraveyardSinkTotalSteps; // 3 -> 2 -> 1 -> 0
    std::int32_t baseZ = 0;
};

struct Pe32GraveyardCollapseStepOutcome {
    bool ranFirstStep = false;
    bool shouldLinkBaseCell = false;
    bool shouldBlastBaseCell0xFF = false;
    bool finished = false;
    std::int32_t graveDepth = 0;
    std::array<Pe32GraveyardColumnEdit, 2> edits{};
    std::uint32_t editCount = 0;
};

using Pe32GraveyardTileReadFn = std::function<std::uint16_t(std::int32_t z)>;

Pe32GraveyardCollapseStepOutcome pe32StepGraveyardColumnCollapse(
    Pe32GraveyardCollapseStepState& state,
    std::int32_t startZ,
    std::int32_t mapZ,
    std::uint16_t tile466ReplacementKind,
    const Pe32GraveyardLayerFlagProbe& hasGraveyardFlag,
    const Pe32GraveyardTileReadFn& readTileId);

// 6.4 25-cell clockwise 5x5 spiral ground-cell snapping (0x00493530, table 0x005dffbc):
inline constexpr std::array<std::pair<std::int32_t, std::int32_t>, 25>
    kPe32Spiral5x5Offsets{{
        {0, 0},   {0, -1},  {1, -1},  {1, 0},   {1, 1},
        {0, 1},   {-1, 1},  {-1, 0},  {-1, -1}, {0, -2},
        {1, -2},  {2, -2},  {2, -1},  {2, 0},   {2, 1},
        {2, 2},   {1, 2},   {0, 2},   {-1, 2},  {-2, 2},
        {-2, 1},  {-2, 0},  {-2, -1}, {-2, -2}, {-1, -2},
    }};
inline constexpr std::uint8_t kPe32GroundSnapPlaceableFlag = 0x08u; // TileDef+0xb0 bit 3

struct Pe32GroundSnapCellInfo {
    std::uint16_t tileId = 0;
    std::uint16_t creatureOccupant = 0xffffu; // cell+0x4
    std::uint16_t itemOccupant = 0xffffu;     // cell+0x6
    std::uint8_t flagsB0 = 0;                 // TileDef+0xb0
    std::int32_t classification94 = 0;        // TileDef+0x94
};

struct Pe32GroundSnapOutcome {
    bool found = false;
    Pe32TileCoord3 snappedCell{};
    std::uint32_t spiralIndex = 0;
};

using Pe32GroundSnapProbe =
    std::function<Pe32GroundSnapCellInfo(std::int32_t x, std::int32_t y, std::int32_t z)>;

// Exact 0x00493530: walks kPe32Spiral5x5Offsets (toroidal X/Y) and z+1, z, z-1 (1 <= z < mapZ),
// picking first unoccupied cell (creature==0xffff && item==0xffff) with (flagsB0 & 8) != 0 and
// either (tileId == 0 && below.tileId != 0 && below.classification94 == 0x10) or
// (tileId != 0 && classification94 == 1).
Pe32GroundSnapOutcome pe32SnapToNearestValidGroundCell25(Pe32TileCoord3 origin,
                                                         Pe32TileCoord3 mapDims,
                                                         const Pe32GroundSnapProbe& probeCell,
                                                         bool wrapToroidal = true);

// 6.5 Judgement persistent area-zap tick (0x00493a20, TickEffect case 69 / 0x45):
inline constexpr std::uint32_t kPe32JudgementZapCooldownTicks = 3u;   // 0x493b6b
inline constexpr std::uint32_t kPe32EffectTypeJudgementBolt = 0x22u;  // 0x493bc9
inline constexpr std::uint32_t kPe32JudgementOwnerFallbackFlag = 4u;  // 0x493a44

// Exact 0x00493a38..0x00493a75: when ownerArmy == -1 && flag54 == 4, falls back
// to the "Wandering" army index (if valid).
std::int32_t pe32ResolveJudgementOwnerArmy(std::int32_t ownerArmy,
                                           std::uint32_t flag54,
                                           std::int32_t wanderingArmyId);

// Exact 0x00493b84..0x00493bb6: sky bolt origin
// (tileX*32 + 16, tileY*32 + 16, min((tileZ + 4)*16, mapZ*16)).
Pe32WorldSubcellPoint pe32JudgementBoltOriginSubcell(std::int32_t tileX,
                                                     std::int32_t tileY,
                                                     std::int32_t tileZ,
                                                     std::int32_t mapZ);

// Exact 0x00493a8f..0x00493b60 target filter: living, hostile, non-wizard, within 0x004e1380 range.
bool pe32IsJudgementAreaTargetEligible(bool alive,
                                       bool allied,
                                       std::int32_t speciesId,
                                       bool withinRange3D);

// ---------------------------------------------------------------------------
// 7. EffectRadius Midpoint-Circle Span Table (0x00484150, 0x004840c0)
// ---------------------------------------------------------------------------
// Built at startup (0x004e75a2) for global [0x006db79a] from EffectRadius and
// consumed by Storm Lightning (0x0048dec7), Meteor Shower (0x0048e0ed), and
// AI regional/bombardment hazard scoring.
struct Pe32CircleRowSpan {
    std::int32_t minX = 0x7fffffff;
    std::int32_t maxX = -0x7fffffff - 1;

    bool empty() const { return minX > maxX; }
};

struct Pe32EffectCircleSpanTable {
    std::int32_t radius = 0;
    std::int32_t minY = 0;          // Exact 0x00484168: -radius - 1
    std::int32_t totalSpanSum = 0;  // Exact 0x00484150 field +0x4: sum(maxX - minX)
    std::int32_t totalCells = 0;    // sum(maxX - minX + 1) across non-empty rows
    std::vector<Pe32CircleRowSpan> rows;
};

// Exact 0x00484150 integer midpoint-circle span builder.
Pe32EffectCircleSpanTable pe32BuildEffectCircleSpanTable(std::int32_t radius);

// Exact 0x004840c0 Nth-cell lookup into a built circle span table.
std::pair<std::int32_t, std::int32_t>
pe32EffectCircleGetNthCell(const Pe32EffectCircleSpanTable& table, std::int32_t n);

// Samples a relative (dx, dy) offset inside the exact 0x00484150 midpoint circle
// using rawPrng (matching 0x0048dec7 / 0x0048e0ed strike selection).
std::pair<std::int32_t, std::int32_t>
pe32SampleEffectCircleOffset(std::int32_t radius, std::uint32_t rawPrng);

// ---------------------------------------------------------------------------
// 8. Group 2 Spell & Hazard Mechanics (250-499 B band:
//    0x0052a150, 0x0048a770, 0x00492890, 0x004919d0, 0x0050cf30, 0x0048a0c0)
// ---------------------------------------------------------------------------

// Shared 8-way clockwise tile direction table at 0x005dfdf8 / 0x005dff5c:
//   0:N(0,-1), 1:NE(1,-1), 2:E(1,0), 3:SE(1,1), 4:S(0,1), 5:SW(-1,1), 6:W(-1,0), 7:NW(-1,-1).
inline constexpr std::array<std::pair<std::int32_t, std::int32_t>, 8>
    kPe32CompassDir8Offsets{{
        {0, -1},
        {1, -1},
        {1, 0},
        {1, 1},
        {0, 1},
        {-1, 1},
        {-1, 0},
        {-1, -1},
    }};

// Exact 0x005dff1c negated 8-way offset table (1-tile step behind Sloth cone origin).
inline constexpr std::array<std::pair<std::int32_t, std::int32_t>, 8>
    kPe32SlothConeBackwardOffsets{{
        {0, 1},
        {-1, 1},
        {-1, 0},
        {-1, -1},
        {0, -1},
        {1, -1},
        {1, 0},
        {1, 1},
    }};

// Exact 0x004eacc0 atan2(dx, -dy) -> 8-way compass direction [0..7].
std::uint32_t pe32Direction8FromDelta(std::int32_t dx, std::int32_t dy);

// 8.1 Sloth 60-degree 3D forward cone (0x004930c0..0x00493233 -> 0x0052b230 -> 0x0052a150):
inline constexpr std::int32_t kPe32SlothDefaultRangeFine = 300; // SPELL[68].SpellStrength (0x6b1274)
inline constexpr std::int32_t kPe32SlothDefaultDuration = 500;  // SPELL[68].Duration (0x6bd34d)

struct Pe32SlothConeSetup {
    Pe32TileCoord3 origin{};     // 1 tile behind effectTile along 0x005dff1c[dir] when distinct from caster
    Pe32TileCoord3 forwardDir{}; // (0x005dff5c[dir].x, 0x005dff5c[dir].y, 0)
    std::uint32_t direction = 0;
};

struct Pe32SlothConeOutcome {
    bool affected = false;
    std::uint32_t newStatus77c = 0; // Sloth timer (+0x77c = SPELL[68].Duration when > 0)
    bool clearStatus778 = false;    // Clears Haste (+0x778 = 0) when slothDuration > 0
    bool dirtyValue = false;        // Sets creature+0x92e = 1
};

Pe32SlothConeSetup pe32ComputeSlothConeSetup(Pe32TileCoord3 casterTile,
                                             Pe32TileCoord3 effectTile,
                                             Pe32TileCoord3 mapDims,
                                             bool wrapToroidal = true);

// Exact 0x0052a150 Creature::ApplySlothCone(sx, sy, sz, dx, dy, dz, range):
//   - Skips creature at exact cone origin tile (cx==sx && cy==sy && cz==sz)
//   - Checks 0x004e1400 fine 3D toroidal distance: int(sqrt(vx^2 + vy^2 + vz^2)) < rangeFine
//   - Checks forward half-space (dot >= 0) and 60-degree half-angle cone:
//       (dot * dot) * 4 >= |v|^2 * |d|^2  (cos(theta) >= 0.5)
//   - Applies to ALL living creatures regardless of team/MR: sets +0x77c = slothDuration,
//     clears +0x778 = 0, sets dirtyValue (+0x92e) = 1.
Pe32SlothConeOutcome pe32EvaluateSlothConeTarget(Pe32TileCoord3 coneOrigin,
                                                 Pe32TileCoord3 coneDirTile,
                                                 Pe32TileCoord3 creatureTile,
                                                 Pe32TileCoord3 mapDims,
                                                 std::int32_t rangeFine = kPe32SlothDefaultRangeFine,
                                                 std::int32_t slothDuration = kPe32SlothDefaultDuration,
                                                 bool wrapToroidal = true);

// 8.2 Fire placement air-drop & burn validation (0x0048a770, InitEffect case 0x0e / SPELL_58):
inline constexpr std::uint16_t kPe32FirePlacementBlockedFlags = 0x30u; // cell+0xa bits 0x10|0x20
inline constexpr std::uint8_t kPe32FireTopOcclusionFlag = 0x20u;       // TileDef+0xb0 bit 5

struct Pe32FirePlacementCellInfo {
    std::uint16_t tileId = 0;
    std::uint16_t cellFlags = 0; // cell+0xa
    std::uint32_t burnTime = 0;  // TileDef+0xc4 (unsigned)
    std::uint8_t flagsB0 = 0;    // TileDef+0xb0 (bit 0x20 = top-face occluder)
};

struct Pe32FirePlacementOutcome {
    bool valid = false;
    Pe32TileCoord3 landedCell{};
    std::uint32_t landedBurnTime = 0;
};

using Pe32FirePlacementProbe =
    std::function<Pe32FirePlacementCellInfo(std::int32_t x, std::int32_t y, std::int32_t z)>;

// Exact 0x0048a770 Effect::ValidateAndDropFirePlacement():
//   - Rejects z + 1 >= mapZ
//   - Drops vertically through air (tileId == 0 && z > 0); rejects if column is air down to z=0
//   - Rejects (cellFlags & 0x30) != 0, TileDef.burnTime (+0xc4) == 0, z < waterLevel
//   - Rejects if (flagsB0 & 0x20) != 0 on landed z AND cell(x,y,z+1) has tileId != 0 && (flagsB0 & 0x20) != 0.
Pe32FirePlacementOutcome pe32ValidateAndDropFirePlacement(Pe32TileCoord3 origin,
                                                          Pe32TileCoord3 mapDims,
                                                          std::int32_t waterLevel,
                                                          const Pe32FirePlacementProbe& probeCell);

// 8.3 Tangle Vine perpendicular wall split & directional spread (0x00492360 & 0x00492890, SPELL_35):
inline constexpr std::int32_t kPe32TangleVineDefaultChainLength = 5; // SPELL[35].SpellStrength / Data1

struct Pe32TangleVineSpreadOutcome {
    bool spawned = false;
    Pe32TileCoord3 targetCell{};
    std::uint32_t dir = 0;
};

// Exact 0x004923c5..0x00492436: returns perpendicular branch directions {(facing - 2) & 7, (facing + 2) & 7}.
std::pair<std::uint32_t, std::uint32_t> pe32TangleVinePerpendicularDirs(std::uint32_t facingDir);

// Exact 0x00492890 Effect::SpreadTangleVineDir(int dir):
//   Steps 1 tile along kPe32CompassDir8Offsets[dir & 7] (toroidal X/Y wrap) and scans
//   z+1, z, z-1 (1 <= z < mapZ) for first valid walkable ground/slope layer.
Pe32TangleVineSpreadOutcome pe32SpreadTangleVineDir(Pe32TileCoord3 origin,
                                                    std::uint32_t dir,
                                                    Pe32TileCoord3 mapDims,
                                                    const Pe32GooeyBlobCellProbe& probeCell,
                                                    bool wrapToroidal = true);

// 8.4 Scythian Bow autonomous hovering turret target scan & launch (0x00491b30 & 0x004919d0, SPELL_78):
inline constexpr std::uint32_t kPe32ScythianBowScanIntervalTicks = 30u; // 0x00498c84 (0x1e)
inline constexpr std::int32_t kPe32ScythianBowDefaultRangeTiles = 9;    // SPELL[78].Damage (0x6bef73)
inline constexpr std::uint32_t kPe32ScythianBowArrowSpellId = 98u;      // 0x62 Magic Arrow
inline constexpr std::int32_t kPe32ScythianBowArrowSpeed = 28;          // SPELL[98].Speed (0x6c27bf)
inline constexpr std::uint32_t kPe32SoundScythianBowFire = 0x407u;      // 0x00491b0a (1031)

// Exact 0x00491c76 / 0x00491cdd: fine range = rangeTiles << 5 (288), ballistic arc flag = fineDist < (rangeFine >> 1).
std::int32_t pe32ScythianBowRangeFine(std::int32_t spell78DamageTiles = kPe32ScythianBowDefaultRangeTiles);
bool pe32ScythianBowUsesBallisticArc(std::int32_t fineDist,
                                     std::int32_t rangeFine = kPe32ScythianBowDefaultRangeTiles << 5);

// Exact 0x00491eff..0x00491f78 candidate priority score:
//   max(0, (35 - tileDist) * 20 - targetHp) + (isWizard ? 100 : 0) + ((rawPrng & 0x7fffffff) % 50)
std::int32_t pe32ScoreScythianBowCandidate(std::int32_t tileDist,
                                           std::int32_t targetHp,
                                           std::int32_t targetSpeciesId,
                                           std::uint32_t rawPrng);

struct Pe32ScythianBowCandidate {
    std::uint32_t slot = 0;
    std::int32_t tileDist = 0;
    std::int32_t fineDist = 0;
    std::int32_t hp = 0;
    std::int32_t speciesId = 0;
    bool active = false;
    bool hostile = false;
    bool visibleToOwner = false;
};

struct Pe32ScythianBowTargetOutcome {
    bool found = false;
    std::uint32_t targetSlot = 0;
    bool ballisticArc = true;
    std::int32_t bestScore = 0;
};

// Exact 0x00491b30 target selector: validates forced/current target first (when wizard
// behavior==3 or flag784!=0), else scans candidates within rangeFine, scores with
// pe32ScoreScythianBowCandidate + nextPrng(), and verifies clearShot(slot, ballisticArc).
Pe32ScythianBowTargetOutcome pe32SelectScythianBowTarget(
    const std::vector<Pe32ScythianBowCandidate>& candidates,
    std::optional<std::uint32_t> forcedTargetSlot,
    bool preferForcedTarget,
    std::int32_t rangeFine,
    const std::function<std::uint32_t()>& nextPrng,
    const std::function<bool(std::uint32_t slot, bool ballisticArc)>& hasClearShot);

// 8.5 Entangled behavior-6 transition (0x0050cf30 Creature::EnterEntangledBehavior6):
inline constexpr std::int32_t kPe32EntangleHermesSpeciesId = 27;       // 0x1b -> resets via 0x0050ab30
inline constexpr std::int32_t kPe32EntangleImmuneSpeciesId = 22;       // 0x16 -> skipped at 0x0050cf60
inline constexpr std::uint32_t kPe32EntangledBehavior = 6u;            // 0x0050d048

struct Pe32EntangleCreatureState {
    std::int32_t speciesId = 0;          // +0xa8
    std::uint32_t prevBehavior = 0;      // +0x5f0
    std::uint32_t behavior = 0;          // +0x5ec
    std::uint32_t mode = 0;              // +0xa0 (0=normal, 1=petrified, 2=frozen)
    std::uint32_t health = 0;            // +0xe4
    bool hasLevitateVisual = false;      // +0x798 != 0
    bool speciesCanFly = false;          // type+0x3c != 0
    std::uint32_t wizardEquipMode = 0;   // +0x7cd (3=Ornithopter)
    bool hasMeleeSlot = false;           // +0x664 != 0
    std::uint32_t action = 0;            // +0x5fc (10=0x0a -> target +0x64c, 20=0x14 -> altTarget +0x6a8)
    std::int32_t meleeTargetSlot = -1;   // +0x64c
    std::int32_t alternateTargetSlot = -1; // +0x6a8
};

struct Pe32EntangleOutcome {
    bool resetHermes = false;              // species == 27 -> call 0x0050ab30
    bool applied = false;                  // passed all guards and cleared combat/route locks
    bool clearCombatRouteFlags = false;    // clears marker, blockDE3, block962, block963, readiness
    bool clearMeleeSlot = false;           // clears engaged (+0x664)
    std::optional<std::uint32_t> decrementIncomingTargetSlot; // peer+0x668 decremented clamped >= 0
    bool transitionToBehavior6 = false;    // health > 0 && behavior != 6 -> ChangeBehavior(6)
};

// Exact 0x0050cf30 Creature::EnterEntangledBehavior6() (does NOT exclude wizards).
Pe32EntangleOutcome pe32EvaluateEnterEntangledBehavior6(const Pe32EntangleCreatureState& state);

// 8.6 Effect vertical ground-surface drop (0x0048a0c0 Effect::DropToGroundSurface):
struct Pe32GroundDropCellInfo {
    std::uint16_t tileId = 0;
    std::int32_t classification94 = 0; // TileDef+0x94 (0x10 = full solid block, 0..15 = surface height)
};

struct Pe32GroundDropOutcome {
    bool released = false;       // z >= mapZ after drop/lift -> effect cancelled (0x004943f0)
    Pe32TileCoord3 landedCell{}; // updated (x, y, z)
    std::int32_t fineZ = 0;      // z*16 + (classification94 != 0x10 ? classification94 : 0)
};

using Pe32GroundDropProbe =
    std::function<Pe32GroundDropCellInfo(std::int32_t x, std::int32_t y, std::int32_t z)>;

// Exact 0x0048a0c0 Effect::DropToGroundSurface():
//   - Drops while tileId == 0 && z > 0
//   - If landed tile has classification94 == 0x10, lifts z by +1
//   - If resulting z >= mapZ (unsigned), marks released = true (0x004943f0)
//   - Sets fineZ = z * 16 + (landedAtZ.classification94 != 0x10 ? landedAtZ.classification94 : 0).
Pe32GroundDropOutcome pe32DropEffectToGroundSurface(Pe32TileCoord3 origin,
                                                    Pe32TileCoord3 mapDims,
                                                    const Pe32GroundDropProbe& probeCell);

// ---------------------------------------------------------------------------
// 9. Group 1 Spells & World Effects Mechanics (100-249 B band:
//    0x00521580, 0x00493e20, 0x00543f30, 0x00493010, 0x004937c0, 0x004882b0)
// ---------------------------------------------------------------------------

// 9.1 Creature::EnterTornadoAirborneState (0x00521580, called by 0x00492de0 Tornado full vortex):
inline constexpr std::uint32_t kPe32TornadoAirborneBehavior = 15u; // 0x0f (0x0050aa30(0xf))

struct Pe32TornadoAirborneCreatureState {
    std::int32_t speciesId = 0;            // +0xa8 (27 = Hermes -> tail-call 0x0050ab30)
    std::uint32_t prevBehavior = 0;        // +0x5f0 (8 = dead/dying -> skip)
    bool hasMeleeSlot = false;             // +0x664 != 0
    std::uint32_t action = 0;              // +0x5fc (10=0x0a -> +0x64c, 20=0x14 -> +0x6a8)
    std::int32_t meleeTargetSlot = -1;     // +0x64c
    std::int32_t alternateTargetSlot = -1; // +0x6a8
};

struct Pe32TornadoAirborneOutcome {
    bool resetHermes = false;              // species == 27 -> tail-call 0x0050ab30
    bool applied = false;                  // prevBehavior != 8
    bool clearMovementCombatFlags = false; // clears +0xb8b, +0xde3, +0x962, +0x963, +0x723, +0x722, +0x164
    bool clearMeleeSlot = false;           // clears +0x664 when engaged && action in {10, 20}
    std::optional<std::uint32_t> decrementIncomingTargetSlot; // peer+0x668 decremented clamped >= 0
    bool transitionToBehavior15 = false;   // calls 0x0050aa30(0x0f)
};

// Exact 0x00492e94..0x00492eb0 Tornado full-vortex octagonal tile distance:
//   max(|dx|, |dy|) + |(|dx| - |dy|)| / 2  (< 2 triggers 0x00521580).
std::int32_t pe32TornadoVortexOctagonalDistance(Pe32TileCoord3 vortexTile,
                                                Pe32TileCoord3 creatureTile,
                                                Pe32TileCoord3 mapDims,
                                                bool wrapToroidal = true);

// Exact 0x00521580 Creature::EnterTornadoAirborneState().
Pe32TornadoAirborneOutcome pe32EvaluateEnterTornadoAirborneState(
    const Pe32TornadoAirborneCreatureState& state);

// 9.2 Spell-vs-EffectType 0x1a (26) counter-interaction (0x00493e20, called by 0x00494ab0 @ 0x4954a8):
inline constexpr std::uint32_t kPe32EffectTypeGooeyBlobActive = 0x1au; // 26
inline constexpr std::int32_t kPe32LightningGooeyCounterDamage = 90;   // [0x006bde8d] = SPELL[72].Damage

struct Pe32CellEffectNode {
    std::uint32_t effectType = 0;         // effect+0x28
    std::int32_t remainingLifetime = 0;   // effect+0x1d2
    std::uint16_t nextEffectId = 0xffffu; // effect+0x1a0
};

struct Pe32CounterEffect1AOutcome {
    bool hit = false;
    Pe32TileCoord3 checkedCell{};
    std::uint16_t matchedEffectId = 0xffffu;
    std::int32_t newRemainingLifetime = 0; // remainingLifetime - counterDelta
    bool resetAnimation = false;           // calls 0x00464cb0 on effect+0x160
};

using Pe32CellEffectHeadProbe = std::function<std::uint16_t(Pe32TileCoord3 cell)>;
using Pe32EffectNodeLookup =
    std::function<std::optional<Pe32CellEffectNode>(std::uint16_t effectId)>;

// Exact 0x00493e20 Effect::CounterEffectType1A():
//   - If origin tile has tileId != 0 && classification94 == 0x10 (full block), checks z + 1
//     (bounds-checking 0 <= x < mapX, 0 <= y < mapY, 0 <= z < mapZ).
//   - Walks cell+0x2 / effect+0x1a0 list (skipping head == 0 or >= pool / 0xffff) for first
//     node with effectType == 0x1a (active Gooey Blob).
//   - Subtracts counterDelta ([0x006bde8d] = SPELL[72].Damage = 90) from +0x1d2 and resets anim.
Pe32CounterEffect1AOutcome pe32EvaluateSpellCounterEffect1A(
    Pe32TileCoord3 origin,
    Pe32TileCoord3 mapDims,
    std::uint16_t originTileId,
    std::int32_t originClass94,
    const Pe32CellEffectHeadProbe& cellEffectHead,
    const Pe32EffectNodeLookup& lookupEffectNode,
    std::int32_t counterDelta = kPe32LightningGooeyCounterDamage);

// 9.3 WorldObject::ConvertToFallingEffect3D (0x00543f30, called by 0x004ec8b0 @ 0x4ec975):
inline constexpr std::uint32_t kPe32EffectTypeFallingWorldObject = 0x3du; // 61

struct Pe32WorldObjectFallSource {
    Pe32TileCoord3 cell{};          // +0x08, +0x0c, +0x10
    std::int32_t objectTypeId = 0;  // +0x2a
    std::int32_t payload6a = 0;     // +0x6a
    std::int32_t payload6e = 0;     // +0x6e
    std::int32_t payload72 = 0;     // +0x72
    std::int32_t payload76 = 0;     // +0x76
};

struct Pe32FallingWorldObjectEffectParams {
    bool spawned = false;
    bool destroySourceObject = false; // Calls 0x00543c60 only when effect pool allocation succeeds
    std::uint32_t effectType = kPe32EffectTypeFallingWorldObject;
    Pe32WorldSubcellPoint startSubcell{}; // (x*32+16, y*32+16, z*16)
    Pe32WorldSubcellPoint endSubcell{};   // (x*32+16, y*32+16, z*16)
    std::int32_t casterId = -1;
    std::int32_t targetId = -1;
    std::int32_t objectTypeId = 0;        // param+0x20 <- wobj+0x2a
    std::int32_t param28 = 1;             // param+0x28 = 1
    std::int32_t param30 = 4;             // param+0x30 = 4 (overwrites initial 7 at 0x543ff6)
    std::int32_t payload6a = 0;           // param+0x34 <- wobj+0x6a
    std::int32_t payload6e = 0;           // param+0x38 <- wobj+0x6e
    std::int32_t payload72 = 0;           // param+0x3c <- wobj+0x72
    std::int32_t payload76 = 0;           // param+0x40 <- wobj+0x76
};

// Exact 0x00543f30 WorldObject::ConvertToFallingEffect3D().
Pe32FallingWorldObjectEffectParams pe32ConvertWorldObjectToFallingEffect3D(
    const Pe32WorldObjectFallSource& source,
    bool effectSlotAllocated);

// 9.4 Vertical multi-tile effect sway (0x00493010, called by 0x00492de0 & 0x004970e0 @ 0x497a87):
// Exact amplitude table at 0x005dfed4 (10 entries, indexed by child.z - parent.z):
inline constexpr std::array<std::int32_t, 10> kPe32VerticalSwayAmplitudes{{
    -1, 3, 4, 5, 6, 7, 8, 9, 10, 12,
}};
// Exact 8-phase sign table at 0x005dfefc (indexed by swayPhase 0..7):
inline constexpr std::array<std::int32_t, 8> kPe32VerticalSwayPhaseSigns{{
    -1, -1, 1, 1, 1, 1, -1, -1,
}};

struct Pe32VerticalSwayChild {
    std::int32_t z = 0;    // child+0x10
    std::int32_t subX = 0; // child+0x14
    std::int32_t subY = 0; // child+0x18
};

// Exact 0x00493011..0x0049302e: phase = currentPhase + 1; if (phase > 7) phase = 0.
std::int32_t pe32AdvanceVerticalSwayPhase(std::int32_t currentPhase);

// Exact 0x00493072..0x004930a5: kPe32VerticalSwayAmplitudes[dz] * kPe32VerticalSwayPhaseSigns[phase].
std::int32_t pe32ComputeVerticalSwayDelta(std::int32_t dz, std::int32_t swayPhase);

// Exact 0x00493010: advances phase (+0x1ea), adds delta to subX (axis==0) or subY (axis!=0)
// for every child sub-effect, and returns the updated phase.
std::int32_t pe32StepVerticalMultiTileSway(std::int32_t currentPhase,
                                           std::int32_t swayAxis,
                                           std::int32_t parentZ,
                                           std::vector<Pe32VerticalSwayChild>& children);

// 9.5 & 9.6 Effect::LinkToMapCell (0x004882b0) & Effect::StepUpOneZCell (0x004937c0):
inline constexpr std::uint16_t kPe32MapCellEffectListEmpty = 0xffffu;
inline constexpr std::uint16_t kPe32MapCellBlockEffectLinkFlag = 0x4000u; // cell+0xb bit 0x40
inline constexpr std::uint16_t kPe32MapCellClearOnLinkBit = 0x0080u;      // cell+0x8 &= ~0x80

struct Pe32EffectMapCellLinkState {
    std::uint16_t effectHead = kPe32MapCellEffectListEmpty; // cell+0x2
    std::uint16_t links8 = 0u;                              // cell+0x8 (bit 0x80 cleared on link)
    std::uint16_t flagsA = 0u;                              // cell+0xa (bit 0x4000 blocks linking)
};

struct Pe32EffectLinkNode {
    std::uint16_t nextEffectId = kPe32MapCellEffectListEmpty; // effect+0x1a0
};

// Exact 0x004882b0 Effect::LinkToMapCell(MapCell* cell):
//   - Returns false without mutation if (cell.flagsA & 0x4000) != 0.
//   - If cell.effectHead == 0xffff: sets cell.effectHead = effectId and clears cell.links8 bit 0x80.
//   - Else walks effect+0x1a0 to tail, appends effectId, sets pool[effectId].nextEffectId = 0xffff,
//     and clears cell.links8 bit 0x80.
bool pe32LinkEffectToMapCell(Pe32EffectMapCellLinkState& cell,
                             std::uint16_t effectId,
                             std::vector<Pe32EffectLinkNode>& pool);

// Companion 0x00488330 Effect::UnlinkFromMapCell(MapCell* cell) invoked by 0x004937c0.
bool pe32UnlinkEffectFromMapCell(Pe32EffectMapCellLinkState& cell,
                                 std::uint16_t effectId,
                                 std::vector<Pe32EffectLinkNode>& pool);

struct Pe32StepUpOneZOutcome {
    bool stepped = false;
    bool linkedNewCell = false;
    Pe32TileCoord3 newCell{};
    std::int32_t newSubZ = 0;   // newCell.z * 16 (newZ << 4)
    std::uint16_t newTileId = 0;
};

// Exact 0x004937c0 Effect::StepUpOneZCell():
//   - Unsigned guard (currentCell.z + 1) < mapZ; no-op if >= mapZ.
//   - Unlinks from oldCellLink (0x00488330), increments z, sets subZ = z * 16,
//     refreshes cell/TileDef, and links into newCellLink (inline 0x004882b0).
Pe32StepUpOneZOutcome pe32StepEffectUpOneZCell(Pe32TileCoord3 currentCell,
                                               std::int32_t mapZ,
                                               std::uint16_t effectId,
                                               Pe32EffectMapCellLinkState& oldCellLink,
                                               Pe32EffectMapCellLinkState& newCellLink,
                                               std::uint16_t newCellTileId,
                                               std::vector<Pe32EffectLinkNode>& pool);

// ---------------------------------------------------------------------------
// 10. Priority-1 < 100 B Band Spell Forced-Move & Delayed Blast Micro-Rules
//     (0x00522970, 0x005229d0, 0x00522a20, 0x0049f650)
// ---------------------------------------------------------------------------

inline constexpr std::uint32_t kPe32SpeciesSpyingEye = 22u;  // 0x16 (CREATURE_22)
inline constexpr std::uint32_t kPe32SoundBlastExplode = 0x3f5u; // 1013 (Explode)

struct Pe32ForcedMoveState {
    std::uint32_t blockDE3 = 0u;     // Creature + 0xde3 (forced-move active flag)
    std::uint8_t block962 = 0u;      // Creature + 0x962 (flagged forced-move latch)
    std::int32_t block963 = 0;       // Creature + 0x963 (timed forced-move countdown ticks)
    std::uint32_t readiness6ac = 0u; // Creature + 0x6ac (forced-move readiness flag)

    bool operator==(const Pe32ForcedMoveState& o) const noexcept {
        return blockDE3 == o.blockDE3 && block962 == o.block962 &&
               block963 == o.block963 && readiness6ac == o.readiness6ac;
    }
    bool operator!=(const Pe32ForcedMoveState& o) const noexcept { return !(*this == o); }
};

// Exact 0x00522970 (87 B, callers 0x0048b0f0 Terror SPELL_76, 0x004908a0 Totem of Fear):
// Rejects Spying Eye (species == 22 / 0x16) or already forced-moving (+0xde3 != 0).
// Otherwise stores durationTicks at +0x963, sets +0xde3 = 1 and +0x6ac = 1, and
// signals the caller to issue IssueMoveOrder(x, y, z) (0x0050fae0).
bool pe32ApplyTimedForcedMove(Pe32ForcedMoveState& state,
                              std::uint32_t speciesId,
                              std::int32_t durationTicks) noexcept;

// Exact 0x005229d0 (74 B, caller 0x004908a0 Lorelei / spell lure forced-move):
// Rejects already forced-moving (+0xde3 != 0). Otherwise sets byte [+0x962] = 1,
// +0xde3 = 1, +0x6ac = 1, and signals the caller to issue IssueMoveOrder(x, y, z).
bool pe32ApplyFlaggedForcedMove(Pe32ForcedMoveState& state) noexcept;

// Exact 0x00522a20 (44 B, caller 0x00492de0 Tornado / forced-move flag toggle):
// Writes value to +0xde3. If value != 0, sets +0x6ac = 1; if value == 0, clears
// both byte [+0x962] = 0 and dword [+0x963] = 0.
void pe32SetForcedMoveFlag(Pe32ForcedMoveState& state, std::uint32_t value) noexcept;

struct Pe32BlastTriggerState {
    bool active = false;         // Blast + 0x00
    Pe32TileCoord3 position{};   // Blast + 0x04 / +0x08 / +0x0c
    std::int32_t countdown = 0;  // Blast + 0x14
};

struct Pe32BlastCountdownTickResult {
    bool detonated = false;
    bool invokeRadialBlast = false;   // 0x0049f6e0
    bool invokeTerrainDamage = false; // 0x004a02e0
    std::uint32_t soundId = 0u;       // 0x3f5 (1013) on detonation
    Pe32TileCoord3 soundPos{};
    std::int32_t remainingCountdown = 0;
};

// Exact 0x0049f650 (71 B, callers 0x0048b0f0, 0x005141e0):
// If countdown (+0x14) <= 0, no-op. Otherwise decrements countdown; on reaching 0,
// fires 0x0049f6e0 (radial DDA blast) + 0x004a02e0 (effect/terrain damage),
// emits sound 1013 (0x3f5, Explode) at (x, y, z) via 0x00571310, and clears active (+0x0).
Pe32BlastCountdownTickResult pe32TickBlastCountdown(Pe32BlastTriggerState& state) noexcept;

// ---------------------------------------------------------------------------
// 11. Batch 3 < 100 B Band EffectManager Iterators, Cast Packet, Gravity,
//     Blast Init, Map Trap Flag & SpellDef Owner-Known Reset Helpers
//     (26 functions, 668 B — verified in tools/verify-pe32-spell-effect-lt100b-helpers.py)
// ---------------------------------------------------------------------------

inline constexpr std::size_t kPe32EffectLowReservedSlots = 125u;   // 0x7d (0x0049cec0 / 0x0049d010)
inline constexpr std::size_t kPe32EffectRecordStrideBytes = 0x22eu; // 558 B
inline constexpr std::size_t kPe32SpellDefTableCount = 104u;       // (0x6c3750 - 0x6b1268) / 0x2d1
inline constexpr std::size_t kPe32SpellDefOwnerKnownMatrixDwords = 64u; // 0x40 = 8x8 matrix
inline constexpr std::size_t kPe32CastPacketSizeBytes = 22u;       // 0x00491280

struct Pe32EffectPoolSlotMeta {
    bool active = false;        // Effect + 0x04 != 0 (0x0049e250 / 0x00491270)
    std::uint32_t effectType = 0u; // Effect + 0x28 (0x0049e400)
    std::uint16_t nextCellEffectId = kPe32MapCellEffectListEmpty; // Effect + 0x1a0 (0x0049e3f0)
    bool reservedFlag20e = false;  // Effect + 0x20e != 0 (0x0049cec0 / 0x0049d020)
    std::int32_t gravityArmed222 = 0; // Effect + 0x222 (0x0049a8b0)
    std::int32_t fallSpeed226 = 0;    // Effect + 0x226 (0x0049a8b0)
};

// Exact 0x0049cec0 (35 B): scans slots 0..124 (< 0x7d) for first slot with
// active (+0x04) == 0 && reservedFlag20e (+0x20e) == 0.
std::optional<std::size_t> pe32EffectPoolAllocFreeLow125(
    const std::vector<Pe32EffectPoolSlotMeta>& pool) noexcept;

// Exact 0x0049cf90 (23 B) + 0x0049cfb0 (83 B): advances cursor < activeBound444
// returning the next active slot matching filterType (+0x28 == +0x43c).
std::optional<std::size_t> pe32EffectPoolNextActiveOfType(
    const std::vector<Pe32EffectPoolSlotMeta>& pool,
    std::size_t activeBound444,
    std::uint32_t filterType,
    std::size_t& cursor440) noexcept;

// Exact 0x0049d010 (11 B) + 0x0049d020 (75 B): advances cursor starting from 125
// (0x7d) up to pool capacity for first slot with active == 0 && flag20e == 0.
std::optional<std::size_t> pe32EffectPoolNextFreeFromCursor(
    const std::vector<Pe32EffectPoolSlotMeta>& pool,
    std::size_t& cursor440) noexcept;

// Exact 0x0049a8b0 (33 B, caller 0x004ec8b0): if gravityArmed (+0x222) != value,
// writes gravityArmed = value and resets fallSpeed (+0x226) = 0.
void pe32SetEffectGravityArmed222(Pe32EffectPoolSlotMeta& slot,
                                  std::int32_t value) noexcept;

// Exact 0x00491280 (76 B, callers 0x0048f490, 0x00592780): packs the 22-byte
// spell cast descriptor ([+0x0c], [+0x08], [+0x3c], [+0x44], 0u8, [+0x00], 0u8).
std::array<std::uint8_t, kPe32CastPacketSizeBytes> pe32BuildCastPacket22B(
    std::uint32_t field00,
    std::uint32_t field08,
    std::uint32_t field0c,
    std::uint32_t field3c,
    std::uint32_t field44) noexcept;

// Exact 0x0049f610 (51 B, caller 0x004571c0): initializes BlastTrigger fields
// (+0x00 active, +0x04..+0x0c xyz, +0x10 damage, +0x14 countdown, +0x18 radius).
struct Pe32BlastTriggerFullState {
    Pe32BlastTriggerState core{};
    std::int32_t damage = 0; // Blast + 0x10
    std::int32_t radius = 0; // Blast + 0x18
};

Pe32BlastTriggerFullState pe32InitBlastTrigger(std::int32_t x,
                                               std::int32_t y,
                                               std::int32_t z,
                                               bool active,
                                               std::int32_t damage,
                                               std::int32_t countdown,
                                               std::int32_t radius) noexcept;

// Exact 0x004f3010 (40 B, caller 0x004970e0): walks map trap list (+0x7e8) for
// first node with id (+0x08) == trapId and sets triggered (+0x2c) = 1.
struct Pe32MapTrapListNode {
    std::int32_t trapId = 0;       // node + 0x08
    std::int32_t triggered2c = 0;  // node + 0x2c
};

bool pe32MapMarkTrapNodeTriggered(std::vector<Pe32MapTrapListNode>& traps,
                                  std::int32_t trapId) noexcept;

// Exact 0x0057b640 (37 B, caller 0x00470950): clears all 64 dwords (8x8 ownerKnown
// matrix at +0x185) across all 104 SpellDef records (0x006b1268..0x006c3750).
void pe32ClearSpellDefOwnerKnownAll(
    std::array<std::array<std::uint32_t, kPe32SpellDefOwnerKnownMatrixDwords>,
               kPe32SpellDefTableCount>& ownerKnownTable) noexcept;

// ---------------------------------------------------------------------------
// 12. Slice 1A EffectType 0..88 Switch-Arm Parity Rules
//     (ET 42 Totem of Life poison-cure roll 0x00498b73, ET 45 3D blast/ignite
//      0x0049871a, ET 57 thrown artifact 0x00499082, shared waterline/landing
//      0x00499d75, ET 64 failure refund 0x00495aac, ET 10/71 PRNG setup rolls)
// ---------------------------------------------------------------------------

// 10.1 ET 42 (0x2a) Totem of Life Poison-Cure Roll (0x00498b73..0x00498be7):
// Exact global [0x006bc985] = SPELL[65].SpellStrength (Pestilence = 15).
inline constexpr std::int32_t kPe32PestilenceDefaultStrength = 15;

struct Pe32TotemOfLifePoisonCureOutcome {
    bool checked = false;
    bool cured = false;                   // Exact 0x00498be3: rollPct > resistThresholdPct
    std::uint32_t rollPct = 0u;           // (rawPrng & 0x7fffffff) % 100 from SIM PRNG 0x006e1ac8
    std::uint32_t resistThresholdPct = 0u; // (100 * pestilenceStrength) / (pestilenceStrength + MR)
};

// Exact 0x00498b73..0x00498be7: only draws/evaluates when target->poisoned (+0x114) != 0;
// clears poison via 0x00516150 (does NOT clear status8d5) strictly when rollPct > threshold.
Pe32TotemOfLifePoisonCureOutcome pe32EvaluateTotemOfLifePoisonCure(
    bool targetPoisoned,
    std::uint32_t rawPrng,
    std::int32_t targetMagicResist,
    std::int32_t pestilenceStrength = kPe32PestilenceDefaultStrength);

// 10.2 ET 45 (0x2d) 3-Mode Explosion / 27-Cell Ignite / Terrain-Burn / Blast (0x0049871a..0x00498a97):
// Exact 26-entry 3D neighbor table at 0x005e178c..0x005e18c4 (origin is checked first, then [0..25]).
inline constexpr std::array<Pe32TileCoord3, 26> kPe32Blast3DNeighborOffsets{{
    {0, -1, 0},  {1, -1, 0},  {1, 0, 0},   {1, 1, 0},   {0, 1, 0},   {-1, 1, 0},
    {-1, 0, 0},  {-1, -1, 0}, {0, 0, 1},   {0, -1, 1},  {1, -1, 1},  {1, 0, 1},
    {1, 1, 1},   {0, 1, 1},   {-1, 1, 1},  {-1, 0, 1},  {-1, -1, 1}, {0, 0, -1},
    {0, -1, -1}, {1, -1, -1}, {1, 0, -1},  {1, 1, -1},  {0, 1, -1},  {-1, 1, -1},
    {-1, 0, -1}, {-1, -1, -1},
}};
inline constexpr std::uint32_t kPe32EffectTypeFireActive = 0x0eu; // 14
inline constexpr std::int32_t kPe32ExplosionRetaliationTimer = 100; // 0x64 at 0x004989d2

enum class Pe32Explosion45Mode : std::uint8_t {
    blastDamageAndBurn = 0, // +0x64 == 0 (0x00498897)
    igniteAndFire = 1,      // +0x64 == 1 (0x00498779)
    spellDispatch = 2,      // +0x64 == 2 (0x0049876d -> 0x0048b0f0)
};

// Returns the exact 0x00498779 / 0x004988aa 27-cell traversal order (origin + 26 neighbors)
// with toroidal X/Y wrap and 0 <= z < mapDims.z bounds filtering.
std::vector<Pe32TileCoord3> pe32Blast3DNeighborhoodCells(Pe32TileCoord3 origin,
                                                         Pe32TileCoord3 mapDims,
                                                         bool wrapToroidal = true);

// Exact 0x0049897d..0x00498992 midpoint height match: creatureZ + (creatureDefHeight >> 1) == effectZ.
bool pe32Explosion45Mode0CreatureHeightMatches(std::int32_t creatureZ,
                                               std::uint32_t creatureDefHeight,
                                               std::int32_t effectZ);

struct Pe32Explosion45BlobDrainOutcome {
    bool hitBlob = false;
    std::int32_t newRemainingLifetime = 0; // If (rem - dmg) <= 10, subtracts an extra 10
    bool resetAnimation = false;           // Only when (rem - dmg) > 10 (0x00498a54..0x00498a8b)
};

// Exact 0x004989e2..0x00498a8b: when (cellFlagsA & 0x30) != 0 && (cellFlagsA & 0x10) == 0
// and cell head effect has type 0x1a (active Gooey Blob), subtracts blastDamage from +0x1d2,
// applying an extra -10 penalty when <= 10 or resetting animation when > 10.
Pe32Explosion45BlobDrainOutcome pe32EvaluateExplosion45GooeyBlobDrain(
    std::uint16_t cellFlagsA,
    std::uint32_t headEffectType,
    std::int32_t blobRemainingLifetime,
    std::int32_t blastDamage);

struct Pe32Explosion45CellOccupant {
    bool hasCreature = false;
    std::uint32_t creatureSlot = 0u;
    Pe32TileCoord3 creaturePos{};
    std::uint32_t creatureDefHeight = 0u; // CreatureDef+0xc
};

struct Pe32Explosion45Outcome {
    bool dispatchSpell = false;
    bool burnCenterTerrain = false;
    bool transitionToFire14 = false;
    bool destroyEffect = false;
    std::vector<std::uint32_t> ignitedCreatureSlots;
    std::optional<std::uint32_t> damagedCreatureSlot;
    std::int32_t retaliationTimer = 0;       // 100 when casterId >= 0
    std::int32_t retaliationAttackerId = -1; // casterId + 1 when casterId >= 0
    Pe32Explosion45BlobDrainOutcome blobDrain{};
};

using Pe32Explosion45CellProbe =
    std::function<Pe32Explosion45CellOccupant(Pe32TileCoord3 cell)>;

Pe32Explosion45Outcome pe32EvaluateExplosion45Tick(
    Pe32Explosion45Mode mode,
    Pe32TileCoord3 origin,
    Pe32TileCoord3 mapDims,
    std::uint16_t centerTileId,
    std::uint16_t centerCellFlagsA,
    std::uint32_t centerHeadEffectType,
    std::int32_t centerBlobLifetime,
    std::int32_t blastDamage,
    std::int32_t casterId,
    const Pe32Explosion45CellProbe& probeCell,
    bool wrapToroidal = true);

// 10.3 ET 57 (0x39) Thrown/Bouncing Artifact Projectile (0x00499082..0x00499320):
inline constexpr std::uint32_t kPe32ThrownArtifactObjectType = 0x0au; // 10 (0x0049930f)
inline constexpr std::uint32_t kPe32SoundThrownArtifactLoop = 0x2c6u; // 710 (0x00499208)

enum class Pe32ThrownArtifactImpactKind : std::uint8_t {
    inFlight = 0,
    hitCreature = 1,        // 0x004883f0 == 0
    hitTerrainOrBound = 2,  // 0x004883f0 in {1, 2, 3}
};

struct Pe32ThrownArtifactOutcome {
    Pe32ThrownArtifactImpactKind impact = Pe32ThrownArtifactImpactKind::inFlight;
    bool applyCreatureImpact = false;      // Calls 0x0048ecf0(artifactTable[10])
    bool spawnDroppedArtifact = false;     // Calls 0x00468ad0(10, x, y, z) when FindDropCell succeeds
    std::uint32_t droppedObjectType = 0u;
    bool destroyEffect = false;
    bool updateOrPlayLoopSound = false;
    std::uint32_t loopSoundId = 0u;
};

Pe32ThrownArtifactOutcome pe32EvaluateThrownArtifactTick(std::int32_t flightStepResult,
                                                         bool hitCreatureValid,
                                                         bool dropCellFound);

// 10.4 Shared Falling / Waterline Landing Tick (0x00499d75..0x00499e23, sub-switch 0x0049a028):
inline constexpr std::uint32_t kPe32SoundWaterSplash = 0x417u; // 1047 (0x00499de2)

enum class Pe32FallingLandingDispatch : std::uint8_t {
    none = 0,
    surfaceLanding49a240 = 1, // gravityStepResult == 0 (0x00499e18)
    impactLanding49a0b0 = 2,  // gravityStepResult == 1 (0x00499e0c)
    cleanup4995ae = 3,        // gravityStepResult in {2, 4}
};

struct Pe32FallingLandingOutcome {
    bool ranGravity = false;
    bool extinguishedFire = false;   // z in [water-2, water) && prevZ >= water && type == 14
    bool playSplashSound = false;    // z in [water-2, water-1) && prevZ >= water-1 -> 0x417
    std::uint32_t splashSoundId = 0u;
    Pe32FallingLandingDispatch landingDispatch = Pe32FallingLandingDispatch::none;
};

Pe32FallingLandingOutcome pe32EvaluateFallingEffectWaterlineAndLanding(
    bool hasGravity,
    bool active,
    std::uint32_t effectType,
    std::int32_t currentZ,
    std::uint32_t prevFineZ,
    std::int32_t waterLevel,
    std::uint32_t gravityStepResult);

// 10.5 ET 64 (0x40) EVT/Artifact Spell-Cast Failure & Wizard Mana Refund (0x00495aac..0x00495b58):
struct Pe32Effect64Outcome {
    bool succeeded = false;
    bool playFailSound = false;
    std::uint32_t soundId = 0u;
    std::uint32_t manaRefundFp8 = 0u;
    bool destroyEffect = false;
};

Pe32Effect64Outcome pe32EvaluateEffect64CastFailure(bool prepSucceeded,
                                                    bool castSucceeded,
                                                    bool casterValid,
                                                    std::uint32_t flag5c,
                                                    std::int32_t casterSpeciesId,
                                                    std::int32_t spellManaCost);

// 10.6 ET 10 (0x0a) & ET 71 (0x47) Simulation PRNG (0x006e1ac8) Setup Rolls:
// Exact 0x00494fd9..0x00494ff6: (rawPrng & 0x7fffffff) % 8 animation advance steps.
std::uint32_t pe32RollEffect10AnimAdvanceSteps(std::uint32_t rawPrng);

struct Pe32Effect71Variant {
    std::uint32_t variantIndex = 0u;     // 0, 1, or 2 ((rawPrng & 0x7fffffff) % 3)
    std::uint32_t spriteTableOffset = 0u; // {0x14, 0x15, 0x0d} << 4
};

// Exact 0x004969ee..0x00496a83: selects variant 0..2 from SIM PRNG 0x006e1ac8.
Pe32Effect71Variant pe32RollEffect71VisualVariant(std::uint32_t rawPrng);

// ============================================================================
// 13. Slice 1E Totem Placement Validator (0x004906f0) & Warmup Pillar Growth
//     (0x0048fdd0) — exact 28-case (0x41..0x5c) spell switches
// ============================================================================

inline constexpr std::uint16_t kPe32TotemTileMin = 0x14du;
inline constexpr std::uint16_t kPe32TotemTileMax = 0x16eu;
inline constexpr std::uint32_t kPe32SoundTotemRise = 0x2d7u; // 727

struct Pe32TotemPillarSpec {
    bool valid = false;
    std::uint16_t baseTileId = 0u;      // 0x0048fdd0: 91->0x14d, 69->0x153, 70->0x159, 92->0x160, 65->0x167
    std::int32_t pillarHeight = 0;      // 0x0048fdd0: 6 for {69, 91}, 7 for {65, 70, 92}
    std::int32_t placementHeadroom = 0; // 0x004906f0: 6 for 91, 7 for {65, 92}, 8 for {69, 70}
};

// Exact 28-case (0x41..0x5c) totem specification across 0x0048fdd0 and 0x004906f0.
Pe32TotemPillarSpec pe32TotemPillarSpec(std::uint32_t spellId) noexcept;

// Exact totem tile predicates (0x004915d0 / 0x004eb040):
// All 5 totem pillars occupy tile IDs [0x14d..0x16e]; base slices are
// {0x14d (Fear), 0x153 (Life), 0x159 (Guardian), 0x160 (Lorelei), 0x167 (Pestilence)}.
bool pe32IsTotemTile(std::uint16_t tileId) noexcept;
bool pe32IsTotemBaseTile(std::uint16_t tileId) noexcept;

using Pe32TileIdProbe =
    std::function<std::uint16_t(std::int32_t x, std::int32_t y, std::int32_t z)>;

// Exact 0x004915d0 (Effect::CanPlaceTotem):
//   1. Requires 1x1 Map::CanPlace(x, y, z, {1,1,0,0}) == true (0x004f4330).
//   2. Inspects cell(x, y, z).kind (or cell(x, y, z-1).kind when base cell is air):
//      permits air (0), non-totem tiles, and the 5 totem base tiles
//      {0x14d, 0x153, 0x159, 0x160, 0x167}; rejects upper totem slices in [0x14d..0x16e].
//   3. Scans all 8 surrounding XY columns across dz in [-8..+7] (0 < z + dz < mapZ),
//      rejecting if any adjacent cell contains a totem tile in [0x14d..0x16e].
bool pe32CanPlaceTotem(Pe32TileCoord3 pos,
                       Pe32TileCoord3 mapDims,
                       bool canPlace1x1,
                       const Pe32TileIdProbe& tileIdAt,
                       bool wrapToroidal = true);

struct Pe32TotemPlacementCheck {
    bool valid = false;
    bool stackedOnExistingTotem = false; // [edi+0x1da] = 1 when cellBelow.terrain in [0x14d..0x16e]
    std::int32_t initialSlice = 0;       // 1 if stacked, 0 otherwise
    std::int32_t checkedHeadroom = 0;    // edx after optional stacking decrement
};

// Exact 0x004906f0..0x0049085d (table 0x00490868):
// Rejects non-totem spells, creature-occupied base cell (cell+4 != 0xffff),
// air-over-air at z == 0, out-of-bounds cellBelow (baseZ < 1), or any obstructed
// headroom cell in [baseZ + 1 .. baseZ + requiredHeadroom] (>= mapZ or !isClearAirAtZ).
Pe32TotemPlacementCheck pe32ValidateTotemPlacement(
    std::uint32_t spellId,
    std::int32_t baseZ,
    std::int32_t mapZ,
    bool baseCellHasCreature,
    std::uint16_t baseTerrainKind,
    std::uint16_t cellBelowTerrainKind,
    const std::function<bool(std::int32_t z)>& isClearAirAtZ);

struct Pe32TotemWarmupSliceResult {
    bool aborted = false;             // true -> return 0 (triggers 0x49a4a0 disruption/refund)
    bool completed = false;           // true when nextSlice >= pillarHeight
    bool playRiseSound = false;       // true when sliceIndex == 1 (sound 0x2d7 = 727)
    bool cancelFireAndBlob = false;   // cancels overlapping ET 14 (Fire) / ET 25-26 (Gooey Blob)
    std::uint32_t soundId = 0u;
    std::uint16_t writtenTileId = 0u; // baseTileId + sliceIndex
    std::int32_t nextSlice = 0;
};

// Exact 0x0048fdd0..0x00490217 (table 0x00490224):
// Aborts if cell+6 != 0xffff (item) or cell+4 != 0xffff (creature) or invalid spell.
Pe32TotemWarmupSliceResult pe32StepTotemWarmupSlice(
    std::uint32_t spellId,
    std::int32_t sliceIndex,
    bool cellHasItem,
    bool cellHasCreature,
    bool cellHasFireOrBlob) noexcept;

// Exact 0x0048fdd0 + 0x00490174 (1-2KB #60 G08):
// Steps totem warmup slice and relinks the totem effect entity upward onto the
// next Z-slice (cell z -> z+1) when warmup continues and z+1 < mapZ.
struct Pe32TotemWarmupRelinkResult {
    Pe32TotemWarmupSliceResult slice{};
    Pe32StepUpOneZOutcome relink{};
};

Pe32TotemWarmupRelinkResult pe32StepTotemWarmupSliceWithRelink(
    std::uint32_t spellId,
    std::int32_t sliceIndex,
    Pe32TileCoord3 currentCell,
    std::int32_t mapZ,
    bool cellHasItem,
    bool cellHasCreature,
    bool cellHasFireOrBlob,
    std::uint16_t effectId,
    Pe32EffectMapCellLinkState& currentCellLink,
    Pe32EffectMapCellLinkState& nextCellLink,
    std::uint16_t nextCellTileId,
    std::vector<Pe32EffectLinkNode>& pool);

// ---------------------------------------------------------------------------
// 14. Wave 5 & Upper-Band Effect Helpers:
//     - 0x00492b40 Effect::SpinupTornado (#094, 643 B)
//     - 0x004908a0 G08 Player spell-journal discovery + 20-entry cap (1-2KB #21)
//     - 0x00520100 G07 Explosion +0x678 parent-chain 2-slot credit pair (1-2KB #64)
// ---------------------------------------------------------------------------

// 14.1 Exact 0x00492b40 Effect::SpinupTornado (643 B):
inline constexpr std::array<std::pair<std::int32_t, std::int32_t>, 4>
    kPe32TornadoSpinupQuadOffsets{{{-1, -1}, {-1, 1}, {1, 1}, {1, -1}}};

struct Pe32TornadoSpinupQuadSpawn {
    Pe32WorldSubcellPoint subPos{};
    std::int32_t spriteIndex = 2; // 2..5 from rotated table 0x5dfb38..0x5dfce8
    std::int32_t childSlot = 0;
    std::int32_t quadIndex = 0;
    std::int32_t level = 0;
};

struct Pe32TornadoSpinupState {
    Pe32TileCoord3 originTile{};     // [esi+0x08/+0x0c/+0x10]
    std::int32_t level = 0;          // [esi+0x50]
    std::int32_t spawnedCount = 0;   // [esi+0x58]
    std::int32_t maxQuads = 36;      // [esi+0x1d6]
    std::int32_t quadIndex = 0;      // [esi+0x1da] (0..3)
    std::int32_t groundClass94 = 0;  // [tileDef+0x94] used when level == 0
    std::uint32_t cameraRotation = 0u; // [0x5fed78] (0..3)
};

struct Pe32TornadoSpinupTickResult {
    bool cappedByCeilingOrPool = false;
    std::vector<Pe32TornadoSpinupQuadSpawn> spawns;
};

Pe32TornadoSpinupTickResult pe32SpinupTornadoTick(
    Pe32TornadoSpinupState& state,
    Pe32TileCoord3 mapDims,
    const std::function<std::optional<std::int32_t>()>& allocateChildSlot);

// 14.4 Exact 0x004908a0 G08 (1-2KB #21): player spell-journal discovery + 20-entry cap.
inline constexpr std::size_t kPe32SpellJournalPopupCap = 20u; // 0x14

struct Pe32SpellJournalState {
    std::array<std::uint8_t, 124> discoveredSpells{};
    std::vector<std::uint32_t> popupQueue; // capped at 20
};

bool pe32RecordAuraSpellJournalDiscovery(Pe32SpellJournalState& journal,
                                         std::uint32_t spellId,
                                         bool isLocalPlayerTarget) noexcept;

// 14.5 Exact 0x00520100 G07 (1-2KB #64): resolve 2-slot brain/task credit pair
// walking creature +0x678 parent chain.
struct Pe32TaskCreditNode {
    std::int32_t taskSlot = -1;
    std::int32_t parentCreatureId = -1; // +0x678
};

std::array<std::int32_t, 2> pe32ResolveExplosionTaskCreditPair(
    std::int32_t creatureId,
    const std::function<Pe32TaskCreditNode(std::int32_t)>& lookupNode);

// Exact 0x00490ed0 Effect::TickGuardianTotem G03 (0x00490f8a, 512B-1KB #20):
// Incremental creature scan batch [startSlot, endSlot) with step = floor(Data1 * 125 / 100),
// clamped at 125 (0x7d) with nextCursor wrapping to 0 when end >= 125.
inline constexpr std::uint32_t kPe32GuardianScanPoolCap = 125u; // 0x7d

struct Pe32GuardianScanBatch {
    std::uint32_t startSlot = 0u;
    std::uint32_t endSlot = 0u;
    std::uint32_t nextCursor = 0u;
    bool wrapped = false;
};

Pe32GuardianScanBatch pe32ComputeGuardianScanBatch(
    std::uint32_t cursor,
    std::int32_t spellData1,
    std::uint32_t poolCap = kPe32GuardianScanPoolCap) noexcept;

// Exact 0x004677f0 Artifact::UseSyrinxPipes G08 (0x00467a2f, 512B-1KB #23):
// Returns 0 when charmed creature is not visible to local player [0x644520];
// otherwise returns (width * (height + 1) + 1) * 6 charm particles (type 0x19).
inline constexpr std::uint32_t kPe32SyrinxCharmParticleType = 0x19u; // 25

std::uint32_t pe32SyrinxCharmParticleCount(bool visibleToLocalPlayer,
                                           std::uint32_t creatureWidth,
                                           std::uint32_t creatureHeight) noexcept;

} // namespace mnm::game
