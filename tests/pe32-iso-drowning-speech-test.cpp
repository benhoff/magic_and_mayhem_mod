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
    require(timers.mrDelay == 25, "retail MRDelay = 60 clamped to 25");
    require(timers.alignDrift == 128, "retail AlignDrift = 128");
    require(timers == canonicalPe32RecoveryTimersConfig(), "retail recovery timers match canonical");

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
    require(mr == 19 && nextMrTick == 76u, "MR incremented and scheduled +25");
    require(pe32StepMrRecoveryTick(mr, 20, 77u, nextMrTick, timers),
            "MR reaches baseMr");
    require(mr == 20 && nextMrTick == 102u, "MR reached baseMr");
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
}

} // namespace

int main() try {
    testTruncDiv2AndToroidalWrap();
    testIsoProjectionAllFourRotations();
    testWaterDrowningSwitch();
    testRecoveryTimersAndMrClampQuirk();
    testMeleePositionalModifierAndSpeechBoxPhysics();
    std::cout << "pe32-iso-drowning-speech-test: all checks passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "pe32-iso-drowning-speech-test failed: " << e.what() << '\n';
    return 1;
}
