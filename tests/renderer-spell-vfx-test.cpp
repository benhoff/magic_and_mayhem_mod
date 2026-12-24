#include "spell_vfx.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void require(bool condition, const std::string& message) {
    if (!condition)
        throw std::runtime_error("FAILED: " + message);
}

mnm::render::Image makeSolidImage(int w, int h, mnm::render::Rgb8 fill) {
    mnm::render::Image img;
    img.width = w;
    img.height = h;
    img.pixels.assign(static_cast<std::size_t>(w) * static_cast<std::size_t>(h),
                      mnm::render::packRgb565(fill));
    return img;
}

int lumaOf(std::uint32_t pixel) {
    const auto c = mnm::render::unpackRgb565(pixel);
    return static_cast<int>(c.r) * 3 + static_cast<int>(c.g) * 6 + static_cast<int>(c.b);
}

std::uint32_t pixelAt(const mnm::render::Image& img, int x, int y) {
    return img.pixels[static_cast<std::size_t>(y) * static_cast<std::size_t>(img.width) +
                      static_cast<std::size_t>(x)];
}

void testRgb565Helpers() {
    using namespace mnm::render;
    const auto red = packRgb565({255, 0, 0});
    const auto green = packRgb565({0, 255, 0});
    const auto blue = packRgb565({0, 0, 255});
    require(red == 0xf800u && green == 0x07e0u && blue == 0x001fu, "RGB565 primary masks");

    const auto ur = unpackRgb565(red);
    require(ur.r == 255 && ur.g == 0 && ur.b == 0, "Unpack red saturates cleanly");

    // Additive blend must saturate at 255, never wrap around.
    const auto sat = blendRgb565Additive(packRgb565({220, 220, 220}), {200, 200, 200}, 255);
    require(sat == 0xffffu, "Additive blend saturates to pure white without wrap");

    // Zero alpha/intensity leaves destination untouched.
    const auto orig = packRgb565({80, 120, 160});
    require(blendRgb565Alpha(orig, {255, 0, 0}, 0) == orig, "Alpha 0 preserves dst");
    require(blendRgb565Additive(orig, {255, 255, 255}, 0) == orig, "Additive 0 preserves dst");
    require(blendRgb565Alpha(orig, {255, 0, 0}, 255) == red, "Alpha 255 replaces dst");
}

void testGroundRingsAndClipping() {
    using namespace mnm::render;
    auto canvas = makeSolidImage(160, 120, {24, 32, 24});
    const auto bgPixel = pixelAt(canvas, 0, 0);

    const auto hazard = makeHazardRing(80.0f, 60.0f, 40.0f, 20.0f, {255, 160, 40}, {220, 64, 16}, 0.25f);
    const std::size_t touched = drawGroundRing(canvas, hazard);
    require(touched > 400, "Hazard ground ring should rasterize >400 pixels");
    require(pixelAt(canvas, 0, 0) == bgPixel && pixelAt(canvas, 159, 119) == bgPixel,
            "Pixels outside ground ring bounding box stay untouched");
    require(lumaOf(pixelAt(canvas, 120, 60)) > lumaOf(bgPixel),
            "Right rim pixel of isometric ellipse should brighten");
    require(lumaOf(pixelAt(canvas, 80, 40)) > lumaOf(bgPixel),
            "Top rim pixel of isometric ellipse should brighten");
    require(lumaOf(pixelAt(canvas, 80, 60)) > lumaOf(bgPixel),
            "Hazard fill interior should brighten");

    // Clipping test: restrict writes strictly to right half [80, 160).
    auto clipped = makeSolidImage(160, 120, {16, 16, 16});
    const auto clipBg = pixelAt(clipped, 0, 0);
    const auto totem = makeTotemRing(80.0f, 60.0f, 36.0f, 18.0f, {80, 240, 160}, 0.1f);
    require(drawGroundRing(clipped, totem, Rect{80, 0, 160, 120}) > 100, "Clipped totem ring writes right half");
    for (int y = 0; y < 120; ++y) {
        for (int x = 0; x < 80; ++x) {
            require(pixelAt(clipped, x, y) == clipBg, "Clip rect must prevent writes outside left boundary");
        }
    }

    // Cast-windup preset grows/brightens with progress.
    auto windup0 = makeSolidImage(120, 80, {10, 10, 10});
    auto windup1 = makeSolidImage(120, 80, {10, 10, 10});
    const std::size_t t0 = drawGroundRing(windup0, makeCastWindupRing(60.0f, 40.0f, 32.0f, 16.0f, 0.0f));
    const std::size_t t1 = drawGroundRing(windup1, makeCastWindupRing(60.0f, 40.0f, 32.0f, 16.0f, 1.0f));
    require(t1 > t0, "Cast windup aura expands from progress 0.0 to 1.0");

    // Negative controls: NaN, zero radius, mismatched canvas fail closed.
    const float nan = std::numeric_limits<float>::quiet_NaN();
    auto badRing = hazard;
    badRing.centerX = nan;
    require(drawGroundRing(canvas, badRing) == 0, "NaN ring fails closed");
    badRing = hazard;
    badRing.radiusX = 0.0f;
    require(drawGroundRing(canvas, badRing) == 0, "Zero radius ring fails closed");
    Image malformed{10, 10, {}};
    require(drawGroundRing(malformed, hazard) == 0, "Malformed canvas fails closed");
}

void testLightningArcsAndProjectiles() {
    using namespace mnm::render;
    VfxBeam bolt;
    bolt.x0 = 16.0f;
    bolt.y0 = 60.0f;
    bolt.x1 = 144.0f;
    bolt.y1 = 60.0f;
    bolt.jaggedness = 12.0f;
    bolt.segments = 10;
    bolt.seed = 42u;

    auto c1 = makeSolidImage(160, 120, {8, 8, 12});
    auto c2 = makeSolidImage(160, 120, {8, 8, 12});
    require(drawLightningArc(c1, bolt) > 300, "Lightning bolt draws substantial pixels");
    require(drawLightningArc(c2, bolt) > 300, "Second draw with same seed");
    require(c1.pixels == c2.pixels, "Lightning arc rasterization must be deterministic for fixed seed");
    require(lumaOf(pixelAt(c1, 16, 60)) > 1000 && lumaOf(pixelAt(c1, 144, 60)) > 1000,
            "Lightning endpoints are anchored and illuminated");

    // Different seed changes interior jitter path.
    auto c3 = makeSolidImage(160, 120, {8, 8, 12});
    bolt.seed = 99u;
    require(drawLightningArc(c3, bolt) > 300, "Different seed draws bolt");
    require(c3.pixels != c1.pixels, "Distinct seed yields distinct lightning path");

    // Out-of-bounds endpoints clip safely without UB.
    auto clippedCanvas = makeSolidImage(64, 64, {0, 0, 0});
    VfxBeam offscreen = bolt;
    offscreen.x0 = -40.0f;
    offscreen.y0 = -20.0f;
    offscreen.x1 = 100.0f;
    offscreen.y1 = 90.0f;
    require(drawLightningArc(clippedCanvas, offscreen) > 50, "Offscreen endpoints clip safely onto canvas");

    // Projectile trail taper: head brighter than midpoint, midpoint brighter than tail.
    auto projCanvas = makeSolidImage(160, 80, {0, 0, 0});
    VfxProjectileTrail fireball;
    fireball.tailX = 24.0f;
    fireball.tailY = 40.0f;
    fireball.headX = 124.0f;
    fireball.headY = 40.0f;
    fireball.headRadius = 6.0f;
    fireball.tailRadius = 1.5f;
    fireball.sparks = false;
    require(drawProjectileTrail(projCanvas, fireball) > 250, "Projectile trail rasterized");
    const int headLuma = lumaOf(pixelAt(projCanvas, 124, 40));
    const int midLuma = lumaOf(pixelAt(projCanvas, 74, 40));
    const int tailLuma = lumaOf(pixelAt(projCanvas, 26, 40));
    require(headLuma > midLuma && midLuma > tailLuma && tailLuma > 0,
            "Projectile trail tapers monotonically from bright head to dimmer tail");

    // Spark toggle adds trailing spark pixels.
    auto sparkCanvas = makeSolidImage(160, 80, {0, 0, 0});
    fireball.sparks = true;
    require(drawProjectileTrail(sparkCanvas, fireball) > 250, "Projectile with sparks");
    require(sparkCanvas.pixels != projCanvas.pixels, "Sparks toggle modifies output");
}

void testSceneDrawTileEmission() {
    using namespace mnm::render;
    SpellVfxFrame frame;
    frame.groundRings.push_back(makeHazardRing(110.0f, 70.0f, 52.0f, 24.0f, {255, 140, 40}, {200, 48, 12}, 0.5f));
    frame.beams.push_back(VfxBeam{20.0f, 30.0f, 200.0f, 100.0f});
    frame.projectiles.push_back(VfxProjectileTrail{40.0f, 95.0f, 150.0f, 45.0f});

    const Rect vp{0, 0, 220, 120};
    const auto draws = emitSpellVfxDraws(frame, vp, CompositeMode::half);
    require(draws.size() >= 2, "Wide VFX scene should split into multiple <=64x64 SceneDraw tiles");
    for (const auto& d : draws) {
        require(d.visible && d.clip && d.colourRectangle.has_value(), "Emitted draw is clipped ColourRectangle");
        const auto& p = d.colourRectangle->pixels;
        require(p.width >= 1 && p.width <= 64 && p.height >= 1 && p.height <= 64,
                "Tile dimensions strictly satisfy SceneRenderer <=64x64 contract");
        require(p.pixels.size() == static_cast<std::size_t>(p.width) * static_cast<std::size_t>(p.height),
                "Tile pixel count matches dimensions");
        bool anyNonZero = false;
        for (std::uint32_t v : p.pixels) {
            require(v <= 65535u, "RGB565 pixel <= 65535");
            if (v != 0u)
                anyNonZero = true;
        }
        require(anyNonZero, "Empty tiles must be omitted");
        require(d.anchorX >= vp.left && d.anchorY >= vp.top &&
                    d.anchorX + p.width <= vp.right && d.anchorY + p.height <= vp.bottom,
                "Tile bounds lie inside viewport");
    }

    // Additive mode preserves CompositeMode::additive so zero pixels stay transparent on GPU.
    const auto addDraws = emitSpellVfxDraws(frame, vp, CompositeMode::additive);
    require(addDraws.size() == draws.size(), "Additive mode emits matching non-empty tile count");
    for (const auto& d : addDraws) {
        require(d.composite.mode == CompositeMode::additive,
                "Additive VFX draw retains CompositeMode::additive");
    }

    // Empty frame / invalid viewport emit zero draws.
    require(emitSpellVfxDraws(SpellVfxFrame{}, vp).empty(), "Empty frame emits 0 draws");
    require(emitSpellVfxDraws(frame, Rect{10, 10, 10, 20}).empty(), "Empty viewport emits 0 draws");
}

void testIsometricFogOfWarDraws() {
    using namespace mnm::render;
    const Rect vp{0, 0, 256, 192};
    IsometricFogTransform tf;
    tf.centerX = 128.0f;
    tf.centerY = 96.0f;
    tf.originCellX = 8.5f;
    tf.originCellY = 8.5f;
    tf.dCellX_dx = 1.0f / 64.0f;
    tf.dCellX_dy = 1.0f / 32.0f;
    tf.dCellY_dx = -1.0f / 64.0f;
    tf.dCellY_dy = 1.0f / 32.0f;

    // 1. All-visible map emits zero draws (bit-for-bit untouched fast path).
    const std::vector<std::uint8_t> allVisible(16u * 16u, 2u);
    require(emitIsometricFogOfWarDraws(16, 16, allVisible, tf, vp).empty(),
            "Fully visible map must emit 0 FOW draws");

    // 2. Mixed map: visible center disk around (8,8), explored ring, unexplored outer.
    std::vector<std::uint8_t> mixed(16u * 16u, 0u);
    for (int y = 0; y < 16; ++y) {
        for (int x = 0; x < 16; ++x) {
            const int dx = x - 8;
            const int dy = y - 8;
            const int d2 = dx * dx + dy * dy;
            if (d2 <= 4)
                mixed[static_cast<std::size_t>(y) * 16u + static_cast<std::size_t>(x)] = 2u;
            else if (d2 <= 16)
                mixed[static_cast<std::size_t>(y) * 16u + static_cast<std::size_t>(x)] = 1u;
        }
    }
    const auto draws = emitIsometricFogOfWarDraws(16, 16, mixed, tf, vp);
    require(!draws.empty(), "Mixed visibility map should emit GPU FOW shroud tiles");

    bool sawFeather = false, sawShroud = false, sawUnexplored = false;
    bool coveredCenter = false;
    for (const auto& d : draws) {
        require(d.visible && d.clip && d.colourRectangle.has_value(), "FOW draw is clipped ColourRectangle");
        const auto& p = d.colourRectangle->pixels;
        require(p.width >= 1 && p.width <= 64 && p.height >= 1 && p.height <= 64,
                "FOW tile dimensions satisfy <=64x64 SceneRenderer contract");
        require(d.anchorX >= vp.left && d.anchorY >= vp.top &&
                    d.anchorX + p.width <= vp.right && d.anchorY + p.height <= vp.bottom,
                "FOW tile lies inside viewport");
        if (d.composite.mode == CompositeMode::quarterSource)
            sawFeather = true;
        else if (d.composite.mode == CompositeMode::half)
            sawShroud = true;
        else if (d.composite.mode == CompositeMode::quarterDestination)
            sawUnexplored = true;
        else
            require(false, "Unexpected FOW composite mode");

        // Center pixel (128, 96) sits strictly inside the visible disk -> must not be covered!
        if (d.anchorX <= 128 && 128 < d.anchorX + p.width &&
            d.anchorY <= 96 && 96 < d.anchorY + p.height) {
            coveredCenter = true;
        }
    }
    require(!coveredCenter, "Visible center cell must not be covered by any FOW shroud tile");
    require(sawFeather && sawShroud && sawUnexplored,
            "Feathered FOW should emit quarterSource, half, and quarterDestination bands");

    // 3. Toroidal seam wrap: visible patch across (0,0) and (15,15) must stay uncovered
    //    when screen samples wrap to negative cell indices (cellX < 0, cellY < 0).
    IsometricFogTransform seamTf = tf;
    seamTf.originCellX = 0.0f;
    seamTf.originCellY = 0.0f;
    std::vector<std::uint8_t> seamVis(16u * 16u, 0u);
    for (int dy = -2; dy <= 2; ++dy) {
        for (int dx = -2; dx <= 2; ++dx) {
            const int wx = (dx + 16) % 16;
            const int wy = (dy + 16) % 16;
            seamVis[static_cast<std::size_t>(wy) * 16u + static_cast<std::size_t>(wx)] = 2u;
        }
    }
    const auto seamDraws = emitIsometricFogOfWarDraws(16, 16, seamVis, seamTf, vp);
    require(!seamDraws.empty(), "Seam FOW map with dark interior should still emit fog draws");
    // Pixel (128, 64) maps to relX=0, relY=-32 -> cellX=-1 -> wrapped 15, cellY=-1 -> wrapped 15 (visible!).
    bool coveredWrappedCell = false;
    for (const auto& d : seamDraws) {
        const auto& p = d.colourRectangle->pixels;
        if (d.anchorX <= 128 && 128 < d.anchorX + p.width &&
            d.anchorY <= 64 && 64 < d.anchorY + p.height) {
            coveredWrappedCell = true;
        }
    }
    require(!coveredWrappedCell,
            "Toroidally visible wrapped cell (-1,-1)->(15,15) must not be covered by clamped FOW");
}

void testFeatheredFogOfWar() {
    using namespace mnm::render;
    // 3x1 grid: [unexplored, explored, visible], each cell 32px wide -> 96x32 canvas.
    const std::vector<FogCellState> states = {
        FogCellState::unexplored,
        FogCellState::explored,
        FogCellState::visible,
    };
    const auto grid = FogOfWarGrid::fromStates(3, 1, states, 32.0f, 32.0f, 0.0f, 0.0f);
    const Rgb8 terrainColor{168, 200, 144};
    const std::uint16_t rawTerrain = packRgb565(terrainColor);

    auto smoothCanvas = makeSolidImage(96, 32, terrainColor);
    const std::size_t smoothDarkened = applyFeatheredFogOfWar(smoothCanvas, grid);
    require(smoothDarkened > 0 && smoothDarkened < 96u * 32u,
            "Feathered FOW darkens shrouded/unexplored pixels while leaving deep visible pixels intact");

    // Deep inside the visible cell (x >= 80, right of center 80): must be bit-for-bit untouched!
    for (int x = 80; x < 96; ++x) {
        require(pixelAt(smoothCanvas, x, 16) == rawTerrain,
                "Fully visible interior pixels must remain bit-for-bit untouched");
    }

    // Luminance ordering: unexplored center (x=8) < explored center (x=48) < visible center (x=88).
    const int lUnexp = lumaOf(pixelAt(smoothCanvas, 8, 16));
    const int lExpl = lumaOf(pixelAt(smoothCanvas, 48, 16));
    const int lVis = lumaOf(pixelAt(smoothCanvas, 88, 16));
    require(lUnexp < lExpl && lExpl < lVis, "FOW luminance strictly increases unexplored < explored < visible");

    // Verify bilinear feathering creates multiple smooth intermediate brightness steps across x=16..80!
    std::set<int> smoothLevels;
    int prevLuma = lumaOf(pixelAt(smoothCanvas, 16, 16));
    for (int x = 16; x <= 80; ++x) {
        const int cur = lumaOf(pixelAt(smoothCanvas, x, 16));
        require(cur >= prevLuma, "Feathered FOW luminance increases monotonically left-to-right");
        smoothLevels.insert(cur);
        prevLuma = cur;
    }
    require(smoothLevels.size() >= 12,
            "Bilinear feathering must produce smooth multi-step gradient across cell borders");

    // Stepped mode (bilinearFeather = false) has exactly 3 discrete luminance levels.
    auto steppedCanvas = makeSolidImage(96, 32, terrainColor);
    FogOfWarStyle steppedStyle;
    steppedStyle.bilinearFeather = false;
    require(applyFeatheredFogOfWar(steppedCanvas, grid, steppedStyle) == 64u * 32u,
            "Stepped FOW darkens exact 2 non-visible cells");
    std::set<int> steppedLevels;
    for (int x = 0; x < 96; ++x)
        steppedLevels.insert(lumaOf(pixelAt(steppedCanvas, x, 16)));
    require(steppedLevels.size() == 3, "Stepped FOW has exactly 3 discrete levels");

    // Negative controls fail closed.
    auto badGrid = grid;
    badGrid.cellWidth = 0.0f;
    require(applyFeatheredFogOfWar(steppedCanvas, badGrid) == 0, "Zero cellWidth fails closed");
    badGrid = grid;
    badGrid.visibility.pop_back();
    require(applyFeatheredFogOfWar(steppedCanvas, badGrid) == 0, "Mismatched grid size fails closed");
}

void testPe32LightningProjectionAndRendering() {
    using namespace mnm::render;
    Pe32LightningPool pool(32 * 32, 32 * 32);
    std::uint32_t rngState = 0x51a7f00du;
    auto rng = [&]() -> std::uint32_t {
        rngState = rngState * 1664525u + 1013904223u;
        return rngState;
    };

    Pe32IsoCamera cam;
    cam.viewLeft = 0;
    cam.viewTop = 0;
    cam.viewWidth = 320;
    cam.viewHeight = 240;
    cam.rotation = 0;
    cam.tileX = 10;
    cam.tileY = 10;
    cam.tileZ = 2;

    // 1. Forked sky strike (0x00491810 -> 0x004E08A0) produces primary + branch segments.
    const Pe32SubTilePos impact{10 * 32 + 16, 10 * 32 + 16, 2 * 16};
    require(pool.spawnSkyStrike(impact, 3, true, rng), "spawnSkyStrike should succeed");
    require(pool.activeCount() >= 16u, "Forked sky strike spawns subdivided 3D segments");

    const Rect vp{0, 0, 320, 240};
    const auto skySegs = projectPe32LightningSegments(pool, cam, 32, 32, vp);
    require(!skySegs.empty(), "Projected sky-strike segments must be visible in viewport");
    bool sawPrimary = false, sawBranch = false;
    for (const auto& s : skySegs) {
        if (s.coreRadius > 1.4f) sawPrimary = true;
        if (s.coreRadius < 1.3f) sawBranch = true;
    }
    require(sawPrimary, "Projected sky-strike includes primary trunk style");
    (void)sawBranch;

    SpellVfxFrame frame;
    frame.lightningSegments = skySegs;
    auto canvas = makeSolidImage(320, 240, {0, 0, 0});
    const std::size_t touched = renderSpellVfx(canvas, frame);
    require(touched > 200u, "Projected 3D PE32 lightning segments rasterize substantial pixels");

    const auto draws = emitSpellVfxDraws(frame, vp, CompositeMode::additive);
    require(!draws.empty(), "emitSpellVfxDraws emits additive ColourRectangle tiles for PE32 lightning");
    for (const auto& d : draws) {
        require(d.composite.mode == CompositeMode::additive && d.colourRectangle.has_value(),
                "PE32 lightning draw is additive ColourRectangle");
        const auto& p = d.colourRectangle->pixels;
        require(p.width >= 1 && p.width <= 64 && p.height >= 1 && p.height <= 64,
                "PE32 lightning tile fits <=64x64 SceneRenderer contract");
    }

    // 2. Entity-to-entity arc (0x004918B0): verify Guardian (style=2 gold/amber) &
    //    Totem of Life (style=3 emerald) palettes and fade/expiry across stepTick (0x004E0F00).
    pool.clear();
    const Pe32SubTilePos fromSub{9 * 32 + 16, 10 * 32 + 16, 2 * 16 + 12};
    const Pe32SubTilePos toSub{11 * 32 + 16, 10 * 32 + 16, 2 * 16 + 12};
    require(pool.spawnEntityArc(fromSub, toSub, 2, 2, 0, 0, 3, 30, rng),
            "spawnEntityArc (style 2 Guardian) should succeed");
    const auto segsT0 = projectPe32LightningSegments(pool, cam, 32, 32, vp);
    require(!segsT0.empty() && segsT0[0].intensity == 255u &&
                segsT0[0].glowColor.r > segsT0[0].glowColor.b && segsT0[0].endpointFlashes,
            "Fresh Guardian (style 2) arc has full intensity, warm gold/amber glow, and endpoint flashes");
    pool.stepTick(); // remainingTicks: 3 -> 2
    const auto segsT1 = projectPe32LightningSegments(pool, cam, 32, 32, vp);
    require(!segsT1.empty() && segsT1[0].intensity == 210u,
            "Entity arc intensity fades at remainingTicks == 2");
    pool.stepTick(); // remainingTicks: 2 -> 1
    const auto segsT2 = projectPe32LightningSegments(pool, cam, 32, 32, vp);
    require(!segsT2.empty() && segsT2[0].intensity == 155u,
            "Entity arc intensity fades further at remainingTicks == 1");
    pool.stepTick(); // remainingTicks: 1 -> 0 (removed)
    require(pool.activeCount() == 0u &&
                projectPe32LightningSegments(pool, cam, 32, 32, vp).empty(),
            "Expired PE32 lightning segments disappear cleanly");

    // 3. Totem of Life (ET 0x2a, style 3) radiant emerald healing beam.
    require(pool.spawnEntityArc(fromSub, toSub, 3, 3, 0, 0, 3, 32, rng),
            "spawnEntityArc (style 3 Totem of Life) should succeed");
    const auto lifeSegs = projectPe32LightningSegments(pool, cam, 32, 32, vp);
    require(!lifeSegs.empty() && lifeSegs[0].glowColor.g > lifeSegs[0].glowColor.r &&
                lifeSegs[0].glowColor.g > lifeSegs[0].glowColor.b && lifeSegs[0].endpointFlashes,
            "Totem of Life (style 3) beam has emerald green glow and endpoint flashes");
}

} // namespace

int main() {
    try {
        testRgb565Helpers();
        testGroundRingsAndClipping();
        testLightningArcsAndProjectiles();
        testSceneDrawTileEmission();
        testIsometricFogOfWarDraws();
        testFeatheredFogOfWar();
        testPe32LightningProjectionAndRendering();
        std::cout << "renderer-spell-vfx-test: all checks passed\n";
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << ex.what() << '\n';
        return 1;
    }
}
