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

    // [MR_RECOVERY] MRDelay: missing default 30, present clamp [0, 25] (60; -> 25!)
    Expect(ClampPe32MrRecoveryDelay(std::nullopt) == 30, "MRDelay missing default == 30");
    Expect(ClampPe32MrRecoveryDelay("60;") == 25, "MRDelay installed 60; clamped -> 25");
    Expect(ClampPe32MrRecoveryDelay("12") == 12, "MRDelay 12 -> 12");
    Expect(ClampPe32MrRecoveryDelay("-5") == 0, "MRDelay -5 -> 0");
    Expect(ClampPe32MrRecoveryDelay("26") == 25, "MRDelay 26 -> 25");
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
        {false, 22}, // < 23 -> infected
        {false, 23}, // == 23 -> not infected
        {true, 0},   // already infected -> skipped
    };

    // Cure roll 89 > 88 cures pestilence, YET authentic PE32 quirk still deals 10 damage this tick!
    auto out = StepPe32PestilenceTick(st, dragon, cfg, 101, 89, neighbors);
    Expect(out.cured && !st.pestilenceActive, "Roll 89 > 88 cures pestilence");
    Expect(out.damageDealt == 10, "Cure tick still deals SPELL_65.Damage (10)");
    Expect(out.neighborSlotCount == 12u, "TileSizeXY == 2 scans 12 neighbors");
    Expect(out.spreadChance == 23, "Contagion uses self.species.Intelligence (23%)");
    Expect(out.newlyInfectedIndices.size() == 1 && out.newlyInfectedIndices[0] == 0u,
           "Only uninfected neighbor with roll < 23 gets infected");
    Expect(out.nextTick == 151u && st.pestilenceNextTick == 151u, "Reloads nextTick = gameTick + 50");

    // Roll == 88 stays infected (strict > required to cure)
    st.pestilenceActive = true;
    st.invulnerableDamageFlag = true;
    auto stay = StepPe32PestilenceTick(st, dragon, cfg, 200, 88, {});
    Expect(!stay.cured && st.pestilenceActive && stay.damageDealt == 0,
           "Roll == 88 stays infected; invulnerable flag suppresses damage");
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
    Expect(st.currentMagicResist == 41 && st.mrNextTick == 126, "MR recovers +1 and reloads +25");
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

    if (gFailures != 0) {
        std::cerr << gFailures << " test(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "PASS: pe32-creature-status-fsm-test (all checks passed)\n";
    return EXIT_SUCCESS;
}
