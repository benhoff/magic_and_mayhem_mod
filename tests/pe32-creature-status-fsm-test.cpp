#include "simulation/pe32_creature_status_fsm.hpp"

#include <cstdlib>
#include <iostream>
#include <vector>

namespace {

using namespace mnm::game::simulation;

int gFailures = 0;

void Expect(bool cond, const char* msg) {
    if (!cond) {
        std::cerr << "FAIL: " << msg << "\n";
        ++gFailures;
    }
}

void TestChaosCfgDelayClamps() {
    // [POISON_POINTS] PoisonDelay: default 5, clamp [0, 25]
    Expect(ClampPe32PoisonDelay(std::nullopt) == 5, "PoisonDelay missing default == 5");
    Expect(ClampPe32PoisonDelay("4") == 4, "PoisonDelay 4 -> 4");
    Expect(ClampPe32PoisonDelay("-3") == 0, "PoisonDelay -3 -> 0");
    Expect(ClampPe32PoisonDelay("0") == 0, "PoisonDelay 0 -> 0");
    Expect(ClampPe32PoisonDelay("25") == 25, "PoisonDelay 25 -> 25");
    Expect(ClampPe32PoisonDelay("99") == 25, "PoisonDelay 99 -> 25");

    // [MR_RECOVERY] MRDelay: missing default 30; native default honors retail 60 (clamped [0, 1000]);
    // strict PE32 mode reproduces the 0x004e7ccd [0, 25] clamp bug (60; -> 25).
    Expect(ClampPe32MrRecoveryDelay(std::nullopt) == 30, "MRDelay missing default == 30");
    Expect(ClampPe32MrRecoveryDelay("60;") == 60, "Native MRDelay honors installed 60;");
    Expect(ClampPe32MrRecoveryDelay("12") == 12, "MRDelay 12 -> 12");
    Expect(ClampPe32MrRecoveryDelay("-5") == 0, "MRDelay -5 -> 0");
    Expect(ClampPe32MrRecoveryDelay("26") == 26, "Native MRDelay 26 -> 26");
    Expect(ClampPe32MrRecoveryDelay("2500") == 1000, "Native MRDelay clamps at 1000");
    Expect(ClampPe32MrRecoveryDelay("60;", true) == 25, "Strict PE32 MRDelay 60; clamped -> 25");
    Expect(ClampPe32MrRecoveryDelay("26", true) == 25, "Strict PE32 MRDelay 26 -> 25");
}

void TestInvisibilityAndWraithGuard() {
    Pe32StatusTickConfig cfg{};
    Pe32CreatureSpeciesTraits wizard{};
    wizard.speciesId = 0;

    Pe32CreatureStatusState st{};
    st.invisTicks = 20;
    auto ev1 = StepPe32CreatureStatusTick(st, wizard, cfg, 100);
    Expect(st.invisTicks == 19, "Invis 20 -> 19");
    Expect(ev1.removedPrintFx.size() == 1 && ev1.removedPrintFx[0] == kPe32PrintFxInvisibility,
           "Invis 20 removes PRINTFX 3");
    Expect(ev1.addedPrintFx.size() == 1 && ev1.addedPrintFx[0] == kPe32PrintFxInvisWarnOrBloodLust,
           "Invis 20 adds PRINTFX 6");
    Expect(!st.dirtyFlag, "Invis 20 does not set dirtyFlag");

    st.invisTicks = 1;
    auto ev2 = StepPe32CreatureStatusTick(st, wizard, cfg, 101);
    Expect(st.invisTicks == 0, "Invis 1 -> 0");
    Expect(ev2.removedPrintFx.size() == 1 && ev2.removedPrintFx[0] == kPe32PrintFxInvisWarnOrBloodLust,
           "Invis 1 removes PRINTFX 6");
    Expect(st.dirtyFlag, "Invis 1 -> 0 sets dirtyFlag");

    // Wraith (species 13) innate invisibility never decays while > 1
    Pe32CreatureSpeciesTraits wraith{};
    wraith.speciesId = kPe32WraithSpeciesId;
    st.invisTicks = 50;
    (void)StepPe32CreatureStatusTick(st, wraith, cfg, 102);
    Expect(st.invisTicks == 50, "Wraith invisibility does not decay at 50");
    st.invisTicks = 2;
    (void)StepPe32CreatureStatusTick(st, wraith, cfg, 103);
    Expect(st.invisTicks == 2, "Wraith invisibility does not decay at 2");
}

void TestIronSkinBloodLustAndPopManaPulse() {
    Pe32StatusTickConfig cfg{};
    Pe32CreatureSpeciesTraits wizard{};
    Pe32CreatureStatusState st{};
    st.ironSkinTicks = 1;
    st.bloodLustTicks = 1;
    st.popManaActive = true;
    st.popNextTick = 100;
    st.ownerWizardId = 0;

    auto ev = StepPe32CreatureStatusTick(st, wizard, cfg, 101);
    Expect(st.ironSkinTicks == 0 && st.bloodLustTicks == 0, "IronSkin and BloodLust expire");
    Expect(ev.removedPrintFx.size() == 2 &&
               ev.removedPrintFx[0] == kPe32PrintFxIronSkin &&
               ev.removedPrintFx[1] == kPe32PrintFxInvisWarnOrBloodLust,
           "IronSkin removes FX 5 and BloodLust removes FX 6");
    Expect(ev.manaGrantedFp8 == (5 << 8), "PoP pulse grants 5<<8 fp8 mana");
    Expect(st.popNextTick == 106, "PoP reloads nextTick = 101 + 5");

    // Strict > check prevents pulse at gameTick == popNextTick
    auto evNoPulse = StepPe32CreatureStatusTick(st, wizard, cfg, 106);
    Expect(evNoPulse.manaGrantedFp8 == 0, "PoP requires strict gameTick > popNextTick");
    Expect(!evNoPulse.popTaskAccountCredited, "No task credit when PoP does not pulse");

    // Exact 0x00509ff6 guard: owner without bound wizard (wizardSlot == -1) skips mana grant & task credit
    st.ownerWizardId = 1;
    st.ownerHasBoundWizard = false;
    st.ownerWizardManaFp8 = 10 << 8;
    auto evUnbound = StepPe32CreatureStatusTick(st, wizard, cfg, 107);
    Expect(evUnbound.manaGrantedFp8 == 0 && !evUnbound.popTaskAccountCredited,
           "PoP skips mana grant when owner has no bound wizard (0x00509ff6)");
    Expect(st.popNextTick == 112, "PoP still reloads popNextTick even when unbound");

    // Exact 0x00509fd7 guard: ownerWizardId == -1 skips mana grant
    st.ownerWizardId = -1;
    st.ownerHasBoundWizard = true;
    auto evNoOwner = StepPe32CreatureStatusTick(st, wizard, cfg, 113);
    Expect(evNoOwner.manaGrantedFp8 == 0 && !evNoOwner.popTaskAccountCredited,
           "PoP skips mana grant when ownerWizardId == -1");

    // Exact 0x0050a060..0x0050a0d5: bound wizard sums Mana Sprite (0x13) inventory charges and credits task account
    st.ownerWizardId = 0;
    st.ownerHasBoundWizard = true;
    st.ownerWizardManaFp8 = (20 << 8) + 128; // 20.5 mana
    st.ownerManaSpriteChargeTotal = 12;      // +12 mana from inventory sprites
    auto evCredited = StepPe32CreatureStatusTick(st, wizard, cfg, 120);
    Expect(evCredited.manaGrantedFp8 == (5 << 8), "Bound PoP grants 5<<8 fp8 mana");
    Expect(evCredited.popAccountManaTotal == 37,
           "PoP account total = (20.5 + 5 + 12) truncated to 37");
    Expect(evCredited.popTaskAccountCredited, "Bound PoP credits AI root task account");

    // Non-expiring decay arms for Iron Skin, Blood Lust, and non-Wraith Invisibility
    st.ironSkinTicks = 4;
    st.bloodLustTicks = 3;
    st.invisTicks = 10;
    auto evDecay = StepPe32CreatureStatusTick(st, wizard, cfg, 121);
    Expect(st.ironSkinTicks == 3 && st.bloodLustTicks == 2 && st.invisTicks == 9,
           "Active timers > 1 decrement cleanly");
    Expect(evDecay.removedPrintFx.empty(), "Decrementing timers > 1 do not remove PRINTFX");
}

void TestIllusionDecayWarningAndEarlyDispel() {
    Pe32StatusTickConfig cfg{};
    Pe32CreatureSpeciesTraits traits{};
    Pe32CreatureStatusState st{};
    st.illusionLifespan = 36;
    st.burnTicks = 5;

    auto ev1 = StepPe32CreatureStatusTick(st, traits, cfg, 10);
    Expect(st.illusionLifespan == 31 && !ev1.illusionWarningTriggered && !ev1.illusionDispelledEarly,
           "Illusion 36 -> 31 without warning");

    auto ev2 = StepPe32CreatureStatusTick(st, traits, cfg, 11);
    Expect(st.illusionLifespan == 26 && ev2.illusionWarningTriggered && st.illusionFadeWarned,
           "Illusion 31 -> 26 triggers warning once");

    st.illusionLifespan = 3;
    st.hasteTicks = 5;
    auto ev3 = StepPe32CreatureStatusTick(st, traits, cfg, 12);
    Expect(st.illusionLifespan == 0 && ev3.illusionDispelledEarly && !st.active,
           "Illusion <= 5 clamps to 0 and dispels");
    Expect(!ev3.behaviorHandlerDispatched && st.hasteTicks == 5,
           "Illusion dispel returns early before downstream timers and FSM dispatch");
}

void TestOnFireDotAndEarlyDeath() {
    Pe32StatusTickConfig cfg{};
    Pe32CreatureSpeciesTraits dragon{};
    dragon.speciesId = kPe32DragonSpeciesId;
    dragon.burnDamage = 13;

    Pe32CreatureStatusState st{};
    st.burnTicks = 5;
    st.burnSubTimer = 0;
    st.heatCounter = -2;
    st.burnSourceHandle = 7;
    st.formMode = 2;

    auto ev1 = StepPe32CreatureStatusTick(st, dragon, cfg, 50);
    Expect(st.burnTicks == 4 && st.heatCounter == -3 && st.burnSubTimer == 10,
           "Burn tick decrements counters and reloads SPELL_58.Data1 (10)");
    Expect(ev1.damageEvents.size() == 1 && ev1.damageEvents[0].amount == 13 &&
               ev1.damageEvents[0].sourceHandle == 7 && ev1.damageEvents[0].sourceKind == 2u,
           "Burn deals species.BurnDamage (13)");
    Expect(st.stunFlag, "Burn on formMode == 2 sets stunFlag");

    // Non-zero sub-timer decrements without damage
    auto ev2 = StepPe32CreatureStatusTick(st, dragon, cfg, 51);
    Expect(st.burnSubTimer == 9 && ev2.damageEvents.empty(), "Burn sub-timer counts down");

    // Extinguished recovers heatCounter toward 0
    st.burnTicks = 0;
    (void)StepPe32CreatureStatusTick(st, dragon, cfg, 52);
    Expect(st.heatCounter == -3, "Extinguished burn recovers heatCounter +1 toward 0");

    // Lethal burn returns early
    st.burnTicks = 2;
    st.burnSubTimer = 0;
    st.hasteTicks = 9;
    auto evKill = StepPe32CreatureStatusTick(st, dragon, cfg, 53, 0, {}, true);
    Expect(evKill.burnKilledEarly && !st.active && !st.alive && !evKill.behaviorHandlerDispatched &&
               st.hasteTicks == 9,
           "Lethal burn returns early before downstream timers");
}

void TestPestilenceQuirksAndContagion() {
    Pe32StatusTickConfig cfg{};
    Pe32CreatureSpeciesTraits dragon{};
    dragon.tileSizeXY = 2;       // 12 neighbor slots
    dragon.immuneSystem = 2;     // stay_chance = floor(1500 / 17) = 88
    dragon.intelligence = 50;    // spread_chance = floor(1500 / 65) = 23

    Pe32CreatureStatusState st{};
    st.pestilenceActive = true;
    st.pestilenceNextTick = 100;
    st.pestilenceSourceHandle = 4;

    std::vector<Pe32PestilenceNeighbor> neighbors = {
        {false, 22, 15}, // native spread vs immuneSystem=15 -> floor(1500/30)=50 (22 < 50 -> infected); strict PE32 vs intel=50 -> 23 (22 < 23 -> infected)
        {false, 23, 15}, // native 23 < 50 -> infected if first; strict PE32 23 == 23 -> not infected
        {true, 0, 2},    // already infected -> skipped
    };

    // Native default fixes: (1) cure roll 89 > 88 cures pestilence with ZERO damage on cure tick;
    // (2) contagion uses neighbor.immuneSystem (15 -> 50%) rather than carrier intelligence (50 -> 23%).
    {
        auto nativeOut = StepPe32PestilenceTick(st, dragon, cfg, 101, 89, neighbors);
        Expect(nativeOut.cured && !st.pestilenceActive, "Native: roll 89 > 88 cures pestilence");
        Expect(nativeOut.damageDealt == 0, "Native fix: cure tick deals 0 damage");
        Expect(nativeOut.neighborSlotCount == 12u, "TileSizeXY == 2 scans 12 neighbors");
        Expect(nativeOut.spreadChance == 50, "Native fix: contagion uses neighbor.immuneSystem (50%)");
        Expect(nativeOut.newlyInfectedIndices.size() == 1 && nativeOut.newlyInfectedIndices[0] == 0u,
               "Native: infects first passing uninfected neighbor");
        Expect(nativeOut.nextTick == 151u && st.pestilenceNextTick == 151u,
               "Reloads nextTick = gameTick + 50");

        // High neighbor immuneSystem (85 -> 15%) blocks roll 20 even when carrier immuneSystem is low (2 -> 88%).
        st.pestilenceActive = true;
        std::vector<Pe32PestilenceNeighbor> resistantNeighbor = {
            {false, 20, 85}, // floor(1500/100) = 15% -> roll 20 resisted
        };
        auto resistOut = StepPe32PestilenceTick(st, dragon, cfg, 152, 50, resistantNeighbor);
        Expect(!resistOut.cured && resistOut.damageDealt == 10,
               "Native: uncured roll 50 <= 88 still deals 10 damage");
        Expect(resistOut.spreadChance == 15 && resistOut.newlyInfectedIndices.empty(),
               "Native fix: high neighbor immuneSystem resists contagion");
    }

    // Strict PE32 parity mode reproduces both Chaos.exe bugs (0x00507d69 cure-tick damage
    // and 0x00507e85 carrier intelligence contagion).
    st.pestilenceActive = true;
    auto out = StepPe32PestilenceTick(st, dragon, cfg, 101, 89, neighbors, /*strictPe32PestilenceQuirks=*/true);
    Expect(out.cured && !st.pestilenceActive, "Strict PE32: roll 89 > 88 cures pestilence");
    Expect(out.damageDealt == 10, "Strict PE32 quirk: cure tick still deals SPELL_65.Damage (10)");
    Expect(out.neighborSlotCount == 12u, "Strict PE32: TileSizeXY == 2 scans 12 neighbors");
    Expect(out.spreadChance == 23, "Strict PE32 quirk: contagion uses self.species.Intelligence (23%)");
    Expect(out.newlyInfectedIndices.size() == 1 && out.newlyInfectedIndices[0] == 0u,
           "Strict PE32: only uninfected neighbor with roll < 23 gets infected");
    Expect(out.nextTick == 151u && st.pestilenceNextTick == 151u, "Reloads nextTick = gameTick + 50");

    // Roll == 88 stays infected (strict > required to cure)
    st.pestilenceActive = true;
    st.invulnerableDamageFlag = true;
    auto stay = StepPe32PestilenceTick(st, dragon, cfg, 200, 88, {}, true);
    Expect(!stay.cured && st.pestilenceActive && stay.damageDealt == 0,
           "Roll == 88 stays infected; invulnerable flag suppresses damage");

    // GAP-512B-09 (0x00507ea4 -> 0x00507ed7): even when multiple uninfected neighbors
    // pass spreadRoll < spreadChance, PE32 infects AT MOST ONE neighbor per 50-tick cycle.
    std::vector<Pe32PestilenceNeighbor> multiPass = {
        {true, 0, 2},   // already infected -> skipped
        {false, 5, 2},  // FIRST uninfected hit (infected!)
        {false, 1, 2},  // MUST NOT be infected on same tick
        {false, 2, 2},  // MUST NOT be infected on same tick
    };
    st.pestilenceActive = true;
    st.invulnerableDamageFlag = false;
    auto oneMax = StepPe32PestilenceTick(st, dragon, cfg, 250, 50, multiPass);
    Expect(oneMax.newlyInfectedIndices.size() == 1u && oneMax.newlyInfectedIndices[0] == 1u,
           "GAP-512B-09 (0x00507ea4): at most 1 neighbor infected per Pestilence tick");
    Expect(kPe32PestilenceRing1x1.size() == 8u && kPe32PestilenceRing2x2.size() == 12u,
           "GAP-512B-09 (0x005e4e70/0x005e4eb0): exact 8/12 same-Z ring table sizes");
}

void TestEarthbindFearLevitateArtifactsPetrifyOrnithopterVenomMr() {
    Pe32StatusTickConfig cfg{};
    Pe32CreatureSpeciesTraits groundUnit{};
    groundUnit.canFly = false;
    groundUnit.magicResist = 50;

    Pe32CreatureStatusState st{};
    st.earthbindTicks = 1;
    st.specialKind = kPe32OrnithopterSpecialKind;
    st.flightSuppressFlag = 1;
    st.hasteTicks = 1;
    st.slothTicks = 1;
    st.fearTicks = 1;
    st.levitateTicks = 5;
    st.hexPendantTicks = 1;
    st.amuletProtectionTicks = 1;
    st.salamanderSkinTicks = 1;
    st.petrifyTicks = 1;
    st.lucifersFarewellActive = true;
    st.lucifersFarewellNextTick = 100;
    st.gauntletMightTicks = 2;
    st.glassesVisionTicks = 2;
    st.meleeCooldownTicks = 2;
    st.airborne = true;
    st.ornithopterFuel = 1;
    st.poisonPoints = 3;
    st.poisonNextTick = 100;
    st.poisonSourceHandle = 9;
    st.currentMagicResist = 40;
    st.mrNextTick = 100;

    auto ev = StepPe32CreatureStatusTick(st, groundUnit, cfg, 101);
    Expect(ev.earthbindRestoredFlight && st.canFlyNow && st.flightSuppressFlag == 0,
           "Earthbind expiry restores Ornithopter flight");
    Expect(ev.fearExpiredGlobalScan && !ev.fearActiveTick, "Fear expiry triggers global scan");
    Expect(!ev.levitateIdleStrength.has_value(), "Ornithopter does not trigger non-flyer levitate hover");
    Expect(ev.petrifyBecamePermanent && st.petrifyTicks == -1, "Petrify 1 -> -1 permanent sentinel");
    Expect(ev.ornithopterForcedLanding && !st.airborne, "Ornithopter fuel 1 -> 0 forces landing");
    Expect(st.poisonPoints == 2 && st.poisonNextTick == 105, "Venom decrements and reloads +4");
    Expect(st.currentMagicResist == 41 && st.mrNextTick == 161, "MR recovers +1 and reloads +60 (native MRDelay)");
    Expect(st.gauntletMightTicks == 1 && st.glassesVisionTicks == 1 && st.meleeCooldownTicks == 1,
           "Artifact and melee timers decrement");
    Expect(st.ownerVisibilityAge[0] == 1u && st.ownerVisibilityAge[7] == 1u,
           "All 8 owner visibility ages increment");
    Expect(ev.damageEvents.size() == 2 &&
               ev.damageEvents[0].sourceKind == 3u && ev.damageEvents[1].sourceKind == 4u,
           "Lucifer's Farewell and Venom each deal 1 damage");
    Expect(st.lucifersFarewellNextTick == 102u, "Lucifer's Farewell reloads gameTick + 1");

    // Non-flyer idle levitate hover + permanent petrify stability
    st.specialKind = 0;
    st.currentState = Pe32BehaviorState::IdleAlertScan;
    auto ev2 = StepPe32CreatureStatusTick(st, groundUnit, cfg, 102);
    Expect(ev2.levitateIdleStrength.has_value() && *ev2.levitateIdleStrength == 60,
           "Non-flyer idle levitate emits SPELL_80.SpellStrength (60)");
    Expect(st.petrifyTicks == -1 && !ev2.petrifyBecamePermanent, "Permanent petrify stays at -1");
}

void TestCanFireRangedAnd16StateFsm() {
    Pe32CreatureSpeciesTraits dragon{};
    dragon.speciesId = kPe32DragonSpeciesId;
    dragon.fireRange = 8;

    Pe32CreatureStatusState st{};
    st.nextRangedTick = 500;
    st.airborne = true;
    Expect(!CanFirePe32Ranged(st, dragon, 500), "Dragon cannot fire ranged while airborne");
    st.airborne = false;
    Expect(CanFirePe32Ranged(st, dragon, 500), "Grounded Dragon can fire when tick >= nextRangedTick");
    Expect(!CanFirePe32Ranged(st, dragon, 499), "Cannot fire before nextRangedTick");
    st.rangedBlockFlag = true;
    Expect(!CanFirePe32Ranged(st, dragon, 500), "Cannot fire with rangedBlockFlag");
    st.rangedBlockFlag = false;
    st.actionLocked = true;
    Expect(!CanFirePe32Ranged(st, dragon, 500), "Cannot fire while actionLocked");

    // Handler VA table checks
    Expect(GetPe32BehaviorHandlerVa(Pe32BehaviorState::DefaultReset) == 0x0050ACA0u, "State 0 reset VA");
    Expect(GetPe32BehaviorHandlerVa(Pe32BehaviorState::IdleAlertScan) == 0x0050ACB0u, "State 1 VA");
    Expect(GetPe32BehaviorHandlerVa(Pe32BehaviorState::NullInert) == 0x00000000u, "State 12 NULL VA");
    Expect(GetPe32BehaviorHandlerVa(Pe32BehaviorState::AnimAction18PostDeath) == 0x00521780u, "State 16 VA");

    // FSM transition guards: action lock -> defer -> state 2 cleanup -> preserve 8/14 -> clear normal -> dead guard
    st.currentState = Pe32BehaviorState::MoveOrCast;
    st.pendingState = Pe32BehaviorState::DefaultReset;
    st.actionLocked = true;
    auto t1 = SetPe32BehaviorState(st, Pe32BehaviorState::MeleeChase);
    Expect(!t1.transitioned && t1.deferredToPending &&
               st.currentState == Pe32BehaviorState::MoveOrCast &&
               st.pendingState == Pe32BehaviorState::MeleeChase,
           "Action lock defers requested state into pendingState");

    st.actionLocked = false;
    auto t2 = SetPe32BehaviorState(st, Pe32BehaviorState::StunHitReact0E);
    Expect(t2.transitioned && t2.releasedState2Effects &&
               st.currentState == Pe32BehaviorState::StunHitReact0E &&
               st.pendingState == Pe32BehaviorState::MeleeChase &&
               t2.invokedHandlerVa == 0x0050D850u,
           "Leaving state 2 releases effects; state 8 preserves pendingState");

    auto t3 = SetPe32BehaviorState(st, Pe32BehaviorState::InterruptTransition);
    Expect(t3.transitioned && st.pendingState == Pe32BehaviorState::MeleeChase,
           "State 14 preserves pendingState");

    auto t4 = SetPe32BehaviorState(st, Pe32BehaviorState::IdleAlertScan);
    Expect(t4.transitioned && st.pendingState == Pe32BehaviorState::DefaultReset,
           "Normal state clears pendingState");

    // Dead creature guard
    st.alive = false;
    Expect(!SetPe32BehaviorState(st, Pe32BehaviorState::MeleeChase).transitioned,
           "Dead creature rejects normal states");
    Expect(SetPe32BehaviorState(st, Pe32BehaviorState::DeathCorpse).transitioned,
           "Dead creature accepts state 5 once");
    Expect(!SetPe32BehaviorState(st, Pe32BehaviorState::DeathCorpse).transitioned,
           "Dead creature ignores duplicate state 5");
    Expect(SetPe32BehaviorState(st, Pe32BehaviorState::AnimAction18PostDeath).transitioned,
           "Dead creature accepts state 16");

    ResetPe32BehaviorToDefault(st);
    Expect(st.activeHandlerVa == 0x0050ACA0u && st.pendingState == Pe32BehaviorState::DefaultReset,
           "ResetPe32BehaviorToDefault sets 0x0050aca0 and clears pendingState");
}

void TestCreatureOrdersAndActionsSwitches() {
    // 1. 0x0050db60 SetAction (25-case switch 0x0050e36c + motion lock + previousMove + callbacks)
    {
        Pe32SetActionInput locked{};
        locked.motionLocked = true;
        locked.actionKind = 15u;
        Expect(EvaluatePe32SetActionSwitch(locked).rejectedByMotionLock,
               "0x50db60 motion lock rejects non-2 actions");
        locked.actionKind = 2u;
        locked.hasOverlayKind1 = true;
        auto allowMove = EvaluatePe32SetActionSwitch(locked);
        Expect(!allowMove.rejectedByMotionLock && !allowMove.clearsRouteCounters &&
                   allowMove.overlayMode == Pe32ActionOverlayMode::Regular &&
                   allowMove.resolvedCallbackVa == 0x005104B0u,
               "0x50db60 motion lock allows action 2 with regular overlay");

        // Action 1 ground roll 0..5 -> 0x40..0x68; airborne flying -> 0xf8; airborne non-flying -> 0x120
        for (std::uint32_t roll = 0; roll < 6; ++roll) {
            Pe32SetActionInput in{};
            in.actionKind = 1u;
            in.idleRollMod6 = roll;
            in.previousAction = 2u;
            in.hasOverlayKind1 = true;
            auto r = EvaluatePe32SetActionSwitch(in);
            Expect(r.setsPreviousMove && !r.clearsPreviousMove && r.clearsRouteCounters &&
                       r.playsMainAnimation && r.animationOffset == 0x40u + roll * 8u &&
                       r.overlayMode == Pe32ActionOverlayMode::Regular &&
                       r.resolvedCallbackVa == 0x0050F090u,
                   "0x50db60 action 1 ground roll offset and previousMove=1");
        }
        Pe32SetActionInput fly1{};
        fly1.actionKind = 1u;
        fly1.airborne = true;
        fly1.speciesCanFly = true;
        fly1.previousAction = 15u;
        auto rFly1 = EvaluatePe32SetActionSwitch(fly1);
        Expect(!rFly1.setsPreviousMove && !rFly1.clearsPreviousMove &&
                   rFly1.animationOffset == 0xF8u,
               "0x50db60 action 1 airborne flying=0xf8 preserves previousMove when prev==15");
        fly1.speciesCanFly = false;
        fly1.previousAction = 6u;
        auto rAirNoFly = EvaluatePe32SetActionSwitch(fly1);
        Expect(rAirNoFly.clearsPreviousMove && rAirNoFly.animationOffset == 0x120u,
               "0x50db60 action 1 airborne non-flying=0x120 clears previousMove");

        // All 25 action cases + out-of-range default
        struct ExpectedAction {
            std::uint32_t kind;
            bool playsAnim;
            std::uint32_t animOff;
            std::uint32_t loop;
            bool readiness;
            Pe32ActionEngageMode engage;
            Pe32ActionOverlayMode overlay;
            std::uint32_t cbVa;
        };
        const std::vector<ExpectedAction> table = {
            {3u, true, 0x138u, 0u, false, Pe32ActionEngageMode::None, Pe32ActionOverlayMode::None, 0x0050F360u},
            {4u, false, 0u, 0u, false, Pe32ActionEngageMode::None, Pe32ActionOverlayMode::None, 0u},
            {5u, false, 0u, 0u, false, Pe32ActionEngageMode::None, Pe32ActionOverlayMode::None, 0u},
            {6u, true, 0x70u, 0u, false, Pe32ActionEngageMode::None, Pe32ActionOverlayMode::Regular, 0x0050F090u},
            {7u, false, 0u, 0u, false, Pe32ActionEngageMode::None, Pe32ActionOverlayMode::None, 0u},
            {8u, true, 0x100u, 0u, true, Pe32ActionEngageMode::None, Pe32ActionOverlayMode::Regular, 0x0050E6F0u},
            {9u, true, 0x100u, 0u, true, Pe32ActionEngageMode::None, Pe32ActionOverlayMode::Regular, 0x0050E670u},
            {10u, false, 0u, 0u, false, Pe32ActionEngageMode::PrimaryTarget, Pe32ActionOverlayMode::Melee, 0x0050E7A0u},
            {11u, false, 0u, 0u, false, Pe32ActionEngageMode::None, Pe32ActionOverlayMode::None, 0u},
            {12u, false, 0u, 0u, false, Pe32ActionEngageMode::None, Pe32ActionOverlayMode::None, 0u},
            {13u, true, 0x10u, 0u, false, Pe32ActionEngageMode::None, Pe32ActionOverlayMode::Regular, 0x0050F3B0u},
            {14u, true, 0x90u, 0u, false, Pe32ActionEngageMode::None, Pe32ActionOverlayMode::Regular, 0x0050F590u},
            {15u, true, 0x120u, 0u, false, Pe32ActionEngageMode::None, Pe32ActionOverlayMode::Regular, 0x0050F7C0u},
            {16u, true, 0x108u, 0u, false, Pe32ActionEngageMode::None, Pe32ActionOverlayMode::Regular, 0x0050F090u},
            {17u, true, 0x100u, 0u, false, Pe32ActionEngageMode::None, Pe32ActionOverlayMode::Regular, 0x0050F090u},
            {18u, false, 0u, 0u, false, Pe32ActionEngageMode::NullTarget, Pe32ActionOverlayMode::Regular, 0x0050EBA0u},
            {19u, true, 0xE8u, 0u, false, Pe32ActionEngageMode::None, Pe32ActionOverlayMode::Regular, 0x0050F090u},
            {20u, false, 0u, 0u, false, Pe32ActionEngageMode::AlternateTarget, Pe32ActionOverlayMode::Melee, 0x005170E0u},
            {21u, true, 0x38u, 0u, false, Pe32ActionEngageMode::None, Pe32ActionOverlayMode::RepairOverlay, 0x00521790u},
            {22u, true, 0xE8u, 1u, false, Pe32ActionEngageMode::None, Pe32ActionOverlayMode::None, 0x0050F090u},
            {23u, true, 0x120u, 0u, false, Pe32ActionEngageMode::None, Pe32ActionOverlayMode::RepairOverlay, 0x005217E0u},
            {24u, true, 0x120u, 0u, false, Pe32ActionEngageMode::None, Pe32ActionOverlayMode::RepairOverlay, 0x00521DD0u},
            {25u, true, 0x100u, 0u, false, Pe32ActionEngageMode::None, Pe32ActionOverlayMode::RepairOverlay, 0x0050F090u},
            {26u, false, 0u, 0u, false, Pe32ActionEngageMode::None, Pe32ActionOverlayMode::None, 0u},
        };
        for (const auto& ex : table) {
            Pe32SetActionInput in{};
            in.actionKind = ex.kind;
            in.corpseStage = 2u;
            in.hasOverlayKind1 = true;
            auto got = EvaluatePe32SetActionSwitch(in);
            Expect(got.playsMainAnimation == ex.playsAnim &&
                       got.animationOffset == ex.animOff &&
                       got.animationLoop == ex.loop &&
                       got.setsReadiness == ex.readiness &&
                       got.engageMode == ex.engage &&
                       got.overlayMode == ex.overlay &&
                       got.resolvedCallbackVa == ex.cbVa,
                   "0x50db60 action table arm mismatch");
        }
        // Action 24 skips 0x120 animation when flightAnimHandled == true (still runs repairOverlay)
        Pe32SetActionInput act24{};
        act24.actionKind = 24u;
        act24.flightAnimHandled = true;
        act24.hasOverlayKind1 = true;
        auto r24 = EvaluatePe32SetActionSwitch(act24);
        Expect(!r24.playsMainAnimation && r24.overlayMode == Pe32ActionOverlayMode::RepairOverlay,
               "0x50db60 action 24 skips 0x120 when 0x510480 returns nonzero");
    }

    // 2. 0x0050e7a0 (alternate=false) & 0x005170e0 (alternate=true) event==4 species sound switches
    for (std::int32_t sp = 0; sp <= 27; ++sp) {
        const std::uint32_t pSound = ResolvePe32MeleeEvent4SoundId(sp, false);
        const std::uint32_t aSound = ResolvePe32MeleeEvent4SoundId(sp, true);
        if (sp == 3) {
            Expect(pSound == 0x1A3u && aSound == 0x1A3u, "species 3 event4 sound 0x1a3");
        } else if (sp == 5) {
            Expect(pSound == 0x117u && aSound == 0x117u, "species 5 event4 sound 0x117");
        } else if (sp == 8) {
            Expect(pSound == 0x01u && aSound == 0u,
                   "species 8 event4 sound 0x01 in 0x50e7a0 but omitted in 0x5170e0");
        } else if (sp == 14) {
            Expect(pSound == 0x7Du && aSound == 0x7Du, "species 14 event4 sound 0x7d");
        } else if (sp == 19) {
            Expect(pSound == 0xFCu && aSound == 0xFCu, "species 19 event4 sound 0xfc");
        } else if (sp == 21) {
            Expect(pSound == 0xC6u && aSound == 0xC6u, "species 21 event4 sound 0xc6");
        } else {
            Expect(pSound == 0u && aSound == 0u, "non-listed species event4 sound == 0");
        }
    }

    // 3. 0x0050f090 event==3 action cue switch (actions 1..19 + out-of-range) & event==6 sound
    Expect(kPe32IdleEvent6SoundId == 0x203u, "0x50f090 event 6 sound == 0x203");
    for (std::uint32_t act = 0; act <= 25; ++act) {
        auto cue = ResolvePe32IdleEvent3Cue(act);
        if (act == 1u) {
            Expect(cue.kind == Pe32IdleEvent3CueKind::IdleCue5705e0, "0x50f090 act 1 -> 0x5705e0");
        } else if (act == 6u) {
            Expect(cue.kind == Pe32IdleEvent3CueKind::InteractionCue570a90, "0x50f090 act 6 -> 0x570a90");
        } else if (act == 16u) {
            Expect(cue.kind == Pe32IdleEvent3CueKind::SoundEffect && cue.soundId == 0x36u,
                   "0x50f090 act 16 -> sound 0x36");
        } else if (act == 17u) {
            Expect(cue.kind == Pe32IdleEvent3CueKind::SoundEffect && cue.soundId == 0xC0u,
                   "0x50f090 act 17 -> sound 0xc0");
        } else if (act == 19u) {
            Expect(cue.kind == Pe32IdleEvent3CueKind::RemoveCue570bd0, "0x50f090 act 19 -> 0x570bd0");
        } else {
            Expect(cue.kind == Pe32IdleEvent3CueKind::None && cue.soundId == 0u,
                   "0x50f090 other action -> no-op");
        }
    }

    // 4. 0x0051c510 autonomous substate jump table (0x0051c5d4, substates 1..9 + default)
    const std::array<std::uint32_t, 11> expectedSubstates = {{
        0u, 0x0051C600u, 0x0051C800u, 0x0051CCC0u, 0x0051CE50u,
        0x0051CF90u, 0x0051D200u, 0x0051C560u, 0x0051DEF0u, 0x0051DFC0u, 0u,
    }};
    for (std::uint32_t s = 0; s < expectedSubstates.size(); ++s) {
        Expect(GetPe32AutonomousSubstateHandlerVa(s) == expectedSubstates[s],
               "0x51c510 substate handler VA mismatch");
    }

    // 5. 0x00520b30 DispatchAIOrder (orders 2, 3, 4, guards, dedup, MP opcode 7, default)
    {
        Pe32DispatchAiOrderInput mv{};
        mv.orderKind = 2;
        mv.x = -1;
        mv.y = 65;
        mv.z = -2;
        mv.mapWidth = 64;
        mv.mapHeight = 64;
        mv.mapDepth = 16;
        auto rMv = EvaluatePe32DispatchAiOrder(mv);
        Expect(rMv.route == Pe32DispatchAiOrderRoute::Move50fd50 &&
                   rMv.wrappedX == 63 && rMv.wrappedY == 1 && rMv.outZ == 14,
               "0x520b30 order 2 wraps XYZ and routes to 0x50fd50");

        Pe32DispatchAiOrderInput atk{};
        atk.orderKind = 3;
        atk.actorSlot = 4u;
        atk.targetSlot = 9u;
        atk.targetHealth = 0;
        Expect(EvaluatePe32DispatchAiOrder(atk).route == Pe32DispatchAiOrderRoute::NoOp,
               "0x520b30 order 3 rejects dead target (+0xe4 == 0)");

        atk.targetHealth = 25;
        atk.pendingState = Pe32BehaviorState::StunHitReact0E;
        Expect(EvaluatePe32DispatchAiOrder(atk).route == Pe32DispatchAiOrderRoute::NoOp,
               "0x520b30 order 3 rejects when pendingState == 8");

        atk.pendingState = Pe32BehaviorState::DefaultReset;
        atk.currentOrderKind = 3;
        atk.currentOrderTargetSlot = 9;
        Expect(EvaluatePe32DispatchAiOrder(atk).route == Pe32DispatchAiOrderRoute::NoOp,
               "0x520b30 order 3 deduplicates matching current order 3 target");

        atk.currentOrderTargetSlot = 7;
        atk.playerCount = 1;
        Expect(EvaluatePe32DispatchAiOrder(atk).route == Pe32DispatchAiOrderRoute::AttackTarget50ad10,
               "0x520b30 order 3 single-player routes to 0x50ad10");

        atk.playerCount = 2;
        auto rMp = EvaluatePe32DispatchAiOrder(atk);
        Expect(rMp.route == Pe32DispatchAiOrderRoute::AttackTargetMpOp7 &&
                   rMp.mpOpcode == 7u && rMp.mpPayloadSize == 0x0Eu &&
                   rMp.mpActorByte == 4u && rMp.mpTargetByte == 9u,
               "0x520b30 order 3 multiplayer encodes opcode 7 size 0x0e");

        Pe32DispatchAiOrderInput coord{};
        coord.orderKind = 4;
        coord.x = -3;
        coord.y = 66;
        coord.z = -5; // passed verbatim without z-wrap
        coord.mapWidth = 64;
        coord.mapHeight = 64;
        coord.mapDepth = 16;
        auto rCoord = EvaluatePe32DispatchAiOrder(coord);
        Expect(rCoord.route == Pe32DispatchAiOrderRoute::CoordAttack50cc10 &&
                   rCoord.wrappedX == 61 && rCoord.wrappedY == 2 && rCoord.outZ == -5,
               "0x520b30 order 4 wraps XY, preserves raw Z, routes to 0x50cc10");

        Pe32DispatchAiOrderInput noop{};
        noop.orderKind = 5;
        Expect(EvaluatePe32DispatchAiOrder(noop).route == Pe32DispatchAiOrderRoute::NoOp,
               "0x520b30 unknown order kind is no-op");
    }
}

} // namespace

int main() {
    TestChaosCfgDelayClamps();
    TestInvisibilityAndWraithGuard();
    TestIronSkinBloodLustAndPopManaPulse();
    TestIllusionDecayWarningAndEarlyDispel();
    TestOnFireDotAndEarlyDeath();
    TestPestilenceQuirksAndContagion();
    TestEarthbindFearLevitateArtifactsPetrifyOrnithopterVenomMr();
    TestCanFireRangedAnd16StateFsm();
    TestCreatureOrdersAndActionsSwitches();

    if (gFailures != 0) {
        std::cerr << gFailures << " test(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "PASS: pe32-creature-status-fsm-test (all checks passed)\n";
    return EXIT_SUCCESS;
}
