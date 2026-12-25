#include "pe32_spell_cast_rules.hpp"
#include "pe32_spell_handlers_internal.hpp"

namespace mnm::game {
using namespace spell_handler_detail;

bool pe32IsWizardSpecies(std::int32_t speciesId) {
    return speciesId == 0 || speciesId == 24 || speciesId == 25 || speciesId == 26;
}

std::uint32_t pe32ManaRefundFp8(std::int32_t manaCost) {
    if (manaCost <= 0)
        return 0u;
    const std::uint32_t clamped = static_cast<std::uint32_t>(std::min<std::int32_t>(manaCost, 0x00ffffff));
    return clamped << 8u;
}

std::uint32_t pe32CheckResistChancePct(std::int32_t strength, std::int32_t resist) {
    if (strength <= 0)
        return 0u;
    if (resist <= 0)
        return 100u;
    const std::uint64_t s = static_cast<std::uint64_t>(strength);
    const std::uint64_t r = static_cast<std::uint64_t>(resist);
    return static_cast<std::uint32_t>((100ull * s) / (s + r));
}

bool pe32CheckSpellResist(std::uint32_t rawPrng,
                          std::int32_t strength,
                          std::int32_t resist,
                          bool doMRCheck,
                          bool doITCheck,
                          bool doBRCheck) {
    if (!doMRCheck && !doITCheck && !doBRCheck)
        return true;
    const std::uint32_t chancePct = pe32CheckResistChancePct(strength, resist);
    const std::uint32_t roll = prngMod(rawPrng, 100u);
    return roll < chancePct;
}

std::uint32_t pe32EarthbindDurationFrames(std::int32_t spellDuration,
                                          std::int32_t targetMagicResist) {
    if (spellDuration <= 0)
        return 0u;
    const std::uint32_t num = static_cast<std::uint32_t>(spellDuration);
    const std::uint32_t denom =
        targetMagicResist > 0 ? static_cast<std::uint32_t>(targetMagicResist) : 1u;
    return num / denom;
}

Pe32LevitateOutcome pe32EvaluateLevitateCast(const Pe32LevitateTargetState& target,
                                             std::int32_t manaCost,
                                             bool isWizardCaster) {
    Pe32LevitateOutcome out;
    if (!target.alive || target.alreadyLevitatingOrAirborne || target.immobileOrLocked) {
        out.applied = false;
        out.spawnVisual = false;
        out.soundId = kPe32SoundSpellFail;
        out.manaRefundFp8 = isWizardCaster ? pe32ManaRefundFp8(manaCost) : 0u;
        return out;
    }
    out.applied = true;
    out.spawnVisual = !target.hasVisualAttachment;
    out.soundId = kPe32SoundLevitate;
    out.manaRefundFp8 = 0u;
    return out;
}

Pe32SubversionOutcome pe32EvaluateSubversionCast(std::uint32_t rawPrng,
                                                 std::int32_t spellStrength,
                                                 std::int32_t targetSpecies,
                                                 std::int32_t targetMagicResist,
                                                 bool doMRCheck) {
    Pe32SubversionOutcome out;
    // Exact Chaos.exe 0x0048bfbd..0x0048c01e: compute hyperbolic chancePct and
    // evaluate the MR roll BEFORE checking wizard species {0, 24, 25, 26}.
    out.chancePct = doMRCheck ? pe32CheckResistChancePct(spellStrength, targetMagicResist) : 100u;
    const bool mrPassed = pe32CheckSpellResist(rawPrng, spellStrength, targetMagicResist,
                                               doMRCheck, false, false);
    if (!mrPassed) {
        out.succeeded = false;
        out.rejectedWizardSpecies = false;
        out.hostilityBoost = 0;
        return out;
    }
    if (pe32IsWizardSpecies(targetSpecies)) {
        out.succeeded = false;
        out.rejectedWizardSpecies = true;
        out.hostilityBoost = 0;
        return out;
    }
    out.succeeded = true;
    out.hostilityBoost = 100;
    return out;
}

Pe32LureOutcome pe32EvaluateLureCast(bool targetValidAndAlive,
                                     std::int32_t spellDuration,
                                     std::int32_t manaCost,
                                     bool isWizardCaster) {
    Pe32LureOutcome out;
    if (!targetValidAndAlive) {
        out.applied = false;
        out.soundId = kPe32SoundSpellFail;
        out.manaRefundFp8 = isWizardCaster ? pe32ManaRefundFp8(manaCost) : 0u;
        return out;
    }
    out.applied = true;
    out.lureTimerFrames = spellDuration > 0 ? static_cast<std::uint32_t>(spellDuration) : 0u;
    out.hostilityBoost = 100;
    out.soundId = kPe32SoundLure;
    out.manaRefundFp8 = 0u;
    return out;
}

Pe32BraveryResistOutcome pe32EvaluateTerrorResist(std::uint32_t rawPrng,
                                                  std::int32_t spellStrength,
                                                  std::int32_t targetBravery,
                                                  bool doBRCheck) {
    Pe32BraveryResistOutcome out;
    out.chancePct = doBRCheck ? pe32CheckResistChancePct(spellStrength, targetBravery) : 100u;
    out.feared = pe32CheckSpellResist(rawPrng, spellStrength, targetBravery,
                                      false, false, doBRCheck);
    return out;
}

std::uint32_t pe32RollRaiseDeadSpecies(std::uint32_t rawPrng) {
    switch (prngMod(rawPrng, 3u)) {
    case 0u:
        return kPe32SpeciesSkeleton;
    case 1u:
        return kPe32SpeciesZombie;
    default:
        return kPe32SpeciesWraith;
    }
}

Pe32SpecialSummonOutcome pe32EvaluateRaiseDeadCast(std::uint32_t rawPrng,
                                                   bool spawnSucceeded,
                                                   std::int32_t manaCost,
                                                   bool isWizardCaster) {
    Pe32SpecialSummonOutcome out;
    out.speciesId = pe32RollRaiseDeadSpecies(rawPrng);
    out.isIllusion = false;
    if (!spawnSucceeded) {
        out.spawned = false;
        out.soundId = kPe32SoundSpellFail;
        out.manaRefundFp8 = isWizardCaster ? pe32ManaRefundFp8(manaCost) : 0u;
        return out;
    }
    out.spawned = true;
    return out;
}

Pe32SpecialSummonOutcome pe32EvaluateIllusionCast(bool targetValidAndAlive,
                                                  std::uint32_t targetSpecies,
                                                  bool placementSucceeded,
                                                  std::int32_t manaCost,
                                                  bool isWizardCaster) {
    Pe32SpecialSummonOutcome out;
    out.isIllusion = true;
    out.speciesId = targetSpecies;
    if (!targetValidAndAlive || !placementSucceeded) {
        out.spawned = false;
        out.soundId = kPe32SoundSpellFail;
        out.manaRefundFp8 = isWizardCaster ? pe32ManaRefundFp8(manaCost) : 0u;
        return out;
    }
    out.spawned = true;
    return out;
}

Pe32BuryTargetOutcome pe32EvaluateBuryTarget(std::uint32_t rawPrng,
                                             std::int32_t runtimeStrength,
                                             std::int32_t targetSpecies,
                                             std::int32_t targetMagicResist,
                                             bool doMRCheck) {
    Pe32BuryTargetOutcome out;
    if (pe32IsWizardSpecies(targetSpecies)) {
        out.buried = false;
        out.rejectedWizardSpecies = true;
        return out;
    }
    out.chancePct = doMRCheck ? pe32CheckResistChancePct(runtimeStrength, targetMagicResist) : 100u;
    out.buried = pe32CheckSpellResist(rawPrng, runtimeStrength, targetMagicResist,
                                      doMRCheck, false, false);
    out.soundId = out.buried ? kPe32SoundBury : 0u;
    return out;
}

Pe32JudgementOutcome pe32EvaluateJudgementTarget(std::uint32_t rawPrng,
                                                 std::int32_t spellDamageAsStrength,
                                                 std::int32_t targetSpecies,
                                                 std::int32_t targetMagicResist,
                                                 bool doMRCheck) {
    Pe32JudgementOutcome out;
    // Exact Chaos.exe 0x0048d53b..0x0048d59d: compute hyperbolic chancePct (Damage=75)
    // and evaluate the MR roll BEFORE checking wizard species {0, 24, 25, 26}.
    out.chancePct =
        doMRCheck ? pe32CheckResistChancePct(spellDamageAsStrength, targetMagicResist) : 100u;
    const bool mrPassed = pe32CheckSpellResist(rawPrng, spellDamageAsStrength, targetMagicResist,
                                               doMRCheck, false, false);
    if (!mrPassed) {
        out.banished = false;
        out.rejectedWizardSpecies = false;
        return out;
    }
    if (pe32IsWizardSpecies(targetSpecies)) {
        out.banished = false;
        out.rejectedWizardSpecies = true;
        return out;
    }
    out.banished = true;
    return out;
}

std::int32_t pe32ResolveFireTileDamage(std::int32_t speciesFireDamage,
                                       bool targetFireImmune,
                                       std::int32_t spellFallbackDamage) {
    if (targetFireImmune)
        return 0;
    if (speciesFireDamage > 0)
        return speciesFireDamage;
    return std::max<std::int32_t>(0, spellFallbackDamage);
}

bool pe32ShouldSpawnMeteor(std::uint32_t rawPrng, std::int32_t spellStrength) {
    if (spellStrength <= 0)
        return false;
    return prngMod(rawPrng, 100u) < static_cast<std::uint32_t>(spellStrength);
}

Pe32TornadoPhase pe32TornadoPhaseForElapsed(std::uint32_t elapsedTicks) {
    return elapsedTicks < kPe32TornadoPhaseThreshold ? Pe32TornadoPhase::initialSpinup
                                                     : Pe32TornadoPhase::fullVortex;
}

std::uint32_t pe32RollTornadoDirection(std::uint32_t rawPrng) {
    return prngMod(rawPrng, 2u);
}

Pe32TotemHandlerKind pe32ClassifyTotemHandler(std::uint32_t spellId) {
    switch (spellId) {
    case 70u:
        return Pe32TotemHandlerKind::guardian;
    case 69u:
        return Pe32TotemHandlerKind::totemOfLife;
    case 65u:
    case 91u:
    case 92u:
        return Pe32TotemHandlerKind::sharedAura;
    default:
        return Pe32TotemHandlerKind::none;
    }
}

Pe32WorldSubcellPoint pe32SnapTotemTileCenter(std::int32_t tileX,
                                              std::int32_t tileY,
                                              std::int32_t tileZ) {
    return {
        clampI32(static_cast<std::int64_t>(tileX) * 32 + 16),
        clampI32(static_cast<std::int64_t>(tileY) * 32 + 16),
        clampI32(static_cast<std::int64_t>(tileZ) * 16),
    };
}

Pe32WizardEquipMode pe32WizardEquipModeForSpell(std::uint32_t spellId) {
    switch (spellId) {
    case 83u:
        return Pe32WizardEquipMode::excalibur;
    case 78u:
        return Pe32WizardEquipMode::scythianBow;
    case 84u:
        return Pe32WizardEquipMode::ornithopter;
    default:
        return Pe32WizardEquipMode::none;
    }
}

Pe32WizardEquipOutcome pe32EvaluateWizardEquip(Pe32WizardEquipMode requestedMode,
                                               bool targetEligibleAndAlive,
                                               bool targetIsFlyingSpecies,
                                               Pe32WizardEquipMode currentMode,
                                               std::int32_t manaCost,
                                               bool isWizardCaster) {
    Pe32WizardEquipOutcome out;
    out.resultingMode = currentMode;

    const bool rejected =
        requestedMode == Pe32WizardEquipMode::none || !targetEligibleAndAlive ||
        (requestedMode == Pe32WizardEquipMode::ornithopter && targetIsFlyingSpecies) ||
        (currentMode == requestedMode);
    if (rejected) {
        out.equipped = false;
        out.soundId = kPe32SoundSpellFail;
        out.manaRefundFp8 = isWizardCaster ? pe32ManaRefundFp8(manaCost) : 0u;
        return out;
    }

    out.equipped = true;
    out.resultingMode = requestedMode;
    out.manaRefundFp8 = 0u;
    switch (requestedMode) {
    case Pe32WizardEquipMode::excalibur:
        out.soundId = kPe32SoundExcalibur;
        break;
    case Pe32WizardEquipMode::scythianBow:
        out.soundId = kPe32SoundScythianBow;
        out.transitionState = kPe32StateScythianBow;
        break;
    case Pe32WizardEquipMode::ornithopter:
    case Pe32WizardEquipMode::none:
        break;
    }
    return out;
}

Pe32LucifersFarewellOutcome pe32EvaluateLucifersFarewellArm(bool targetValidAndAlive,
                                                            bool alreadyArmed,
                                                            std::int32_t targetHp,
                                                            std::uint32_t currentTick,
                                                            std::int32_t spellDuration,
                                                            std::int32_t manaCost,
                                                            bool isWizardCaster,
                                                            bool alreadyPlayedArmSound) {
    Pe32LucifersFarewellOutcome out;
    if (!targetValidAndAlive || alreadyArmed || targetHp <= 0) {
        out.armed = false;
        out.soundId = kPe32SoundSpellFail;
        out.manaRefundFp8 = isWizardCaster ? pe32ManaRefundFp8(manaCost) : 0u;
        return out;
    }
    out.armed = true;
    out.armedPayloadHp = targetHp;
    const std::uint32_t dur = spellDuration > 0 ? static_cast<std::uint32_t>(spellDuration) : 0u;
    out.detonateTick = currentTick + dur;
    out.soundId = alreadyPlayedArmSound ? 0u : kPe32SoundLucifersFarewell;
    out.manaRefundFp8 = 0u;
    return out;
}

Pe32Spell102Outcome pe32ResolveSpell102(bool hasValidTarget, std::int32_t spellDamage) {
    Pe32Spell102Outcome out;
    if (hasValidTarget) {
        out.branch = Pe32Spell102Branch::targetedCreature;
        out.areaDamage = 0;
    } else {
        out.branch = Pe32Spell102Branch::areaDamageTail;
        out.areaDamage = std::max<std::int32_t>(0, spellDamage);
    }
    return out;
}


} // namespace mnm::game
