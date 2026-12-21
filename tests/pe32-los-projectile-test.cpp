#include "simulation/pe32_los_projectile.hpp"

#include <cstdlib>
#include <iostream>

using namespace mnm::game;

namespace {

int gFailures = 0;

void expectEq(std::int32_t actual, std::int32_t expected, const char* label) {
    if (actual != expected) {
        std::cerr << "FAIL " << label << ": got " << actual << ", expected " << expected << "\n";
        ++gFailures;
    }
}

void expectTrue(bool cond, const char* label) {
    if (!cond) {
        std::cerr << "FAIL " << label << ": expected true\n";
        ++gFailures;
    }
}

void testRangeChecksAndToroidalSeams() {
    // 3 tiles across 64-wide map seam: x=1 to x=62 -> dx=3.
    const auto rSeam = pe32CheckTileRange3D({1, 0, 0}, {62, 0, 0}, 3, 64, 64);
    expectTrue(rSeam.withinRange, "tile_range_seam_in");
    expectEq(rSeam.distTiles, 3, "tile_range_seam_dist");

    // Vertical Z has half weight (<<4 vs <<5): dz=4 tiles => 2 tile-equivalents.
    const auto rVert = pe32CheckTileRange3D({10, 10, 0}, {10, 10, 4}, 2, 64, 64);
    expectTrue(rVert.withinRange, "tile_range_z_half_weight");
    expectEq(rVert.distTiles, 2, "tile_range_z_dist");

    // Sub-tile check is strict '<' (0x004e148d setl).
    expectTrue(pe32IsWithinSubTileRange3D({0, 0, 0}, {30, 40, 0}, 51, 64, 64), "subtile_50_lt_51");
    expectTrue(!pe32IsWithinSubTileRange3D({0, 0, 0}, {30, 40, 0}, 50, 64, 64), "subtile_50_not_lt_50");
}

void testVoxelMaskAndCreatureHitbox() {
    Pe32VoxelMask32 mask{};
    mask[2 * 8 + 5] = 0x10u; // vx=3 (0x80>>3), vy=5, vz=2
    expectTrue(pe32IsTerrainVoxelSolid(mask, 3, 5, 2), "voxel_3_5_2_solid");
    expectTrue(!pe32IsTerrainVoxelSolid(mask, 4, 5, 2), "voxel_4_5_2_empty");

    const auto smallHb = Pe32CreatureHitbox::init(2, false);
    expectTrue(smallHb.contains(16, 16, 10), "small_hb_center");
    expectTrue(!smallHb.contains(0, 0, 10), "small_hb_corner");
    expectTrue(!smallHb.contains(16, 16, 32), "small_hb_above_height");

    const auto bigHb = Pe32CreatureHitbox::init(3, true);
    expectTrue(bigHb.contains(8, 8, 47), "big_hb_inside");
    expectTrue(!bigHb.contains(4, 8, 10), "big_hb_margin_col1");
    expectTrue(!bigHb.contains(8, 8, 48), "big_hb_above_height");
}

void testLosRaymarchWallAndMagicMistBlinding() {
    const auto openWorld = [](std::int32_t, std::int32_t, std::int32_t, std::int32_t, std::int32_t, std::int32_t) {
        return false;
    };
    expectTrue(pe32TraceLineOfSightQuarterSub({16, 16, 16}, {112, 16, 16}, 256, 64, 64, openWorld),
               "los_clear_3tiles");

    const auto wallAtX2 = [](std::int32_t tx, std::int32_t ty, std::int32_t tz, std::int32_t, std::int32_t, std::int32_t) {
        return tx == 2 && ty == 0 && tz == 1;
    };
    expectTrue(!pe32TraceLineOfSightQuarterSub({16, 16, 16}, {112, 16, 16}, 256, 64, 64, wallAtX2),
               "los_blocked_by_wall");

    // Two tiles of Magic Mist add 2 * 100 = 200 to dist, exceeding budget 128 and blinding LOS!
    const auto mistAtX12 = [](std::int32_t tx, std::int32_t, std::int32_t) {
        return tx == 1 || tx == 2;
    };
    expectTrue(!pe32TraceLineOfSightQuarterSub(
                   {16, 16, 16}, {112, 16, 16}, 256, 64, 64, openWorld, mistAtX12, false),
               "los_blinded_by_magic_mist");
    expectTrue(pe32TraceLineOfSightQuarterSub(
                   {16, 16, 16}, {112, 16, 16}, 256, 64, 64, openWorld, mistAtX12, true),
               "los_ignore_mist_clears");
}

void testBallisticArcAndLinearSweep() {
    // Exact 0x00489080 parabolic trajectory (g=0.969f, pitchScale=8/pi).
    const auto s1 = pe32EvalBallisticArcStep({100, 200, 32}, 10.0f, 0.0f, 12.0f, 1, 16);
    expectEq(s1.nextSubPos.x, 110, "arc_t1_x");
    expectEq(s1.nextSubPos.y, 200, "arc_t1_y");
    expectEq(s1.nextSubPos.z, 43, "arc_t1_z");
    expectTrue(s1.pitchFrame < 2, "arc_t1_ascending");
    expectTrue(!s1.outOfZBounds, "arc_t1_in_z");

    const auto s12 = pe32EvalBallisticArcStep({100, 200, 32}, 10.0f, 0.0f, 12.0f, 12, 16);
    expectEq(s12.nextSubPos.z, 106, "arc_t12_apex_z");
    expectEq(s12.pitchFrame, 2, "arc_t12_level_pitch");

    const auto s25 = pe32EvalBallisticArcStep({100, 200, 32}, 10.0f, 0.0f, 12.0f, 25, 16);
    expectEq(s25.nextSubPos.z, 29, "arc_t25_desc_z");
    expectTrue(s25.pitchFrame > 2, "arc_t25_descending");

    // Linear projectile sweep: hits target hitbox, skips caster, skips species 0x1b.
    const Pe32ProjectileTarget targets[3] = {
        {7, 1, {0, 0, 0}, Pe32CreatureHitbox::init(2, false)},     // caster
        {8, 0x1b, {32, 0, 0}, Pe32CreatureHitbox::init(2, false)}, // species 0x1b skipped
        {9, 2, {64, 0, 0}, Pe32CreatureHitbox::init(2, false)},    // valid hostile
    };
    const auto openWorld = [](std::int32_t, std::int32_t, std::int32_t, std::int32_t, std::int32_t, std::int32_t) {
        return false;
    };
    const auto hitRes = pe32SweepLinearProjectileSegment(
        {16, 16, 10}, {112, 16, 10}, 128, 71, 7, 256, 0, 64, 64, 16, openWorld, targets, 3);
    expectEq(static_cast<std::int32_t>(hitRes.outcome),
             static_cast<std::int32_t>(Pe32ProjectileOutcome::HitCreature),
             "sweep_hits_creature");
    expectEq(hitRes.hitCreatureId, 9, "sweep_hits_target_9");

    // SPELL_68 (0x44) skips creature collision and reaches target tile in flight.
    const auto skipRes = pe32SweepLinearProjectileSegment(
        {16, 16, 10}, {112, 16, 10}, 128, 0x44, 7, 256, 0, 64, 64, 16, openWorld, targets, 3);
    expectEq(static_cast<std::int32_t>(skipRes.outcome),
             static_cast<std::int32_t>(Pe32ProjectileOutcome::InFlight),
             "sweep_spell68_skips_creatures");

    // Creature projectile PE32 effect-type & ballistic classification.
    expectEq(static_cast<std::int32_t>(pe32CreatureProjectileEffectType(93u)), 4, "spell93_directthrow");
    expectEq(static_cast<std::int32_t>(pe32CreatureProjectileEffectType(94u)), 5, "spell94_indirectthrow");
    expectEq(static_cast<std::int32_t>(pe32CreatureProjectileEffectType(95u)), 4, "spell95_directthrow");
    expectEq(static_cast<std::int32_t>(pe32CreatureProjectileEffectType(96u)), 5, "spell96_indirectthrow");
    expectEq(static_cast<std::int32_t>(pe32CreatureProjectileEffectType(97u)), 34, "spell97_gaze");
    expectEq(static_cast<std::int32_t>(pe32CreatureProjectileEffectType(98u)), 4, "spell98_directthrow");
    expectEq(static_cast<std::int32_t>(pe32CreatureProjectileEffectType(99u)), 2, "spell99_exploding");
    expectEq(static_cast<std::int32_t>(pe32CreatureProjectileEffectType(100u)), 46, "spell100_bolt");
    expectTrue(pe32IsBallisticCreatureSpell(93u), "spell93_ballistic");
    expectTrue(pe32IsBallisticCreatureSpell(94u), "spell94_ballistic");
    expectTrue(!pe32IsBallisticCreatureSpell(99u), "spell99_linear");

    // Exact 0x004e1db0 parabolic throw solver:
    // 1. Stone (speed=16) over 5 tiles (160 sub-units) in open air arcs upward then falls into ground on miss.
    const auto stoneOpen = pe32SolveBallisticThrowVelocity(
        {32, 32, 32}, {192, 32, 32}, 16, 64, 64, 16, openWorld, true);
    expectTrue(stoneOpen.clear, "stone_open_clear");
    expectTrue(stoneOpen.vx > 0.0f, "stone_open_vx_pos");
    expectTrue(stoneOpen.vz > 2.0f, "stone_open_vz_upward");
    expectTrue(stoneOpen.apexHeight > 32, "stone_open_apex_above_start");
    const auto stoneMid = pe32EvalBallisticArcStep({32, 32, 32}, stoneOpen.vx, stoneOpen.vy, stoneOpen.vz, 5, 16);
    expectTrue(stoneMid.nextSubPos.z > 32, "stone_rises_midflight");
    const auto stonePast = pe32EvalBallisticArcStep({32, 32, 32}, stoneOpen.vx, stoneOpen.vy, stoneOpen.vz, 16, 16);
    expectTrue(stonePast.nextSubPos.z < 16, "stone_drops_into_ground_past_target");

    // 2. Stone lobs higher over a 2-tile solid wall at x=3 between x=1 and x=5.
    const auto midWall = [](std::int32_t tx, std::int32_t ty, std::int32_t tz,
                            std::int32_t, std::int32_t, std::int32_t) {
        return tx == 3 && ty == 1 && tz >= 1 && tz <= 3;
    };
    const auto stoneLob = pe32SolveBallisticThrowVelocity(
        {48, 48, 24}, {176, 48, 24}, 16, 64, 64, 16, midWall, true);
    expectTrue(stoneLob.clear, "stone_lobs_over_wall");
    expectTrue(stoneLob.apexHeight > 60, "stone_lob_clears_wall_top");
    expectTrue(stoneLob.vz > stoneOpen.vz, "stone_lob_steeper_than_open");

    // 3. Arrow (speed=28) over the same 5 tiles is flatter and faster than Stone (speed=16).
    const auto arrowOpen = pe32SolveBallisticThrowVelocity(
        {32, 32, 32}, {192, 32, 32}, 28, 64, 64, 16, openWorld, true);
    expectTrue(arrowOpen.clear, "arrow_open_clear");
    expectTrue(arrowOpen.vx > stoneOpen.vx, "arrow_faster_horiz_than_stone");
    expectTrue(arrowOpen.vz < stoneOpen.vz, "arrow_flatter_than_stone");

    // 4. Target far beyond Stone ballistic reach (15 tiles = 480 sub-units) is unreachable.
    const auto stoneTooFar = pe32SolveBallisticThrowVelocity(
        {32, 32, 32}, {512, 32, 32}, 16, 64, 64, 16, openWorld, true);
    expectTrue(!stoneTooFar.clear, "stone_15_tiles_unreachable");
}

void testSplashBlastRadiusAndToroidalKnockback() {
    // Blast at tile (1, 10, 2), target at tile (63, 12, 2) on 64x64 map -> dx=-2, dy=+2.
    const auto kb = pe32EvaluateSplashKnockback({1, 10, 2}, {63, 12, 2}, 4, 2, 64, 64);
    expectTrue(kb.affected, "splash_in_radius");
    expectEq(kb.knockbackDx, -2, "splash_torus_kb_dx");
    expectEq(kb.knockbackDy, 2, "splash_torus_kb_dy");

    const auto miss = pe32EvaluateSplashKnockback({1, 10, 2}, {10, 10, 2}, 4, 2, 64, 64);
    expectTrue(!miss.affected, "splash_outside_radius");

    expectEq(static_cast<std::int32_t>(kPe32NeighborOffsets27.size()), 27, "neighbor27_size");
}

} // namespace

int main() {
    testRangeChecksAndToroidalSeams();
    testVoxelMaskAndCreatureHitbox();
    testLosRaymarchWallAndMagicMistBlinding();
    testBallisticArcAndLinearSweep();
    testSplashBlastRadiusAndToroidalKnockback();
    if (gFailures != 0) {
        std::cerr << gFailures << " failure(s)\n";
        return EXIT_FAILURE;
    }
    std::cout << "pe32-los-projectile-test: PASS\n";
    return EXIT_SUCCESS;
}
