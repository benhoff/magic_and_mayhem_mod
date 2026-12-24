#include "pe32_iso_projection.hpp"

#include <cstdlib>
#include <iostream>

using namespace mnm::render;

namespace {

int gFailures = 0;

void expectEq(int actual, int expected, const char* label) {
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

void testTruncDiv2Parity() {
    // Matches x86 `cdq; sub eax, edx; sar eax, 1` (truncation toward zero, NOT floor).
    expectEq(pe32TruncDiv2(5), 2, "tdiv2(+5)");
    expectEq(pe32TruncDiv2(-5), -2, "tdiv2(-5)");
    expectEq(pe32TruncDiv2(-1), 0, "tdiv2(-1)");
    expectEq(pe32TruncDiv2(1), 0, "tdiv2(+1)");
    expectEq(pe32TruncDiv2(-2), -1, "tdiv2(-2)");
    expectEq(pe32TruncDiv2(0), 0, "tdiv2(0)");
}

void testFourRotationProjectionAndOddDeltas() {
    Pe32IsoCamera cam;
    cam.viewLeft = 0;
    cam.viewTop = 0;
    cam.viewWidth = 640;
    cam.viewHeight = 480;
    cam.tileX = 10;
    cam.tileY = 10;
    cam.tileZ = 2;
    cam.offX = 0;
    cam.offY = 0;
    cam.offZ = 0;

    // camSub = (336, 336, 32). World sub = (305, 316, 16) -> dx=+31, dy=+20, dz=+16.
    // dx+dy = +51 -> tdiv2 = +25; dx-dy = +11 -> tdiv2 = +5.
    const Pe32ScreenPoint expectedPos[4] = {
        {320 + 20 - 31, 240 + 16 - 25}, // rot 0: (309, 231)
        {320 - 31 - 20, 240 + 16 + 5},  // rot 1: (269, 261)
        {320 + 31 - 20, 240 + 16 + 25}, // rot 2: (331, 281)
        {320 + 31 + 20, 240 + 16 - 5},  // rot 3: (371, 251)
    };
    for (std::uint8_t rot = 0; rot < 4; ++rot) {
        cam.rotation = rot;
        const Pe32ScreenPoint p = pe32ProjectSubTile(cam, 305, 316, 16, 64, 64);
        expectEq(p.x, expectedPos[rot].x, "rot_pos_x");
        expectEq(p.y, expectedPos[rot].y, "rot_pos_y");
    }

    // Negative odd sum: world sub = (341, 336, 32) -> dx=-5, dy=0, dz=0.
    // tdiv2(-5) = -2 (NOT -3 as Python floor-div would give).
    cam.rotation = 0;
    const Pe32ScreenPoint negOdd = pe32ProjectSubTile(cam, 341, 336, 32, 64, 64);
    expectEq(negOdd.x, 325, "neg_odd_rot0_x");
    expectEq(negOdd.y, 242, "neg_odd_rot0_y");
}

void testToroidalSeamWrapAndInversePick() {
    Pe32IsoCamera cam;
    cam.viewWidth = 800;
    cam.viewHeight = 600;
    cam.tileX = 1;
    cam.tileY = 0;
    cam.tileZ = 4;

    // 64-tile map (2048 sub-units). Tile 63 is 2 tiles left of tile 1 -> dx = +64 sub-units.
    cam.rotation = 0;
    const Pe32ScreenPoint seam = pe32ProjectTileCenter(cam, 63, 0, 4, 64, 64);
    expectEq(seam.x, 400 - 64, "seam_rot0_x");
    expectEq(seam.y, 300 - 32, "seam_rot0_y");

    // Round-trip projection -> pick across all 4 rotations and toroidal wrap boundary.
    const int testTiles[][2] = {{1, 0}, {0, 0}, {63, 0}, {63, 63}, {5, 60}, {2, 3}};
    for (std::uint8_t rot = 0; rot < 4; ++rot) {
        cam.rotation = rot;
        for (const auto& t : testTiles) {
            const Pe32ScreenPoint sp = pe32ProjectTileCenter(cam, t[0], t[1], 4, 64, 64);
            const Pe32IsoTileXY picked = pe32PickTileAtZ(cam, sp.x, sp.y, 4, 64, 64);
            expectEq(picked.x, t[0], "roundtrip_pick_x");
            expectEq(picked.y, t[1], "roundtrip_pick_y");
        }
    }

    // Regression (UBSan): negative tile coordinates must wrap cleanly without signed left-shift UB.
    cam.rotation = 0;
    const Pe32ScreenPoint negWrap = pe32ProjectTileCenter(cam, -1, -2, -1, 64, 64);
    const Pe32ScreenPoint posWrap = pe32ProjectTileCenter(cam, 63, 62, -1, 64, 64);
    expectEq(negWrap.x, posWrap.x, "neg_tile_wrap_x");
    expectEq(negWrap.y, posWrap.y, "neg_tile_wrap_y");
    const Pe32IsoTileXY negPick = pe32PickTileAtZ(cam, negWrap.x, negWrap.y, -1, 64, 64);
    expectEq(negPick.x, 63, "neg_tile_pick_x");
    expectEq(negPick.y, 62, "neg_tile_pick_y");
}

void testSelectToleranceAndChaosCfgParser() {
    const char* sampleCfg =
        "[GLOBAL_OPTIONS]\n"
        "SelectTolerence = 45 ; retail spelling\n"
        "WaterLevel = 6\n";
    expectEq(pe32ParseSelectToleranceFromChaosCfg(sampleCfg), 45, "cfg_retail_select_tol");
    expectEq(pe32ParseSelectToleranceFromChaosCfg("[OTHER]\nSelectTolerence = 12\n", 45),
             45,
             "cfg_wrong_section_default");
    expectEq(pe32ParseSelectToleranceFromChaosCfg("[GLOBAL_OPTIONS]\nSelectTolerence = -7\n", 45),
             -7,
             "cfg_unclamped_atoi");

    expectTrue(pe32IsWithinSelectTolerance({100, 100}, {145, 100}, 45), "tol_exact_edge");
    expectTrue(!pe32IsWithinSelectTolerance({100, 100}, {146, 100}, 45), "tol_just_outside");
    expectTrue(pe32IsWithinSelectTolerance({100, 100}, {131, 131}, 45), "tol_diag_inside");
    expectTrue(!pe32IsWithinSelectTolerance({100, 100}, {132, 132}, 45), "tol_diag_outside");
    expectTrue(!pe32IsWithinSelectTolerance({100, 100}, {100, 100}, -1), "tol_negative_rejects");
}

} // namespace

int main() {
    testTruncDiv2Parity();
    testFourRotationProjectionAndOddDeltas();
    testToroidalSeamWrapAndInversePick();
    testSelectToleranceAndChaosCfgParser();
    if (gFailures != 0) {
        std::cerr << gFailures << " failure(s)\n";
        return EXIT_FAILURE;
    }
    std::cout << "renderer-pe32-iso-projection-test: PASS\n";
    return EXIT_SUCCESS;
}
