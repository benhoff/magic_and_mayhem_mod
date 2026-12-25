#include "../assets/encrypted_cfg_catalog.hpp"
#include "../renderer/scenes/sprite_printfx.hpp"
#include <cmath>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

void require(bool cond, const char* msg) {
    if (!cond)
        throw std::runtime_error(msg);
}

mnm::render::Image makeRgb565Image(int w, int h, mnm::render::Rgb8 fill) {
    mnm::render::Image img;
    img.width = w;
    img.height = h;
    img.pixels.assign(static_cast<std::size_t>(w) * static_cast<std::size_t>(h),
                      mnm::render::packRgb565(fill));
    return img;
}

std::uint16_t pixelAt(const mnm::render::Image& img, int x, int y) {
    const std::size_t off =
        static_cast<std::size_t>(y) * static_cast<std::size_t>(img.width) +
        static_cast<std::size_t>(x);
    return static_cast<std::uint16_t>(img.pixels[off] & 0xffffu);
}

void setPixelAt(mnm::render::Image& img, int x, int y, std::uint16_t px) {
    const std::size_t off =
        static_cast<std::size_t>(y) * static_cast<std::size_t>(img.width) +
        static_cast<std::size_t>(x);
    img.pixels[off] = px;
}

mnm::render::Image makeTestSprite16x16() {
    auto sprite = makeRgb565Image(16, 16, {0, 0, 0}); // 0x0000 = transparent key
    const std::uint16_t fill = mnm::render::packRgb565({80, 180, 100});
    for (int y = 3; y <= 12; ++y) {
        for (int x = 3; x <= 12; ++x)
            setPixelAt(sprite, x, y, fill);
    }
    return sprite;
}

void testColorLutProcessor() {
    const auto cfg = mnm::render::canonicalInstalledColorLutConfig();
    const mnm::render::Rgb8 src{120, 160, 100};

    // Stone: pure greyscale >= darkest, deterministic for fixed seed.
    const auto stone1 = mnm::render::transformColorLut(src, mnm::render::ColorLutEffect::stone, cfg, 42u);
    const auto stone2 = mnm::render::transformColorLut(src, mnm::render::ColorLutEffect::stone, cfg, 42u);
    require(stone1.r == stone1.g && stone1.g == stone1.b && stone1.r >= cfg.stone.darkest,
            "stone LUT must produce greyscale >= darkest");
    require(stone1.r == stone2.r, "stone LUT must be deterministic for same seed");

    // Metal: desaturates saturated colors to luminance before boosting blue tint
    // (Iron Skin 74 must turn colored tunics metallic silver-blue, not stay green/red).
    const auto metal = mnm::render::transformColorLut(
        {120, 120, 120}, mnm::render::ColorLutEffect::metal, cfg, 7u);
    require(metal.b > metal.r && metal.b > metal.g, "metal LUT boosts blue tint");
    const auto metalGreen = mnm::render::transformColorLut(
        {40, 200, 50}, mnm::render::ColorLutEffect::metal, cfg, 7u);
    require(metalGreen.b >= metalGreen.g && metalGreen.b >= metalGreen.r &&
                std::abs(int(metalGreen.r) - int(metalGreen.g)) <= 8,
            "metal LUT desaturates saturated green tunic to silver-blue");
    const auto metalRed = mnm::render::transformColorLut(
        {220, 40, 40}, mnm::render::ColorLutEffect::metal, cfg, 7u);
    require(metalRed.b >= metalRed.r && metalRed.b >= metalRed.g &&
                std::abs(int(metalRed.r) - int(metalRed.g)) <= 8,
            "metal LUT desaturates saturated red to silver-blue");

    // RedTint: increases red and reduces green & blue.
    const auto red = mnm::render::transformColorLut(src, mnm::render::ColorLutEffect::redTint, cfg, 0u);
    require(red.r > src.r && red.g < src.g && red.b < src.b,
            "redTint LUT increases R and reduces G/B");

    // Pale: lifts cool pale brightness.
    const auto pale = mnm::render::transformColorLut({80, 140, 80}, mnm::render::ColorLutEffect::pale, cfg, 0u);
    require(pale.b > 80 && pale.r > 80, "pale LUT desaturates and lifts tone");

    // Blue (CFX_BLUE): blue dominates red.
    const auto blue = mnm::render::transformColorLut(src, mnm::render::ColorLutEffect::blue, cfg, 0u);
    require(blue.b > blue.r && blue.b > src.b, "blue LUT shifts strongly toward arcane blue");

    // 256-entry palette LUT builder.
    std::array<mnm::render::Rgb8, 256> pal{};
    for (std::size_t i = 0; i < 256u; ++i)
        pal[i] = {static_cast<std::uint8_t>(i), static_cast<std::uint8_t>(255u - i), 128u};
    const auto lut = mnm::render::buildPaletteRgb565Lut(pal, mnm::render::ColorLutEffect::redTint, cfg);
    require(lut[0] != mnm::render::packRgb565(pal[0]), "palette LUT transformed entries");

    // In-place RGB565 image LUT preserves transparent key 0x0000 untouched.
    auto spr = makeTestSprite16x16();
    const std::size_t touched =
        mnm::render::applyColorLutToRgb565Image(spr, mnm::render::ColorLutEffect::stone, 0u, cfg, 9u);
    require(touched == 100u, "only 10x10 opaque sprite pixels transformed");
    require(pixelAt(spr, 0, 0) == 0u && pixelAt(spr, 15, 15) == 0u,
            "transparent color-key pixels preserved bit-for-bit");
}

void testPrintFxStateMachine() {
    const auto cat = mnm::render::canonicalInstalledPrintFxCatalog();
    require(cat.programs.size() == 17u, "canonical PrintFX catalog has 17 programs");

    // PRINTFX_0 (Normal): FrameSteps=0 holds indefinitely.
    auto st0 = mnm::render::startPrintFx(mnm::render::PrintFxId::normal);
    require(!mnm::render::advancePrintFx(st0, cat, 100u) && !st0.finished && st0.stepIndex == 0u,
            "PRINTFX_0 steady-state never finishes");

    // PRINTFX_1 (Fade in: 2,2,2 END) -> finishes after 6 ticks without callback.
    auto st1 = mnm::render::startPrintFx(mnm::render::PrintFxId::fadeIn);
    require(mnm::render::currentPrintFxStep(st1, cat)->pass1 == mnm::assets::SpritePrintType::trans25,
            "FadeIn starts at trans25");
    require(mnm::render::advancePrintFx(st1, cat, 2u) && st1.stepIndex == 1u &&
                mnm::render::currentPrintFxStep(st1, cat)->pass1 == mnm::assets::SpritePrintType::trans50,
            "FadeIn step 1 is trans50");
    require(mnm::render::advancePrintFx(st1, cat, 2u) && st1.stepIndex == 2u &&
                mnm::render::currentPrintFxStep(st1, cat)->pass1 == mnm::assets::SpritePrintType::trans75,
            "FadeIn step 2 is trans75");
    require(mnm::render::advancePrintFx(st1, cat, 2u) && st1.finished && !st1.callbackTriggered,
            "FadeIn ends cleanly at tick 6 without callback");

    // PRINTFX_5 (Summon: 5,3,4,5 CALLBACK) -> fires callback at tick 17.
    auto st5 = mnm::render::startPrintFx(mnm::render::PrintFxId::summon);
    require(mnm::render::advancePrintFx(st5, cat, 16u) && !st5.finished && st5.stepIndex == 3u,
            "Summon still on final step at tick 16");
    require(mnm::render::advancePrintFx(st5, cat, 1u) && st5.finished && st5.callbackTriggered,
            "Summon triggers callback at exact tick 17");

    // PRINTFX_6 (Flash: 2,3 LOOP) -> wraps cleanly every 5 ticks.
    auto st6 = mnm::render::startPrintFx(mnm::render::PrintFxId::flash);
    require(mnm::render::advancePrintFx(st6, cat, 2u) && st6.stepIndex == 1u, "Flash enters step 1");
    require(mnm::render::advancePrintFx(st6, cat, 3u) && st6.stepIndex == 0u && !st6.finished,
            "Flash loops back to step 0 at tick 5");

    // PRINTFX_9 (Disappear Teleport: 3,3,2,2 CALLBACK, CFX_BLUE, LightAdjuster 0..127).
    auto st9 = mnm::render::startPrintFx(mnm::render::PrintFxId::disappearTeleport);
    require(mnm::render::advancePrintFx(st9, cat, 8u) && st9.stepIndex == 3u &&
                mnm::render::currentPrintFxStep(st9, cat)->lightAdjuster == 127 &&
                mnm::render::currentPrintFxStep(st9, cat)->colorFx == mnm::assets::PrintFxColorMode::blue,
            "Teleport disappear reaches LightAdjuster=127 & CFX_BLUE on step 3");
    require(mnm::render::advancePrintFx(st9, cat, 2u) && st9.finished && st9.callbackTriggered,
            "Teleport disappear triggers callback at exact tick 10");
}

void testSpriteCompositorAndSceneDraws() {
    const auto sprite = makeTestSprite16x16();
    const auto cat = mnm::render::canonicalInstalledPrintFxCatalog();

    // 1. Transparency ordering: trans25 < trans50 < trans75 < normal over dark background.
    auto sampleCenterGreen = [&](mnm::assets::SpritePrintType pt) {
        auto canvas = makeRgb565Image(40, 40, {20, 20, 20});
        mnm::render::SpritePrintFxParams p;
        p.step.pass1 = pt;
        mnm::render::compositeSpriteWithPrintFx(canvas, sprite, 10, 10, p);
        return mnm::render::unpackRgb565(pixelAt(canvas, 17, 17)).g;
    };
    const auto g25 = sampleCenterGreen(mnm::assets::SpritePrintType::trans25);
    const auto g50 = sampleCenterGreen(mnm::assets::SpritePrintType::trans50);
    const auto g75 = sampleCenterGreen(mnm::assets::SpritePrintType::trans75);
    const auto g100 = sampleCenterGreen(mnm::assets::SpritePrintType::normal);
    require(g25 < g50 && g50 < g75 && g75 < g100,
            "trans25 < trans50 < trans75 < normal monotonic alpha ramp");

    // 2. Shadow offset pass darkens destination pixels behind (dstX + 4, dstY + 2).
    {
        auto canvas = makeRgb565Image(40, 40, {120, 120, 120});
        mnm::render::SpritePrintFxParams p;
        p.step = *mnm::render::currentPrintFxStep(
            mnm::render::startPrintFx(mnm::render::PrintFxId::normal), cat);
        mnm::render::compositeSpriteWithPrintFx(canvas, sprite, 10, 10, p);
        // (10 + 12 + 4 = 26, 10 + 12 + 2 = 24) is shadow-only (outside sprite bounds 13..22).
        const auto sh = mnm::render::unpackRgb565(pixelAt(canvas, 25, 23));
        require(sh.r < 80 && sh.g < 80 && sh.b < 80, "shadow pass darkens offset background");
        // Unrelated corner untouched.
        const auto bg = mnm::render::unpackRgb565(pixelAt(canvas, 0, 0));
        require(bg.r >= 112 && bg.g >= 116 && bg.b >= 112, "background outside sprite untouched");
    }

    // 3. Outline pass highlights border pixels (13,13) without overwriting interior (17,17).
    {
        auto canvas = makeRgb565Image(40, 40, {20, 20, 20});
        mnm::render::SpritePrintFxParams p;
        p.step = *mnm::render::currentPrintFxStep(
            mnm::render::startPrintFx(mnm::render::PrintFxId::outlineGold), cat);
        mnm::render::compositeSpriteWithPrintFx(canvas, sprite, 10, 10, p);
        const auto edge = mnm::render::unpackRgb565(pixelAt(canvas, 13, 13));
        const auto center = mnm::render::unpackRgb565(pixelAt(canvas, 17, 17));
        require(edge.r > 230 && edge.g > 190 && edge.b < 90, "gold outline paints border pixels gold");
        require(center.g > center.r && center.g > 160, "gold outline leaves interior sprite green");
    }

    // 4. Shimmer density: shimmer8 produces more sparkles than shimmer2.
    auto countShimmer = [&](mnm::assets::SpritePrintType pt) {
        auto canvas = makeRgb565Image(40, 40, {16, 16, 16});
        mnm::render::SpritePrintFxParams p;
        p.step.pass1 = pt;
        p.frameSeed = 12345u;
        return mnm::render::compositeSpriteWithPrintFx(canvas, sprite, 10, 10, p);
    };
    require(countShimmer(mnm::assets::SpritePrintType::shimmer8) >
                countShimmer(mnm::assets::SpritePrintType::shimmer2),
            "shimmer8 produces more sparkles than shimmer2");

    // 5. Teleport disappear (water + CFX_BLUE + LightAdjuster=127) + SceneDraw emitter.
    {
        auto st = mnm::render::startPrintFx(mnm::render::PrintFxId::disappearTeleport);
        mnm::render::advancePrintFx(st, cat, 8u);
        mnm::render::SpritePrintFxParams p;
        p.step = *mnm::render::currentPrintFxStep(st, cat);
        p.frameSeed = 9u;
        const auto draws = mnm::render::emitPrintFxSpriteDraws(
            sprite, 10, 10, {0, 0, 128, 128}, p, mnm::render::CompositeMode::half);
        require(!draws.empty(), "emitPrintFxSpriteDraws produced SceneDraw tile(s)");
        for (const auto& d : draws) {
            require(d.colourRectangle.has_value() && d.visible &&
                        d.colourRectangle->pixels.width > 0 && d.colourRectangle->pixels.width <= 64 &&
                        d.colourRectangle->pixels.height > 0 && d.colourRectangle->pixels.height <= 64 &&
                        d.colourRectangle->pixels.pixels.size() ==
                            static_cast<std::size_t>(d.colourRectangle->pixels.width) *
                                static_cast<std::size_t>(d.colourRectangle->pixels.height),
                    "emitted PrintFX SceneDraw tiles satisfy <=64x64 ColourRectangle contract");
        }
    }

    // 6. Dynamic point light radial falloff.
    {
        auto canvas = makeRgb565Image(64, 64, {20, 20, 20});
        const std::size_t lit =
            mnm::render::applyDynamicPointLight(canvas, 32, 32, 16, {255, 180, 80}, 200u);
        require(lit > 0u, "dynamic point light illuminated pixels");
        const auto center = mnm::render::unpackRgb565(pixelAt(canvas, 32, 32));
        const auto mid = mnm::render::unpackRgb565(pixelAt(canvas, 40, 32));
        const auto far = mnm::render::unpackRgb565(pixelAt(canvas, 0, 0));
        require(center.r > mid.r && mid.r > far.r, "point light falls off smoothly with distance");
        require(pixelAt(canvas, 0, 0) == mnm::render::packRgb565({20, 20, 20}),
                "pixels outside light radius untouched");
    }

    // 7. GPU-direct dynamic point light SceneDraw tile emitter.
    {
        const std::vector<mnm::render::DynamicPointLight> lights = {
            {64, 64, 48, {255, 160, 64}, 200u},
            {92, 64, 36, {120, 190, 255}, 180u},
            {500, 500, 32, {255, 255, 255}, 255u}, // outside viewport -> culled
        };
        const auto draws = mnm::render::emitDynamicPointLightDraws(
            lights, {0, 0, 160, 160}, 64u);
        require(!draws.empty() && draws.size() <= 64u,
                "emitDynamicPointLightDraws produced bounded additive tile draws");
        bool sawNonZeroPixel = false;
        for (const auto& d : draws) {
            require(d.colourRectangle.has_value() && d.visible && d.clip &&
                        d.composite.mode == mnm::render::CompositeMode::additive &&
                        d.colourRectangle->pixels.width > 0 && d.colourRectangle->pixels.width <= 64 &&
                        d.colourRectangle->pixels.height > 0 && d.colourRectangle->pixels.height <= 64,
                    "dynamic light tile draw satisfies additive <=64x64 ColourRectangle contract");
            for (const std::uint32_t px : d.colourRectangle->pixels.pixels) {
                if (px != 0u) {
                    sawNonZeroPixel = true;
                    break;
                }
            }
        }
        require(sawNonZeroPixel, "dynamic light tiles contain non-zero RGB565 light energy");
        const auto capped = mnm::render::emitDynamicPointLightDraws(
            lights, {0, 0, 160, 160}, 2u);
        require(capped.size() <= 2u, "emitDynamicPointLightDraws respects maxDraws cap");
    }
}

void testInstalledParity(const std::filesystem::path& assetsRoot) {
    auto storeRes = mnm::assets::AssetStore::create(assetsRoot);
    require(std::holds_alternative<mnm::assets::AssetStore>(storeRes), "opened AssetStore");
    const auto& store = std::get<mnm::assets::AssetStore>(storeRes);

    auto bundleRes = mnm::assets::loadEncryptedGameDataBundle(store);
    if (auto* err = std::get_if<mnm::assets::PersistenceError>(&bundleRes))
        throw std::runtime_error("loadEncryptedGameDataBundle failed: " + err->detail);
    const auto& bundle = std::get<mnm::assets::EncryptedGameDataBundle>(bundleRes);

    // 1. Verify tables.cfg matches canonicalInstalledColorLutConfig().
    const auto liveCfg = mnm::render::colorLutConfigFromCatalog(bundle.colorTables);
    const auto canonCfg = mnm::render::canonicalInstalledColorLutConfig();
    require(std::abs(liveCfg.stone.reducer - canonCfg.stone.reducer) < 1e-9 &&
                liveCfg.stone.speckleValue == canonCfg.stone.speckleValue &&
                liveCfg.metal.blueTint == canonCfg.metal.blueTint &&
                std::abs(liveCfg.redTint.reducer - canonCfg.redTint.reducer) < 1e-9,
            "canonical ColorLutConfig matches shipped tables.cfg");

    // 2. Verify all 17/17 programs in canonicalInstalledPrintFxCatalog() match shipped printfx.cfg!
    const auto canonPfx = mnm::render::canonicalInstalledPrintFxCatalog();
    require(bundle.printFx.programs.size() == canonPfx.programs.size() &&
                bundle.printFx.programs.size() == 17u,
            "all 17 PRINTFX programs present in both shipped and canonical catalogs");
    for (std::size_t i = 0; i < 17u; ++i) {
        const auto& a = bundle.printFx.programs[i];
        const auto& b = canonPfx.programs[i];
        require(a.id == b.id && a.endCondition == b.endCondition && a.steps.size() == b.steps.size(),
                "PRINTFX program header/step count matches shipped printfx.cfg");
        for (std::size_t s = 0; s < a.steps.size(); ++s) {
            require(a.steps[s].pass1 == b.steps[s].pass1 &&
                        a.steps[s].pass2 == b.steps[s].pass2 &&
                        a.steps[s].pass3 == b.steps[s].pass3 &&
                        a.steps[s].shadow == b.steps[s].shadow &&
                        a.steps[s].frameSteps == b.steps[s].frameSteps &&
                        a.steps[s].lightAdjuster == b.steps[s].lightAdjuster &&
                        a.steps[s].colorFx == b.steps[s].colorFx,
                    "every PRINTFX step matches shipped printfx.cfg field-for-field");
        }
    }

    // 3. Verify all 89 effects.cfg FXA entries resolve cleanly and light-emitting effects illuminate.
    std::size_t lightEmitters = 0;
    for (const auto& fx : bundle.effects.effects) {
        const auto meta = mnm::render::resolveEffectRenderMetadata(fx.id, bundle.effects);
        require(meta.effectId == fx.id, "FXA effectId matched");
        if (meta.lightRadiusPixels > 0)
            ++lightEmitters;
    }
    require(bundle.effects.effects.size() == 89u && lightEmitters > 0u,
            "resolved all 89 installed FXA entries including light emitters");
}

void testPe32HillCurveAndUnderwaterPaletteLut() {
    using namespace mnm::render;

    // 1. Shade-level shift helper (0x005822d0).
    require(pe32ShadeLevelShift(2) == 7 && pe32ShadeLevelShift(4) == 6 &&
                pe32ShadeLevelShift(8) == 5 && pe32ShadeLevelShift(16) == 4 &&
                pe32ShadeLevelShift(32) == 3 && pe32ShadeLevelShift(64) == 2 &&
                pe32ShadeLevelShift(128) == 1 && pe32ShadeLevelShift(256) == 0 &&
                pe32ShadeLevelShift(12) == 0,
            "pe32ShadeLevelShift matches 0x005822d0");

    // 2. Hill-function desaturation + brightness attenuation (0x005824dc..0x005826ad).
    const Rgb8 passthrough = pe32ShadeRgbHill({200, 100, 50}, 0);
    require(passthrough.r == 200 && passthrough.g == 100 && passthrough.b == 50,
            "darkness 0 preserves RGB exactly");
    const Rgb8 halfGrey = pe32ShadeRgbHill({200, 200, 200}, 50);
    require(halfGrey.r == 100 && halfGrey.g == 100 && halfGrey.b == 100,
            "darkness==LightCurve==50 yields exact half brightness on neutral grey");
    const Rgb8 halfRed = pe32ShadeRgbHill({200, 0, 0}, 50);
    require(halfRed.r == 65 && halfRed.g == 0 && halfRed.b == 0,
            "darkness==50 on (200,0,0) desaturates toward BT.601 luma 60 -> 65 and preserves 0 channels");
    const Rgb8 forcedBlack = pe32ShadeRgbHill({255, 255, 255}, 127, 50, 2.2, 50, 2.2, true);
    require(forcedBlack.r == 0 && forcedBlack.g == 0 && forcedBlack.b == 0,
            "row 1 hard black override");

    // 3. Underwater RGB tint: native fix applies BlueFactor to pure-blue (0,0,100);
    //    strictPe32Quirks=true reproduces the 0x005846cf pure-blue skip bug.
    const Rgb8 uwGrey = pe32ApplyUnderwaterRgbTint({100, 100, 100}, -0.3, -0.1, 0.6);
    require(uwGrey.r == 70 && uwGrey.g == 90 && uwGrey.b == 160,
            "retail underwater tint (-0.3,-0.1,+0.6) on (100,100,100) -> (70,90,160)");
    const Rgb8 uwPureBlueNative = pe32ApplyUnderwaterRgbTint({0, 0, 100}, -0.3, -0.1, 0.6);
    require(uwPureBlueNative.r == 0 && uwPureBlueNative.g == 0 && uwPureBlueNative.b == 160,
            "native fix: pure blue (0,0,100) applies BlueFactor (+0.6) -> (0,0,160)");
    const Rgb8 uwPureBlueStrict = pe32ApplyUnderwaterRgbTint({0, 0, 100}, -0.3, -0.1, 0.6, true);
    require(uwPureBlueStrict.r == 0 && uwPureBlueStrict.g == 0 && uwPureBlueStrict.b == 100,
            "strict PE32 0x005846cf quirk: pure blue (0,0,100) skips BlueFactor");

    // 4. RGB555 vs RGB565 packing (0x005826d1..0x00582710).
    require(pe32PackRgb16({255, 255, 255}, false) == 0xffffu &&
                pe32PackRgb16({255, 255, 255}, true) == 0x7fffu,
            "white packing RGB565 vs RGB555");
    require(pe32PackRgb16({0, 255, 0}, false) == 0x07e0u &&
                pe32PackRgb16({0, 255, 0}, true) == 0x03e0u,
            "green packing RGB565 vs RGB555");

    // 5. Full 32-level palette shade table & underwater table + Pe32Light lookup bridge.
    std::array<Rgb8, 256> pal{};
    for (std::size_t i = 0; i < 256u; ++i)
        pal[i] = {static_cast<std::uint8_t>(i), static_cast<std::uint8_t>(i), static_cast<std::uint8_t>(i)};
    pal[1] = {180, 180, 180};

    const auto lut = buildPe32PaletteShadeTable(pal, 32, Pe32ShadeLutConfig::retailDefaults());
    require(lut.numLevels == 32 && lut.levelShift == 3 && lut.entries.size() == 32u * 256u,
            "32-level palette LUT geometry");
    require(lut.lookup(0, 1) == 0u, "row 0 (s=1) is forced black");
    require(lut.lookupByLightValue(-127, 1) == 0u, "light -127 maps to black row 0");
    const Rgb8 brightRgb = unpackRgb565(lut.lookupByLightValue(0, 1));
    require(brightRgb.r >= 165 && brightRgb.g >= 165 && brightRgb.b >= 165,
            "light 0 maps to brightest row");

    const auto uwLut =
        buildPe32UnderwaterPaletteShadeTable(pal, 32, Pe32ShadeLutConfig::retailDefaults());
    const Rgb8 uwBright = unpackRgb565(uwLut.lookupByLightValue(0, 1));
    require(uwBright.b > uwBright.g && uwBright.g > uwBright.r,
            "underwater palette LUT shifts neutral grey strongly toward blue-green");

    // Verify native uwLightPower fix vs strict PE32 0x005844eb lightPower bug.
    {
        auto powerCfg = Pe32ShadeLutConfig::retailDefaults();
        powerCfg.lightPower = 1.0;
        powerCfg.uwLightPower = 4.0;
        const auto uwLutNative = buildPe32UnderwaterPaletteShadeTable(pal, 32, powerCfg, false);
        const auto uwLutStrict = buildPe32UnderwaterPaletteShadeTable(pal, 32, powerCfg, true);
        require(uwLutNative.lookup(10, 1) != uwLutStrict.lookup(10, 1),
                "native underwater LUT honors uwLightPower instead of surface lightPower");
    }

    // 6. Direct RGB565 image shading preserves transparent key.
    auto spr = makeTestSprite16x16();
    const std::size_t shadedPixels =
        applyPe32HillShadeToRgb565Image(spr, 50, Pe32ShadeLutConfig::retailDefaults(), true, 0u);
    require(shadedPixels == 100u && pixelAt(spr, 0, 0) == 0u,
            "applyPe32HillShadeToRgb565Image transforms 100 opaque pixels and keeps transparent key");
}

} // namespace

int main(int argc, char** argv) try {
    testColorLutProcessor();
    testPrintFxStateMachine();
    testSpriteCompositorAndSceneDraws();
    testPe32HillCurveAndUnderwaterPaletteLut();
    if (argc >= 2) {
        testInstalledParity(std::filesystem::path(argv[1]));
    } else if (std::filesystem::is_directory("working/game-nocd/CFG/Encrypted")) {
        testInstalledParity("working/game-nocd");
    }
    std::cout << "renderer-printfx-lut-test: all checks passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "renderer-printfx-lut-test failed: " << e.what() << '\n';
    return 1;
}
