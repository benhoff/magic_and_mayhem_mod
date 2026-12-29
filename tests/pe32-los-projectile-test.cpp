#include "simulation/pe32_los_projectile.hpp"

#include <cmath>
#include <cstdlib>
#include <cstring>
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

void testRangedKiteSelection50b650() {
    // Exact 0x005e50a0 retreat offset table layout.
    expectEq(static_cast<std::int32_t>(kPe32RetreatOffsets27.size()), 27, "retreat27_size");
    expectTrue(kPe32RetreatOffsets27[0] == Pe32IntVec3{0, 0, 0}, "retreat27_0");
    expectTrue(kPe32RetreatOffsets27[1] == Pe32IntVec3{0, -1, 0}, "retreat27_1");
    expectTrue(kPe32RetreatOffsets27[9] == Pe32IntVec3{0, 0, 1}, "retreat27_9");
    expectTrue(kPe32RetreatOffsets27[18] == Pe32IntVec3{0, 0, -1}, "retreat27_18");

    // Exact 0x004eac10 3D distance: 2*max + mid + min (with toroidal XY wrap).
    expectEq(pe32CreatureDistance3D({10, 10, 2}, {13, 12, 3}, 64, 64), 2 * 3 + 2 + 1, "dist3d_basic");
    expectEq(pe32CreatureDistance3D({1, 10, 2}, {63, 10, 2}, 64, 64), 4, "dist3d_torus_seam");

    // Exact 0x004eacc0 8-way facing direction from toroidal delta.
    expectEq(static_cast<std::int32_t>(pe32DirectionFromDelta(0, -1)), 0, "dir_N");
    expectEq(static_cast<std::int32_t>(pe32DirectionFromDelta(1, -1)), 1, "dir_NE");
    expectEq(static_cast<std::int32_t>(pe32DirectionFromDelta(1, 0)), 2, "dir_E");
    expectEq(static_cast<std::int32_t>(pe32DirectionFromDelta(1, 1)), 3, "dir_SE");
    expectEq(static_cast<std::int32_t>(pe32DirectionFromDelta(0, 1)), 4, "dir_S");
    expectEq(static_cast<std::int32_t>(pe32DirectionFromDelta(-1, 1)), 5, "dir_SW");
    expectEq(static_cast<std::int32_t>(pe32DirectionFromDelta(-1, 0)), 6, "dir_W");
    expectEq(static_cast<std::int32_t>(pe32DirectionFromDelta(-1, -1)), 7, "dir_NW");

    // Exact 0x0050b9ca..0x0050ba3d step-cost divisor (2 for 1-axis, 3 for 2-axis, 4 for 3-axis).
    expectEq(pe32RangedKiteStepScore(8, 6, {-1, 0, 0}), 10, "score_1axis");
    expectEq(pe32RangedKiteStepScore(9, 6, {-1, -1, 0}), 10, "score_2axis");
    expectEq(pe32RangedKiteStepScore(9, 6, {-1, -1, 1}), 7, "score_3axis");

    // 1. Multi-enemy min-distance scan: shooter at (10,10,2), target east at (13,10,2),
    // second visible hostile west at (7,10,2). Stepping west moves closer to enemy 2,
    // so 0x0050b650 must step north/south (first best in table order is N = (10,9,2) or
    // NE/NW; check dist increases strictly above curMinDist=6).
    Pe32RangedKiteInput in{};
    in.selfTile = {10, 10, 2};
    in.targetTile = {13, 10, 2};
    in.targetAimSub = {13 * 32 + 16, 10 * 32 + 16, 2 * 16 + 8};
    in.selfAimXY = 16;
    in.selfAimZ = 8;
    in.fireRangeTiles = 8;
    in.rangedSpellId = 94u; // Stone (ballistic branch 93..96)
    in.mapWidthTiles = 64;
    in.mapHeightTiles = 64;
    in.mapDepthTiles = 8;

    const Pe32IntVec3 flankedHostiles[2] = {{13, 10, 2}, {7, 10, 2}};
    const auto planarOnly = [](Pe32IntVec3 cand) { return cand.z == 2; };
    const auto alwaysClear = [](Pe32IntVec3, Pe32IntVec3, std::uint32_t, bool) { return true; };
    const auto flankRes = pe32SelectRangedKiteStep(in, flankedHostiles, 2, planarOnly, alwaysClear);
    expectTrue(flankRes.found, "kite_flanked_found");
    expectEq(flankRes.currentMinEnemyDist, 6, "kite_flanked_cur_min");
    expectTrue(flankRes.bestMinEnemyDist > flankRes.currentMinEnemyDist, "kite_flanked_improves_min");
    expectEq(flankRes.destination.x, 10, "kite_flanked_avoids_west_enemy");
    expectEq(flankRes.destination.y, 9, "kite_flanked_picks_north_first_tie");

    // 2. Exact 0x005e50a0 tie-breaking order:
    // Enemy east at (13,10,2): SW (9,11,2) [idx=6] gives dist 9 (+3, 2-axis -> score=10),
    // W (9,10,2) [idx=7] gives dist 8 (+2, 1-axis -> score=10), NW (9,9,2) [idx=8] gives score=10.
    // Earlier offset in 0x005e50a0 wins ties -> idx=6 SW (9,11,2); if SW loses LOS, falls back to idx=7 W (9,10,2).
    const Pe32IntVec3 singleHostile[1] = {{13, 10, 2}};
    const auto singleRes = pe32SelectRangedKiteStep(in, singleHostile, 1, planarOnly, alwaysClear);
    expectTrue(singleRes.found, "kite_single_found");
    expectEq(singleRes.offsetIndex, 6, "kite_single_idx6_sw");
    expectTrue(singleRes.destination == Pe32IntVec3{9, 11, 2}, "kite_single_prefers_sw_table_order");

    const auto losBlockedSw = [](Pe32IntVec3 cand, Pe32IntVec3, std::uint32_t, bool) {
        return !(cand == Pe32IntVec3{9, 11, 2});
    };
    const auto losRes = pe32SelectRangedKiteStep(in, singleHostile, 1, planarOnly, losBlockedSw);
    expectTrue(losRes.found, "kite_los_fallback_found");
    expectEq(losRes.offsetIndex, 7, "kite_los_fallback_idx7_w");
    expectTrue(losRes.destination == Pe32IntVec3{9, 10, 2}, "kite_los_fallback_picks_west");

    // Enemy south at (10,13,2): N (10,9,2) [idx=1] gives dist 8 (+2, 1-axis -> score=10),
    // beating NE (11,9,2) [idx=2] (score=10) by table order.
    auto southIn = in;
    southIn.targetTile = {10, 13, 2};
    southIn.targetAimSub = {10 * 32 + 16, 13 * 32 + 16, 2 * 16 + 8};
    const Pe32IntVec3 southHostile[1] = {{10, 13, 2}};
    const auto southRes = pe32SelectRangedKiteStep(southIn, southHostile, 1, planarOnly, alwaysClear);
    expectTrue(southRes.found, "kite_south_found");
    expectEq(southRes.offsetIndex, 1, "kite_south_idx1_n");
    expectTrue(southRes.destination == Pe32IntVec3{10, 9, 2}, "kite_south_picks_north");

    // 3. Ballistic range gate (0x004e1400): FireRange=4 (128 sub-units) rejects stepping
    // from 3 tiles away to 4 tiles away (128 is NOT strictly < 128), forcing a side-step!
    auto shortRangeIn = in;
    shortRangeIn.fireRangeTiles = 4;
    const auto rangeRes = pe32SelectRangedKiteStep(shortRangeIn, singleHostile, 1, planarOnly, alwaysClear);
    expectTrue(rangeRes.found, "kite_range_gate_found");
    expectTrue(!(rangeRes.destination == Pe32IntVec3{9, 10, 2}), "kite_range_gate_rejects_out_of_range_west");
    expectTrue(rangeRes.destination == Pe32IntVec3{10, 9, 2}, "kite_range_gate_picks_in_range_north");

    // 4. 3D vertical step & z <= 0 guard: at z=1 with planar steps blocked, cannot step to z=0,
    // must step up to z=2.
    auto lowZIn = in;
    lowZIn.selfTile = {10, 10, 1};
    lowZIn.targetTile = {13, 10, 1};
    lowZIn.targetAimSub = {13 * 32 + 16, 10 * 32 + 16, 1 * 16 + 8};
    const Pe32IntVec3 lowHostile[1] = {{13, 10, 1}};
    const auto onlyVertical = [](Pe32IntVec3 cand) { return cand.z != 1; };
    const auto vertRes = pe32SelectRangedKiteStep(lowZIn, lowHostile, 1, onlyVertical, alwaysClear);
    expectTrue(vertRes.found, "kite_3d_vertical_found");
    expectEq(vertRes.destination.z, 2, "kite_3d_avoids_z0_picks_z2");

    // 5. Enemies beyond distance 20 are ignored -> curMinDist=20 -> no strict improvement.
    const Pe32IntVec3 farHostile[1] = {{25, 10, 2}}; // dist = 30 > 20
    const auto farRes = pe32SelectRangedKiteStep(in, farHostile, 1, planarOnly, alwaysClear);
    expectTrue(!farRes.found, "kite_ignores_enemies_beyond_20");
    expectEq(farRes.currentMinEnemyDist, 20, "kite_far_cur_min_capped_20");
}

void testConePushback4f6390() {
    const auto noWall = [](std::int32_t, std::int32_t, std::int32_t) { return false; };
    const auto anyMove = [](Pe32IntVec3) { return true; };

    // 1. Open forward push along +X: src=(8,10,2), dir=(1,0,0), target=(10,10,2) -> (11,10,2).
    Pe32ConePushbackInput in{};
    in.srcTile = {8, 10, 2};
    in.dirTiles = {1, 0, 0};
    in.maxRangeTiles = 10;
    in.footprintWidth = 1;
    in.footprintHeight = 2;
    in.targetTile = {10, 10, 2};
    in.mapWidthTiles = 64;
    in.mapHeightTiles = 64;
    in.mapDepthTiles = 8;
    const auto openRes = pe32FindConePushbackTile(in, noWall, anyMove);
    expectTrue(openRes.found, "push_open_found");
    expectTrue(openRes.destination == Pe32IntVec3{11, 10, 2}, "push_open_dest_east");

    // 2. 60-degree cone gate rejects perpendicular and rear targets.
    auto perpIn = in;
    perpIn.targetTile = {8, 13, 2};
    expectTrue(!pe32FindConePushbackTile(perpIn, noWall, anyMove).found, "push_cone_rejects_perp");
    auto rearIn = in;
    rearIn.targetTile = {6, 10, 2};
    expectTrue(!pe32FindConePushbackTile(rearIn, noWall, anyMove).found, "push_cone_rejects_rear");

    // 3. Range gate rejects target beyond maxRangeTiles.
    auto farIn = in;
    farIn.maxRangeTiles = 1;
    expectTrue(!pe32FindConePushbackTile(farIn, noWall, anyMove).found, "push_range_rejects_far");

    // 4. Solid wall between src and target blocks DDA ray across full footprint height.
    const auto wallAtX9 = [](std::int32_t tx, std::int32_t ty, std::int32_t tz) {
        return tx == 9 && ty == 10 && tz >= 0 && tz <= 7;
    };
    expectTrue(!pe32FindConePushbackTile(in, wallAtX9, anyMove).found, "push_wall_blocks_ray");

    // 5. Elevation fallback probes z, then z-1, then z+1 when level step is blocked.
    const auto onlyDown = [](Pe32IntVec3 cand) { return cand == Pe32IntVec3{11, 10, 1}; };
    const auto downRes = pe32FindConePushbackTile(in, noWall, onlyDown);
    expectTrue(downRes.found && downRes.destination == Pe32IntVec3{11, 10, 1}, "push_fallback_z_minus_1");

    const auto onlyUp = [](Pe32IntVec3 cand) { return cand == Pe32IntVec3{11, 10, 3}; };
    const auto upRes = pe32FindConePushbackTile(in, noWall, onlyUp);
    expectTrue(upRes.found && upRes.destination == Pe32IntVec3{11, 10, 3}, "push_fallback_z_plus_1");

    // 6. Tornado pushback table helper (0x00492f73..0x00492fb1 -> 0x005dfe58 / 0x005dfe98).
    // Vortex at (10,10,2), victim at (12,10,2): delta = vortex - victim = (-2,0) -> dir 6 (W),
    // srcOff = (+2,0) -> src (14,10,2), pushDir = (-1,0), maxRangeTiles = 3 -> pulls inward to (11,10,2).
    const auto tIn = pe32MakeTornadoPushbackInput({10, 10, 2}, {12, 10, 2}, 1, 2, 64, 64, 8);
    expectTrue(tIn.srcTile == Pe32IntVec3{14, 10, 2}, "tornado_src_behind_victim");
    expectTrue(tIn.dirTiles == Pe32IntVec3{-1, 0, 0}, "tornado_dir_inward_west");
    expectEq(tIn.maxRangeTiles, 3, "tornado_max_range_3");
    const auto tRes = pe32FindConePushbackTile(tIn, noWall, anyMove);
    expectTrue(tRes.found && tRes.destination == Pe32IntVec3{11, 10, 2}, "tornado_pulls_inward_west");
}

void testVoxelRicochet4f6ae0And48ee40() {
    // 1. Flat vertical wall at subX >= 160: incoming (+32, +16, 0) reflects to (-32, +16, 0).
    const auto verticalWall = [](std::int32_t sx, std::int32_t, std::int32_t) { return sx >= 160; };
    const auto vRefl = pe32ReflectVelocityOnVoxels(
        {160, 100, 32}, 1.0f, 32.0f, 16.0f, 0.0f, 64, 64, 16, verticalWall);
    expectTrue(vRefl.reflected, "ricochet_vert_reflected");
    expectTrue(vRefl.surfaceNeighborCount >= 2, "ricochet_vert_surface_neighbors");
    expectTrue(vRefl.vx < -31.5f && vRefl.vx > -32.5f, "ricochet_vert_vx_flipped");
    expectTrue(vRefl.vy > 15.5f && vRefl.vy < 16.5f, "ricochet_vert_vy_preserved");
    expectTrue(vRefl.vz > -0.5f && vRefl.vz < 0.5f, "ricochet_vert_vz_zero");

    // 2. Flat floor at subZ < 32: incoming (+24, 0, -16) reflects upward to (+24, 0, +16).
    const auto flatFloor = [](std::int32_t, std::int32_t, std::int32_t sz) { return sz < 32; };
    const auto fRefl = pe32ReflectVelocityOnVoxels(
        {100, 100, 28}, 1.0f, 24.0f, 0.0f, -16.0f, 64, 64, 16, flatFloor);
    expectTrue(fRefl.reflected, "ricochet_floor_reflected");
    expectTrue(fRefl.surfaceNeighborCount >= 2, "ricochet_floor_surface_neighbors");
    expectTrue(fRefl.vx > 23.5f && fRefl.vx < 24.5f, "ricochet_floor_vx_preserved");
    expectTrue(fRefl.vz > 15.5f && fRefl.vz < 16.5f, "ricochet_floor_vz_flipped");

    // 3. Isolated single voxel (0 exposed neighbors): reverses velocity scaled by restitution.
    const auto singleVoxel = [](std::int32_t sx, std::int32_t sy, std::int32_t sz) {
        return (sx & ~3) == 160 && (sy & ~3) == 100 && (sz & ~3) == 32;
    };
    const auto isoRefl = pe32ReflectVelocityOnVoxels(
        {160, 100, 32}, 0.5f, 20.0f, 0.0f, 0.0f, 64, 64, 16, singleVoxel);
    expectTrue(isoRefl.reflected, "ricochet_iso_reflected");
    expectEq(isoRefl.surfaceNeighborCount, 0, "ricochet_iso_zero_neighbors");
    expectTrue(isoRefl.vx < -9.5f && isoRefl.vx > -10.5f, "ricochet_iso_restitution_half");

    // 4. Exact 0x0048ee40 trajectory rebuilder: bounces off vertical wall and clamps Z bounds.
    const auto traj = pe32ComputeRicochetTrajectory(
        {156, 100, 32}, {160, 100, 32}, {96, 68, 32}, {160, 100, 32}, 64, 64, 16, verticalWall, 1.0f);
    expectTrue(traj.reflected, "ricochet_traj_reflected");
    expectTrue(traj.nextStartSub == Pe32IntVec3{156, 100, 32}, "ricochet_traj_start_prev_open");
    // Exact Chaos.exe 0x0048f066..0x0048f0b9 adds prevOpenSub.x (156) in floating-point
    // before _ftol truncation: 156 + (-64.000008) = 91.999992 -> 91.
    expectEq(traj.nextTargetSub.x, 91, "ricochet_traj_target_x_reflected");
    expectEq(traj.nextTargetSub.y, 132, "ricochet_traj_target_y_continues");
    expectEq(traj.nextTargetSub.z, 32, "ricochet_traj_target_z_level");

    // Steep downward bounce clamps nextTargetSub.z to [0, mapDSub - 1].
    const auto ceilingWall = [](std::int32_t, std::int32_t, std::int32_t sz) { return sz >= 60; };
    const auto clampTraj = pe32ComputeRicochetTrajectory(
        {100, 100, 56}, {100, 100, 60}, {100, 100, 0}, {100, 100, 80}, 64, 64, 4, ceilingWall, 1.0f);
    expectTrue(clampTraj.reflected, "ricochet_ceiling_reflected");
    expectEq(clampTraj.nextTargetSub.z, 0, "ricochet_ceiling_clamps_z_to_0");

    // 5. Exact Chaos.exe 0x004f750c..0x004f7516 x87 intermediate precision:
    // Flat vertical wall at subX >= 1480 with prevOpenSub=(1474,1152,113) walks to
    // o=(1476,1152,112), solid=(1480,1156,112), giving count=8, nx=-704 (nLenSq=495616).
    // With incoming (+96, +70, 0), factor32 = float(192 / 704) = 0.272727280855f;
    // x87 evaluates -704 * factor32 + 96 = -96.00000572 -> -96.0000076f so
    // trunc(1474 + vx) = 1377 (whereas SSE2 float32 intermediate product rounds
    // -704 * factor32 to -192.0f and yields 1378; Greek_R3 seg 2 @t1041).
    const auto greek3Wall = [](std::int32_t sx, std::int32_t, std::int32_t) { return sx >= 1480; };
    const auto x87Traj = pe32ComputeRicochetTrajectory(
        {1474, 1152, 113}, {1475, 1151, 113}, {1264, 1168, 113}, {1360, 1238, 113},
        100, 100, 28, greek3Wall, 1.0f);
    expectTrue(x87Traj.reflected, "ricochet_x87_ulp_reflected");
    expectEq(x87Traj.surfaceNeighborCount, 8, "ricochet_x87_ulp_neighbors_8");
    expectEq(x87Traj.nextTargetSub.x, 1377, "ricochet_x87_ulp_target_x_1377");
    expectEq(x87Traj.nextTargetSub.y, 1222, "ricochet_x87_ulp_target_y_1222");
    expectEq(x87Traj.nextTargetSub.z, 113, "ricochet_x87_ulp_target_z_113");
}

void testBlastWaveAttenuation49f7e0And49f6e0() {
    // 1. 0x004A08F0..0x004A0B8F 3-axis voxel block opacity.
    std::array<std::byte, 32> emptyMask{};
    const auto aEmpty = pe32ComputeBlastTerrainAtten(emptyMask.data());
    expectEq(aEmpty.attenY, 0, "blast_atten_empty_y");
    expectEq(aEmpty.attenX, 0, "blast_atten_empty_x");
    expectEq(aEmpty.attenZ, 0, "blast_atten_empty_z");

    std::array<std::byte, 32> solidMask{};
    solidMask.fill(std::byte{0xff});
    const auto aSolid = pe32ComputeBlastTerrainAtten(solidMask.data());
    expectEq(aSolid.attenY, 100, "blast_atten_solid_y");
    expectEq(aSolid.attenX, 100, "blast_atten_solid_x");
    expectEq(aSolid.attenZ, 100, "blast_atten_solid_z");

    // Single floor layer vz=0 (all 8x8 solid in z=0 -> 8 rows blocked in X/Y <= 8 -> 0,
    // all 64 columns blocked in Z -> 100).
    std::array<std::byte, 32> floor1Mask{};
    for (std::size_t i = 0; i < 8; ++i)
        floor1Mask[i] = std::byte{0xff};
    const auto aFloor1 = pe32ComputeBlastTerrainAtten(floor1Mask.data());
    expectEq(aFloor1.attenY, 0, "blast_atten_floor1_threshold_y");
    expectEq(aFloor1.attenX, 0, "blast_atten_floor1_threshold_x");
    expectEq(aFloor1.attenZ, 100, "blast_atten_floor1_z_100");

    // Two floor layers vz=0,1 (16 rows blocked > 8 -> 16*100/32 = 50 in X/Y, 100 in Z).
    std::array<std::byte, 32> floor2Mask{};
    for (std::size_t i = 0; i < 16; ++i)
        floor2Mask[i] = std::byte{0xff};
    const auto aFloor2 = pe32ComputeBlastTerrainAtten(floor2Mask.data());
    expectEq(aFloor2.attenY, 50, "blast_atten_floor2_y_50");
    expectEq(aFloor2.attenX, 50, "blast_atten_floor2_x_50");
    expectEq(aFloor2.attenZ, 100, "blast_atten_floor2_z_100");

    // 2. 0x0049FF00 single-axis attenuation & blastResistance cap.
    const Pe32BlastTerrainAtten partial{30, 20, 40}; // Y+X = 50%, Z = 40%
    expectEq(pe32BlastAttenuateAxis(0, 100, partial, 0xffu, false), 50, "blast_axis_y_50pct");
    expectEq(pe32BlastAttenuateAxis(1, 100, partial, 0xffu, false), 50, "blast_axis_x_50pct");
    expectEq(pe32BlastAttenuateAxis(2, 100, partial, 0xffu, false), 60, "blast_axis_z_40pct");
    // Destructible tile with blastResistance=15 caps absorbed loss at 15 -> 100 - 15 = 85.
    expectEq(pe32BlastAttenuateAxis(0, 100, partial, 15u, false), 85, "blast_axis_resistance_cap");
    // ignoreResistance=true bypasses resistance cap -> 50.
    expectEq(pe32BlastAttenuateAxis(0, 100, partial, 15u, true), 50, "blast_axis_ignore_resistance");

    // 3. 0x0049F7E0 step costs (2=Z, 4=X/Y, 5=XZ, 6=XY, 7=XYZ) & blockedFlag0x40.
    const auto openMap = [](std::int32_t, std::int32_t, std::int32_t) {
        return Pe32BlastCellInfo{};
    };
    const Pe32IntVec3 center{10, 10, 4};
    // From origin (9,9,9): falloffPerTile=20 -> drop=(20*stepCost)/4: Z=10, X=20, XZ=25, XY=30, XYZ=35.
    expectEq(pe32BlastWaveStep({9, 9, 9}, {9, 9, 10}, 100, center, 20, false, 32, 32, 10, openMap),
             90, "blast_step_cost2_z");
    expectEq(pe32BlastWaveStep({9, 9, 9}, {10, 9, 9}, 100, center, 20, false, 32, 32, 10, openMap),
             80, "blast_step_cost4_x");
    expectEq(pe32BlastWaveStep({9, 9, 9}, {10, 9, 10}, 100, center, 20, false, 32, 32, 10, openMap),
             75, "blast_step_cost5_xz");
    expectEq(pe32BlastWaveStep({9, 9, 9}, {10, 10, 9}, 100, center, 20, false, 32, 32, 10, openMap),
             70, "blast_step_cost6_xy");
    expectEq(pe32BlastWaveStep({9, 9, 9}, {10, 10, 10}, 100, center, 20, false, 32, 32, 10, openMap),
             65, "blast_step_cost7_xyz");

    // Non-origin step through blockedFlag0x40 zeros power.
    const auto blockedAt11 = [](std::int32_t wx, std::int32_t, std::int32_t) {
        Pe32BlastCellInfo info;
        if (wx == 11)
            info.blockedFlag0x40 = true;
        return info;
    };
    expectEq(pe32BlastWaveStep({10, 9, 9}, {11, 9, 9}, 80, center, 10, false, 32, 32, 10, blockedAt11),
             0, "blast_step_blocked_flag_0x40_zeros");

    // 4. 0x0049F6E0 full 19x19x19 propagation: solid wall at wx==12 shields wx==13,14 while
    //    west side wx==8,7 stays fully lit, and toroidal wrap works across x=0/31 seam.
    const auto wallAt12 = [&](std::int32_t wx, std::int32_t, std::int32_t) {
        Pe32BlastCellInfo info;
        if (wx == 12)
            info.atten = aSolid;
        return info;
    };
    const auto grid = pe32PropagateBlastWave(center, 100, 10, false, 32, 32, 10, wallAt12);
    expectEq(grid.atOffset(0, 0, 0), 100, "blast_prop_center_100");
    expectEq(grid.atOffset(-1, 0, 0), 90, "blast_prop_west1_90");
    expectEq(grid.atOffset(-2, 0, 0), 80, "blast_prop_west2_80");
    expectEq(grid.atOffset(2, 0, 0), 80, "blast_prop_wall_face_80");
    expectEq(grid.atOffset(3, 0, 0), 0, "blast_prop_behind_wall_0");
    expectEq(grid.atOffset(4, 0, 0), 0, "blast_prop_behind_wall2_0");

    // Toroidal wrap: blast at x=1 propagates across x=0 to x=31 (dx=-2 -> power=80).
    const auto wrapGrid = pe32PropagateBlastWave({1, 1, 2}, 100, 10, false, 32, 32, 10, openMap);
    expectEq(wrapGrid.atOffset(-2, 0, 0), 80, "blast_prop_toroidal_west2_80");
    // Out-of-range Z (center.z=2, dz=-3 -> wz=-1) clipped to 0.
    expectEq(wrapGrid.atOffset(0, 0, -3), 0, "blast_prop_z_below_zero_clipped");
}

void testBlastTerrainMorphing4a02e0And4eb040() {
    // 1. Raw 356-byte TTD record decoding (+0x94, +0x9C, +0xA4, +0xAC, +0xB0).
    std::array<std::uint8_t, 0x164> rawTtd{};
    const std::int32_t cls16 = 16;
    const std::uint32_t res60 = 60u;
    const std::uint32_t morph2 = 2u;
    const std::uint32_t chain0 = 0u;
    std::memcpy(rawTtd.data() + 0x94u, &cls16, sizeof(cls16));
    std::memcpy(rawTtd.data() + 0x9cu, &res60, sizeof(res60));
    std::memcpy(rawTtd.data() + 0xa4u, &morph2, sizeof(morph2));
    std::memcpy(rawTtd.data() + 0xacu, &chain0, sizeof(chain0));
    rawTtd[0xb0u] = 0x08u;
    const auto decoded = pe32DecodeBlastTerrainRecord(rawTtd.data());
    expectEq(decoded.classification94, 16, "ttd_decode_cls94");
    expectEq(static_cast<std::int32_t>(decoded.blastResistance), 60, "ttd_decode_res9c");
    expectEq(static_cast<std::int32_t>(decoded.destroyedMorphKind), 2, "ttd_decode_morph_a4");
    expectEq(static_cast<std::int32_t>(decoded.chainGroup), 0, "ttd_decode_chain_ac");
    expectEq(static_cast<std::int32_t>(decoded.flagsB0), 0x08, "ttd_decode_flags_b0");

    // Terrain catalog:
    //   0: air (cls=0, res=0xFF)
    //   1: indestructible stone (cls=16, res=0xFF)
    //   2: intact wall (cls=16, res=40, morph->3, chain=0xFF)
    //   3: cracked wall (cls=16, res=25, morph->0, chain=0xFF)
    //   4: chain structure (cls=16, res=50, morph->0, chain=0)
    //   5: walkable grass (cls=4, res=10, morph->6, chain=0xFF, flagsB0=0x08)
    //   6: scorched grass (cls=4, res=0xFF, morph->0, chain=0xFF, flagsB0=0x08)
    //   7: non-walkable bush (cls=8, res=10, morph->6, chain=0xFF, flagsB0=0x00)
    std::vector<Pe32BlastTerrainRecord> terrain(8);
    terrain[0] = {0, 0xffu, 0u, 0xffu, 0u};
    terrain[1] = {16, 0xffu, 0u, 0xffu, 0u};
    terrain[2] = {16, 40u, 3u, 0xffu, 0u};
    terrain[3] = {16, 25u, 0u, 0xffu, 0u};
    terrain[4] = {16, 50u, 0u, 0u, 0u};
    terrain[5] = {4, 10u, 6u, 0xffu, 0x08u};
    terrain[6] = {4, 0xffu, 0u, 0xffu, 0x08u};
    terrain[7] = {8, 10u, 6u, 0xffu, 0x00u};

    // 2. 0x004EB710 occupied-cell morph guard.
    Pe32BlastMorphCellState occGrass{5u, 1u, 0u, 0x0001u};
    expectTrue(pe32CanMorphTerrainCell(occGrass, 6u, terrain),
               "occupied_same_cls_flag08_morph_allowed");
    Pe32BlastMorphCellState occBush{7u, 1u, 0u, 0x0001u};
    expectTrue(!pe32CanMorphTerrainCell(occBush, 6u, terrain),
               "occupied_mismatch_cls_non_air_morph_blocked");
    expectTrue(pe32CanMorphTerrainCell(occBush, 0u, terrain),
               "occupied_morph_to_air_allowed");

    // 3. Single-cell morph, residual-power cascade (0x004EB457), and animated bit 0x0008 clear.
    constexpr std::int32_t W = 16, H = 16, D = 6;
    std::vector<Pe32BlastMorphCellState> grid(static_cast<std::size_t>(W * H * D));
    auto idxAt = [&](std::int32_t x, std::int32_t y, std::int32_t z) {
        return static_cast<std::size_t>((z * H + y) * W + x);
    };
    auto getCell = [&](std::int32_t x, std::int32_t y, std::int32_t z) {
        return grid[idxAt(x, y, z)];
    };
    auto setCell = [&](std::int32_t x, std::int32_t y, std::int32_t z,
                       const Pe32BlastMorphCellState& st) {
        grid[idxAt(x, y, z)] = st;
    };

    // Power 50 < 40+25: intact wall (2, res=40) morphs once to cracked wall (3), stops (rem=10 < 25).
    grid[idxAt(6, 6, 2)] = {2u, 0xffffu, 0u, 0x0009u}; // cls=16 bit 0x1 + animated bit 0x8
    const auto editsOneStage = pe32ApplyBlastDamageToCell(
        {6, 6, 2}, 50, W, H, D, terrain, getCell, setCell);
    expectEq(static_cast<std::int32_t>(editsOneStage.size()), 1, "single_stage_morph_count");
    expectEq(static_cast<std::int32_t>(grid[idxAt(6, 6, 2)].kind), 3, "single_stage_morphed_to_cracked");
    expectEq(static_cast<std::int32_t>(grid[idxAt(6, 6, 2)].flags), 0x0001, "animated_bit_0x8_cleared_solid_0x1_kept");

    // Power 70 >= 40+25: intact wall (2) cascades 2->3->0 (air) in one blast!
    grid[idxAt(7, 6, 2)] = {2u, 0xffffu, 0u, 0x0001u};
    const auto editsCascade = pe32ApplyBlastDamageToCell(
        {7, 6, 2}, 70, W, H, D, terrain, getCell, setCell);
    expectEq(static_cast<std::int32_t>(editsCascade.size()), 2, "cascade_two_stage_morph_count");
    expectEq(static_cast<std::int32_t>(grid[idxAt(7, 6, 2)].kind), 0, "cascade_shattered_to_air");
    expectEq(static_cast<std::int32_t>(grid[idxAt(7, 6, 2)].flags), 0, "shattered_air_clears_flags_0x3");

    // Indestructible wall (1, res=0xFF) is never morphed.
    grid[idxAt(8, 6, 2)] = {1u, 0xffffu, 0u, 0x0001u};
    const auto editsIndest = pe32ApplyBlastDamageToCell(
        {8, 6, 2}, 200, W, H, D, terrain, getCell, setCell);
    expectEq(static_cast<std::int32_t>(editsIndest.size()), 0, "indestructible_wall_unchanged");
    expectEq(static_cast<std::int32_t>(grid[idxAt(8, 6, 2)].kind), 1, "indestructible_kind_preserved");

    // 4. 0x004EB490 10-neighbor 3D chain destruction (vertical pillar + horizontal wing).
    grid[idxAt(10, 10, 2)] = {4u, 0xffffu, 0u, 0x0181u};
    grid[idxAt(10, 10, 3)] = {4u, 0xffffu, 0u, 0x0181u}; // Z+1 neighbor
    grid[idxAt(11, 11, 2)] = {4u, 0xffffu, 0u, 0x0181u}; // (+1,+1,0) diagonal neighbor
    grid[idxAt(12, 10, 2)] = {1u, 0xffffu, 0u, 0x0001u}; // adjacent indestructible stops chain
    const auto chainEdits = pe32ApplyBlastDamageToCell(
        {10, 10, 2}, 60, W, H, D, terrain, getCell, setCell);
    expectEq(static_cast<std::int32_t>(chainEdits.size()), 3, "chain_destroy_all_3_connected_cells");
    expectEq(static_cast<std::int32_t>(grid[idxAt(10, 10, 2)].kind), 0, "chain_root_destroyed");
    expectEq(static_cast<std::int32_t>(grid[idxAt(10, 10, 3)].kind), 0, "chain_z_plus_1_destroyed");
    expectEq(static_cast<std::int32_t>(grid[idxAt(11, 11, 2)].kind), 0, "chain_xy_diag_destroyed");
    expectEq(static_cast<std::int32_t>(grid[idxAt(10, 10, 2)].flags), 0, "chain_clears_0x180_and_solid_flags");
    expectEq(static_cast<std::int32_t>(grid[idxAt(12, 10, 2)].kind), 1, "chain_stops_at_indestructible");

    // 5. 0x004A02E0 outer blast-wave terrain pass: power=80, falloff=20 around (4,4,2)
    //    destroys intact wall (2) at (5,4,2) (power=60 >= 40) while sparing distant wall at (8,4,2) (power=0).
    grid[idxAt(5, 4, 2)] = {2u, 0xffffu, 0u, 0x0001u};
    grid[idxAt(8, 4, 2)] = {2u, 0xffffu, 0u, 0x0001u};
    const auto openQuery = [](std::int32_t, std::int32_t, std::int32_t) {
        return Pe32BlastCellInfo{};
    };
    const auto wave = pe32PropagateBlastWave({4, 4, 2}, 80, 20, false, W, H, D, openQuery);
    const auto waveEdits = pe32ApplyBlastWaveToTerrain(wave, W, H, D, terrain, getCell, setCell);
    expectTrue(!waveEdits.empty(), "wave_terrain_pass_applied_edits");
    expectEq(static_cast<std::int32_t>(grid[idxAt(5, 4, 2)].kind), 3, "near_wall_morphed_by_blast_wave");
    expectEq(static_cast<std::int32_t>(grid[idxAt(8, 4, 2)].kind), 2, "distant_wall_beyond_falloff_intact");
}

void testTerrainCellReset4eb8a0() {
    std::vector<Pe32BlastTerrainRecord> terrain(4);
    terrain[0] = {0, 0xffu, 0u, 0xffu, 0u};
    terrain[1] = {16, 0xffu, 0u, 0xffu, 0u}; // full solid (cls == 0x10)
    terrain[2] = {4, 10u, 0u, 0xffu, 0x08u}; // non-solid animated tile

    // 1. Animated solid tile on empty cell -> unlinks animated bit 0x0008, morphs to 0,
    //    applies masks 0xfe6f/0x80fc, and sets empty-cell links bit 0x0080.
    Pe32BlastMorphCellState animSolid{1u, 0xffffu, 0xffffu, 0x019bu};
    const auto r1 = pe32ResetTerrainCellState(animSolid, terrain, true);
    expectTrue(r1.unlinkedAnimated && !r1.morphBlockedByOccupant, "reset_anim_solid_unlinked");
    expectEq(static_cast<std::int32_t>(animSolid.kind), 0, "reset_anim_solid_kind_zero");
    expectEq(static_cast<std::int32_t>(animSolid.flags & 0x019bu), 0, "reset_anim_solid_masks_cleared");
    expectEq(static_cast<std::int32_t>(animSolid.links), 0x80fc, "reset_anim_solid_links_masked_with_0x80");

    // 2. Non-animated cell with creature occupant -> kind=0, links bit 0x0080 cleared.
    Pe32BlastMorphCellState occCell{2u, 3u, 0x00ffu, 0x0191u};
    const auto r2 = pe32ResetTerrainCellState(occCell, terrain, true);
    expectTrue(!r2.unlinkedAnimated, "reset_non_anim_no_unlink");
    expectEq(static_cast<std::int32_t>(occCell.kind), 0, "reset_non_anim_kind_zero");
    expectEq(static_cast<std::int32_t>(occCell.links & 0x0080u), 0, "reset_occupied_clears_empty_bit_0x80");
    expectEq(static_cast<std::int32_t>(occCell.flags), 0x0001, "reset_preserves_unmasked_flag_bits");

    // 3. Empty cell with flag 0x2000 or an object on cell -> links bit 0x0080 cleared.
    Pe32BlastMorphCellState objCell{1u, 0xffffu, 0x00ffu, 0x2000u};
    (void)pe32ResetTerrainCellState(objCell, terrain, true);
    expectEq(static_cast<std::int32_t>(objCell.links & 0x0080u), 0, "reset_flag2000_clears_empty_bit_0x80");
    Pe32BlastMorphCellState artCell{1u, 0xffffu, 0x00ffu, 0x0000u};
    (void)pe32ResetTerrainCellState(artCell, terrain, false);
    expectEq(static_cast<std::int32_t>(artCell.links & 0x0080u), 0, "reset_artifact_clears_empty_bit_0x80");
}

void testCoordRangedFire515350() {
    constexpr std::int32_t W = 32, H = 32, D = 8;
    // Low wall at tile (12, 10, 1) only (z=16..31 fine) so ballistic arcs clear it,
    // while direct-fire rays at z=24 fine hit it.
    auto wallVoxel = [](std::int32_t tx, std::int32_t ty, std::int32_t tz,
                        std::int32_t, std::int32_t, std::int32_t) -> bool {
        return tx == 12 && ty == 10 && tz == 1;
    };

    Pe32CoordRangedFireInput in{};
    in.shooterFinePos = {10 * 32, 10 * 32, 1 * 16};
    in.shooterAimXY = 16;
    in.shooterAimZ = 8;
    in.muzzleOffset = {0, 0, 0};
    in.targetFinePos = {14 * 32 + 16, 10 * 32 + 16, 1 * 16 + 8};
    in.rangeFine = 8 * 32; // 8 tiles
    in.rangedSpellId = 94u; // Stone (0x5e -> ballistic)
    in.projectileSpeed = 16;
    in.mapWidthTiles = W;
    in.mapHeightTiles = H;
    in.mapDepthTiles = D;

    // Ballistic Stone arcs over the 1-layer wall at x=12.
    expectTrue(pe32CanCreatureFireAtPoint(in, wallVoxel),
               "coord_ranged_ballistic_clears_low_wall");

    // Out of strict '<' sub-tile range -> rejected before solver.
    in.rangeFine = 4 * 32; // exact distance 128 -> not strictly '<' 128
    expectTrue(!pe32CanCreatureFireAtPoint(in, wallVoxel),
               "coord_ranged_ballistic_strict_less_range");

    // Direct-fire Magic Arrow (98) blocked by wall at x=12, clear when unobstructed.
    in.rangeFine = 8 * 32;
    in.rangedSpellId = 98u;
    expectTrue(!pe32CanCreatureFireAtPoint(in, wallVoxel),
               "coord_ranged_direct_blocked_by_wall");
    auto openVoxel = [](std::int32_t, std::int32_t, std::int32_t,
                        std::int32_t, std::int32_t, std::int32_t) { return false; };
    expectTrue(pe32CanCreatureFireAtPoint(in, openVoxel),
               "coord_ranged_direct_clear_in_open");

    // Direct-fire custom 0x004E1740 callback: accepts 0 and 5, rejects 1.
    expectTrue(pe32CanCreatureFireAtPoint(
                   in, openVoxel, [](Pe32IntVec3, Pe32IntVec3, std::int32_t) { return 0; }),
               "coord_ranged_direct_cb_0_ok");
    expectTrue(pe32CanCreatureFireAtPoint(
                   in, openVoxel, [](Pe32IntVec3, Pe32IntVec3, std::int32_t) { return 5; }),
               "coord_ranged_direct_cb_5_ok");
    expectTrue(!pe32CanCreatureFireAtPoint(
                    in, openVoxel, [](Pe32IntVec3, Pe32IntVec3, std::int32_t) { return 1; }),
               "coord_ranged_direct_cb_1_blocked");
}

void testGroupSpreadSpiral517a50() {
    constexpr std::int32_t W = 16, H = 16, D = 6;
    const Pe32IntVec3 anchor{0, 0, 2};
    auto allTrue = [](Pe32IntVec3) { return true; };
    auto lineTrue = [](Pe32IntVec3, Pe32IntVec3) { return true; };

    // Slot 0 returns anchor and advances cursor to 1.
    const auto r0 = pe32SpreadGroupDestination(
        anchor, 99, true, W, H, D, allTrue, allTrue, lineTrue);
    expectTrue(r0.found, "spread_slot0_found");
    expectEq(r0.destination.x, 0, "spread_slot0_x");
    expectEq(r0.destination.y, 0, "spread_slot0_y");
    expectEq(r0.destination.z, 2, "spread_slot0_z");
    expectEq(r0.nextCursor, 1, "spread_slot0_next_cursor");

    // Slot 1 applies (+1, -1) with toroidal wrap -> (1, 15, 2).
    const auto r1 = pe32SpreadGroupDestination(
        anchor, r0.nextCursor, false, W, H, D, allTrue, allTrue, lineTrue);
    expectTrue(r1.found, "spread_slot1_found");
    expectEq(r1.destination.x, 1, "spread_slot1_wrap_x");
    expectEq(r1.destination.y, 15, "spread_slot1_wrap_y");
    expectEq(r1.destination.z, 2, "spread_slot1_z");
    expectEq(r1.nextCursor, 2, "spread_slot1_next_cursor");

    // z-1 drop probe: at slot 2 (+1, +1) -> (1,1,2) is legal but has no ground,
    // while (1,1,1) is legal and grounded -> accepts (1,1,1).
    auto groundLower = [](Pe32IntVec3 q) { return q.z == 1; };
    const auto r2 = pe32SpreadGroupDestination(
        anchor, r1.nextCursor, false, W, H, D, allTrue, groundLower, lineTrue);
    expectTrue(r2.found, "spread_slot2_z_minus_1_found");
    expectEq(r2.destination.x, 1, "spread_slot2_x");
    expectEq(r2.destination.y, 1, "spread_slot2_y");
    expectEq(r2.destination.z, 1, "spread_slot2_dropped_to_z1");

    // z-1 guard: when anchor.z == 1, z > 1 is false -> does NOT drop to z=0.
    const auto rGuard = pe32SpreadGroupDestination(
        {5, 5, 1}, 1, false, W, H, D, allTrue,
        [](Pe32IntVec3 q) { return q.z == 0; }, lineTrue);
    expectTrue(!rGuard.found, "spread_z1_never_drops_to_z0");
    expectEq(rGuard.destination.x, 5, "spread_exhausted_falls_back_anchor_x");
    expectEq(rGuard.destination.z, 1, "spread_exhausted_falls_back_anchor_z");
    expectEq(rGuard.nextCursor, 17, "spread_exhausted_cursor_17");

    // z+1 step-up probe: at slot 3 (-1, +1) -> (15,1,2) is NOT legal,
    // while (15,1,3) is legal and grounded -> steps up to (15,1,3).
    auto legalUpper = [](Pe32IntVec3 q) { return q.z == 3; };
    const auto r3 = pe32SpreadGroupDestination(
        anchor, r2.nextCursor, false, W, H, D, legalUpper, allTrue, lineTrue);
    expectTrue(r3.found, "spread_slot3_z_plus_1_found");
    expectEq(r3.destination.x, 15, "spread_slot3_wrap_x");
    expectEq(r3.destination.y, 1, "spread_slot3_y");
    expectEq(r3.destination.z, 3, "spread_slot3_stepped_up_to_z3");
}

void testMapObservationPointIntel52b8a0() {
    Pe32MapObservationIntel intel{};
    expectTrue(!pe32ObservedPointHolder(intel, 0u, 0).has_value(),
               "obs_point_initially_unseen");

    // Two PoPs: point 0 at (-1, 0, 2) wraps to (31, 0, 2); point 1 at (20, 20, 2).
    const std::array<Pe32IntVec3, 2> pts = {{{-1, 0, 2}, {20, 20, 2}}};
    const std::array<Pe32ObservationPointActor, 3> actors = {{
        {{30, 0, 2}, 1, true, true},   // owner 1 claiming PoP 0 (dist 1 <= 3 across seam)
        {{5, 0, 2}, 0, true, false},   // owner 0 scouting within 10 across toroidal seam (dist 6)
        {{20, 20, 2}, 2, true, false}, // owner 2 near PoP 1 (non-claimer, >10 from PoP 0)
    }};

    // Tick 1: cursor 0 scans PoP 0 -> owner 0 and owner 1 both observe holder=1; owner 2 stays unseen.
    pe32StepMapObservationPointVisibility(
        intel, pts.data(), pts.size(), actors.data(), actors.size(), 32, 32);
    expectEq(intel.scanCursor, 1, "obs_cursor_advanced_to_1");
    const auto o0p0 = pe32ObservedPointHolder(intel, 0u, 0);
    const auto o1p0 = pe32ObservedPointHolder(intel, 0u, 1);
    const auto o2p0 = pe32ObservedPointHolder(intel, 0u, 2);
    expectTrue(o0p0.has_value() && *o0p0 == 1, "owner0_observed_owner1_on_pop0_across_seam");
    expectTrue(o1p0.has_value() && *o1p0 == 1, "owner1_observed_self_on_pop0");
    expectTrue(!o2p0.has_value(), "owner2_beyond_radius10_unseen");
    expectEq(static_cast<std::int32_t>(intel.ticksSinceSeen[0][0]), 0, "fresh_obs_age_zero");

    // Age + Tick 2: PoP 0 age becomes 1; cursor 1 scans PoP 1 -> non-claimer owner 2 sees holder=-1.
    pe32AgeObservationPointIntel(intel);
    expectEq(static_cast<std::int32_t>(intel.ticksSinceSeen[0][0]), 1, "obs_age_incremented");
    expectEq(intel.ticksSinceSeen[0][2], kPe32ObservationPointUnseenAge,
             "unseen_age_stays_saturated");
    pe32StepMapObservationPointVisibility(
        intel, pts.data(), pts.size(), actors.data(), actors.size(), 32, 32);
    expectEq(intel.scanCursor, 2, "obs_cursor_advanced_to_2");
    const auto o2p1 = pe32ObservedPointHolder(intel, 1u, 2);
    expectTrue(o2p1.has_value() && *o2p1 == -1, "owner2_observed_unclaimed_pop1");

    // Tick 3: cursor wraps back to 0 -> scans PoP 0 again.
    pe32StepMapObservationPointVisibility(
        intel, pts.data(), pts.size(), actors.data(), actors.size(), 32, 32);
    expectEq(intel.scanCursor, 1, "obs_cursor_wrapped_to_0_then_1");
    expectEq(static_cast<std::int32_t>(intel.ticksSinceSeen[0][0]), 0,
             "obs_age_reset_on_rescan");
}

void testFallShatter513af0() {
    // Wizard species (0, 24, 25, 26) and non-petrified/frozen modes skip shatter & RNG draw.
    int draws = 0;
    auto rng = [&]() -> std::uint32_t {
        ++draws;
        return 0u; // roll = (0 % 99) + 1 = 1
    };
    const auto wiz = pe32EvaluateFallShatter({0, 1, 10, 2, 0, false}, rng);
    expectTrue(!wiz.eligible && !wiz.rngConsumed && !wiz.shattered, "shatter_wizard_exempt");
    expectEq(draws, 0, "shatter_wizard_no_rng");

    const auto normalMode = pe32EvaluateFallShatter({17, 0, 10, 2, 0, false}, rng);
    expectTrue(!normalMode.eligible && !normalMode.rngConsumed, "shatter_mode0_exempt");
    expectEq(draws, 0, "shatter_mode0_no_rng");

    // Hard ground drop of 5 layers (startZ=7, landZ=2, waterline=0) => chance=50.
    // Roll=1 (< 50) shatters petrified creature (mode=1) with arg=30 (SpellDef[46].Data1).
    const auto petrHard = pe32EvaluateFallShatter({17, 1, 7, 2, 0, false}, rng);
    expectTrue(petrHard.eligible && petrHard.rngConsumed && petrHard.triggered && petrHard.shattered,
               "shatter_petrified_hard_triggers");
    expectEq(petrHard.chancePct, 50, "shatter_hard_chance_50");
    expectEq(petrHard.roll, 1, "shatter_roll_1");
    expectEq(petrHard.shatterDamageArg, kPe32PetrifyShatterThreshold, "shatter_petrify_arg_30");

    // Soft ground (terrain+0xf0 == 1) halves chance (50 -> 25). Roll=25 is NOT < 25.
    auto rng24 = []() -> std::uint32_t { return 24u; }; // roll = 25
    const auto softMiss = pe32EvaluateFallShatter({17, 2, 7, 2, 0, true}, rng24);
    expectEq(softMiss.chancePct, 25, "shatter_soft_chance_25");
    expectEq(softMiss.roll, 25, "shatter_roll_25");
    expectTrue(!softMiss.triggered && !softMiss.shattered, "shatter_strict_less_than_25");

    // Roll=24 (< 25) triggers frozen shatter (mode=2) with arg=60 (SpellDef[101].Data1).
    auto rng23 = []() -> std::uint32_t { return 23u; }; // roll = 24
    const auto softHit = pe32EvaluateFallShatter({17, 2, 7, 2, 0, true}, rng23);
    expectTrue(softHit.triggered && softHit.shattered, "shatter_frozen_soft_hits");
    expectEq(softHit.shatterDamageArg, kPe32FreezeShatterThreshold, "shatter_freeze_arg_60");

    // Landing at or below waterline yields chance=0, still consumes RNG, never shatters.
    draws = 0;
    const auto waterLand = pe32EvaluateFallShatter({17, 1, 7, 1, 1, false}, rng);
    expectTrue(waterLand.eligible && waterLand.rngConsumed && !waterLand.triggered,
               "shatter_waterline_zero_chance");
    expectEq(waterLand.chancePct, 0, "shatter_waterline_chance_0");
    expectEq(draws, 1, "shatter_waterline_still_draws_rng");

    // Species 27: 0x00513af0 triggers (returns true) while 0x00513e40 refuses destruction.
    const auto sp27 = pe32EvaluateFallShatter({27, 1, 7, 2, 0, false}, rng);
    expectTrue(sp27.triggered && !sp27.shattered, "shatter_species27_guard");
}

void testVoxelFaceContactAndFloatingCollapse4e3990And501810() {
    Pe32VoxelMask32 fullBlock{};
    fullBlock.fill(0xffu);
    Pe32VoxelMask32 emptyBlock{};

    // Full 8x8x4 cube contacts: Z faces have 64 voxels, X/Y faces have 32 voxels.
    expectEq(pe32CountVoxelFaceContact(fullBlock, fullBlock, 0, 0, -1), 64, "voxel_contact_z_minus");
    expectEq(pe32CountVoxelFaceContact(fullBlock, fullBlock, 0, 0, 1), 64, "voxel_contact_z_plus");
    expectEq(pe32CountVoxelFaceContact(fullBlock, fullBlock, 1, 0, 0), 32, "voxel_contact_x_plus");
    expectEq(pe32CountVoxelFaceContact(fullBlock, fullBlock, -1, 0, 0), 32, "voxel_contact_x_minus");
    expectEq(pe32CountVoxelFaceContact(fullBlock, fullBlock, 0, 1, 0), 32, "voxel_contact_y_plus");
    expectEq(pe32CountVoxelFaceContact(fullBlock, fullBlock, 0, -1, 0), 32, "voxel_contact_y_minus");
    expectEq(pe32CountVoxelFaceContact(fullBlock, fullBlock, 0, 0, 0), 0, "voxel_contact_zero_delta");
    expectEq(pe32CountVoxelFaceContact(fullBlock, emptyBlock, 0, 0, -1), 0, "voxel_contact_empty");

    // Asymmetric half-block: only bottom layer z=0 solid -> touches z=-1 (64) but NOT z=+1 (0).
    Pe32VoxelMask32 bottomSlab{};
    for (std::size_t y = 0; y < 8; ++y)
        bottomSlab[y] = 0xffu;
    expectEq(pe32CountVoxelFaceContact(bottomSlab, fullBlock, 0, 0, -1), 64, "slab_touches_below");
    expectEq(pe32CountVoxelFaceContact(bottomSlab, fullBlock, 0, 0, 1), 0, "slab_no_touch_above");

    // 4x4x4 map floating-terrain collapse test via 0x00501810 + 0x0046f800:
    // Anchor at (1,1,0); pillar at (1,1,1) was just removed; floating bridge at (1,1,2) + (2,1,2);
    // separate anchored pillar at (3,3,0)-(3,3,1)-(3,3,2) stays intact.
    std::uint16_t grid[4][4][4]{};
    grid[0][1][1] = 1; // anchored ground (z==0)
    grid[2][1][1] = 1; // floating after (1,1,1) removed
    grid[2][1][2] = 1; // connected only to (1,1,2)
    grid[0][3][3] = 1; // anchored
    grid[1][3][3] = 1; // supported
    grid[2][3][3] = 1; // supported

    auto kindAt = [&](std::int32_t x, std::int32_t y, std::int32_t z) -> std::uint16_t {
        return grid[z][y][x];
    };
    auto maskAt = [&](std::uint16_t k) -> const Pe32VoxelMask32* {
        return k == 1u ? &fullBlock : &emptyBlock;
    };
    auto anchored = [&](std::int32_t, std::int32_t, std::int32_t z) -> bool {
        return z == 0;
    };

    // Out-of-bounds 0x00501810 returns 0.
    expectEq(pe32CountMapVoxelFaceContact(-1, 0, 0, 0, 0, 0, 4, 4, 4, kindAt, maskAt), 0,
             "map_contact_oob_returns_0");
    expectEq(pe32CountMapVoxelFaceContact(1, 1, 2, 2, 1, 2, 4, 4, 4, kindAt, maskAt), 32,
             "map_contact_bridge_x_32");

    const auto collapsed = pe32FindFloatingTerrainCollapse(
        {{1, 1, 1}}, 4, 4, 4, kindAt, maskAt, anchored);
    expectEq(static_cast<std::int32_t>(collapsed.size()), 2, "floating_bridge_2_tiles_collapse");
    bool saw112 = false, saw212 = false;
    for (const auto& c : collapsed) {
        if (c == Pe32IntVec3{1, 1, 2})
            saw112 = true;
        if (c == Pe32IntVec3{2, 1, 2})
            saw212 = true;
    }
    expectTrue(saw112 && saw212, "floating_bridge_exact_coords");
}

void testGooeyBlobStrike50ec80() {
    // Flag 0x10 set or 0x30 clear => no strike.
    auto rng3 = []() -> std::uint32_t { return 3u; };
    const auto badFlags = pe32EvaluateGooeyBlobStrike(0x30u, true, 100, 10, rng3);
    expectTrue(!badFlags.struck, "gooey_flag10_rejects");
    const auto noFlags = pe32EvaluateGooeyBlobStrike(0x00u, true, 100, 10, rng3);
    expectTrue(!noFlags.struck, "gooey_no_flag20_rejects");

    // Valid flag 0x20, hth22=10, rng=3 => damage = (3 % 10) + 10 = 13.
    // 50 - 13 = 37 >= 11 => survives and plays hit anim (0x0049a560).
    const auto survive = pe32EvaluateGooeyBlobStrike(0x20u, true, 50, 10, rng3);
    expectTrue(survive.struck && !survive.destroyed && survive.playHitAnimation,
               "gooey_strike_survives");
    expectEq(survive.damage, 13, "gooey_strike_damage_13");
    expectEq(survive.newHp, 37, "gooey_strike_hp_37");

    // 23 - 13 = 10 (< 11) => extra -10 (newHp = 0), destroyed=true (latches actor+0x688=1).
    const auto kill = pe32EvaluateGooeyBlobStrike(0x20u, true, 23, 10, rng3);
    expectTrue(kill.struck && kill.destroyed && !kill.playHitAnimation,
               "gooey_strike_threshold_10_destroys");
    expectEq(kill.newHp, 0, "gooey_strike_extra_minus_10");
}

void testFallingCorpseCellFlags509630() {
    // Sole corpse leaving empty cell: clears 0x2000 on flags and sets 0x0080 on links.
    const auto sole = pe32RelocateDeadOldCellFlags(
        {0u, 0xffffu, 0xffffu, 0xffffu, 0x0000u, 0x2004u, 1u, true});
    expectEq(sole.flags, 0x0004, "corpse_old_sole_clears_2000");
    expectEq(sole.links, 0x0080, "corpse_old_empty_sets_0080");

    // Two corpses at old cell (count == 2): leaves 0x2000 untouched.
    const auto shared = pe32RelocateDeadOldCellFlags(
        {0u, 0xffffu, 0xffffu, 0xffffu, 0x0000u, 0x2000u, 2u, true});
    expectEq(shared.flags, 0x2000, "corpse_old_shared_keeps_2000");
    expectEq(shared.links, 0x0000, "corpse_old_shared_keeps_links");

    // New cell: sets 0x2000 on flags, clears 0x0080 on links.
    const auto dest = pe32RelocateDeadNewCellFlags(0x0083u, 0x0001u);
    expectEq(dest.flags, 0x2001, "corpse_new_sets_2000");
    expectEq(dest.links, 0x0003, "corpse_new_clears_0080");
}

void testBresenhamPath4f61f0() {
    // Toroidal 16x16 path from (14, 2, 1) to (2, 2, 3) crosses X seam: 14->15->0->1->2.
    std::vector<Pe32IntVec3> visited;
    const bool ok = pe32CheckBresenhamPath3D(
        {14, 2, 1}, {2, 2, 3}, 16, 16,
        [&](Pe32IntVec3, Pe32IntVec3 next) {
            visited.push_back(next);
            return true;
        });
    expectTrue(ok, "bresenham_seam_clear");
    expectEq(static_cast<std::int32_t>(visited.size()), 4, "bresenham_seam_4_steps");
    expectTrue(visited.front().x == 15 && visited.back() == Pe32IntVec3{2, 2, 3},
               "bresenham_seam_endpoints");

    // Blocking a step mid-path returns false immediately.
    int calls = 0;
    const bool blocked = pe32CheckBresenhamPath3D(
        {14, 2, 1}, {2, 2, 3}, 16, 16,
        [&](Pe32IntVec3, Pe32IntVec3 next) {
            ++calls;
            return next.x != 0;
        });
    expectTrue(!blocked, "bresenham_blocked_at_x0");
    expectEq(calls, 2, "bresenham_stops_on_first_failure");
}

void testRandomUnusedPopAllocation4f0e70() {
    std::vector<Pe32PoPSpawnSlot> pops = {
        {-1, 33, 2, false},
        {5, 6, 3, true}, // already used
        {10, 12, 4, false},
    };
    // Sequence: first draw hits slot 1 (used), second draw hits slot 0 (unused).
    const std::array<std::uint32_t, 3> seq = {1u, 0u, 2u};
    std::size_t cursor = 0;
    auto rng = [&]() -> std::uint32_t { return seq[cursor++ % seq.size()]; };

    const auto a1 = pe32AllocateRandomUnusedPoP(pops, 32, 32, true, rng);
    expectTrue(a1.allocated, "pop_alloc_1_succeeded");
    expectEq(static_cast<std::int32_t>(a1.slotIndex), 0, "pop_alloc_1_rerolled_to_slot0");
    expectEq(static_cast<std::int32_t>(a1.rngDraws), 2, "pop_alloc_1_consumed_2_draws");
    expectEq(a1.x, 31, "pop_alloc_1_wrapped_neg_x");
    expectEq(a1.y, 1, "pop_alloc_1_wrapped_hi_y");
    expectEq(a1.z, 3, "pop_alloc_1_class16_incremented_z");
    expectTrue(pops[0].used, "pop_alloc_1_marked_used");

    // Next allocation picks slot 2 with popBlockClassIs16=false (z stays 4).
    const auto a2 = pe32AllocateRandomUnusedPoP(pops, 32, 32, false, rng);
    expectTrue(a2.allocated && a2.slotIndex == 2u && a2.z == 4, "pop_alloc_2_slot2_z4");

    // All slots used => clean failure (no crash), still consumes initial draw (0x004f0e88).
    const auto a3 = pe32AllocateRandomUnusedPoP(pops, 32, 32, false, rng);
    expectTrue(!a3.allocated && a3.rngDraws == 1u, "pop_alloc_3_exhausted_clean_fail");
}

void testPe32LosProjectileEdgeBranches() {
    // Ballistic throw velocity: vertical throw (dx==0 && dy==0) and invalid argument guards
    const auto badSpeed = pe32SolveBallisticThrowVelocity(
        {64, 64, 16}, {96, 64, 16}, 0, 16, 16, 8, {}, true, 1.0f);
    expectTrue(!badSpeed.clear, "ballistic_bad_speed_rejected");
    const auto badGravity = pe32SolveBallisticThrowVelocity(
        {64, 64, 16}, {96, 64, 16}, 16, 16, 16, 8, {}, true, 0.0f);
    expectTrue(!badGravity.clear, "ballistic_bad_gravity_rejected");
    const auto vertical = pe32SolveBallisticThrowVelocity(
        {64, 64, 16}, {64, 64, 48}, 16, 16, 16, 8, {}, true, 1.0f);
    expectTrue(vertical.vx == 0.0f && vertical.vy == 0.0f,
               "ballistic_vertical_dx0_dy0");

    // Reflect velocity on voxels: zero velocity (maxComp == 0) & invalid dims
    const auto neverSolid = [](std::int32_t, std::int32_t, std::int32_t) { return false; };
    const auto reflZero = pe32ReflectVelocityOnVoxels(
        {32, 32, 16}, 1.0f, 0.0f, 0.0f, 0.0f, 16, 16, 8, neverSolid, 0);
    expectTrue(!reflZero.reflected, "reflect_zero_velocity_no_bounce");
    const auto reflBad = pe32ReflectVelocityOnVoxels(
        {32, 32, 16}, 1.0f, 8.0f, 0.0f, 0.0f, 0, 16, 8, neverSolid, 0);
    expectTrue(!reflBad.reflected, "reflect_invalid_dims_no_bounce");

    // RelocateDeadOldCellFlags (0x00509630): exercise every individual guard arm
    Pe32CorpseRelocateOldCellInput base{};
    base.links = 0x0000u;
    base.flags = 0x2000u;
    base.actorsAtOldCell = 1u;
    base.kind = 0u;
    base.objSlot = 0xffffu;
    base.occupant = 0xffffu;
    base.auxSlot = 0xffffu;
    base.mistAllowsOpenBit = true;
    const auto allOpen = pe32RelocateDeadOldCellFlags(base);
    expectTrue((allOpen.flags & 0x2000u) == 0u && (allOpen.links & 0x0080u) != 0u,
               "corpse_old_cell_all_clear_sets_open");

    auto multiActor = base;
    multiActor.actorsAtOldCell = 2u;
    expectTrue((pe32RelocateDeadOldCellFlags(multiActor).flags & 0x2000u) != 0u,
               "corpse_old_cell_multi_actor_keeps_flag");

    auto solidKind = base;
    solidKind.kind = 3u;
    expectTrue((pe32RelocateDeadOldCellFlags(solidKind).links & 0x0080u) == 0u,
               "corpse_old_cell_nonzero_kind_blocks_open");

    auto hasObj = base;
    hasObj.objSlot = 5u;
    expectTrue((pe32RelocateDeadOldCellFlags(hasObj).links & 0x0080u) == 0u,
               "corpse_old_cell_obj_blocks_open");

    auto hasOcc = base;
    hasOcc.occupant = 2u;
    expectTrue((pe32RelocateDeadOldCellFlags(hasOcc).links & 0x0080u) == 0u,
               "corpse_old_cell_occupant_blocks_open");

    auto hasAux = base;
    hasAux.auxSlot = 1u;
    expectTrue((pe32RelocateDeadOldCellFlags(hasAux).links & 0x0080u) == 0u,
               "corpse_old_cell_aux_blocks_open");

    auto noMist = base;
    noMist.mistAllowsOpenBit = false;
    expectTrue((pe32RelocateDeadOldCellFlags(noMist).links & 0x0080u) == 0u,
               "corpse_old_cell_mist_blocks_open");

    // Blast wave to terrain: invalid dims + out-of-Z-bounds skip
    Pe32BlastWaveGrid wave{};
    wave.center = {4, 4, 0};
    wave.power[Pe32BlastWaveGrid::index(
        kPe32BlastGridCenter, kPe32BlastGridCenter, kPe32BlastGridCenter - 1)] = 100;
    std::vector<Pe32BlastTerrainRecord> terrain(2);
    const auto emptyBad = pe32ApplyBlastWaveToTerrain(wave, 0, 8, 4, terrain, nullptr, nullptr);
    expectTrue(emptyBad.empty(), "blast_wave_bad_dims_empty");
    const auto oobZ = pe32ApplyBlastWaveToTerrain(
        wave, 8, 8, 4, terrain,
        [](std::int32_t, std::int32_t, std::int32_t) { return Pe32BlastMorphCellState{}; },
        [](std::int32_t, std::int32_t, std::int32_t, const Pe32BlastMorphCellState&) {});
    expectTrue(oobZ.empty(), "blast_wave_negative_z_skipped");
}

void testStage2WaveAGaps09_10_12() {
    // 1. GAP-1K-09 (0x004EB1B9 & 0x004EB3F6): Totem-pillar collapse & attached effect teardown.
    {
        std::vector<Pe32BlastTerrainRecord> terrain(0x170u);
        terrain[1].blastResistance = 10u;
        terrain[1].destroyedMorphKind = 0u; // morphs to air
        terrain[0x150u].blastResistance = 10u;
        Pe32BlastMorphCellState totemCell{};
        totemCell.kind = 0x150u;
        bool collapsedTotem = false;
        Pe32BlastEffectCallbacks cb{};
        cb.collapseTotemColumn = [&](std::int32_t, std::int32_t, std::int32_t) {
            collapsedTotem = true;
            return true;
        };
        const auto totemEdits = pe32ApplyBlastDamageToCell(
            {2, 2, 1}, 50, 8, 8, 4, terrain,
            [&](std::int32_t, std::int32_t, std::int32_t) { return totemCell; },
            [&](std::int32_t, std::int32_t, std::int32_t, const Pe32BlastMorphCellState&) {},
            &cb);
        expectTrue(collapsedTotem && totemEdits.empty(),
                   "gap1k09_totem_tile_triggers_column_collapse_and_returns");

        Pe32BlastMorphCellState wallCell{};
        wallCell.kind = 1u;
        bool toreDownAir = false;
        cb.onTileDestroyed = [&](std::int32_t, std::int32_t, std::int32_t, bool becameAir) {
            toreDownAir = becameAir;
        };
        const auto wallEdits = pe32ApplyBlastDamageToCell(
            {2, 2, 1}, 50, 8, 8, 4, terrain,
            [&](std::int32_t, std::int32_t, std::int32_t) { return wallCell; },
            [&](std::int32_t, std::int32_t, std::int32_t, const Pe32BlastMorphCellState& s) {
                wallCell = s;
            },
            &cb);
        expectTrue(wallEdits.size() == 1u && toreDownAir,
                   "gap1k09_destroyed_tile_calls_attached_effect_teardown");
    }

    // 2. GAP-1K-10 (0x00488995 type-0x23 continuation & 0x00488BD0 StepVerticalDrop).
    {
        bool tileBroken = false;
        const auto res35 = pe32SweepLinearProjectileSegment(
            {32, 32, 24}, {160, 32, 24}, 64, 71, 0, 200, 0, 16, 16, 8,
            [&](std::int32_t tx, std::int32_t, std::int32_t, std::int32_t, std::int32_t, std::int32_t) {
                return tx == 2 && !tileBroken;
            },
            nullptr, 0u, /*effectType=*/0x23,
            [&](std::int32_t tx, std::int32_t, std::int32_t) {
                if (tx == 2) {
                    tileBroken = true;
                    return true;
                }
                return false;
            });
        expectTrue(tileBroken && res35.outcome == Pe32ProjectileOutcome::InFlight,
                   "gap1k10_type35_breaks_terrain_and_continues_flight");

        // StepVerticalDrop: caster self-hit skip, mode 3 pass-through, quarter-Z solid stop, wall-0x40 relink skip.
        std::array<Pe32ProjectileTarget, 2> dropTargets{};
        dropTargets[0].creatureId = 7; // caster -> must skip (G02)
        dropTargets[0].subPos = {32, 32, 32};
        dropTargets[0].hitbox = Pe32CreatureHitbox::init(2, false);
        dropTargets[1].creatureId = 9; // non-caster victim
        dropTargets[1].subPos = {32, 32, 32};
        dropTargets[1].hitbox = Pe32CreatureHitbox::init(2, false);

        auto cellProbe = [](std::int32_t tx, std::int32_t ty, std::int32_t tz) {
            Pe32VerticalDropCellInfo ci{};
            if (tx == 1 && ty == 1 && tz == 2)
                ci.occupant = 9u;
            if (tx == 1 && ty == 1 && tz == 3)
                ci.occupant = 7u;
            if (tx == 1 && ty == 1 && tz == 1) {
                ci.tileId = 5u;
                ci.flags0b = 0x40u;
            }
            return ci;
        };
        const auto dropMode3 = pe32StepVerticalDrop(
            {48, 48, 44}, 12, /*mode=*/3, /*casterId=*/7, 8, 8, 6,
            cellProbe,
            [](std::int32_t, std::int32_t, std::int32_t tz, std::int32_t, std::int32_t, std::int32_t qz) {
                return tz == 1 && qz == 3;
            },
            dropTargets.data(), dropTargets.size());
        expectTrue(dropMode3.hitCreatureId == 9 && dropMode3.hitCreatures.size() == 1u &&
                       dropMode3.returnCode == 0 && dropMode3.finalSubPos.z == 32,
                   "gap1k10_vertical_drop_skips_caster_and_passes_through_in_mode3");

        const auto dropHitWall = pe32StepVerticalDrop(
            {48, 48, 34}, 10, /*mode=*/1, /*casterId=*/7, 8, 8, 6,
            cellProbe,
            [](std::int32_t, std::int32_t, std::int32_t tz, std::int32_t, std::int32_t, std::int32_t) {
                return tz == 1;
            },
            nullptr, 0u);
        expectTrue(dropHitWall.returnCode == 1 && dropHitWall.skippedRelinkOnWall40,
                   "gap1k10_vertical_drop_stops_on_quarter_z_solid_and_skips_wall40_relink");
    }

    // 3. GAP-1K-12 (0x004F13F0 IsFootprintBlocked & 0x004F5230 FindNearestValidPlacement).
    {
        // Unlocked door (0x80) bypasses base occupancy; upper class_94==0 passes; class_94>0 blocks; OOB headroom blocks.
        const bool unlockedPasses = !pe32IsFootprintBlocked(
            {2, 2, 1}, 1, 2, -1, 8, 8, 4,
            [](std::int32_t, std::int32_t, std::int32_t tz) {
                Pe32FootprintCellState s{};
                if (tz == 1) { s.flags = 0x83u; s.occupant = 5u; } // 0x80 door bypass
                if (tz == 2) { s.tileId = 12u; s.classification94 = 0; } // class 0 passable
                return s;
            });
        expectTrue(unlockedPasses, "gap1k12_footprint_unlocked_door_and_upper_class0_pass");

        const bool upperClassBlocks = pe32IsFootprintBlocked(
            {2, 2, 1}, 1, 2, -1, 8, 8, 4,
            [](std::int32_t, std::int32_t, std::int32_t tz) {
                Pe32FootprintCellState s{};
                if (tz == 2) { s.tileId = 12u; s.classification94 = 16; }
                return s;
            });
        const bool oobHeadroomBlocks = pe32IsFootprintBlocked(
            {2, 2, 3}, 1, 2, -1, 8, 8, 4,
            [](std::int32_t, std::int32_t, std::int32_t) { return Pe32FootprintCellState{}; });
        expectTrue(upperClassBlocks && oobHeadroomBlocks,
                   "gap1k12_footprint_upper_class94_and_oob_z_block");

        // FindNearestValidPlacement: dz=+3 + downward gravity drop onto z=0 + species 22 skips occupied fallback.
        Pe32NearestPlacementInput pin{};
        pin.anchor = {3, 3, 5};
        pin.speciesId = 1;
        pin.mapWidthTiles = 8;
        pin.mapHeightTiles = 8;
        pin.mapDepthTiles = 8;
        std::uint32_t rng = 1u;
        const auto dropRes = pe32FindNearestValidPlacement(
            pin, [&]() { return rng++; },
            [](Pe32IntVec3) { return true; },
            [](Pe32IntVec3) { return false; },
            [](Pe32IntVec3 q) { return q.z == 0; }, // ground only at z=0 (5 tiles down -> gravity settle!)
            [](Pe32IntVec3) { return true; });
        expectTrue(dropRes.found && dropRes.cell.z == 0 && !dropRes.usedOccupiedFallback,
                   "gap1k12_placement_gravity_drop_settles_to_z0");

        pin.speciesId = 0x16; // Spying Eye never latches occupied fallback
        const auto sp22NoFallback = pe32FindNearestValidPlacement(
            pin, [&]() { return rng++; },
            [](Pe32IntVec3) { return true; },
            [](Pe32IntVec3) { return false; },
            [](Pe32IntVec3 q) { return q.z == 0; },
            [](Pe32IntVec3) { return false; }); // all cells occupied
        expectTrue(!sp22NoFallback.found, "gap1k12_placement_species22_rejects_occupied_fallback");
    }
}

void testWaveBMovingCasterThrowLead4e2e70() {
    // GAP-1K-15 (#35 0x004E2E70 G08): moving-caster velocity lead (action == 2).
    // Stationary caster (action != 2) must not alter velocity.
    Pe32MovingCasterLeadInput stationary{};
    stationary.casterAction = 0;
    stationary.motionSpeed = 720;
    stationary.casterTile = {3, 3, 2};
    stationary.nextWaypoint = {4, 3, 2};
    stationary.mapWidthTiles = 32;
    stationary.mapHeightTiles = 32;
    float vx = 0.0f, vy = 0.0f, vz = 12.0f;
    expectTrue(!pe32ApplyMovingCasterVelocityLead(vx, vy, vz, stationary),
               "0x4e2e70_g08_stationary_no_lead");
    expectTrue(std::fabs(vx) < 1e-6f && std::fabs(vy) < 1e-6f && std::fabs(vz - 12.0f) < 1e-6f,
               "0x4e2e70_g08_stationary_velocity_unchanged");

    // Moving caster (action == 2): delta tile=(1, 0, 0) -> sub=(32, 0, 0), dist=32, motionSpeed=720 ->
    // scale = (720*4)/(32*72) = 1.25 -> dvx = 1.25 * 32 = 40.0 (or tile-space scaled per 0x4e327f).
    Pe32MovingCasterLeadInput moving = stationary;
    moving.casterAction = 2;
    expectTrue(pe32ApplyMovingCasterVelocityLead(vx, vy, vz, moving),
               "0x4e2e70_g08_moving_applies_lead");
    expectTrue(vx > 0.0f && std::fabs(vy) < 1e-6f && std::fabs(vz - 12.0f) < 1e-6f,
               "0x4e2e70_g08_moving_exact_lead_direction");

    // Integrated vertical throw via pe32SolveBallisticThrowVelocity.
    const auto vNoLead = pe32SolveBallisticThrowVelocity(
        {100, 100, 32}, {100, 100, 64}, 100, 32, 32, 8, {}, true, kPe32BallisticGravity, nullptr);
    const auto vLead = pe32SolveBallisticThrowVelocity(
        {100, 100, 32}, {100, 100, 64}, 100, 32, 32, 8, {}, true, kPe32BallisticGravity, &moving);
    expectTrue(vNoLead.clear && vLead.clear &&
                   std::fabs(vNoLead.vx) < 1e-6f &&
                   std::fabs(vLead.vx - vx) < 1e-4f &&
                   std::fabs(vLead.vz - vNoLead.vz) < 1e-4f,
               "0x4e2e70_g08_vertical_throw_applies_moving_lead");
}

void testBatchDBlastWave4a02e0() {
    // GAP-512B-34 (#13 0x004A02E0): delayed EffectType 0x2c, pool-exhausted immediate fallback,
    // mode-0 terrain + creature (-1,0) + Gooey Blob 0x1a drain, and mode-1 Fire 0x0e / ignition.
    std::vector<Pe32BlastTerrainRecord> terrain(3u);
    terrain[0].blastResistance = kPe32BlastIndestructibleResistance;
    terrain[1].classification94 = 0x10;
    terrain[1].blastResistance = 10u;
    terrain[1].destroyedMorphKind = 0u;
    terrain[1].flagsB0 = 0x08u;

    Pe32BlastWaveGrid wave{};
    wave.center = {5, 5, 2};
    wave.power[Pe32BlastWaveGrid::index(
        kPe32BlastGridCenter, kPe32BlastGridCenter, kPe32BlastGridCenter)] = 40;
    wave.power[Pe32BlastWaveGrid::index(
        kPe32BlastGridCenter + 2, kPe32BlastGridCenter, kPe32BlastGridCenter)] = 25;

    // 1. Delayed EffectType 0x2c with pool budget = 1 -> 1 delayed, 1 immediate fallback.
    std::int32_t recordedDelay = -1;
    std::int32_t damagedOwner = 99;
    std::int32_t damagedSource = 99;
    int blobDrained = 0;
    Pe32BlastWaveDispatchCallbacks cb0{};
    int delayedBudget = 1;
    cb0.spawnDelayedBlastCell = [&](std::int32_t, std::int32_t, std::int32_t,
                                    std::int32_t, std::int32_t delay,
                                    Pe32BlastWaveMode) -> bool {
        if (delayedBudget > 0) {
            --delayedBudget;
            recordedDelay = delay;
            return true;
        }
        return false;
    };
    cb0.probeCreatureMidHeightMatch = [](std::int32_t wx, std::int32_t, std::int32_t) {
        return wx == 7;
    };
    cb0.damageCreature = [&](std::int32_t, std::int32_t, std::int32_t, std::int32_t,
                             std::int32_t ownerId, std::int32_t sourceId) {
        damagedOwner = ownerId;
        damagedSource = sourceId;
    };
    cb0.drainGooeyBlob = [&](std::int32_t, std::int32_t, std::int32_t, std::int32_t) {
        ++blobDrained;
        return true;
    };
    auto getCell0 = [](std::int32_t wx, std::int32_t, std::int32_t) -> Pe32BlastMorphCellState {
        Pe32BlastMorphCellState st{};
        if (wx == 7) {
            st.kind = 1u;
            st.occupant = 3u;
            st.flags = 0x20u; // Gooey Blob present (flags & 0x30 != 0 && !(flags & 0x10))
        }
        return st;
    };
    int sets0 = 0;
    auto setCell0 = [&](std::int32_t, std::int32_t, std::int32_t,
                        const Pe32BlastMorphCellState&) { ++sets0; };
    const auto sum0 = pe32ApplyBlastWave(
        wave, Pe32BlastWaveMode::explosive, 2, 16, 16, 8, terrain,
        getCell0, setCell0, nullptr, &cb0);
    expectEq(sum0.delayedCellsSpawned, 1u, "0x4a02e0_delayed_0x2c_spawned");
    expectEq(recordedDelay, 1, "0x4a02e0_center_delay_eq_1");
    expectEq(sum0.immediateFallbackCells, 1u, "0x4a02e0_pool_exhausted_fallback");
    expectEq(sum0.creaturesDamaged, 1u, "0x4a02e0_mode0_creature_damaged");
    expectEq(damagedOwner, -1, "0x4a02e0_mode0_creature_owner_neg1");
    expectEq(damagedSource, 0, "0x4a02e0_mode0_creature_source_0");
    expectEq(sum0.gooeyBlobsDrained, 1u, "0x4a02e0_mode0_blob_drained");
    expectTrue(sets0 > 0 && blobDrained == 1, "0x4a02e0_mode0_terrain_and_blob_called");

    // 2. Mode 1 (fire wave): non-air spawns Fire 0x0e; air with creature ignites with casterOwner.
    std::int32_t ignitedOwner = -1;
    Pe32BlastWaveDispatchCallbacks cb1{};
    cb1.probeCreatureMidHeightMatch = [](std::int32_t wx, std::int32_t, std::int32_t) {
        return wx == 5;
    };
    cb1.igniteCreature = [&](std::int32_t, std::int32_t, std::int32_t, std::int32_t co) {
        ignitedOwner = co;
    };
    cb1.spawnFireEffect = [](std::int32_t, std::int32_t, std::int32_t, std::int32_t) {
        return true;
    };
    auto getCell1 = [](std::int32_t wx, std::int32_t, std::int32_t) -> Pe32BlastMorphCellState {
        Pe32BlastMorphCellState st{};
        if (wx == 5) {
            st.kind = 0u;
            st.occupant = 2u;
        } else if (wx == 7) {
            st.kind = 1u;
        }
        return st;
    };
    const auto sum1 = pe32ApplyBlastWave(
        wave, Pe32BlastWaveMode::fireWave, 4, 16, 16, 8, terrain,
        getCell1, setCell0, nullptr, &cb1);
    expectEq(sum1.creaturesIgnited, 1u, "0x4a02e0_mode1_air_creature_ignited");
    expectEq(ignitedOwner, 4, "0x4a02e0_mode1_ignite_caster_owner");
    expectEq(sum1.fireEffectsSpawned, 1u, "0x4a02e0_mode1_nonair_fire_spawned");
}

void testSkyDropImpactTrace48a270() {
    // GAP-512B-36 (#73 0x0048A270 Effect::TraceSkyDropImpact): exercises G01..G08 T/F arms.
    auto emptyCell = [](std::int32_t, std::int32_t, std::int32_t) {
        return Pe32SkyDropCellInfo{};
    };
    auto noVoxel = [](std::uint16_t, std::int32_t, std::int32_t, std::int32_t) {
        return false;
    };
    auto noCreature = [](std::int32_t) -> std::optional<Pe32ProjectileTarget> {
        return std::nullopt;
    };

    // G01: OOB column X/Y returns valid == false (0).
    {
        const auto oobX = pe32TraceSkyDropImpact({-1, 64, 16}, -1, 16, 16, 8, emptyCell, noVoxel, noCreature);
        expectTrue(!oobX.valid, "0x48a270_G01_negX_aborts");
        const auto oobXHi = pe32TraceSkyDropImpact({16 * 32, 64, 16}, -1, 16, 16, 8, emptyCell, noVoxel, noCreature);
        expectTrue(!oobXHi.valid, "0x48a270_G01_hiX_aborts");
        const auto oobYHi = pe32TraceSkyDropImpact({64, 16 * 32, 16}, -1, 16, 16, 8, emptyCell, noVoxel, noCreature);
        expectTrue(!oobYHi.valid, "0x48a270_G01_hiY_aborts");
    }

    // G02 + G03 + G08: open-air descent from mapDepth*16 (128) down to targetEndZ (32)
    // refreshes cell only on Z-layer transitions (6 layers: 7,6,5,4,3,2), latches
    // impactFineZ = 0x20, hitCreatureSlot = -1, state = 1, resetStartFineZ = 127.
    {
        const auto air = pe32TraceSkyDropImpact({5 * 32 + 16, 5 * 32 + 16, 32}, -1, 16, 16, 8,
                                                emptyCell, noVoxel, noCreature);
        expectTrue(air.valid && air.reachedTargetEndZ && !air.hitTerrainVoxel, "0x48a270_G03_endZ_reached");
        expectEq(air.impactFineZ, 0x20, "0x48a270_G03_endZ_latches_0x20");
        expectEq(air.hitCreatureSlot, -1, "0x48a270_G03_endZ_clears_target");
        expectEq(air.state, 1, "0x48a270_G03_endZ_state1");
        expectEq(air.resetStartFineZ, 8 * 16 - 1, "0x48a270_G08_resetStartZ");
        expectEq(air.zLayerRefreshes, 6u, "0x48a270_G02_layer_refreshes_only_on_Z_change");
    }

    // G04: 8x8x4 sub-voxel probe — hollow upper half of tile (5,5,4) passes through,
    // solid lower voxel at vz == 1 (fineZ = 4*16 + 7 = 71) latches impactFineZ == 71.
    {
        auto cellFn = [](std::int32_t tx, std::int32_t ty, std::int32_t tz) {
            Pe32SkyDropCellInfo info{};
            if (tx == 5 && ty == 5 && tz == 4)
                info.tileId = 7u;
            return info;
        };
        Pe32VoxelMask32 partialMask{};
        // Fill vz == 1 (bytes 8..15) solid, leave vz == 2,3 (bytes 16..31) air.
        for (std::size_t i = 8u; i < 16u; ++i)
            partialMask[i] = 0xffu;
        auto voxelFn = [&](std::uint16_t tid, std::int32_t vx, std::int32_t vy, std::int32_t vz) {
            return tid == 7u && pe32IsTerrainVoxelSolid(partialMask, vx, vy, vz);
        };
        const auto hitVox = pe32TraceSkyDropImpact({5 * 32 + 16, 5 * 32 + 16, 0}, -1, 16, 16, 8,
                                                   cellFn, voxelFn, noCreature);
        expectTrue(hitVox.valid && hitVox.hitTerrainVoxel, "0x48a270_G04_partial_voxel_hit");
        expectEq(hitVox.impactFineZ, 4 * 16 + 7, "0x48a270_G04_top_of_vz1_latched");
        expectEq(hitVox.hitCreatureSlot, -1, "0x48a270_G04_voxel_clears_target");
    }

    // G05 + G06 + G07: 27-neighbor 3D hitbox interception excludes casterSlot (slot 0) at z=5
    // and intercepts a 2x2 enemy creature (slot 3) anchored in neighbor cell (4,5,3) whose
    // 2x2 hitbox overlaps column (5,5) at z=3 (fineZ top = 3*16 + 2*16 - 1 = 79).
    {
        auto cellFn = [](std::int32_t tx, std::int32_t ty, std::int32_t tz) {
            Pe32SkyDropCellInfo info{};
            if (tx == 5 && ty == 5 && tz == 5)
                info.occupant = 0u; // Caster standing directly in column above
            else if (tx == 4 && ty == 5 && tz == 3)
                info.occupant = 3u; // 2x2 enemy anchored at neighbor (4,5,3)
            return info;
        };
        auto creatureFn = [](std::int32_t slot) -> std::optional<Pe32ProjectileTarget> {
            Pe32ProjectileTarget t{};
            t.creatureId = slot;
            if (slot == 0) {
                t.subPos = {5 * 32, 5 * 32, 5 * 16};
                t.hitbox = Pe32CreatureHitbox::init(2, false);
                return t;
            }
            if (slot == 3) {
                t.subPos = {4 * 32, 5 * 32, 3 * 16};
                t.hitbox = Pe32CreatureHitbox::init(2, true); // 2x2 extends into x=5
                return t;
            }
            return std::nullopt;
        };
        const auto hitCr = pe32TraceSkyDropImpact({5 * 32 + 12, 5 * 32 + 16, 0}, /*casterSlot=*/0,
                                                  16, 16, 8, cellFn, noVoxel, creatureFn);
        expectTrue(hitCr.valid && !hitCr.hitTerrainVoxel, "0x48a270_G07_creature_hitbox_hit");
        expectEq(hitCr.hitCreatureSlot, 3, "0x48a270_G06_G07_skips_caster_hits_neighbor_2x2");
        expectEq(hitCr.impactFineZ, 3 * 16 + 2 * 16 - 1, "0x48a270_G07_latches_top_hitbox_fineZ");
        expectEq(hitCr.resetStartFineZ, 8 * 16 - 1, "0x48a270_G07_resets_startZ");

        // 5. strictPe32CenterCellOnly reproduces 0x0048a3ed ebx==0-only occupant scan:
        //    neighbor slot 3 at x=4 is skipped, while a center-cell occupant at x=5 still hits.
        const auto centerOnlyMiss = pe32TraceSkyDropImpact(
            {5 * 32 + 12, 5 * 32 + 16, 0}, /*casterSlot=*/0, 16, 16, 8, cellFn, noVoxel,
            creatureFn, std::nullopt, /*strictPe32CenterCellOnly=*/true);
        expectTrue(centerOnlyMiss.valid && centerOnlyMiss.hitCreatureSlot == -1 &&
                       centerOnlyMiss.reachedTargetEndZ,
                   "0x48a270_strict_center_only_skips_neighbor");
    }
}

void testGap15BallisticThrowApexAndCasterLead() {
    // 1. G07 (0x004e2b56): unobstructed apex wins over blocked apex.
    const std::vector<Pe32BallisticApexCandidate> mixed{
        {true, 1.0f, 0.0f, 2.0f, 100.0f},
        {false, 3.0f, 4.0f, 5.0f, 50.0f},
        {false, 6.0f, 7.0f, 8.0f, 149.0f},
    };
    const auto clearSol = pe32SolveBallisticThrowVelocity(mixed);
    expectTrue(clearSol.unobstructed && !clearSol.usedBlockedFallback && !clearSol.appliedCasterLead &&
                   clearSol.selectedIndex == 1u && clearSol.vx == 3.0f && clearSol.vy == 4.0f &&
                   clearSol.vz == 5.0f,
               "0x004e2b56_selects_first_unobstructed_apex");

    // 2. G07 fallback: when all blocked, selects highest speedSquared candidate.
    const std::vector<Pe32BallisticApexCandidate> allBlocked{
        {true, 1.0f, 0.0f, 2.0f, 40.0f},
        {true, 2.0f, 1.0f, 3.0f, 125.0f},
        {true, 0.5f, 0.5f, 1.0f, 20.0f},
    };
    const auto fbSol = pe32SolveBallisticThrowVelocity(allBlocked);
    expectTrue(!fbSol.unobstructed && fbSol.usedBlockedFallback && fbSol.selectedIndex == 1u &&
                   fbSol.vx == 2.0f,
               "0x004e2b5a_all_blocked_fallback_highest_vsq");

    // 3. G08 (0x004e2c53..0x004e2e10): moving-caster velocity lead only when 0<=slot<125 && action==2.
    Pe32MovingCasterMotion stationary{};
    stationary.casterSlot = 0;
    stationary.casterAction = 1u;
    stationary.casterCell = {10, 10, 2};
    stationary.waypointCell = {12, 10, 2};
    stationary.moveSpeed = 36u;
    stationary.mapWidthTiles = 64;
    stationary.mapHeightTiles = 64;
    const auto noLead = pe32SolveBallisticThrowVelocity(mixed, stationary);
    expectTrue(!noLead.appliedCasterLead && noLead.vx == 3.0f,
               "0x004e2c84_stationary_caster_skips_lead");

    Pe32MovingCasterMotion outOfBounds = stationary;
    outOfBounds.casterSlot = 125;
    outOfBounds.casterAction = 2u;
    expectTrue(!pe32SolveBallisticThrowVelocity(mixed, outOfBounds).appliedCasterLead,
               "0x004e2c5c_caster_slot_ge_125_skips_lead");

    Pe32MovingCasterMotion walking = stationary;
    walking.casterAction = 2u;
    // dx=+2, dy=0, dz=0, dist=2, speed=36 -> scale=(36*4)/(2*72)=1.0 -> vx+=2.0
    const auto ledSol = pe32SolveBallisticThrowVelocity(mixed, walking);
    expectTrue(ledSol.appliedCasterLead && std::abs(ledSol.vx - 5.0f) < 1e-4f &&
                   std::abs(ledSol.vy - 4.0f) < 1e-4f && std::abs(ledSol.vz - 5.0f) < 1e-4f,
               "0x004e2d53_moving_caster_adds_exact_segment_lead");
}

void testPlacementRingCase1And5AndBallisticCreatureBlocking() {
    // 1. Regression for Chaos.exe 0x004F5230 jump table 0x004f5a14 (case 1 vs case 5):
    //    Previously case 1 was (-r, k) duplicating case 2 when k==0 and omitting (0, +r) South
    //    and (-r, +r) SW. Verify all 8 ring offsets at r=2 (k=0 cardinals + k=1 octants + k=2 diagonals).
    constexpr Pe32IntVec3 anchor{20, 20, 4};
    const Pe32IntVec3 targets[] = {
        {22, 20, 4}, // ( +r,  0) East  (case 0, k=0)
        {20, 22, 4}, // (  0, +r) South (case 1, k=0) <-- previously omitted!
        {18, 20, 4}, // ( -r,  0) West  (case 2, k=0)
        {20, 18, 4}, // (  0, -r) North (case 3, k=0)
        {22, 21, 4}, // ( +r, +1) (case 0, k=1)
        {19, 22, 4}, // ( -1, +r) (case 1, k=1) <-- previously omitted!
        {18, 21, 4}, // ( -r, +1) (case 5, k=1)
        {18, 22, 4}, // ( -r, +r) SW diagonal (case 1/5, k=r) <-- previously omitted!
    };
    for (const auto& tgt : targets) {
        Pe32NearestPlacementInput in{};
        in.anchor = anchor;
        in.speciesId = 1;
        in.canFly = true;
        in.mapWidthTiles = 64;
        in.mapHeightTiles = 64;
        in.mapDepthTiles = 16;
        in.wrapToroidal = true;
        std::uint32_t rngState = 12345u;
        auto rng = [&]() -> std::uint32_t {
            rngState = rngState * 1664525u + 1013904223u;
            return rngState;
        };
        const auto placed = pe32FindNearestValidPlacement(
            in, rng,
            [&](Pe32IntVec3 p) { return p == tgt; },
            [](Pe32IntVec3) { return false; },
            [](Pe32IntVec3) { return true; },
            [](Pe32IntVec3) { return true; });
        expectTrue(placed.found && placed.cell == tgt,
                   "0x4f5230_must_reach_all_cardinals_and_octants");
    }

    // 2. Regression for Chaos.exe 0x004e1db0 creature blocking (0x004e2642..0x004e289f):
    //    (a) Clear ballistic shot from Elf muzzle (256,2149,112) to Basilisk aim (432,2032,89) at speed=28.
    const auto clearShot = pe32SolveBallisticThrowVelocity(
        {256, 2149, 112}, {432, 2032, 89}, 28, 128, 128, 16,
        [](std::int32_t, std::int32_t, std::int32_t, std::int32_t, std::int32_t, std::int32_t) {
            return false;
        },
        true);
    expectTrue(clearShot.clear, "0x4e1db0_elf_arrow_to_basilisk_clear");

    //    (b) Ground-targeted throw (10,71,4 -> 11,64,4; tz=72) blocked by creature standing on (11,64,4)
    //        whose aim center lies in Z=6 (cAimZ=97 != tz=72): must block all arcs (clear=false).
    const auto blockedByOccupant = pe32SolveBallisticThrowVelocity(
        {336, 2288, 97}, {368, 2064, 72}, 28, 128, 128, 16,
        nullptr, true, kPe32BallisticGravity, nullptr,
        [](std::int32_t cx, std::int32_t cy, std::int32_t zCell,
           std::int32_t, std::int32_t, bool,
           const std::function<void(std::int32_t, std::int32_t)>& blockSpan) {
            if (cx == 11 && cy == 64 && zCell == 4) {
                for (std::int32_t zi = 65; zi < 80; zi += 4)
                    blockSpan(zi, 4);
            }
        });
    expectTrue(!blockedByOccupant.clear,
               "0x4e1db0_occupant_on_ground_target_blocks_throw_arc");
}

void testVerticalThrowFullColumnBlock4e2ee0() {
    // Regression for Chaos.exe 0x004e2ee0..0x004e31c9 (dx == 0 && dy == 0 vertical throw):
    // Must scan every Z cell from (zMin >> 4) through (zMax >> 4) across all 4 voxel slices
    // without exempting cz == (tz >> 4).
    const Pe32IntVec3 src{49 * 32 + 16, 74 * 32 + 16, 7 * 16 + 20}; // elevated caster on z=7
    const Pe32IntVec3 dst{49 * 32 + 16, 74 * 32 + 16, 6 * 16 + 8};  // solid ground directly below (z=6)
    const auto solidFloor = [](std::int32_t cx, std::int32_t cy, std::int32_t cz,
                               std::int32_t, std::int32_t, std::int32_t) -> bool {
        return cx == 49 && cy == 74 && cz == 6;
    };
    const auto blockedDown = pe32SolveBallisticThrowVelocity(
        src, dst, 20, 128, 128, 16, solidFloor, true);
    expectTrue(!blockedDown.clear,
               "0x4e2ee0_vertical_throw_into_solid_target_z_cell_must_block");

    // Clear column returns clear=true.
    const auto emptyCol = [](std::int32_t, std::int32_t, std::int32_t,
                             std::int32_t, std::int32_t, std::int32_t) -> bool {
        return false;
    };
    const auto clearDown = pe32SolveBallisticThrowVelocity(
        src, dst, 20, 128, 128, 16, emptyCol, true);
    expectTrue(clearDown.clear,
               "0x4e2ee0_vertical_throw_in_open_column_must_succeed");

    // Upward vertical throw where only top voxel slice vz==3 of target Z cell (zMax>>4) is solid
    // must also block because all 4 voxel slices (0..3) of each Z cell are tested.
    const Pe32IntVec3 srcLow{49 * 32 + 16, 74 * 32 + 16, 5 * 16 + 8};
    const Pe32IntVec3 dstHigh{49 * 32 + 16, 74 * 32 + 16, 8 * 16 + 8};
    const auto ceilingSlice = [](std::int32_t cx, std::int32_t cy, std::int32_t cz,
                                 std::int32_t, std::int32_t, std::int32_t vz) -> bool {
        return cx == 49 && cy == 74 && cz == 8 && vz == 3;
    };
    const auto blockedUp = pe32SolveBallisticThrowVelocity(
        srcLow, dstHigh, 20, 128, 128, 16, ceilingSlice, true);
    expectTrue(blockedUp.clear == false,
               "0x4e2ee0_vertical_throw_checks_all_4_voxel_slices_of_zmax_cell");
}

void testBlastTotemResistanceOrderAndZeroNormalRicochetRbf19() {
    // 1. Chaos.exe 0x004eb070..0x004eb0cd: blastResistance must gate [0x14d..0x16e] totem collapse.
    {
        std::vector<Pe32BlastTerrainRecord> terrain(0x170u);
        terrain[0x150u].blastResistance = 120u;
        Pe32BlastMorphCellState totemCell{};
        totemCell.kind = 0x150u;
        bool collapsed = false;
        Pe32BlastEffectCallbacks cb{};
        cb.collapseTotemColumn = [&](std::int32_t, std::int32_t, std::int32_t) {
            collapsed = true;
            return true;
        };
        const auto resisted = pe32ApplyBlastDamageToCell(
            {3, 3, 2}, 80, 16, 16, 8, terrain,
            [&](std::int32_t, std::int32_t, std::int32_t) { return totemCell; },
            [&](std::int32_t, std::int32_t, std::int32_t, const Pe32BlastMorphCellState&) {},
            &cb);
        expectTrue(!collapsed && resisted.empty(),
                   "0x4eb070_totem_collapse_blocked_when_power_below_blast_resistance");

        const auto broken = pe32ApplyBlastDamageToCell(
            {3, 3, 2}, 150, 16, 16, 8, terrain,
            [&](std::int32_t, std::int32_t, std::int32_t) { return totemCell; },
            [&](std::int32_t, std::int32_t, std::int32_t, const Pe32BlastMorphCellState&) {},
            &cb);
        expectTrue(collapsed && broken.empty(),
                   "0x4eb0cd_totem_collapse_fires_when_power_meets_blast_resistance");
    }

    // 2. RBF-19 (0x004f7508 -> 0x0059bee0): thin 1-voxel vertical pillar produces 2 antiparallel
    //    surface tangents (0,0,-4) and (0,0,+4) -> nLenSq == 0.
    //    Native default cleanly reverses velocity; strictPe32ZeroNormalNan targets {0, 0, 0}.
    {
        auto thinPillar = [](std::int32_t subX, std::int32_t subY, std::int32_t subZ) -> bool {
            const std::int32_t vx = subX & ~3;
            const std::int32_t vy = subY & ~3;
            const std::int32_t vz = subZ & ~3;
            return vx == 1376 && vy == 1824 && (vz == 124 || vz == 128 || vz == 132);
        };
        const Pe32IntVec3 prevOpen{1376, 1828, 129};
        const Pe32IntVec3 hitSub{1376, 1827, 129};
        const Pe32IntVec3 segOrigin{1376, 1924, 129};
        const Pe32IntVec3 segTarget{1376, 1828, 129};

        const auto refl = pe32ReflectVelocityOnVoxels(
            prevOpen, 1.0f, 0.0f, -96.0f, 0.0f, 100, 100, 30, thinPillar, 0);
        expectTrue(refl.reflected && refl.surfaceNeighborCount == 2 && refl.zeroNormalDegenerate,
                   "rbf19_thin_pillar_sets_zero_normal_degenerate_flag");

        const auto nativeDefault = pe32ComputeRicochetTrajectory(
            prevOpen, hitSub, segOrigin, segTarget, 100, 100, 30, thinPillar, 1.0f, 0, false);
        expectTrue(nativeDefault.reflected &&
                       nativeDefault.nextTargetSub.x == 1376 &&
                       nativeDefault.nextTargetSub.y == 1924 &&
                       nativeDefault.nextTargetSub.z == 129,
                   "rbf19_native_default_reverses_velocity_cleanly");

        const auto pe32Strict = pe32ComputeRicochetTrajectory(
            prevOpen, hitSub, segOrigin, segTarget, 100, 100, 30, thinPillar, 1.0f, 0, true);
        expectTrue(pe32Strict.reflected &&
                       pe32Strict.nextTargetSub.x == 0 &&
                       pe32Strict.nextTargetSub.y == 0 &&
                       pe32Strict.nextTargetSub.z == 0,
                   "rbf19_strict_pe32_reproduces_zero_normal_nan_ftol_origin_target");
    }
}

void testCoarseBallisticClassification94Height4e289f() {
    // Exact Chaos.exe 0x004e289f..0x004e2996: fineCheck == false passes
    // TerrainDef[kind].classification_94 directly as the obstacle height in pixels
    // rather than hardcoding 16px per non-empty cell.
    // Source at (1, 1, 2) -> (64, 64, 32), target at (7, 1, 2) -> (224, 64, 32), speed 20.
    // Intervening wall column at x=4, y=1, z=2 (zPx=32):
    // - A flat ground slab (classification_94 == 0) must NOT block the throw arc.
    // - A full 16px wall blocking z=2..14 must block the arc when ceiling is also low.
    const Pe32IntVec3 startSub{32, 32, 32};
    const Pe32IntVec3 targetSub{224, 32, 32};
    auto lowSlabProbe = [](std::int32_t cx, std::int32_t cy, std::int32_t cz) -> std::int32_t {
        if (cx == 4 && cy == 1 && cz == 2)
            return 0; // classification_94 == 0 (flat passable ledge)
        if (cx == 4 && cy == 1 && cz >= 3 && cz <= 15)
            return 16; // low overhang right above z=2
        return -1;
    };
    const auto clearUnderOverhang = pe32SolveBallisticThrowVelocity(
        startSub, targetSub, 24, 16, 16, 16, {}, /*fineCheck=*/false,
        kPe32BallisticGravity, nullptr, {}, lowSlabProbe);
    expectTrue(clearUnderOverhang.clear && clearUnderOverhang.apexHeight < 48,
               "coarse_ballistic_class94_0px_slab_clears_under_overhang");

    auto tallWallProbe = [](std::int32_t cx, std::int32_t cy, std::int32_t cz) -> std::int32_t {
        if (cx == 4 && cy == 1 && cz >= 2 && cz <= 15)
            return 16; // full 16px wall closing the gap
        return -1;
    };
    const auto blockedByTallWall = pe32SolveBallisticThrowVelocity(
        startSub, targetSub, 24, 16, 16, 16, {}, /*fineCheck=*/false,
        kPe32BallisticGravity, nullptr, {}, tallWallProbe);
    expectTrue(!blockedByTallWall.clear,
               "coarse_ballistic_class94_16px_wall_blocks_arc");
}

} // namespace

int main() {
    testRangeChecksAndToroidalSeams();
    testVoxelMaskAndCreatureHitbox();
    testLosRaymarchWallAndMagicMistBlinding();
    testBallisticArcAndLinearSweep();
    testSplashBlastRadiusAndToroidalKnockback();
    testRangedKiteSelection50b650();
    testConePushback4f6390();
    testVoxelRicochet4f6ae0And48ee40();
    testBlastWaveAttenuation49f7e0And49f6e0();
    testBlastTerrainMorphing4a02e0And4eb040();
    testTerrainCellReset4eb8a0();
    testCoordRangedFire515350();
    testGroupSpreadSpiral517a50();
    testMapObservationPointIntel52b8a0();
    testFallShatter513af0();
    testVoxelFaceContactAndFloatingCollapse4e3990And501810();
    testGooeyBlobStrike50ec80();
    testFallingCorpseCellFlags509630();
    testBresenhamPath4f61f0();
    testRandomUnusedPopAllocation4f0e70();
    testPe32LosProjectileEdgeBranches();
    testStage2WaveAGaps09_10_12();
    testWaveBMovingCasterThrowLead4e2e70();
    testBatchDBlastWave4a02e0();
    testSkyDropImpactTrace48a270();
    testGap15BallisticThrowApexAndCasterLead();
    testPlacementRingCase1And5AndBallisticCreatureBlocking();
    testVerticalThrowFullColumnBlock4e2ee0();
    testBlastTotemResistanceOrderAndZeroNormalRicochetRbf19();
    testCoarseBallisticClassification94Height4e289f();
    if (gFailures != 0) {
        std::cerr << gFailures << " failure(s)\n";
        return EXIT_FAILURE;
    }
    std::cout << "pe32-los-projectile-test: PASS\n";
    return EXIT_SUCCESS;
}
