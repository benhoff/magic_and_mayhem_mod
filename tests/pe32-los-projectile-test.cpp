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
