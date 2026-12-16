#include "ambient_weather.hpp"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace mnm::render;

void require(bool cond, const std::string& msg) {
    if (!cond)
        throw std::runtime_error("FAILED: " + msg);
}

Image makeCanvas(int w, int h, Rgb8 fill = {24, 32, 48}) {
    Image img;
    img.width = w;
    img.height = h;
    img.pixels.assign(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), packRgb565(fill));
    return img;
}

void validateSceneDrawsContract(const std::vector<SceneDraw>& draws, Rect viewport) {
    for (const auto& d : draws) {
        require(d.visible && d.clip, "SceneDraw must be visible and clipped");
        require(!d.additive && !d.colours && !d.rowEffect,
                "ColourRectangle draw must not mix additive/colours/rowEffect");
        require(d.colourRectangle.has_value(), "Expected ColourRectangle payload");
        const auto& px = d.colourRectangle->pixels;
        require(px.width >= 1 && px.width <= 64 && px.height >= 1 && px.height <= 64,
                "ColourRectangle tile must be in [1..64]x[1..64]");
        require(px.pixels.size() == static_cast<std::size_t>(px.width) * static_cast<std::size_t>(px.height),
                "ColourRectangle pixel count mismatch");
        require(d.anchorX >= viewport.left && d.anchorY >= viewport.top &&
                    d.anchorX + px.width <= viewport.right &&
                    d.anchorY + px.height <= viewport.bottom,
                "ColourRectangle tile must stay inside viewport");
        require(d.viewport.has_value() && d.viewport->left == viewport.left &&
                    d.viewport->top == viewport.top && d.viewport->right == viewport.right &&
                    d.viewport->bottom == viewport.bottom,
                "SceneDraw viewport must match requested viewport");
        const bool validMode =
            d.composite.mode == CompositeMode::copy ||
            d.composite.mode == CompositeMode::half ||
            d.composite.mode == CompositeMode::quarterSource ||
            d.composite.mode == CompositeMode::quarterDestination ||
            d.composite.mode == CompositeMode::additive;
        require(validMode, "ColourRectangle composite mode must pass SceneRenderer::validate()");
        bool hasNonZero = false;
        for (std::uint32_t v : px.pixels) {
            require(v <= 65535u, "RGB565 pixel must fit in 16 bits");
            if (v != 0u)
                hasNonZero = true;
        }
        require(hasNonZero, "Emitted ColourRectangle tile must contain visible pixels");
    }
}

void testAllWeatherKindsAndDeterminism() {
    const Rect vp{0, 0, 320, 200};
    const std::array<WeatherKind, 6> kActiveKinds = {
        WeatherKind::rain,
        WeatherKind::heavyStorm,
        WeatherKind::snow,
        WeatherKind::mist,
        WeatherKind::embers,
        WeatherKind::fireflies,
    };

    for (WeatherKind kind : kActiveKinds) {
        WeatherConfig cfg;
        cfg.kind = kind;
        cfg.intensity = 0.75f;
        cfg.windX = -0.35f;
        cfg.speedScale = 1.0f;
        cfg.maxParticles = 140u;
        cfg.seed = 4242u;
        cfg.compositeMode = (kind == WeatherKind::embers || kind == WeatherKind::fireflies)
                                ? CompositeMode::additive
                                : CompositeMode::half;

        // 1. Direct CPU rasterization determinism + animation + camera parallax.
        auto c1 = makeCanvas(320, 200);
        auto c2 = makeCanvas(320, 200);
        auto cLater = makeCanvas(320, 200);
        auto cPanned = makeCanvas(320, 200);

        const std::size_t n1 = renderAmbientWeather(c1, cfg, 1.25f, 0.0f, 0.0f);
        const std::size_t n2 = renderAmbientWeather(c2, cfg, 1.25f, 0.0f, 0.0f);
        const std::size_t nLater = renderAmbientWeather(cLater, cfg, 2.75f, 0.0f, 0.0f);
        const std::size_t nPanned = renderAmbientWeather(cPanned, cfg, 1.25f, 42.0f, -18.0f);

        require(n1 > 0u && n1 == n2 && c1.pixels == c2.pixels,
                std::string("Deterministic weather raster for ") + weatherKindName(kind));
        require(nLater > 0u && c1.pixels != cLater.pixels,
                std::string("Animated weather evolution for ") + weatherKindName(kind));
        require(nPanned > 0u && c1.pixels != cPanned.pixels,
                std::string("Camera parallax shift for ") + weatherKindName(kind));

        // 2. SceneDraw <=64x64 tile emission + contract validation.
        const auto draws1 = emitAmbientWeatherDraws(cfg, vp, 1.25f, 0.0f, 0.0f);
        const auto draws2 = emitAmbientWeatherDraws(cfg, vp, 1.25f, 0.0f, 0.0f);
        require(!draws1.empty(), std::string("Non-empty SceneDraws for ") + weatherKindName(kind));
        require(draws1.size() == draws2.size(), "Deterministic SceneDraw tile count");
        validateSceneDrawsContract(draws1, vp);
        for (std::size_t i = 0; i < draws1.size(); ++i) {
            require(draws1[i].anchorX == draws2[i].anchorX &&
                        draws1[i].anchorY == draws2[i].anchorY &&
                        draws1[i].colourRectangle->pixels.pixels ==
                            draws2[i].colourRectangle->pixels.pixels,
                    "Bit-identical SceneDraw weather tiles");
        }
    }

    // WeatherKind::none emits zero pixels & zero draws.
    WeatherConfig noneCfg;
    noneCfg.kind = WeatherKind::none;
    auto cNone = makeCanvas(160, 120);
    require(renderAmbientWeather(cNone, noneCfg, 1.0f) == 0u, "WeatherKind::none modifies 0 pixels");
    require(emitAmbientWeatherDraws(noneCfg, {0, 0, 160, 120}, 1.0f).empty(),
            "WeatherKind::none emits 0 draws");

    // Verify canonical realm presets across Celtic (0), Greek (1), and Medieval (2).
    require(weatherPresetForRealm(0, 6).kind == WeatherKind::mist, "Celtic 6 Misty Marshes = mist");
    require(weatherPresetForRealm(0, 8).kind == WeatherKind::rain, "Celtic 8 Joyous Garde = rain");
    require(weatherPresetForRealm(1, 2).kind == WeatherKind::none, "Greek 2 Aegean Isles = clear");
    require(weatherPresetForRealm(1, 11).kind == WeatherKind::embers, "Greek 11 Hades = embers");
    require(weatherPresetForRealm(2, 4).kind == WeatherKind::heavyStorm, "Medieval 4 Mire = heavyStorm");
    require(weatherPresetForRealm(2, 15).kind == WeatherKind::snow, "Medieval 15 peaks = snow");
    require(weatherPresetForRealm(2, 16).kind == WeatherKind::embers, "Medieval 16 Dinas Emrys = embers");
}

void testWaterShoreMaskAndIsometricShimmer() {
    // 5x5 map with a 3x3 pond in the center (x=1..3, y=1..3) + open river edge at (2, 0).
    // 0 = dry land, 1 = water.
    const std::vector<std::uint8_t> grid = {
        0, 0, 1, 0, 0,
        0, 1, 1, 1, 0,
        0, 1, 1, 1, 0,
        0, 1, 1, 1, 0,
        0, 0, 0, 0, 0,
    };
    require(computeWaterShoreMask(5, 5, grid, 0, 0) == WaterShoreMask::none, "Dry tile has no shore mask");
    require(computeWaterShoreMask(5, 5, grid, 2, 2) == WaterShoreMask::none,
            "Interior pond tile surrounded by water has no shore mask");
    require(computeWaterShoreMask(5, 5, grid, 1, 1) == (WaterShoreMask::north | WaterShoreMask::west),
            "Top-left pond corner borders N and W land");
    require(computeWaterShoreMask(5, 5, grid, 3, 3) == (WaterShoreMask::south | WaterShoreMask::east),
            "Bottom-right pond corner borders S and E land");
    require(computeWaterShoreMask(5, 5, grid, 2, 0) == (WaterShoreMask::west | WaterShoreMask::east),
            "Map-edge river tile ignores out-of-bounds north border");

    // Single tile completely surrounded by dry land has all 4 shore bits.
    const std::vector<std::uint8_t> singlePond = {
        0, 0, 0,
        0, 1, 0,
        0, 0, 0,
    };
    require(computeWaterShoreMask(3, 3, singlePond, 1, 1) ==
                (WaterShoreMask::north | WaterShoreMask::east | WaterShoreMask::south | WaterShoreMask::west),
            "Isolated pond tile borders land on all 4 sides");

    // Render an isometric water diamond at (80, 60) with halfWidth=32, halfHeight=16 and verify:
    //  - Strictly zero pixels modified outside the isometric diamond!
    //  - Shimmer + foam animate smoothly over time!
    WaterTileInstance tile;
    tile.screenX = 80;
    tile.screenY = 60;
    tile.halfWidth = 32;
    tile.halfHeight = 16;
    tile.gridX = 4;
    tile.gridY = 7;
    tile.shoreMask = WaterShoreMask::north | WaterShoreMask::west;

    const Rgb8 bg{16, 48, 84};
    const std::uint16_t bg565 = packRgb565(bg);
    auto w1 = makeCanvas(160, 120, bg);
    auto w2 = makeCanvas(160, 120, bg);
    auto wLater = makeCanvas(160, 120, bg);

    const std::size_t m1 = renderWaterEffects(w1, {tile}, 0.5f);
    const std::size_t m2 = renderWaterEffects(w2, {tile}, 0.5f);
    const std::size_t mLater = renderWaterEffects(wLater, {tile}, 1.9f);
    require(m1 > 40u && m1 == m2 && w1.pixels == w2.pixels, "Deterministic water rasterization");
    require(mLater > 40u && w1.pixels != wLater.pixels, "Animated water shimmer & foam evolution");

    // Verify strict isometric diamond containment (zero pixel leakage outside |dx|/32 + |dy|/16 <= 1).
    for (int y = 0; y < 120; ++y) {
        for (int x = 0; x < 160; ++x) {
            const float diamond =
                std::abs(static_cast<float>(x - 80)) / 32.0f +
                std::abs(static_cast<float>(y - 60)) / 16.0f;
            if (diamond > 1.0001f) {
                const std::uint32_t px = w1.pixels[static_cast<std::size_t>(y) * 160u + static_cast<std::size_t>(x)];
                require(px == bg565, "Water raster must never leak pixels outside isometric diamond");
            }
        }
    }

    // Verify SceneDraw emission for multi-tile water patch + combined environment draws!
    std::vector<WaterTileInstance> patch = {
        {80, 60, 32, 16, 1, 1, WaterShoreMask::north | WaterShoreMask::west, false},
        {112, 76, 32, 16, 2, 1, WaterShoreMask::east, true},
        {48, 76, 32, 16, 1, 2, WaterShoreMask::south | WaterShoreMask::west, false},
        {80, 92, 32, 16, 2, 2, WaterShoreMask::south | WaterShoreMask::east, true},
    };
    const Rect vp{16, 16, 256, 196}; // Non-zero viewport origin test!
    WaterSurfaceStyle style;
    const auto waterDraws = emitWaterSurfaceDraws(patch, vp, 1.1f, style);
    require(!waterDraws.empty(), "Water patch emits SceneDraws");
    validateSceneDrawsContract(waterDraws, vp);

    bool sawShimmer = false;
    bool sawFoam = false;
    for (const auto& d : waterDraws) {
        if (d.composite.mode == CompositeMode::additive)
            sawShimmer = true;
        if (d.composite.mode == CompositeMode::half)
            sawFoam = true;
    }
    require(sawShimmer && sawFoam, "Water patch emits both additive shimmer and half-alpha shore foam");

    // Disabling shore foam suppresses half-alpha foam draws.
    style.enableShoreFoam = false;
    const auto noFoamDraws = emitWaterSurfaceDraws(patch, vp, 1.1f, style);
    require(!noFoamDraws.empty(), "Water shimmer still emits with foam disabled");
    for (const auto& d : noFoamDraws)
        require(d.composite.mode == CompositeMode::additive, "No foam draws when enableShoreFoam=false");

    // Combined environment helper emits water draws followed by weather draws.
    const auto envDraws = emitAmbientEnvironmentDraws(
        weatherPresetForRealm(2, 4), patch, vp, 1.1f, 12.0f, 6.0f);
    require(envDraws.size() > waterDraws.size(),
            "Combined environment emits both water and weather layers");
    validateSceneDrawsContract(envDraws, vp);
}

void testNegativeControlsFailClosed() {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    auto canvas = makeCanvas(64, 64);
    const auto original = canvas.pixels;

    WeatherConfig cfg = weatherPresetForRealm(0, 8);
    require(renderAmbientWeather(canvas, cfg, nan) == 0u, "NaN time fails closed");
    require(renderAmbientWeather(canvas, cfg, inf) == 0u, "Inf time fails closed");
    require(renderAmbientWeather(canvas, cfg, 1.0f, nan, 0.0f) == 0u, "NaN cameraX fails closed");
    require(renderAmbientWeather(canvas, cfg, 1.0f, 0.0f, inf) == 0u, "Inf cameraY fails closed");
    cfg.intensity = 0.0f;
    require(renderAmbientWeather(canvas, cfg, 1.0f) == 0u, "Zero intensity fails closed");
    cfg.intensity = nan;
    require(renderAmbientWeather(canvas, cfg, 1.0f) == 0u, "NaN intensity fails closed");
    require(canvas.pixels == original, "Fail-closed weather calls leave canvas untouched");

    // Invalid viewports emit 0 draws.
    WeatherConfig ok = weatherPresetForRealm(0, 8);
    require(emitAmbientWeatherDraws(ok, {-1, 0, 64, 64}, 1.0f).empty(), "Negative viewport.left fails closed");
    require(emitAmbientWeatherDraws(ok, {0, 0, 0, 64}, 1.0f).empty(), "Zero-width viewport fails closed");

    // Malformed water inputs fail closed.
    WaterTileInstance tile{32, 32, 16, 8, 0, 0, WaterShoreMask::north, false};
    require(renderWaterEffects(canvas, {tile}, nan) == 0u, "NaN water time fails closed");
    require(emitWaterSurfaceDraws({tile}, {0, 0, -4, 64}, 1.0f).empty(), "Invalid water viewport fails closed");
    require(computeWaterShoreMask(0, 5, {}, 0, 0) == WaterShoreMask::none, "Zero mapWidth shore mask fails closed");
    require(computeWaterShoreMask(3, 3, {1, 1}, 1, 1) == WaterShoreMask::none,
            "Short water grid shore mask fails closed");
    require(computeWaterShoreMask(3, 3, std::vector<std::uint8_t>(9, 1), -1, 0) == WaterShoreMask::none,
            "OOB shore mask fails closed");
    require(canvas.pixels == original, "Fail-closed water calls leave canvas untouched");
}

} // namespace

int main() try {
    testAllWeatherKindsAndDeterminism();
    testWaterShoreMaskAndIsometricShimmer();
    testNegativeControlsFailClosed();
    std::cout << "renderer-ambient-weather-test: all checks passed\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
