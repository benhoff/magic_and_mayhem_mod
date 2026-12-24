#include "../game/simulation/pe32_iso_drowning_speech.hpp"

#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

using namespace mnm::game;

void require(bool cond, const char* msg) {
    if (!cond)
        throw std::runtime_error(msg);
}

void testTruncDiv2AndToroidalWrap() {
    // Exact x86 `cdq; sub eax, edx; sar eax, 1` truncation toward zero.
    require(pe32TruncDiv2(0) == 0, "tdiv2(0)");
    require(pe32TruncDiv2(1) == 0, "tdiv2(1)");
    require(pe32TruncDiv2(-1) == 0, "tdiv2(-1) truncates toward zero");
    require(pe32TruncDiv2(-3) == -1, "tdiv2(-3) truncates toward zero");
    require(pe32TruncDiv2(5) == 2, "tdiv2(5)");
    require(pe32TruncDiv2(-4) == -2, "tdiv2(-4)");

    // Exact 0x004f814e..0x004f815e toroidal wrap into [-half, +half).
    const std::int32_t extent = 64 * 32; // 2048, half = 1024
    require(pe32WrapSignedSubTile(0, extent) == 0, "wrap 0");
    require(pe32WrapSignedSubTile(1023, extent) == 1023, "wrap +half-1");
    require(pe32WrapSignedSubTile(1024, extent) == -1024, "wrap +half -> -half");
    require(pe32WrapSignedSubTile(-1024, extent) == -1024, "wrap -half stays -half");
    require(pe32WrapSignedSubTile(-1025, extent) == 1023, "wrap -half-1 -> +half-1");
    require(pe32WrapSignedSubTile(2000, extent) == -48, "wrap +2000 -> -48");
}

void testIsoProjectionAllFourRotations() {
    Pe32IsoCamera cam;
    cam.camTileX = 10;
    cam.camTileY = 12;
    cam.camTileZ = 2;
    cam.camOffX = 4;
    cam.camOffY = -6;
    cam.camOffZ = 3;
    cam.viewLeft = 10;
    cam.viewTop = 20;
    cam.viewWidth = 640;
    cam.viewHeight = 480;
    cam.mapTilesW = 64;
    cam.mapTilesH = 64;

    // camSub = (340, 394, 35), cx = 330, cy = 260.
    // worldSub = (327, 405, 19) -> dx = +13, dy = -11, dz = +16 -> cy+dz = 276.
    // dx + dy = 2 (tdiv2 = 1), dx - dy = 24 (tdiv2 = 12).
    cam.rotation = 0u;
    require(pe32ProjectSubTile(327, 405, 19, cam) == Pe32ScreenPoint{330 + (-11 - 13), 276 - 1},
            "rot0 exact projection");
    cam.rotation = 1u;
    require(pe32ProjectSubTile(327, 405, 19, cam) == Pe32ScreenPoint{330 - (13 + -11), 276 + 12},
            "rot1 exact projection");
    cam.rotation = 2u;
    require(pe32ProjectSubTile(327, 405, 19, cam) == Pe32ScreenPoint{330 + (13 - -11), 276 + 1},
            "rot2 exact projection");
    cam.rotation = 3u;
    require(pe32ProjectSubTile(327, 405, 19, cam) == Pe32ScreenPoint{330 + (13 + -11), 276 - 12},
            "rot3 exact projection");

    // Odd negative sum exercises signed truncation toward zero (dx + dy = -3 -> tdiv2 = -1, NOT -2).
    // worldSub = (341, 396, 35) -> dx = -1, dy = -2, dz = 0.
    cam.rotation = 0u;
    require(pe32ProjectSubTile(341, 396, 35, cam) == Pe32ScreenPoint{330 + (-2 - -1), 260 - (-1)},
            "rot0 odd negative tdiv2");
    cam.rotation = 2u;
    require(pe32ProjectSubTile(341, 396, 35, cam) == Pe32ScreenPoint{330 + (-1 - -2), 260 + (-1)},
            "rot2 odd negative tdiv2");

    // Toroidal wrap across map seam: camTileX = 1 (camSubX = 52), worldSubX = 2032 -> dx = -1980 -> wraps +68.
    Pe32IsoCamera seamCam;
    seamCam.camTileX = 1;
    seamCam.camTileY = 0;
    seamCam.camTileZ = 0;
    seamCam.camOffX = 4;
    seamCam.mapTilesW = 64;
    seamCam.mapTilesH = 64;
    seamCam.rotation = 0u;
    const auto p = pe32ProjectSubTile(2032, 16, 0, seamCam);
    // cx = 320, cy = 240, dx = +68, dy = 0 -> x = 320 - 68 = 252, y = 240 - 34 = 206.
    require(p == Pe32ScreenPoint{252, 206}, "toroidal seam wrap projection");
}

void testWaterDrowningSwitch() {
    // topZ = z + height - 1; waterLevel = 6.
    // SwimmingAbility 0 & 1: drowns iff topZ < waterLevel.
    for (std::int32_t swim : {0, 1}) {
        require(pe32IsCreatureDrowning(4, 2, 6, swim, true), "swim 0/1 topZ=5 < 6 drowns");
        require(!pe32IsCreatureDrowning(5, 2, 6, swim, false), "swim 0/1 topZ=6 == 6 safe");
        require(pe32ComputeDrowningHealthDelta(4, 2, 6, swim, true, 5) == -5,
                "swim 0/1 drowning deals -5 HP");
    }

    // SwimmingAbility 2: drowns iff topZ < waterLevel - 1 OR (topZ == waterLevel - 1 && !support).
    require(pe32IsCreatureDrowning(3, 2, 6, 2, true), "swim 2 topZ=4 < 5 always drowns");
    require(pe32IsCreatureDrowning(4, 2, 6, 2, false), "swim 2 topZ=5 without support drowns");
    require(!pe32IsCreatureDrowning(4, 2, 6, 2, true), "swim 2 topZ=5 with support survives");
    require(!pe32IsCreatureDrowning(5, 2, 6, 2, false), "swim 2 topZ=6 survives");

    // SwimmingAbility 3: amphibious / aquatic never drowns.
    require(!pe32IsCreatureDrowning(0, 1, 6, 3, false), "swim 3 never drowns");
    require(pe32ComputeDrowningHealthDelta(0, 1, 6, 3, false, 5) == 0,
            "swim 3 drowning health delta is 0");

    // Non-positive RateOfDrowning deals 0.
    require(pe32ComputeDrowningHealthDelta(0, 1, 6, 0, false, 0) == 0, "rate 0 deals 0");
}

void testRecoveryTimersAndMrClampQuirk() {
    // Missing defaults: PoisonDelay = 5, MRDelay = 30, AlignDrift = 256.
    const auto missing = parsePe32RecoveryTimersConfigFromChaosCfg("");
    require(missing.poisonDelay == 5, "missing PoisonDelay default 5");
    require(missing.mrDelay == 30, "missing MRDelay default 30");
    require(missing.alignDrift == 256, "missing AlignDrift .data default 256");

    // Retail chaos.cfg quirk: MRDelay = 60 is clamped down to 25 by 0x004e7ccd!
    const char* retailCfg =
        "[GLOBAL_OPTIONS]\n"
        "SelectTolerence = 45\n"
        "WaterLevel = 6\n"
        "RateOfDrowning = 5\n"
        "AlignDrift = 128\n"
        "[POISON_POINTS]\n"
        "PoisonDelay = 4\n"
        "[MR_RECOVERY]\n"
        "MRDelay = 60\n"
        "[SPEECH_BOX]\n"
        "Maxspeed_0 = 64\nStartspeed_0 = 8\nAccelspeed_0 = 6\n"
        "Maxspeed_1 = 128\nStartspeed_1 = 16\nAccelspeed_1 = 8\n"
        "Maxspeed_2 = 256\nStartspeed_2 = 24\nAccelspeed_2 = 12\n";

    const auto water = parsePe32WaterDrowningConfigFromChaosCfg(retailCfg);
    require(water == canonicalPe32WaterDrowningConfig(), "retail water/drowning/tolerance parse");

    const auto timers = parsePe32RecoveryTimersConfigFromChaosCfg(retailCfg);
    require(timers.poisonDelay == 4, "retail PoisonDelay = 4");
    require(timers.mrDelay == 60, "native fix honors retail MRDelay = 60");
    require(timers.alignDrift == 128, "retail AlignDrift = 128");
    require(timers == canonicalPe32RecoveryTimersConfig(), "retail recovery timers match native canonical");

    // Strict PE32 parity mode reproduces the 0x004e7ccd bug: MRDelay = 60 clamped down to 25.
    const auto strictTimers = parsePe32RecoveryTimersConfigFromChaosCfg(retailCfg, true);
    require(strictTimers.mrDelay == 25, "strict PE32 MRDelay = 60 clamped to 25");
    require(strictTimers == canonicalPe32RecoveryTimersConfig(true),
            "strict retail recovery timers match strict canonical");

    // Negative / out-of-range clamps.
    const auto clamped = parsePe32RecoveryTimersConfigFromChaosCfg(
        "[GLOBAL_OPTIONS]\nAlignDrift = 99999\n"
        "[POISON_POINTS]\nPoisonDelay = -7\n"
        "[MR_RECOVERY]\nMRDelay = -3\n");
    require(clamped.poisonDelay == 0, "negative PoisonDelay clamps to 0");
    require(clamped.mrDelay == 0, "negative MRDelay clamps to 0");
    require(clamped.alignDrift == 10000, "huge AlignDrift clamps to 10000");

    // Poison schedule (0x0050a7b4).
    require(pe32ScheduleNextPoisonTick(100u, timers) == 104u, "poison schedule gameTick + 4");

    // MR recovery stepping (0x0050a7d3..0x0050a80e): strictly `gameTick > nextMrTick`.
    std::int32_t mr = 18;
    std::uint32_t nextMrTick = 50u;
    require(!pe32StepMrRecoveryTick(mr, 20, 50u, nextMrTick, timers),
            "MR recovery requires gameTick > nextMrTick");
    require(mr == 18 && nextMrTick == 50u, "MR unchanged when gameTick == nextMrTick");
    require(pe32StepMrRecoveryTick(mr, 20, 51u, nextMrTick, timers),
            "MR recovery fires when gameTick > nextMrTick");
    require(mr == 19 && nextMrTick == 111u, "MR incremented and scheduled +60 (native MRDelay)");
    require(pe32StepMrRecoveryTick(mr, 20, 112u, nextMrTick, timers),
            "MR reaches baseMr");
    require(mr == 20 && nextMrTick == 172u, "MR reached baseMr");
    require(!pe32StepMrRecoveryTick(mr, 20, 200u, nextMrTick, timers),
            "MR does not exceed baseMr");

    // Speech box parse.
    const auto speech = parsePe32SpeechBoxConfigFromChaosCfg(retailCfg);
    require(speech == canonicalPe32SpeechBoxConfig(), "retail SPEECH_BOX parse");
    const auto speechDef = parsePe32SpeechBoxConfigFromChaosCfg("");
    require(speechDef == dataDefaultPe32SpeechBoxConfig(), "missing SPEECH_BOX .data defaults");
}

void testMeleePositionalModifierAndSpeechBoxPhysics() {
    const auto mods = canonicalPe32CombatModifiers();
    bool hasImpetus = true;
    // Higher ground (+62), rear flank octant 4 (+125), momentum 1001 (>1000 => 4*125 = +500).
    const std::int32_t total =
        pe32EvaluateMeleePositionalModifier(5, 3, 4u, hasImpetus, 1001, mods);
    require(!hasImpetus, "strike clears hasImpetus atomically");
    require(total == 62 + 125 + 500, "melee positional modifier high ground + backstab + 4x impetus");

    // Subsequent strike without impetus adds only height + facing (low ground -62, side octant 2 +25).
    const std::int32_t second =
        pe32EvaluateMeleePositionalModifier(2, 4, 2u, hasImpetus, 1001, mods);
    require(second == -62 + 25, "melee positional modifier low ground + flank without impetus");

    // Speech box 3-tier scroll physics (0x005745b0..0x00574617).
    const auto speech = canonicalPe32SpeechBoxConfig();
    // Tier 0: start=8, accel=6, max=64.
    require(pe32StepSpeechBoxSpeed(8, 200, 100, 0u, speech) == 14, "tier 0 accel");
    require(pe32StepSpeechBoxSpeed(62, 200, 100, 0u, speech) == 64, "tier 0 clamp at maxSpeed");
    require(pe32StepSpeechBoxSpeed(20, 50, 100, 0u, speech) == 14, "tier 0 decel inside brakingDist");
    require(pe32StepSpeechBoxSpeed(10, -40, 100, 0u, speech) == 8,
            "tier 0 decel with negative remaining clamps at startSpeed");
    // Tier 2: start=24, accel=12, max=256.
    require(pe32StepSpeechBoxSpeed(24, 500, 120, 2u, speech) == 36, "tier 2 accel");
    require(pe32StepSpeechBoxSpeed(250, 500, 120, 2u, speech) == 256, "tier 2 clamp max");

    // Exact 0x00574591..0x00574617 2D Chebyshev 8*speed braking threshold:
    // speed=20 => 8*speed=160. If |dx|<160 && |dy|<160 => decel; if either >=160 => accel.
    require(pe32StepSpeechBoxSpeed2D(20, 159, 100, 0, 0, 0u, speech) == 14,
            "2D Chebyshev decel when both |dx| and |dy| < 8*speed");
    require(pe32StepSpeechBoxSpeed2D(20, 160, 10, 0, 0, 0u, speech) == 26,
            "2D Chebyshev accel when |dx| >= 8*speed even if |dy| is small");
    require(pe32StepSpeechBoxSpeed2D(20, 10, 160, 0, 0, 0u, speech) == 26,
            "2D Chebyshev accel when |dy| >= 8*speed even if |dx| is small");
}

void testSpeechBoxTickScrollAndDismissFsm() {
    const auto cfg = canonicalPe32SpeechBoxConfig();

    // 1. Inactive gate (+0x21 == 0): no-op, frameCounter unchanged.
    {
        Pe32SpeechBoxState st{};
        st.active = false;
        st.frameCounter = 5;
        const auto r = pe32TickSpeechBoxScrollAndDismiss(st, 32, 32, cfg);
        require(!r.cameraMoved && !r.dismissed && !r.textScrolled && st.frameCounter == 5,
                "0x00574435 inactive speechbox must return immediately");
    }

    // 2. Camera pan loop with toroidal wrap, target-tile latch (+0xbe), and 2D speed ramp.
    {
        Pe32SpeechBoxState st{};
        st.active = true;
        st.curSubX = 10;
        st.curSubY = 64;
        st.curSubZ = 16;
        st.targetSubX = 32 * 32 - 10; // wrapped west across X=0 boundary (delta = -20)
        st.targetSubY = 64;
        st.targetSubZ = 16;
        st.speed = 12;
        st.speedTier = 0u;
        st.ray = Pe32Ray3D::init(st.curSubX, st.curSubY, st.curSubZ,
                                 st.targetSubX, st.targetSubY, st.targetSubZ,
                                 32, 32, 32);

        const auto r1 = pe32TickSpeechBoxScrollAndDismiss(st, 32, 32, cfg);
        require(r1.cameraMoved && r1.cameraStepsTaken == 12 && st.frameCounter == 1,
                "0x00574410 camera pan step 1");
        require(st.curSubX == 32 * 32 - 2 && st.enteredTargetTile,
                "0x005744c0 toroidal X wrap and +0xbe target-tile latch");
        // Distance to target is huge in unwrapped abs(1014-1022)=8 < 8*12=96 => decel 12-6=6 clamped to startSpeed 8.
        require(st.speed == 8, "0x005745dd deceleration clamps to startSpeed[0]=8");

        const auto r2 = pe32TickSpeechBoxScrollAndDismiss(st, 32, 32, cfg);
        require(r2.cameraMoved && st.curSubX == st.targetSubX && st.curSubY == st.targetSubY,
                "0x00574505 camera arrives at exact target sub-coordinates");
    }

    // 3. Target-tile overshoot exit break (+0xbe): moving past target tile breaks loop early.
    {
        Pe32SpeechBoxState st{};
        st.active = true;
        st.curSubX = 32 + 28; // inside target tile x=1 (32..63)
        st.curSubY = 64;
        st.curSubZ = 16;
        st.targetSubX = 32 + 20; // behind ray direction so ray exits tile 1 into tile 2
        st.targetSubY = 64;
        st.targetSubZ = 16;
        st.speed = 32;
        st.ray = Pe32Ray3D::init(st.curSubX, st.curSubY, st.curSubZ,
                                 st.curSubX + 64, st.curSubY, st.curSubZ,
                                 32, 32, 32);
        const auto r = pe32TickSpeechBoxScrollAndDismiss(st, 32, 32, cfg);
        require(st.enteredTargetTile && r.cameraStepsTaken < 32 && st.curSubX == 64,
                "0x00574578 exiting target tile after +0xbe latch breaks pan loop early");
    }

    // 4. skipScroll (+0x60) -> 2-frame text-scroll cadence [0x5f08f4], voice stop (+0xb9==0),
    //    readyToDismiss (+0x23), and dismissal (+0x22 -> state 2).
    {
        Pe32SpeechBoxState st{};
        st.active = true;
        st.skipScroll = true;
        st.curSubX = 0;
        st.targetSubX = 400; // not arrived, bypassed by +0x60
        st.voiceHandle = 7;
        st.keepVoiceOpen = false;
        st.scrollDelayCounter = 2;

        // Tick 1: 2 -> 1 (no scroll)
        auto r = pe32TickSpeechBoxScrollAndDismiss(st, 32, 32, cfg);
        require(!r.cameraMoved && !r.textScrolled && st.scrollDelayCounter == 1 && st.voiceHandle == 7,
                "0x00574648 delay 2->1 waits");
        // Tick 2: 1 -> 0 (no scroll)
        r = pe32TickSpeechBoxScrollAndDismiss(st, 32, 32, cfg);
        require(!r.textScrolled && st.scrollDelayCounter == 0 && st.voiceHandle == 7,
                "0x00574648 delay 1->0 waits");
        // Tick 3: prev==0 -> textScrolled, reset delay=2, stop voice since keepVoiceOpen==0.
        r = pe32TickSpeechBoxScrollAndDismiss(st, 32, 32, cfg,
                                              [](Pe32SpeechBoxState& s) { s.scrollComplete = 1; });
        require(r.textScrolled && r.voiceStopped && st.voiceHandle == -1 &&
                    st.scrollDelayCounter == 2 && !st.readyToDismiss,
                "0x00574659 text scroll fires, resets delay to 2, stops voice");
        // Tick 4: scrollComplete != 0 -> latches readyToDismiss (+0x23 = 1).
        r = pe32TickSpeechBoxScrollAndDismiss(st, 32, 32, cfg);
        require(r.becameReadyToDismiss && st.readyToDismiss,
                "0x00574698 scrollComplete latches +0x23 readyToDismiss");
        // Tick 5: closing (+0x22) -> dismisses and sets gameState = 2.
        st.closing = true;
        r = pe32TickSpeechBoxScrollAndDismiss(st, 32, 32, cfg);
        require(r.dismissed && !st.active && r.newGameState == 2,
                "0x0057461d closing dismisses speech box and sets gameState=2");
    }
}

void testEffectFacing16And8() {
    // 0x00487d60 Effect::UpdateFacing16
    std::uint32_t f16 = 9u;
    pe32UpdateEffectFacing16(100, 100, 100, 100, 64, 64, f16);
    require(f16 == 9u, "0x00487e56 zero delta must preserve existing facing16");

    // Cardinal axes: N=0 (dy<0), E=4 (dx>0), S=8 (dy>0), W=12 (dx<0)
    pe32UpdateEffectFacing16(100, 100, 100, 50, 64, 64, f16);
    require(f16 == 0u, "facing16 North");
    pe32UpdateEffectFacing16(100, 100, 150, 100, 64, 64, f16);
    require(f16 == 4u, "facing16 East");
    pe32UpdateEffectFacing16(100, 100, 100, 150, 64, 64, f16);
    require(f16 == 8u, "facing16 South");
    pe32UpdateEffectFacing16(100, 100, 50, 100, 64, 64, f16);
    require(f16 == 12u, "facing16 West");

    // Diagonals (45 deg): NE=2, SE=6, SW=10, NW=14
    pe32UpdateEffectFacing16(100, 100, 200, 0, 64, 64, f16);
    require(f16 == 2u, "facing16 NE");
    pe32UpdateEffectFacing16(100, 100, 200, 200, 64, 64, f16);
    require(f16 == 6u, "facing16 SE");
    pe32UpdateEffectFacing16(100, 100, 0, 200, 64, 64, f16);
    require(f16 == 10u, "facing16 SW");
    pe32UpdateEffectFacing16(100, 100, 0, 0, 64, 64, f16);
    require(f16 == 14u, "facing16 NW");

    // Non-uniform 16-way buckets in NE quadrant (dx>0, dy<0): {12, 38, 52, 78, 90}
    // atan(10/100)*57.295 = 5 deg (<12 -> 4), atan(40/100)*57.295 = 21 deg (<38 -> 3),
    // atan(100/100)*57.295 = 45 deg (<52 -> 2), atan(200/100)*57.295 = 63 deg (<78 -> 1),
    // atan(1000/100)*57.295 = 84 deg (<=90 -> 0).
    pe32UpdateEffectFacing16(0, 1000, 100, 990, 64, 64, f16);
    require(f16 == 4u, "facing16 NE <12 deg bucket");
    pe32UpdateEffectFacing16(0, 1000, 100, 960, 64, 64, f16);
    require(f16 == 3u, "facing16 NE [12,38) deg bucket");
    pe32UpdateEffectFacing16(0, 1000, 100, 800, 64, 64, f16);
    require(f16 == 1u, "facing16 NE [52,78) deg bucket");
    pe32UpdateEffectFacing16(0, 1000, 100, 0, 64, 64, f16);
    require(f16 == 0u, "facing16 NE [78,90] deg bucket");

    // Modulo-16 wrap: NW near North (dx<0, dy<0, deg=5 -> 90-5=85 -> base=0; wait: near West dx=-100, dy=-10 -> deg=5 -> 90-5=85 -> base=0 + 12 = 12; near North dx=-10, dy=-100 -> deg=84 -> 90-84=6 -> base=4 + 12 = 16 -> wraps to 0!)
    pe32UpdateEffectFacing16(1000, 1000, 990, 900, 64, 64, f16);
    require(f16 == 0u, "0x00487ffc facing16 modulo-16 wrap (4+12=16 -> 0)");

    // Toroidal wrap on 16x16 map (wSub = 512): start=10, end=502 -> wrapped dx=-20 -> West (12)
    pe32UpdateEffectFacing16(10, 100, 502, 100, 16, 16, f16);
    require(f16 == 12u, "0x00487df2 facing16 toroidal X wrap");

    // 0x00488010 Effect::ComputeFacing8
    require(pe32ComputeEffectFacing8(100, 100, 100, 100, 64, 64) == 0u,
            "0x00488103 facing8 zero delta returns 0");
    require(pe32ComputeEffectFacing8(100, 100, 100, 50, 64, 64) == 0u, "facing8 N");
    require(pe32ComputeEffectFacing8(100, 100, 200, 0, 64, 64) == 1u, "facing8 NE");
    require(pe32ComputeEffectFacing8(100, 100, 150, 100, 64, 64) == 2u, "facing8 E");
    require(pe32ComputeEffectFacing8(100, 100, 200, 200, 64, 64) == 3u, "facing8 SE");
    require(pe32ComputeEffectFacing8(100, 100, 100, 150, 64, 64) == 4u, "facing8 S");
    require(pe32ComputeEffectFacing8(100, 100, 0, 200, 64, 64) == 5u, "facing8 SW");
    require(pe32ComputeEffectFacing8(100, 100, 50, 100, 64, 64) == 6u, "facing8 W");
    require(pe32ComputeEffectFacing8(100, 100, 0, 0, 64, 64) == 7u, "facing8 NW");
    // Modulo-8 wrap: NW near North (dx=-10, dy=-100 -> deg=84 -> 90-84=6 < 23 -> base=2 + 6 = 8 -> wraps to 0!)
    require(pe32ComputeEffectFacing8(1000, 1000, 990, 900, 64, 64) == 0u,
            "0x00488241 facing8 modulo-8 wrap (2+6=8 -> 0)");
    // Toroidal wrap on 16x16 map (wSub = 512): start=502, end=10 -> wrapped dx=+20 -> East (2)
    require(pe32ComputeEffectFacing8(502, 100, 10, 100, 16, 16) == 2u,
            "0x0048809b facing8 toroidal X wrap");
}

} // namespace

int main() try {
    testTruncDiv2AndToroidalWrap();
    testIsoProjectionAllFourRotations();
    testWaterDrowningSwitch();
    testRecoveryTimersAndMrClampQuirk();
    testMeleePositionalModifierAndSpeechBoxPhysics();
    testSpeechBoxTickScrollAndDismissFsm();
    testEffectFacing16And8();
    std::cout << "pe32-iso-drowning-speech-test: all checks passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "pe32-iso-drowning-speech-test failed: " << e.what() << '\n';
    return 1;
}
