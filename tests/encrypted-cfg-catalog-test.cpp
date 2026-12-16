#include "../assets/encrypted_cfg_catalog.hpp"
#include "../game/simulation/difficulty_artifacts.hpp"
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

mnm::assets::Config parseInlineConfig(const std::string& text) {
    mnm::assets::Bytes bytes(text.begin(), text.end());
    auto res = mnm::assets::decodeConfig(bytes);
    if (auto* err = std::get_if<mnm::assets::PersistenceError>(&res))
        throw std::runtime_error("decodeConfig failed: " + err->detail);
    return std::get<mnm::assets::Config>(std::move(res));
}

void testSyntheticDecoders() {
    // 1. objects.cfg synthetic + negative control
    {
        const auto cfg = parseInlineConfig(
            "[HEADER]\nValidConfig=TRUE\nNumberOfObjects=2\n"
            "[OBJECT_0]\nData1=25\nData2=0\nData3=0\nData4=1\nOccurance=1\nUsedBy=CREATURE\nAnimNum=102\nWeighting=500\n"
            "[OBJECT_62]\nData1=15.6666666666667\nData2=0\nData3=0\nData4=3\nOccurance=1\nUsedBy=WIZARD\nAnimNum=160\nWeighting=24\n");
        auto res = mnm::assets::decodeObjectCatalog(cfg);
        require(std::holds_alternative<mnm::assets::ObjectCatalog>(res), "synthetic objects.cfg decoded");
        const auto& cat = std::get<mnm::assets::ObjectCatalog>(res);
        require(cat.objects.size() == 2, "2 objects decoded");
        require(cat.find(0)->data[0] == 25.0 && cat.find(0)->usedBy == mnm::assets::ObjectUser::creature,
                "OBJECT_0 fields matched");
        require(std::abs(cat.find(62)->data[0] - 15.6666666666667) < 1e-6 &&
                    cat.find(62)->usedBy == mnm::assets::ObjectUser::wizard,
                "OBJECT_62 float Data1 matched");

        const auto bad = parseInlineConfig("[HEADER]\nValidConfig=TRUE\nNumberOfObjects=5\n");
        require(std::holds_alternative<mnm::assets::PersistenceError>(
                    mnm::assets::decodeObjectCatalog(bad)),
                "mismatched NumberOfObjects rejected");
    }

    // 2. ai.cfg synthetic (including blank entry like OG_MANA_INCOME)
    {
        const auto cfg = parseInlineConfig(
            "[EMPIRICAL_DECISION_DATA]\n"
            "OG_NCREATURES = 2 , 1 ; inline comment\n"
            "OG_MANA_INCOME =\n"
            "SC_CHANCE = 75, 25\n");
        auto res = mnm::assets::decodeAiDecisionCatalog(cfg);
        require(std::holds_alternative<mnm::assets::AiDecisionCatalog>(res), "synthetic ai.cfg decoded");
        const auto& ai = std::get<mnm::assets::AiDecisionCatalog>(res);
        require(ai.parameters.size() == 3, "3 ai params decoded");
        require(ai.find("OG_NCREATURES") && *ai.find("OG_NCREATURES")->threshold == 2 &&
                    *ai.find("OG_NCREATURES")->scale == 1,
                "OG_NCREATURES threshold/scale matched");
        require(ai.find("og_mana_income") && !ai.find("og_mana_income")->threshold.has_value(),
                "blank OG_MANA_INCOME preserved as nullopt");
        const auto score = ai.normalizedScore("SC_CHANCE", 100.0);
        require(score.has_value() && std::abs(*score - 1.0) < 1e-9, "normalizedScore matched");
        require(!ai.normalizedScore("OG_MANA_INCOME", 50.0).has_value(),
                "blank param normalizedScore returns nullopt");
    }

    // 3. tables.cfg synthetic
    {
        const auto cfg = parseInlineConfig(
            "[STONE_EFFECT]\nReducer=0.50 ; grey\nSpecalValue=120\nDarkest=5\n"
            "[METAL_EFFECT]\nReducer=0.10\nSpecalValue=80\nDarkest=5\nBlueTint=30\nContrast=0\n"
            "[REDTINT_EFFECT]\nReducer=0.25\n"
            "[PALE_EFFECT]\n");
        auto res = mnm::assets::decodeColorTableCatalog(cfg);
        require(std::holds_alternative<mnm::assets::ColorTableCatalog>(res), "synthetic tables.cfg decoded");
        const auto& t = std::get<mnm::assets::ColorTableCatalog>(res);
        require(std::abs(t.stone.reducer - 0.50) < 1e-9 && t.stone.speckleValue == 120, "stone matched");
        require(t.metal.blueTint == 30 && t.hasPaleSection, "metal/pale matched");
    }

    // 4. effects.cfg synthetic
    {
        const auto cfg = parseInlineConfig(
            "[HEADER]\nValidConfig=TRUE\n"
            "[FXA_0]\nLightSourceDiameter=0\nLightSourceAffected=TRUE\nClippedToHeight=FALSE\n"
            "[FXA_7]\nLightSourceDiameter=5\nLightSourceAffected=FALSE\nClippedToHeight=TRUE\n");
        auto res = mnm::assets::decodeEffectTypeCatalog(cfg);
        require(std::holds_alternative<mnm::assets::EffectTypeCatalog>(res), "synthetic effects.cfg decoded");
        const auto& fx = std::get<mnm::assets::EffectTypeCatalog>(res);
        require(fx.effects.size() == 2 && fx.find(7)->lightSourceDiameter == 5 &&
                    fx.find(7)->clippedToHeight,
                "FXA_7 matched");
    }

    // 5. printfx.cfg synthetic (step expansion rule)
    {
        const auto cfg = parseInlineConfig(
            "[HEADER]\nNumberOfFX=1\n"
            "[PRINTFX_1]\n"
            "PrintType1=PRT_TRANS25,PRT_TRANS50,PRT_TRANS75\n"
            "PrintType2=PRT_NONE\n"
            "PrintType3=PRT_NONE\n"
            "ShadowPrintType=PRT_SHADOW\n"
            "FrameSteps=2,4\n"
            "LightAdjuster=0\n"
            "EndCondition=END\n"
            "ColourFX=CFX_BLUE\n");
        auto res = mnm::assets::decodePrintFxCatalog(cfg);
        require(std::holds_alternative<mnm::assets::PrintFxCatalog>(res), "synthetic printfx.cfg decoded");
        const auto& pfx = std::get<mnm::assets::PrintFxCatalog>(res);
        const auto* p1 = pfx.find(1);
        require(p1 && p1->steps.size() == 3 && p1->endCondition == mnm::assets::PrintFxEndCondition::end,
                "PRINTFX_1 expanded to 3 steps");
        require(p1->steps[0].frameSteps == 2 && p1->steps[1].frameSteps == 4 &&
                    p1->steps[2].frameSteps == 4,
                "shorter FrameSteps list repeats final entry");
        require(p1->steps[2].colorFx == mnm::assets::PrintFxColorMode::blue,
                "ColourFX expanded cleanly");
    }
}

void testInstalledEncryptedCfgs(const std::filesystem::path& assetsRoot) {
    auto storeRes = mnm::assets::AssetStore::create(assetsRoot);
    require(std::holds_alternative<mnm::assets::AssetStore>(storeRes), "opened installed AssetStore");
    const auto& store = std::get<mnm::assets::AssetStore>(storeRes);

    auto bundleRes = mnm::assets::loadEncryptedGameDataBundle(store);
    if (auto* err = std::get_if<mnm::assets::PersistenceError>(&bundleRes))
        throw std::runtime_error("loadEncryptedGameDataBundle failed: " + err->detail);
    const auto& bundle = std::get<mnm::assets::EncryptedGameDataBundle>(bundleRes);

    // 1. objects.cfg (123 objects)
    require(bundle.objects.declaredCount == 123u && bundle.objects.objects.size() == 123u,
            "installed objects.cfg has 123 objects");
    require(bundle.objects.find(0) && bundle.objects.find(0)->data[0] == 25.0, "OBJECT_0 == 25");
    require(bundle.objects.find(7) && bundle.objects.find(7)->data[0] == 1200.0, "OBJECT_7 == 1200");
    require(bundle.objects.find(10) && bundle.objects.find(10)->data[0] == 29.0 &&
                bundle.objects.find(10)->data[1] == 20.0 && bundle.objects.find(10)->data[2] == 10.0,
            "OBJECT_10 Thor's Hammer data matched");
    require(bundle.objects.find(19) && bundle.objects.find(19)->data[0] == 30.0 &&
                bundle.objects.find(19)->usedBy == mnm::assets::ObjectUser::wizard,
            "OBJECT_19 Mana Sprite matched");
    require(bundle.objects.find(50) && bundle.objects.find(50)->data[0] == -1.0 &&
                bundle.objects.find(50)->usedBy == mnm::assets::ObjectUser::wizard,
            "OBJECT_50 Chest matched");
    require(bundle.objects.find(62) && std::abs(bundle.objects.find(62)->data[0] - 15.6666666666667) < 1e-6,
            "OBJECT_62 float Data1 matched");

    // Cross-check ALL 123 entries of built ArtifactCatalog against canonicalInstalledArtifactCatalog()
    const auto liveArtifacts = mnm::game::buildArtifactCatalog(bundle.objects);
    const auto canonical = mnm::game::canonicalInstalledArtifactCatalog();
    require(liveArtifacts.artifacts.size() == canonical.artifacts.size() &&
                liveArtifacts.artifacts.size() == 123u,
            "live and canonical artifact catalogs have 123 entries");
    for (std::uint32_t id = 0; id < 123u; ++id) {
        const auto* a = liveArtifacts.find(id);
        const auto* b = canonical.find(id);
        require(a && b && a->name == b->name && a->category == b->category &&
                    a->dispatchKind == b->dispatchKind &&
                    a->data1 == b->data1 && a->data2 == b->data2 && a->data3 == b->data3 &&
                    a->initialCharges == b->initialCharges &&
                    a->animNum == b->animNum && a->weighting == b->weighting &&
                    a->healthRestore == b->healthRestore && a->manaRestore == b->manaRestore &&
                    a->durationTicks == b->durationTicks && a->directDamage == b->directDamage &&
                    a->effectRadius == b->effectRadius && a->usableByWizard == b->usableByWizard &&
                    a->usableByCreature == b->usableByCreature,
                "canonical artifact rules match installed objects.cfg across all 123 objects");
    }

    // 2. ai.cfg (130 parameters)
    require(bundle.ai.parameters.size() == 130u, "installed ai.cfg has 130 parameters");
    require(bundle.ai.find("OG_NCREATURES") && *bundle.ai.find("OG_NCREATURES")->threshold == 2 &&
                *bundle.ai.find("OG_NCREATURES")->scale == 1,
            "installed OG_NCREATURES matched");
    require(bundle.ai.find("OG_MANA_INCOME") && !bundle.ai.find("OG_MANA_INCOME")->threshold.has_value(),
            "installed OG_MANA_INCOME is blank");
    require(bundle.ai.find("SC_CHANCE") && *bundle.ai.find("SC_CHANCE")->threshold == 75 &&
                *bundle.ai.find("SC_CHANCE")->scale == 25,
            "installed SC_CHANCE matched");

    // 3. tables.cfg
    require(std::abs(bundle.colorTables.stone.reducer - 0.50) < 1e-9 &&
                bundle.colorTables.stone.speckleValue == 120 && bundle.colorTables.stone.darkest == 5,
            "installed STONE_EFFECT matched");
    require(std::abs(bundle.colorTables.metal.reducer - 0.10) < 1e-9 &&
                bundle.colorTables.metal.speckleValue == 80 && bundle.colorTables.metal.blueTint == 30,
            "installed METAL_EFFECT matched");
    require(std::abs(bundle.colorTables.redTint.reducer - 0.25) < 1e-9 &&
                bundle.colorTables.hasPaleSection,
            "installed REDTINT_EFFECT and PALE_EFFECT matched");

    // 4. effects.cfg (89 entries)
    require(bundle.effects.effects.size() == 89u, "installed effects.cfg has 89 FXA entries");
    require(bundle.effects.find(0) && bundle.effects.find(0)->lightSourceAffected &&
                !bundle.effects.find(0)->clippedToHeight,
            "installed FXA_0 matched");

    // 5. printfx.cfg (17 entries)
    require(bundle.printFx.declaredCount == 17u && bundle.printFx.programs.size() == 17u,
            "installed printfx.cfg has 17 PRINTFX programs");
    const auto* fx0 = bundle.printFx.find(0);
    const auto* fx1 = bundle.printFx.find(1);
    require(fx0 && fx0->steps.size() == 1 && fx0->steps[0].pass1 == mnm::assets::SpritePrintType::normal &&
                fx0->steps[0].shadow == mnm::assets::SpritePrintType::shadow &&
                fx0->endCondition == mnm::assets::PrintFxEndCondition::loop,
            "installed PRINTFX_0 matched");
    require(fx1 && fx1->steps.size() == 3 && fx1->steps[0].pass1 == mnm::assets::SpritePrintType::trans25 &&
                fx1->steps[1].pass1 == mnm::assets::SpritePrintType::trans50 &&
                fx1->steps[2].pass1 == mnm::assets::SpritePrintType::trans75 &&
                fx1->endCondition == mnm::assets::PrintFxEndCondition::end,
            "installed PRINTFX_1 fade-in matched");
}

} // namespace

int main(int argc, char** argv) try {
    testSyntheticDecoders();
    if (argc >= 2) {
        testInstalledEncryptedCfgs(std::filesystem::path(argv[1]));
    } else if (std::filesystem::is_directory("working/game-nocd/CFG/Encrypted")) {
        testInstalledEncryptedCfgs("working/game-nocd");
    }
    std::cout << "encrypted-cfg-catalog-test: all checks passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "encrypted-cfg-catalog-test failed: " << e.what() << '\n';
    return 1;
}
