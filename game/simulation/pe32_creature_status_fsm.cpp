#include "simulation/pe32_creature_status_fsm.hpp"

#include <algorithm>
#include <cctype>
#include <limits>

namespace mnm::game::simulation {

namespace {

constexpr std::array<std::uint32_t, 17> kPe32BehaviorHandlerTable = {
    0x0050ACA0u, // 0: DefaultReset (0x0050ab10)
    0x0050ACB0u, // 1: IdleAlertScan
    0x00510010u, // 2: MoveOrCast
    0x0050AFA0u, // 3: MeleeChase
    0x0050CCD0u, // 4: RangedAttack
    0x0050D580u, // 5: DeathCorpse
    0x0050D840u, // 6: AnimAction0D
    0x0050D860u, // 7: AnimAction06
    0x0050D850u, // 8: StunHitReact0E
    0x0050D870u, // 9: GuardEngage
    0x0050D8F0u, // 10: WanderPatrol
    0x0051C510u, // 11: SubStateDispatch
    0x00000000u, // 12: NullInert (explicit NULL)
    0x0051C230u, // 13: MoveToWaypoint
    0x00521750u, // 14: InterruptTransition
    0x00521770u, // 15: AnimAction17
    0x00521780u, // 16: AnimAction18PostDeath
};

} // namespace

std::int32_t ParsePe32ConfigAtoi(std::string_view raw) noexcept {
    const std::size_t semi = raw.find(';');
    if (semi != std::string_view::npos) {
        raw = raw.substr(0, semi);
    }
    std::size_t i = 0;
    while (i < raw.size() && std::isspace(static_cast<unsigned char>(raw[i])) != 0) {
        ++i;
    }
    if (i >= raw.size()) {
        return 0;
    }
    std::int64_t sign = 1;
    if (raw[i] == '-') {
        sign = -1;
        ++i;
    } else if (raw[i] == '+') {
        ++i;
    }
    std::int64_t value = 0;
    bool anyDigit = false;
    while (i < raw.size() && std::isdigit(static_cast<unsigned char>(raw[i])) != 0) {
        anyDigit = true;
        value = value * 10 + static_cast<std::int64_t>(raw[i] - '0');
        if (value > 0x7FFFFFFFLL) {
            value = 0x7FFFFFFFLL;
        }
        ++i;
    }
    if (!anyDigit) {
        return 0;
    }
    return static_cast<std::int32_t>(sign * value);
}

std::int32_t ClampPe32PoisonDelay(std::optional<std::string_view> raw) noexcept {
    if (!raw.has_value()) {
        return kPe32PoisonDelayDefault;
    }
    const std::int32_t parsed = ParsePe32ConfigAtoi(*raw);
    if (parsed <= 0) {
        return 0;
    }
    if (parsed >= kPe32PoisonDelayMax) {
        return kPe32PoisonDelayMax;
    }
    return parsed;
}

std::int32_t ClampPe32MrRecoveryDelay(std::optional<std::string_view> raw,
                                      bool strictPe32MrDelayClamp) noexcept {
    if (!raw.has_value()) {
        return kPe32MrRecoveryDelayMissingDefault;
    }
    const std::int32_t parsed = ParsePe32ConfigAtoi(*raw);
    if (parsed <= 0) {
        return 0;
    }
    const std::int32_t ceiling =
        strictPe32MrDelayClamp ? kPe32MrRecoveryDelayMax : kPe32MrRecoveryDelayNativeMax;
    if (parsed >= ceiling) {
        return ceiling;
    }
    return parsed;
}

Pe32PestilenceOutcome StepPe32PestilenceTick(
    Pe32CreatureStatusState& state,
    const Pe32CreatureSpeciesTraits& traits,
    const Pe32StatusTickConfig& cfg,
    std::uint32_t gameTick,
    std::int32_t cureRoll,
    const std::vector<Pe32PestilenceNeighbor>& neighbors,
    bool strictPe32PestilenceQuirks) {
    Pe32PestilenceOutcome out{};
    out.neighborSlotCount = (traits.tileSizeXY == 2) ? 12u : 8u;

    const std::uint64_t strength =
        static_cast<std::uint64_t>(std::max<std::int32_t>(0, cfg.spell65Strength));
    auto computeChance = [&](std::int32_t resistStat) -> std::int32_t {
        const std::uint64_t denom =
            strength + static_cast<std::uint64_t>(std::max<std::int32_t>(0, resistStat));
        return (denom > 0u) ? static_cast<std::int32_t>((strength * 100u) / denom) : 0;
    };

    if (state.alive) {
        out.stayInfectedChance = computeChance(traits.immuneSystem);

        if (cureRoll > out.stayInfectedChance) {
            out.cured = true;
            state.pestilenceActive = false;
        }

        // Authentic PE32 bug (0x00507d69): damage still executes even on the cure tick.
        // Native default fixes this so curing prevents damage on the cure tick.
        if (!state.invulnerableDamageFlag && (strictPe32PestilenceQuirks || !out.cured)) {
            out.damageDealt = cfg.spell65Damage;
        }
    }

    // Authentic PE32 bug (0x00507e85..0x00507ea4): contagion divides by
    // self.species.Intelligence (+0x14), not neighbor.species.ImmuneSystem (+0x2c).
    // Native default uses each neighbor's immuneSystem (falling back to carrier immuneSystem).
    out.spreadChance = computeChance(strictPe32PestilenceQuirks ? traits.intelligence : traits.immuneSystem);

    const std::size_t scanCount =
        std::min<std::size_t>(neighbors.size(), static_cast<std::size_t>(out.neighborSlotCount));
    for (std::size_t i = 0; i < scanCount; ++i) {
        const std::int32_t neighborSpreadChance =
            strictPe32PestilenceQuirks
                ? out.spreadChance
                : computeChance(neighbors[i].immuneSystem >= 0 ? neighbors[i].immuneSystem
                                                               : traits.immuneSystem);
        if (!strictPe32PestilenceQuirks && !neighbors[i].alreadyInfected) {
            out.spreadChance = neighborSpreadChance;
        }
        if (!neighbors[i].alreadyInfected && neighbors[i].prngRoll < neighborSpreadChance) {
            out.newlyInfectedIndices.push_back(i);
            // Exact Chaos.exe 0x00507ea4 -> 0x00507ed7 -> ret: infect at most ONE
            // neighbor per 50-tick Pestilence cycle, then immediately reschedule & return.
            break;
        }
    }

    state.pestilenceNextTick = gameTick + kPe32PestilenceTickInterval;
    out.nextTick = state.pestilenceNextTick;
    return out;
}

Pe32StatusTickEvents StepPe32CreatureStatusTick(
    Pe32CreatureStatusState& state,
    const Pe32CreatureSpeciesTraits& traits,
    const Pe32StatusTickConfig& cfg,
    std::uint32_t gameTick,
    std::int32_t pestilenceCureRoll,
    const std::vector<Pe32PestilenceNeighbor>& pestilenceNeighbors,
    bool burnLethal,
    bool strictPe32PestilenceQuirks) {
    Pe32StatusTickEvents ev{};

    // 1. Invisibility (+0x8c, 0x00509ee5..0x00509f48)
    if (state.invisTicks == kPe32InvisWarningTick) {
        ev.removedPrintFx.push_back(kPe32PrintFxInvisibility);
        ev.addedPrintFx.push_back(kPe32PrintFxInvisWarnOrBloodLust);
        --state.invisTicks;
    } else if (state.invisTicks > 1) {
        if (traits.speciesId != kPe32WraithSpeciesId) {
            --state.invisTicks;
        }
    } else if (state.invisTicks == 1) {
        state.invisTicks = 0;
        ev.removedPrintFx.push_back(kPe32PrintFxInvisWarnOrBloodLust);
        state.dirtyFlag = true;
    }

    // 2. Iron Skin (+0x90, 0x00509f48..0x00509f76)
    if (state.ironSkinTicks > 1) {
        --state.ironSkinTicks;
    } else if (state.ironSkinTicks == 1) {
        state.ironSkinTicks = 0;
        ev.removedPrintFx.push_back(kPe32PrintFxIronSkin);
        state.dirtyFlag = true;
    }

    // 3. Blood Lust (+0x94, 0x00509f76..0x00509fa4)
    if (state.bloodLustTicks > 1) {
        --state.bloodLustTicks;
    } else if (state.bloodLustTicks == 1) {
        state.bloodLustTicks = 0;
        ev.removedPrintFx.push_back(kPe32PrintFxInvisWarnOrBloodLust);
        state.dirtyFlag = true;
    }

    // 4. Place of Power mana pulse (+0xfc / +0x100, 0x00509fa4..0x0050a0da)
    // Exact 0x00509fd7..0x00509ffa: requires BOTH owner (+0x174) != -1 AND
    // ownerTable[owner].wizardSlot (+0x0c) != -1 before granting mana, summing
    // 42 inventory Mana Sprite (type 0x13) charges, and crediting root task accounts.
    if (state.popManaActive && gameTick > state.popNextTick) {
        auto clampI32 = [](std::int64_t v) noexcept -> std::int32_t {
            return static_cast<std::int32_t>(std::clamp<std::int64_t>(
                v, std::numeric_limits<std::int32_t>::min(),
                std::numeric_limits<std::int32_t>::max()));
        };
        state.popNextTick = gameTick + static_cast<std::uint32_t>(std::max<std::int32_t>(0, cfg.manaGenDelay));
        if (state.ownerWizardId != -1 && state.ownerHasBoundWizard) {
            const std::int64_t grantedFp8 = static_cast<std::int64_t>(cfg.manaPerPulse) * 256;
            ev.manaGrantedFp8 = clampI32(grantedFp8);
            state.ownerWizardManaFp8 =
                clampI32(static_cast<std::int64_t>(state.ownerWizardManaFp8) + ev.manaGrantedFp8);
            const std::int64_t spriteFp8 =
                static_cast<std::int64_t>(std::max<std::int32_t>(0, state.ownerManaSpriteChargeTotal)) * 256;
            const std::int64_t totalFp8 =
                static_cast<std::int64_t>(state.ownerWizardManaFp8) + spriteFp8;
            ev.popAccountManaTotal = clampI32(totalFp8 / 256); // 0x0050a084: cltd; and 0xff; add; sar 8
            ev.popTaskAccountCredited = true;
        }
    }

    // 5. Pestilence DOT (+0x114 / +0x118, 0x0050a0e1..0x0050a152)
    if (state.pestilenceActive && gameTick > state.pestilenceNextTick) {
        const Pe32PestilenceOutcome pest = StepPe32PestilenceTick(
            state, traits, cfg, gameTick, pestilenceCureRoll, pestilenceNeighbors,
            strictPe32PestilenceQuirks);
        if (pest.damageDealt > 0) {
            ev.damageEvents.push_back(Pe32DamageEvent{pest.damageDealt, state.pestilenceSourceHandle, 1u});
        }
        ev.triggeredSounds.push_back(kPe32PestilenceSoundId);
    }

    // 6. Illusion lifespan (+0xcff / +0x750, 0x0050a198..0x0050a21e)
    if (state.illusionLifespan > 0) {
        state.illusionLifespan = std::max<std::int32_t>(0, state.illusionLifespan - kPe32IllusionDecayStep);
        if (state.illusionLifespan <= kPe32IllusionWarningThreshold && !state.illusionFadeWarned) {
            state.illusionFadeWarned = true;
            ev.illusionWarningTriggered = true;
        }
        if (state.illusionLifespan == 0) {
            ev.illusionDispelledEarly = true;
            state.active = false;
            return ev;
        }
    }

    // 7. On-Fire / Burning DOT (+0x744 / +0x748 / +0xddf, 0x0050a1d5..0x0050a27f)
    if (state.burnTicks != 0) {
        if (state.burnTicks > std::numeric_limits<std::int32_t>::min())
            --state.burnTicks;
        if (state.heatCounter > std::numeric_limits<std::int32_t>::min())
            --state.heatCounter;
        if (state.burnSubTimer != 0) {
            if (state.burnSubTimer > std::numeric_limits<std::int32_t>::min())
                --state.burnSubTimer;
        } else {
            ev.damageEvents.push_back(Pe32DamageEvent{traits.burnDamage, state.burnSourceHandle, 2u});
            if (burnLethal) {
                state.active = false;
                state.alive = false;
                ev.burnKilledEarly = true;
                return ev;
            }
            state.burnSubTimer = cfg.spell58FireData1;
            if (state.formMode == 2) {
                state.stunFlag = true;
            }
        }
    } else if (state.heatCounter < 0) {
        ++state.heatCounter;
    }

    // 8. Earthbind (+0x110, 0x0050a27f..0x0050a2bb)
    if (state.earthbindTicks > 0) {
        --state.earthbindTicks;
        if (state.earthbindTicks == 0 &&
            (traits.canFly || state.specialKind == kPe32OrnithopterSpecialKind)) {
            state.canFlyNow = true;
            state.flightSuppressFlag = 0;
            state.dirtyFlag = true;
            ev.earthbindRestoredFlight = true;
        }
    }

    // 9. Haste (+0x778) & Sloth (+0x77c) (0x0050a2bb..0x0050a2fd)
    if (state.hasteTicks > 0) {
        --state.hasteTicks;
        if (state.hasteTicks == 0) {
            state.dirtyFlag = true;
        }
    }
    if (state.slothTicks > 0) {
        --state.slothTicks;
        if (state.slothTicks == 0) {
            ev.removedPrintFx.push_back(kPe32PrintFxSloth);
            state.dirtyFlag = true;
        }
    }

    // 10. Fear / Terror (+0x780, 0x0050a2fd..0x0050a351)
    if (state.fearTicks > 0) {
        --state.fearTicks;
        if (state.fearTicks > 0) {
            ev.fearActiveTick = true;
        } else {
            ev.fearExpiredGlobalScan = true;
        }
    }

    // 11. Levitate (+0x798, 0x0050a351..0x0050a3af)
    if (state.levitateTicks > 0) {
        --state.levitateTicks;
        if (state.levitateTicks == 0) {
            ev.levitateDropped = true;
        } else if (!state.levitateBlockedFlag &&
                   !traits.canFly &&
                   state.specialKind != kPe32OrnithopterSpecialKind &&
                   state.currentState == Pe32BehaviorState::IdleAlertScan) {
            ev.levitateIdleStrength = cfg.spell80Strength;
        }
    }

    // 12. Artifact & Petrify timers (+0x821, +0x8c5, +0x8c9, +0x8cd, 0x0050a3d6..0x0050a468)
    if (state.hexPendantTicks > 0) {
        --state.hexPendantTicks;
        if (state.hexPendantTicks == 0) {
            ev.removedPrintFx.push_back(kPe32PrintFxHexPendant);
        }
    }
    if (state.amuletProtectionTicks > 0) {
        --state.amuletProtectionTicks;
        if (state.amuletProtectionTicks == 0) {
            ev.removedPrintFx.push_back(kPe32PrintFxAmuletProtection);
        }
    }
    if (state.salamanderSkinTicks > 0) {
        --state.salamanderSkinTicks;
        if (state.salamanderSkinTicks == 0) {
            ev.removedPrintFx.push_back(kPe32PrintFxSalamanderSkin);
        }
    }
    if (state.petrifyTicks > 0) {
        --state.petrifyTicks;
        if (state.petrifyTicks == 0) {
            state.petrifyTicks = kPe32PetrifyPermanentSentinel;
            ev.addedPrintFx.push_back(kPe32PrintFxPetrify);
            ev.petrifyBecamePermanent = true;
        }
    }

    // 13. Lucifer's Farewell DOT (+0x78c / +0x790, 0x0050a468..0x0050a52d)
    if (state.lucifersFarewellActive && gameTick > state.lucifersFarewellNextTick) {
        ev.damageEvents.push_back(Pe32DamageEvent{1, -1, 3u});
        state.lucifersFarewellNextTick =
            gameTick + static_cast<std::uint32_t>(std::max<std::int32_t>(0, cfg.spell79Duration));
        ev.triggeredSounds.push_back(kPe32LucifersFarewellSoundId);
    }

    // 14. Gauntlet / Glasses / Melee cooldown (+0x81d, +0x819, +0x660, 0x0050a52d..0x0050a56f)
    if (state.gauntletMightTicks > 0) {
        --state.gauntletMightTicks;
    }
    if (state.glassesVisionTicks > 0) {
        --state.glassesVisionTicks;
    }
    if (state.meleeCooldownTicks > 0) {
        --state.meleeCooldownTicks;
    }

    // 15. Ornithopter flight fuel (+0x7cd == 3, +0x108, +0x809, 0x0050a56f..0x0050a780)
    if (state.specialKind == kPe32OrnithopterSpecialKind && state.airborne) {
        ev.triggeredSounds.push_back(kPe32OrnithopterLoopSoundId);
        if (state.ornithopterFuel > std::numeric_limits<std::int32_t>::min())
            --state.ornithopterFuel;
        if (state.ornithopterFuel <= 0) {
            state.airborne = false;
            ev.ornithopterForcedLanding = true;
            ev.triggeredSounds.push_back(kPe32OrnithopterStopSoundId);
        }
    }

    // 16. Poison Points / Venom Pool DOT (+0x8d5 / +0x8d9, 0x0050a780..0x0050a7d3)
    if (state.poisonPoints > 0 && gameTick > state.poisonNextTick) {
        --state.poisonPoints;
        ev.damageEvents.push_back(Pe32DamageEvent{1, state.poisonSourceHandle, 4u});
        state.poisonNextTick =
            gameTick + static_cast<std::uint32_t>(std::max<std::int32_t>(0, cfg.poisonDelay));
    }

    // 17. Magic Resist Recovery (+0x84 / +0x8e1, 0x0050a7d3..0x0050a80e)
    if (state.currentMagicResist < traits.magicResist && gameTick > state.mrNextTick) {
        ++state.currentMagicResist;
        state.mrNextTick =
            gameTick + static_cast<std::uint32_t>(std::max<std::int32_t>(0, cfg.mrRecoveryDelay));
    }

    // 18. Per-owner visibility age array (+0xe0b[0..7], 0x0050a898..0x0050a8cf)
    for (std::uint32_t& age : state.ownerVisibilityAge) {
        ++age;
    }
    ev.behaviorHandlerDispatched = true;
    return ev;
}

bool CanFirePe32Ranged(
    const Pe32CreatureStatusState& state,
    const Pe32CreatureSpeciesTraits& traits,
    std::uint32_t gameTick) noexcept {
    if (traits.speciesId == kPe32DragonSpeciesId && state.airborne) {
        return false;
    }
    if (traits.fireRange <= 0) {
        return false;
    }
    if (gameTick < state.nextRangedTick) {
        return false;
    }
    if (state.rangedBlockFlag || state.actionLocked) {
        return false;
    }
    return true;
}

std::uint32_t GetPe32BehaviorHandlerVa(Pe32BehaviorState state) noexcept {
    const std::uint32_t idx = static_cast<std::uint32_t>(state);
    if (idx < kPe32BehaviorHandlerTable.size()) {
        return kPe32BehaviorHandlerTable[idx];
    }
    return 0u;
}

Pe32BehaviorTransitionResult SetPe32BehaviorState(
    Pe32CreatureStatusState& state,
    Pe32BehaviorState requestedState) noexcept {
    Pe32BehaviorTransitionResult res{};

    if (!state.alive) {
        if (requestedState == Pe32BehaviorState::DeathCorpse) {
            if (state.currentState == Pe32BehaviorState::DeathCorpse) {
                return res;
            }
        } else if (requestedState != Pe32BehaviorState::AnimAction18PostDeath) {
            return res;
        }
    }

    if (state.actionLocked) {
        state.pendingState = requestedState;
        res.deferredToPending = true;
        return res;
    }

    if (state.currentState == Pe32BehaviorState::MoveOrCast) {
        res.releasedState2Effects = true;
    }

    state.currentState = requestedState;
    if (requestedState != Pe32BehaviorState::StunHitReact0E &&
        requestedState != Pe32BehaviorState::InterruptTransition) {
        state.pendingState = Pe32BehaviorState::DefaultReset;
    }

    state.activeHandlerVa = GetPe32BehaviorHandlerVa(requestedState);
    res.transitioned = true;
    res.invokedHandlerVa = state.activeHandlerVa;
    return res;
}

void ResetPe32BehaviorToDefault(Pe32CreatureStatusState& state) noexcept {
    state.pendingState = Pe32BehaviorState::DefaultReset;
    state.activeHandlerVa = GetPe32BehaviorHandlerVa(Pe32BehaviorState::DefaultReset);
}

namespace {

// Exact 25-entry action callback table from Creature::GetActionCallback (0x0050da50).
constexpr std::array<std::uint32_t, 25> kPe32ActionCallbackTable = {{
    0x0050F090u, // 1: idle
    0x005104B0u, // 2: motion
    0x0050F360u, // 3: corpse
    0x00000000u, // 4: null
    0x00000000u, // 5: null
    0x0050F090u, // 6: interaction gesture
    0x00000000u, // 7: null
    0x0050E6F0u, // 8: alternate ranged
    0x0050E670u, // 9: primary ranged
    0x0050E7A0u, // 10: primary melee
    0x00000000u, // 11: null
    0x00000000u, // 12: null
    0x0050F3B0u, // 13: object action
    0x0050F590u, // 14: stun / hit-react
    0x0050F7C0u, // 15: ready / cooldown wait
    0x0050F090u, // 16: idle variant
    0x0050F090u, // 17: idle variant
    0x0050EBA0u, // 18: interaction hit
    0x0050F090u, // 19: death/remove cue
    0x005170E0u, // 20: alternate melee
    0x00521790u, // 21: finishing flight
    0x0050F090u, // 22: looping idle variant
    0x005217E0u, // 23: ascending flight
    0x00521DD0u, // 24: descending flight
    0x0050F090u, // 25: idle variant
}};

// Exact 9-entry autonomous substate handler VAs from 0x0051c510 (jump table 0x0051c5d4).
constexpr std::array<std::uint32_t, 9> kPe32AutonomousSubstateHandlers = {{
    0x0051C600u, // 1: attack at home (non-assist)
    0x0051C800u, // 2: local combat retreat
    0x0051CCC0u, // 3: Troll corpse action
    0x0051CE50u, // 4: Redcap corpse action
    0x0051CF90u, // 5: assist attack at home
    0x0051D200u, // 6: local hazard escape
    0x0051C560u, // 7: inline return-home check -> 0x50ab30 / 0x50db60(15) / 0x510e80
    0x0051DEF0u, // 8: interaction destination pursuit
    0x0051DFC0u, // 9: world-object destination pursuit
}};

std::int32_t WrapCoordMod(std::int32_t value, std::int32_t extent) noexcept {
    if (extent <= 0) {
        return value;
    }
    const std::int32_t r = value % extent;
    return r < 0 ? r + extent : r;
}

} // namespace

std::uint32_t GetPe32ActionCallbackVa(std::uint32_t actionKind) noexcept {
    if (actionKind >= 1u && actionKind <= kPe32ActionCallbackTable.size()) {
        return kPe32ActionCallbackTable[actionKind - 1u];
    }
    return 0u;
}

Pe32SetActionOutcome EvaluatePe32SetActionSwitch(const Pe32SetActionInput& in) noexcept {
    Pe32SetActionOutcome out{};
    if (in.motionLocked && in.actionKind != 2u) {
        out.rejectedByMotionLock = true;
        return out;
    }

    if (in.previousAction == 2u) {
        out.setsPreviousMove = true;
    } else if (in.previousAction != 15u) {
        out.clearsPreviousMove = true;
    }

    if (in.actionKind != 2u) {
        out.clearsRouteCounters = true;
    }

    const auto setRegularOverlay = [&]() noexcept {
        if (in.hasOverlayKind1) {
            out.overlayMode = Pe32ActionOverlayMode::Regular;
        }
    };
    const auto setMeleeOverlay = [&]() noexcept {
        if (in.hasOverlayKind1) {
            out.overlayMode = Pe32ActionOverlayMode::Melee;
        }
    };
    const auto setRepairOverlay = [&]() noexcept {
        if (in.hasOverlayKind1) {
            out.overlayMode = Pe32ActionOverlayMode::RepairOverlay;
        }
    };

    switch (in.actionKind) {
    case 1u:
        out.playsMainAnimation = true;
        if (!in.airborne) {
            out.animationOffset = 0x40u + (in.idleRollMod6 % 6u) * 8u;
        } else {
            out.animationOffset = in.speciesCanFly ? 0xF8u : 0x120u;
        }
        setRegularOverlay();
        break;
    case 2u:
        setRegularOverlay();
        break;
    case 3u:
        out.playsMainAnimation = true;
        out.animationOffset = 0x128u + in.corpseStage * 8u;
        break;
    case 4u:
    case 5u:
    case 7u:
    case 11u:
    case 12u:
        break;
    case 6u:
        out.playsMainAnimation = true;
        out.animationOffset = 0x70u;
        setRegularOverlay();
        break;
    case 8u:
    case 9u:
        out.playsMainAnimation = true;
        out.animationOffset = 0x100u;
        out.setsReadiness = true;
        setRegularOverlay();
        break;
    case 10u:
        out.engageMode = Pe32ActionEngageMode::PrimaryTarget;
        setMeleeOverlay();
        break;
    case 13u:
        out.playsMainAnimation = true;
        out.animationOffset = 0x10u;
        setRegularOverlay();
        break;
    case 14u:
        out.playsMainAnimation = true;
        out.animationOffset = 0x90u;
        setRegularOverlay();
        break;
    case 15u:
        out.playsMainAnimation = true;
        out.animationOffset = 0x120u;
        setRegularOverlay();
        break;
    case 16u:
        out.playsMainAnimation = true;
        out.animationOffset = 0x108u;
        setRegularOverlay();
        break;
    case 17u:
        out.playsMainAnimation = true;
        out.animationOffset = 0x100u;
        setRegularOverlay();
        break;
    case 18u:
        out.engageMode = Pe32ActionEngageMode::NullTarget;
        setRegularOverlay();
        break;
    case 19u:
        out.playsMainAnimation = true;
        out.animationOffset = 0xE8u;
        setRegularOverlay();
        break;
    case 20u:
        out.engageMode = Pe32ActionEngageMode::AlternateTarget;
        setMeleeOverlay();
        break;
    case 21u:
        out.playsMainAnimation = true;
        out.animationOffset = 0x38u;
        setRepairOverlay();
        break;
    case 22u:
        out.playsMainAnimation = true;
        out.animationOffset = 0xE8u;
        out.animationLoop = 1u;
        break;
    case 23u:
        out.playsMainAnimation = true;
        out.animationOffset = 0x120u;
        setRepairOverlay();
        break;
    case 24u:
        if (!in.flightAnimHandled) {
            out.playsMainAnimation = true;
            out.animationOffset = 0x120u;
        }
        setRepairOverlay();
        break;
    case 25u:
        out.playsMainAnimation = true;
        out.animationOffset = 0x100u;
        setRepairOverlay();
        break;
    default:
        break;
    }

    out.resolvedCallbackVa = GetPe32ActionCallbackVa(in.actionKind);
    return out;
}

std::uint32_t ResolvePe32MeleeEvent4SoundId(std::int32_t speciesId, bool alternate) noexcept {
    switch (speciesId) {
    case 3:
        return 0x1A3u;
    case 5:
        return 0x117u;
    case 8:
        return alternate ? 0u : 0x01u;
    case 14:
        return 0x7Du;
    case 19:
        return 0xFCu;
    case 21:
        return 0xC6u;
    default:
        return 0u;
    }
}

Pe32IdleEvent3Cue ResolvePe32IdleEvent3Cue(std::uint32_t actionKind) noexcept {
    switch (actionKind) {
    case 1u:
        return {Pe32IdleEvent3CueKind::IdleCue5705e0, 0u};
    case 6u:
        return {Pe32IdleEvent3CueKind::InteractionCue570a90, 0u};
    case 16u:
        return {Pe32IdleEvent3CueKind::SoundEffect, 0x36u};
    case 17u:
        return {Pe32IdleEvent3CueKind::SoundEffect, 0xC0u};
    case 19u:
        return {Pe32IdleEvent3CueKind::RemoveCue570bd0, 0u};
    default:
        return {Pe32IdleEvent3CueKind::None, 0u};
    }
}

std::uint32_t GetPe32AutonomousSubstateHandlerVa(std::uint32_t substate) noexcept {
    if (substate >= 1u && substate <= kPe32AutonomousSubstateHandlers.size()) {
        return kPe32AutonomousSubstateHandlers[substate - 1u];
    }
    return 0u;
}

Pe32DispatchAiOrderDecision EvaluatePe32DispatchAiOrder(const Pe32DispatchAiOrderInput& in) noexcept {
    Pe32DispatchAiOrderDecision out{};
    if (in.orderKind == 2) {
        out.route = Pe32DispatchAiOrderRoute::Move50fd50;
        out.wrappedX = WrapCoordMod(in.x, in.mapWidth);
        out.wrappedY = WrapCoordMod(in.y, in.mapHeight);
        out.outZ = WrapCoordMod(in.z, in.mapDepth);
        return out;
    }
    if (in.orderKind == 3) {
        if (in.targetHealth == 0) {
            return out;
        }
        if (in.pendingState == Pe32BehaviorState::StunHitReact0E) {
            return out;
        }
        if (in.currentOrderKind == 3 &&
            in.currentOrderTargetSlot == static_cast<std::int32_t>(in.targetSlot)) {
            return out;
        }
        if (in.playerCount > 1) {
            out.route = Pe32DispatchAiOrderRoute::AttackTargetMpOp7;
            out.mpOpcode = kPe32DispatchAiOrderMpAttackOpcode;
            out.mpPayloadSize = kPe32DispatchAiOrderMpAttackSize;
            out.mpActorByte = static_cast<std::uint8_t>(in.actorSlot & 0xFFu);
            out.mpTargetByte = static_cast<std::uint8_t>(in.targetSlot & 0xFFu);
        } else {
            out.route = Pe32DispatchAiOrderRoute::AttackTarget50ad10;
        }
        return out;
    }
    if (in.orderKind == 4) {
        out.route = Pe32DispatchAiOrderRoute::CoordAttack50cc10;
        out.wrappedX = WrapCoordMod(in.x, in.mapWidth);
        out.wrappedY = WrapCoordMod(in.y, in.mapHeight);
        out.outZ = in.z; // 0x00520b51..0x00520b5c passes raw z verbatim
        return out;
    }
    return out;
}

} // namespace mnm::game::simulation
