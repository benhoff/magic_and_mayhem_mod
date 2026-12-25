#pragma once

#include "pe32_spell_types.hpp"
#include <cstdint>

namespace mnm::game {

// Exact static PE32 formulas, target guards, resist checks, mana refunds, and
// cast outcome evaluators recovered from No-CD Chaos.exe (40209ca7).

// Wizard species excluded by Subversion (54), Bury (38), and Judgement (81):
// species 0, 24 (0x18), 25 (0x19), 26 (0x1a).
bool pe32IsWizardSpecies(std::int32_t speciesId);

// Exact 24.8 fixed-point mana refund added via AddMana (0x00507f00): ManaCost << 8.
std::uint32_t pe32ManaRefundFp8(std::int32_t manaCost);

// Exact unsigned integer hyperbolic resist percentage (0x0048ec9b..0x0048ecba):
//   floor((100 * S) / (S + R))
std::uint32_t pe32CheckResistChancePct(std::int32_t strength, std::int32_t resist);

// Exact Spell::CheckResist(int strength, int resist) at 0x0048ec30.
bool pe32CheckSpellResist(std::uint32_t rawPrng,
                          std::int32_t strength,
                          std::int32_t resist,
                          bool doMRCheck,
                          bool doITCheck,
                          bool doBRCheck);

// Earthbind (SPELL_44, 0x0048b722..0x0048b8c6):
//   duration_frames = SPELL[44].Duration / target->magicResist (12000 / MR).
std::uint32_t pe32EarthbindDurationFrames(std::int32_t spellDuration,
                                          std::int32_t targetMagicResist);

// Levitate (SPELL_80, 0x0048bcd6..0x0048be83):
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

// Subversion (SPELL_54, 0x0048be83..0x0048c225):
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

// Lure (SPELL_50, 0x0048d033..0x0048d198):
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

// Terror (SPELL_76, 0x0048e5ff..0x0048e8f3) & Totem of Fear (SPELL_91):
struct Pe32BraveryResistOutcome {
    bool feared = false;
    std::uint32_t chancePct = 0;
};

Pe32BraveryResistOutcome pe32EvaluateTerrorResist(std::uint32_t rawPrng,
                                                  std::int32_t spellStrength,
                                                  std::int32_t targetBravery,
                                                  bool doBRCheck = true);

// Raise Dead (SPELL_52, 0x0048c67f..0x0048ca26):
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

// Illusion (SPELL_86, 0x0048cba9..0x0048cd60):
Pe32SpecialSummonOutcome pe32EvaluateIllusionCast(bool targetValidAndAlive,
                                                  std::uint32_t targetSpecies,
                                                  bool placementSucceeded,
                                                  std::int32_t manaCost = 12,
                                                  bool isWizardCaster = true);

// Bury (SPELL_38, 0x0048d198..0x0048d49e):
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

// Judgement (SPELL_81, 0x0048d49e..0x0048d679):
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

// Fire (SPELL_58, 0x0048db4c..0x0048dc89):
std::int32_t pe32ResolveFireTileDamage(std::int32_t speciesFireDamage,
                                       bool targetFireImmune,
                                       std::int32_t spellFallbackDamage = 10);

// Meteor Shower (SPELL_34, 0x0048e014..0x0048e25f):
bool pe32ShouldSpawnMeteor(std::uint32_t rawPrng, std::int32_t spellStrength = 15);

// Tornado (SPELL_75, 0x0048e8f3..0x0048e986):
enum class Pe32TornadoPhase : std::uint8_t {
    initialSpinup = 0, // timer < 36 (0x00492b40)
    fullVortex = 1,    // timer >= 36 (0x00492de0)
};

Pe32TornadoPhase pe32TornadoPhaseForElapsed(std::uint32_t elapsedTicks);
std::uint32_t pe32RollTornadoDirection(std::uint32_t rawPrng);

// Shared Totem & Aura Dispatcher (0x0048d85b..0x0048d92f):
enum class Pe32TotemHandlerKind : std::uint8_t {
    none = 0,
    guardian = 1,       // SPELL_70 -> 0x00490ed0
    totemOfLife = 2,    // SPELL_69 -> 0x004912d0
    sharedAura = 3,     // SPELL_65 (Pestilence), SPELL_91 (Totem of Fear), SPELL_92 (Lorelei) -> 0x004908a0
};

Pe32TotemHandlerKind pe32ClassifyTotemHandler(std::uint32_t spellId);

// Snaps tile coordinates to exact totem placement center: (x*32+16, y*32+16, z*16).
Pe32WorldSubcellPoint pe32SnapTotemTileCenter(std::int32_t tileX,
                                              std::int32_t tileY,
                                              std::int32_t tileZ);

// Wizard Equipment Transformations (Creature::EquipWizardMode at 0x0051ff00):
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

// Lucifer's Farewell (SPELL_79, 0x0048e2f3..0x0048e37d + 0x00520690):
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

// Unused Projectile/Debuff Slot (SPELL_102, 0x0048b3ee..0x0048b449):
enum class Pe32Spell102Branch : std::uint8_t {
    areaDamageTail = 0,   // targetId == -1 -> shared Magic Arrow area-damage tail (Damage = 20)
    targetedCreature = 1, // valid target -> 0x00515f70
};

struct Pe32Spell102Outcome {
    Pe32Spell102Branch branch = Pe32Spell102Branch::areaDamageTail;
    std::int32_t areaDamage = 0;
};

Pe32Spell102Outcome pe32ResolveSpell102(bool hasValidTarget, std::int32_t spellDamage = 20);

} // namespace mnm::game
