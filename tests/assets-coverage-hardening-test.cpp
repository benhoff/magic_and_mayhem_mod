#include "creature_movement.hpp"
#include "effect_animation_catalog.hpp"
#include "effect_lighting.hpp"
#include "encrypted_cfg_catalog.hpp"
#include "grimoire_catalog.hpp"
#include "map.hpp"
#include "multiplayer_catalog.hpp"
#include "palette_lighting.hpp"
#include "profile.hpp"
#include "sp1_balance.hpp"
#include "terrain_catalog.hpp"
#include "wizard.hpp"
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace mnm::assets;

void require(bool cond, const std::string& msg) {
    if (!cond)
        throw std::runtime_error("FAILED: " + msg);
}

void writeLe32(Bytes& out, std::uint32_t v) {
    out.push_back(std::uint8_t(v & 0xffu));
    out.push_back(std::uint8_t((v >> 8) & 0xffu));
    out.push_back(std::uint8_t((v >> 16) & 0xffu));
    out.push_back(std::uint8_t((v >> 24) & 0xffu));
}

void writeLe16(Bytes& out, std::uint16_t v) {
    out.push_back(std::uint8_t(v & 0xffu));
    out.push_back(std::uint8_t((v >> 8) & 0xffu));
}

Bytes packMode0(const Bytes& payload, std::uint32_t seed = 0x24681357u) {
    auto rdWord = [](const Bytes& b, std::size_t p) -> std::uint32_t {
        return std::uint32_t(b[p]) | (std::uint32_t(b[p + 1]) << 8) |
               (std::uint32_t(b[p + 2]) << 16) | (std::uint32_t(b[p + 3]) << 24);
    };
    std::uint32_t csum = 0;
    for (std::size_t p = 0; p + 4 <= payload.size(); p += 4) {
        if ((p / 4) & 1u)
            csum += rdWord(payload, p);
        else
            csum ^= rdWord(payload, p);
    }
    Bytes out;
    out.reserve(20 + payload.size());
    writeLe32(out, seed);
    writeLe32(out, static_cast<std::uint32_t>(payload.size()));
    writeLe32(out, csum);
    writeLe32(out, csum);
    writeLe32(out, 0u);
    out.insert(out.end(), payload.begin(), payload.end());

    std::array<std::uint32_t, 250> st{};
    std::uint32_t s = seed;
    for (std::size_t i = 250; i-- > 0;) {
        const std::uint64_t prod = std::uint64_t(s) * 0x41c64e6du;
        const auto old = static_cast<std::uint32_t>(prod);
        s = old + 0x3039u;
        const auto high = static_cast<std::uint32_t>((prod >> 32) << 16) + 0xffffu +
                          std::uint32_t(s < old);
        st[i] = (s >> 16) | (high & 0xffff0000u);
    }
    std::uint32_t bit = 0x80000000u, keep = 0xffffffffu;
    for (std::size_t i = 3; i < 224; i += 7) {
        st[i] = (st[i] & keep) | bit;
        bit >>= 1;
        keep >>= 1;
    }
    std::size_t left = 0, right = 103;
    auto nextRng = [&]() -> std::uint32_t {
        const auto v = st[left] ^ st[right];
        st[left] = v;
        left = (left + 1) % 250;
        right = (right + 1) % 250;
        return v;
    };
    std::size_t p = 4;
    for (; p + 4 <= out.size(); p += 4) {
        const auto v = rdWord(out, p) ^ nextRng();
        for (unsigned i = 0; i < 4; ++i)
            out[p + i] = static_cast<std::uint8_t>(v >> (8 * i));
    }
    for (; p < out.size(); ++p)
        out[p] ^= static_cast<std::uint8_t>(nextRng());
    return out;
}

Bytes packString(const std::string& text) {
    return packMode0(Bytes(text.begin(), text.end()));
}

void writeFile(const std::filesystem::path& path, const Bytes& bytes) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    require(bool(out), "Write file: " + path.string());
    out.write(reinterpret_cast<const char*>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
    require(bool(out), "Short write: " + path.string());
}

void writeText(const std::filesystem::path& path, const std::string& text) {
    writeFile(path, Bytes(text.begin(), text.end()));
}

Config parseCfg(const std::string& text) {
    auto res = decodeConfig(Bytes(text.begin(), text.end()));
    require(std::holds_alternative<Config>(res), "decodeConfig failed");
    return std::get<Config>(std::move(res));
}

void testPaletteLighting(const std::filesystem::path& tmp) {
    const std::string goodText =
        "[GLOBAL_OPTIONS]\n"
        "AmbientLight = +12 ; comment\n"
        "LightRamp = -4\n"
        "LightCurve = 2\n"
        "ColourFactor = 3\n"
        "LightPower = +1.25 ; power\n"
        "ColourPower = 0.75\n"
        "[VIDEO]\n"
        "TerrainLightLevels = 16 ; levels\n";

    const auto cfg = parseCfg(goodText);
    const auto tl = decodeTerrainLightingFields(cfg);
    require(std::holds_alternative<TerrainLightingFields>(tl) &&
                std::get<TerrainLightingFields>(tl).ambientLight == 12 &&
                std::get<TerrainLightingFields>(tl).lightRamp == -4,
            "decodeTerrainLightingFields valid");

    const auto pref = decodeTerrainPalettePreference(cfg);
    require(std::holds_alternative<TerrainPalettePreference>(pref) &&
                std::get<TerrainPalettePreference>(pref).lightLevels == 16,
            "decodeTerrainPalettePreference valid");

    const auto pl = decodePaletteLightingFields(cfg);
    require(std::holds_alternative<PaletteLightingFields>(pl) &&
                std::get<PaletteLightingFields>(pl).lightCurve == 2 &&
                std::get<PaletteLightingFields>(pl).colourFactor == 3 &&
                std::abs(*std::get<PaletteLightingFields>(pl).lightPower - 1.25) < 1e-9 &&
                std::abs(*std::get<PaletteLightingFields>(pl).colourPower - 0.75) < 1e-9,
            "decodePaletteLightingFields valid");

    // Negative controls: empty value, repeated sign, trailing junk, non-finite.
    for (const std::string& bad : {
             "[GLOBAL_OPTIONS]\nAmbientLight = ;\n",
             "[GLOBAL_OPTIONS]\nAmbientLight = ++5\n",
             "[GLOBAL_OPTIONS]\nAmbientLight = +-5\n",
             "[GLOBAL_OPTIONS]\nAmbientLight = 5abc\n",
             "[GLOBAL_OPTIONS]\nLightPower = NaN\n",
             "[GLOBAL_OPTIONS]\nLightPower = inf\n",
         }) {
        const auto badCfg = parseCfg(bad);
        const bool badTl = std::holds_alternative<PersistenceError>(decodeTerrainLightingFields(badCfg));
        const bool badPl = std::holds_alternative<PersistenceError>(decodePaletteLightingFields(badCfg));
        require(badTl || badPl, "Malformed palette_lighting field must fail");
    }

    // File loaders (packed & unpacked + malformed file error propagation).
    const auto dir = tmp / "pal_light";
    writeFile(dir / "packed.cfg", packString(goodText));
    writeText(dir / "plain.ini", goodText);
    writeText(dir / "corrupt.cfg", "not a packed container");
    auto st = AssetStore::create(dir);
    require(std::holds_alternative<AssetStore>(st), "pal_light store");
    const auto& store = std::get<AssetStore>(st);

    {
        auto f = std::get<std::unique_ptr<AssetFile>>(store.open("packed.cfg"));
        auto r = loadTerrainLightingFields(*f);
        require(std::holds_alternative<TerrainLightingFields>(r), "loadTerrainLightingFields");
    }
    {
        auto f = std::get<std::unique_ptr<AssetFile>>(store.open("plain.ini"));
        auto r = loadTerrainPalettePreference(*f);
        require(std::holds_alternative<TerrainPalettePreference>(r), "loadTerrainPalettePreference");
    }
    {
        auto f = std::get<std::unique_ptr<AssetFile>>(store.open("packed.cfg"));
        auto r = loadPaletteLightingFields(*f, true);
        require(std::holds_alternative<PaletteLightingFields>(r), "loadPaletteLightingFields packed");
    }
    {
        auto f = std::get<std::unique_ptr<AssetFile>>(store.open("plain.ini"));
        auto r = loadPaletteLightingFields(*f, false);
        require(std::holds_alternative<PaletteLightingFields>(r), "loadPaletteLightingFields plain");
    }
    {
        auto f = std::get<std::unique_ptr<AssetFile>>(store.open("corrupt.cfg"));
        require(std::holds_alternative<PersistenceError>(loadTerrainLightingFields(*f)),
                "corrupt packed terrain lighting fails");
        require(std::holds_alternative<PersistenceError>(loadPaletteLightingFields(*f, true)),
                "corrupt packed palette lighting fails");
    }
    {
        PersistenceLimits tiny;
        tiny.inputBytes = 4;
        auto f = std::get<std::unique_ptr<AssetFile>>(store.open("plain.ini"));
        require(std::holds_alternative<PersistenceError>(loadTerrainPalettePreference(*f, tiny)),
                "oversized plain preference fails");
    }
}

void testSp1Balance() {
    // Creature patches + missing section guard.
    Config cr = parseCfg("[CREATURE_3]\nHealth=70\n[CREATURE_12]\nHealth=130\n[CREATURE_22]\nHealth=125\n");
    applySp1CreatureBalance(cr);
    require(*cr.find("CREATURE_3", "Health") == "75", "SP1 Elf HP 75");
    require(*cr.find("CREATURE_12", "Health") == "120", "SP1 Vampire HP 120");
    require(*cr.find("CREATURE_22", "Health") == "170", "SP1 Eye HP 170");

    Config emptyCfg;
    applySp1CreatureBalance(emptyCfg);
    applySp1SpellBalance(emptyCfg);
    require(emptyCfg.sections.empty(), "SP1 patches do not invent missing sections");

    // Spell patches.
    Config sp = parseCfg("[SPELL_1]\nManaCost=8\n[SPELL_71]\nManaCost=10\n[SPELL_102]\nRange=8\n");
    applySp1SpellBalance(sp);
    require(*sp.find("SPELL_1", "ManaCost") == "6", "SP1 Brownie mana 6");
    require(*sp.find("SPELL_71", "ManaCost") == "7", "SP1 Fireball mana 7");
    require(*sp.find("SPELL_102", "Range") == "12", "SP1 Fire Attack range 12");

    // All 4 SP1 wizards + non-matching wizard guard.
    auto makeWiz = [](const char* name, int hp, int mana, int ctrl) {
        WizardDefinition w;
        w.stats.name = name;
        w.stats.maxHealth = hp;
        w.stats.maxMana = mana;
        w.stats.controlLimit = ctrl;
        w.config = parseCfg("[GENERAL]\nMaxMana=999\nControlLimit=99\n");
        return w;
    };
    auto dio = makeWiz("Dionysus", 650, 140, 12);
    applySp1WizardBalance(dio);
    require(dio.stats.maxMana == 120 && dio.stats.controlLimit == 8 &&
                *dio.config.find("GENERAL", "MaxMana") == "120",
            "SP1 Dionysus");

    auto ari = makeWiz("Ariadne", 650, 250, 5);
    applySp1WizardBalance(ari);
    require(ari.stats.maxMana == 200 && ari.stats.controlLimit == 5, "SP1 Ariadne");

    auto phi = makeWiz("Philoctetes", 750, 120, 15);
    applySp1WizardBalance(phi);
    require(phi.stats.maxMana == 100 && phi.stats.controlLimit == 12, "SP1 Philoctetes");

    auto mob = makeWiz("Mobus", 750, 120, 14);
    applySp1WizardBalance(mob);
    require(mob.stats.maxMana == 100 && mob.stats.controlLimit == 12, "SP1 Mobus");

    auto other = makeWiz("Cornelius", 650, 140, 12);
    applySp1WizardBalance(other);
    require(other.stats.maxMana == 140 && other.stats.controlLimit == 12, "SP1 leaves other wizards untouched");
}

void testCreatureMovement() {
    const Config cfg = parseCfg(
        "[CREATURE_0]\nTileHeight=2\nTileSizeXY=1\nAcceleration=5\nSwimmingAbility=0\n"
        "CanFly=TrUe\nGroundSpeed=10\nFlyingSpeed=20\n"
        "[CREATURE_1]\nTileHeight=1\nTileSizeXY=1\nAcceleration=3\nSwimmingAbility=2\n"
        "CanFly=FALSE\nGroundSpeed=8\nFlyingSpeed=0\n"
        "[CREATURE_2]\nTileHeight=bad\nTileSizeXY=1\nAcceleration=3\nSwimmingAbility=0\n"
        "CanFly=FALSE\nGroundSpeed=8\nFlyingSpeed=0\n"
        "[CREATURE_3]\nTileHeight=1\nTileSizeXY=1\nAcceleration=3\nSwimmingAbility=0\n"
        "CanFly=MAYBE\nGroundSpeed=8\nFlyingSpeed=0\n");
    const auto c0 = creatureMovementConfig(cfg, 0);
    require(c0.canFly && c0.flyingSpeed == 20 && c0.height == 2, "creature 0 flying");
    const auto c1 = creatureMovementConfig(cfg, 1);
    require(!c1.canFly && c1.swimming == 2, "creature 1 ground");

    auto expectThrow = [](auto fn, const char* what) {
        bool threw = false;
        try { fn(); } catch (const std::exception&) { threw = true; }
        require(threw, what);
    };
    expectThrow([&] { (void)creatureMovementConfig(cfg, 28); }, "type >= 28 rejected");
    expectThrow([&] { (void)creatureMovementConfig(cfg, 5); }, "missing section rejected");
    expectThrow([&] { (void)creatureMovementConfig(cfg, 2); }, "non-decimal rejected");
    expectThrow([&] { (void)creatureMovementConfig(cfg, 3); }, "bad CanFly rejected");
}

void testProfileSnapshot(const std::filesystem::path& tmp) {
    const std::string text =
        "; leading comment\n"
        "[Alpha] ; section comment\n"
        "KeyOne = \"Quoted Value\"\n"
        "KeyTwo = 'SingleQuoted'\n"
        "NumKey = 42\n"
        "BadNum = 12x\n"
        "BareKey\n"
        "[EmptySec]\n";
    const auto snap = ProfileSnapshot::parse(Bytes(text.begin(), text.end()));
    require(snap.value("alpha", "keyone", 64, "def") == "Quoted Value", "double unquote");
    require(snap.value("ALPHA", "KEYTWO", 64, "def") == "SingleQuoted", "single unquote");
    require(snap.value("alpha", "keyone", 5, "def") == "Quot", "capacity truncation");
    require(snap.value("alpha", "missing", 64, "fallback   ") == "fallback", "fallback trailing spaces trimmed");
    require(snap.value("missing", "k", 64, "fb") == "fb", "missing section fallback");
    require(snap.integer("alpha", "numkey", 0) == 42u, "integer parsed");
    require(snap.integer("alpha", "missing", 7) == 7u, "integer missing key fallback");
    require(snap.integer("nope", "numkey", 9) == 9u, "integer missing section fallback");

    const auto sec = snap.section("alpha", 512);
    require(sec.entries.size() == 5u && sec.returned > 0u, "section listing complete");
    // Exact-fit/overflow capacity returns capacity-2 with empty entries.
    const auto trunc = snap.section("alpha", sec.returned + 1u);
    require(trunc.returned == sec.returned - 1u && trunc.entries.empty(), "section exact-fit truncation");
    const auto emptySec = snap.section("emptysec", 16);
    require(emptySec.returned == 0u && emptySec.entries.empty(), "empty section listing");
    const auto missSec = snap.section("none", 16);
    require(missSec.returned == 0u && missSec.entries.empty(), "missing section listing");

    auto expectThrow = [](auto fn, const char* what) {
        bool threw = false;
        try { fn(); } catch (const std::exception&) { threw = true; }
        require(threw, what);
    };
    expectThrow([&] { (void)snap.section("alpha", 1); }, "section capacity < 2");
    expectThrow([&] { (void)snap.value("alpha", "keyone", 0); }, "value capacity 0");
    expectThrow([&] { (void)snap.integer("alpha", "badnum", 0); }, "bad integer");

    for (const std::string& bad : {
             std::string("OrphanKey=1\n"),
             std::string("[NoClose\n"),
             std::string("[Sec] trailing\n"),
             std::string("[]\n"),
             std::string("[Dup]\n[dup]\n"),
             std::string("[Sec]\n=val\n"),
             std::string("[Sec]\nA=1\na=2\n"),
             std::string("[Sec]\nA=\x01\n"),
         }) {
        expectThrow([&] { (void)ProfileSnapshot::parse(Bytes(bad.begin(), bad.end())); },
                    "malformed profile rejected");
    }
    expectThrow([&] { (void)ProfileSnapshot::parse(Bytes(ProfileInputLimit + 1u, 'a')); },
                "oversized profile rejected");

    // loadProfile via AssetFile (valid & malformed).
    const auto dir = tmp / "prof";
    writeText(dir / "good.ini", text);
    writeText(dir / "bad.ini", "[Unclosed\n");
    auto st = AssetStore::create(dir);
    const auto& store = std::get<AssetStore>(st);
    {
        auto f = std::get<std::unique_ptr<AssetFile>>(store.open("good.ini"));
        auto r = loadProfile(*f);
        require(std::holds_alternative<ProfileSnapshot>(r), "loadProfile good");
    }
    {
        auto f = std::get<std::unique_ptr<AssetFile>>(store.open("bad.ini"));
        auto r = loadProfile(*f);
        require(std::holds_alternative<Error>(r), "loadProfile bad returns Error");
    }
}

Bytes buildValidAni(std::uint32_t seqCount) {
    // ANI v5 format: 44-byte header + (seqCount+1)*4 start offsets + seqCount*44-byte records.
    const std::uint32_t offsets = seqCount + 1u;
    const std::uint32_t recordBytes = 44u;
    const std::uint32_t totalSize = 44u + offsets * 4u + seqCount * recordBytes;
    Bytes out;
    out.reserve(totalSize);
    writeLe32(out, 0x00494e41u); // "ANI\0"
    writeLe32(out, totalSize);
    writeLe32(out, seqCount);    // record count
    writeLe32(out, 5u);          // version 5
    writeLe32(out, 0u);          // opaque header
    writeLe32(out, offsets);     // offsets count
    for (int i = 0; i < 20; ++i)
        out.push_back(0u);       // spriteName
    for (std::uint32_t i = 0; i <= seqCount; ++i)
        writeLe32(out, i);
    for (std::uint32_t i = 0; i < seqCount; ++i) {
        writeLe32(out, 6u);      // terminal stop opcode
        for (int k = 1; k < 11; ++k)
            writeLe32(out, 0u);
    }
    return out;
}

void testEffectAnimationCatalog(const std::filesystem::path& tmp) {
    const std::string cfgText =
        "[HEADER]\nNumberofAnimations=5\nNumberOfEffectsFile=2\n"
        "[ANI_0]\nAnimationFileRef=\"EFFECTS0\"\nSpritePrinter=NORMAL\nAnimationNo=0\nData1=1\n"
        "[ANI_1]\nAnimationFileRef='effects1'\nSpritePrinter=TRANSPARENT\nAnimationNo=0\nData1=2\n"
        "[ANI_2]\nAnimationFileRef=EFFECTS0\nSpritePrinter=TRANSPARENT25\nAnimationNo=1\nData1=3\n"
        "[ANI_3]\nAnimationFileRef=EFFECTS1\nSpritePrinter=TRANSPARENT50\nAnimationNo=1\nData1=4\n"
        "[ANI_4]\nAnimationFileRef=EFFECTS0\nSpritePrinter=TRANSPARENT75 ; c\nAnimationNo=0\nData1=5\n";
    const auto recipes = readEffectAnimationRecipes(parseCfg(cfgText));
    require(recipes.fileCount == 2u && recipes.entries.size() == 5u, "5 recipes parsed");
    require(recipes.entries[0].printer == 31u && recipes.entries[1].printer == 2u &&
                recipes.entries[2].printer == 3u && recipes.entries[3].printer == 4u &&
                recipes.entries[4].printer == 5u,
            "All 5 SpritePrinter codes mapped");

    auto expectThrow = [](auto fn, const char* what) {
        bool threw = false;
        try { fn(); } catch (const std::exception&) { threw = true; }
        require(threw, what);
    };
    expectThrow([&] { (void)readEffectAnimationRecipes(parseCfg("[HEADER]\nNumberofAnimations=0\nNumberOfEffectsFile=1\n")); },
                "0 animations rejected");
    expectThrow([&] { (void)readEffectAnimationRecipes(parseCfg("[HEADER]\nNumberofAnimations=bad\nNumberOfEffectsFile=1\n")); },
                "non-decimal rejected");
    expectThrow([&] {
        (void)readEffectAnimationRecipes(parseCfg(
            "[HEADER]\nNumberofAnimations=1\nNumberOfEffectsFile=1\n"
            "[ANI_0]\nAnimationFileRef=EFFECTS9\nSpritePrinter=NORMAL\nAnimationNo=0\nData1=0\n"));
    }, "unknown EFFECTS ref rejected");
    expectThrow([&] {
        (void)readEffectAnimationRecipes(parseCfg(
            "[HEADER]\nNumberofAnimations=1\nNumberOfEffectsFile=1\n"
            "[ANI_0]\nAnimationFileRef=EFFECTS0\nSpritePrinter=UNKNOWN\nAnimationNo=0\nData1=0\n"));
    }, "unknown SpritePrinter rejected");
    expectThrow([&] {
        (void)readEffectAnimationRecipes(parseCfg(
            "[HEADER]\nNumberofAnimations=1\nNumberOfEffectsFile=1\n[ANI_0]\n"));
    }, "missing field rejected");

    // Full loadEffectAnimationCatalog from temp AssetStore + OOB sequence refusal.
    const auto dir = tmp / "fx_ani";
    writeFile(dir / "CFG/Encrypted/effectani.cfg", packString(cfgText));
    writeFile(dir / "Sprites/EFFECTS0.ani", buildValidAni(2));
    writeFile(dir / "Sprites/EFFECTS1.ani", buildValidAni(2));
    auto st = AssetStore::create(dir);
    const auto cat = loadEffectAnimationCatalog(std::get<AssetStore>(st));
    require(cat.animations.size() == 2u && cat.spritePaths.size() == 2u, "loadEffectAnimationCatalog ok");

    // OOB AnimationNo refused.
    writeFile(dir / "Sprites/EFFECTS0.ani", buildValidAni(1));
    expectThrow([&] { (void)loadEffectAnimationCatalog(std::get<AssetStore>(st)); },
                "OOB sequence index refused");
}

void testGrimoireAndEncryptedCfgAndMapTerrain(const std::filesystem::path& tmp) {
    // 1. GrimoireDynamicKind names (all enum values + default).
    for (int k = 0; k <= int(GrimoireDynamicKind::unknown) + 1; ++k) {
        const char* name = grimoireDynamicKindName(static_cast<GrimoireDynamicKind>(k));
        require(name && name[0] != '\0', "grimoireDynamicKindName non-empty");
    }

    // 2. Synthetic GrimoireCatalog with sorting + minLevel/maxLevel/findByFlatIndex + loadGrimoireCatalog.
    std::string grimTxt;
    for (int c = 0; c < 8; ++c) {
        grimTxt += "~C" + std::to_string(c) + "-000-\"Chapter " + std::to_string(c) + "\"\n";
        grimTxt += "~S001-001-\"Zeta " + std::to_string(c) + "\"\n~L0\nPage Z\n~L2\nPage Z2\n";
        grimTxt += "~S002-002-\"Alpha " + std::to_string(c) + "\"\n~L1\nPage A\n";
    }
    const auto dir = tmp / "grim_enc";
    writeText(dir / "Interface/Grimoire/Grimoire.txt", grimTxt);
    writeText(dir / "Interface/Grimoire/Grimoire.cfg", "[CHAPTERS]\nC0_SORTED=TRUE\n");

    // Build spells.cfg, creature.cfg, HTH.cfg, mitems.cfg, objects.cfg, ai.cfg, tables.cfg, effects.cfg, printfx.cfg.
    const std::string spellsTxt =
        "[SPELL_1]\nTextName=Brownie\nManaCost=8\nRange=5\nAlignment=LAW\nBalanceAmount=2\nSpellBoxSound=726\n"
        "[SPELL_71]\nTextName=Fireball\nManaCost=10\nRange=12\nAlignment=CHAOS\nBalanceAmount=-3\n"
        "[SPELL_72]\nTextName=Lightning\nManaCost=35\nRange=10\nAlignment=NEUTRAL\n";
    const std::string creatureTxt =
        "[CREATURE_3]\nHealth=70\nFireRange=8\nViewRange=12\nMagicResist=25\nIntelligence=50\n"
        "Weight=40\nGroundSpeed=14\nFlyingSpeed=0\nBravery=60\n";
    std::string hthRow;
    for (int i = 0; i < 28; ++i)
        hthRow += (i ? "," : "") + std::to_string(i + 1);
    const std::string hthTxt =
        "[HTH_Matrix]\nCreat_03=" + hthRow + "\n"
        "[LRC_Matrix]\nCreat_03=" + hthRow + "\n";
    std::string mitemsTxt;
    for (int i = 0; i < 21; ++i) {
        mitemsTxt += "[Item_" + std::to_string(i) + "]\nLawSpell=1\nNeutralSpell=72\nChaosSpell=71\nSelectionWeight=150\n";
    }
    const std::string objectsTxt =
        "[HEADER]\nValidConfig=TRUE\nNumberOfObjects=1\n"
        "[OBJECT_0]\nData1=10\nData2=0\nData3=0\nData4=1\nOccurance=1\nUsedBy=CREATURE\nAnimNum=102\nWeighting=100\n";
    const std::string aiTxt = "[EMPIRICAL_DECISION_DATA]\nOG_NCREATURES=2,1\n";
    const std::string tablesTxt =
        "[STONE_EFFECT]\nReducer=0.5\nSpecalValue=120\nDarkest=5\n"
        "[METAL_EFFECT]\nReducer=0.1\nSpecalValue=80\nDarkest=5\nBlueTint=30\nContrast=0\n"
        "[REDTINT_EFFECT]\nReducer=0.25\n[PALE_EFFECT]\n";
    const std::string effectsTxt =
        "[HEADER]\nValidConfig=TRUE\n[FXA_0]\nLightSourceDiameter=3\nLightSourceAffected=TRUE\nClippedToHeight=FALSE\n";
    const std::string printfxTxt =
        "[HEADER]\nNumberOfFX=1\n[PRINTFX_1]\nPrintType1=PRT_NORMAL\nPrintType2=PRT_NONE\nPrintType3=PRT_NONE\n"
        "ShadowPrintType=PRT_SHADOW\nFrameSteps=2\nLightAdjuster=0\nEndCondition=LOOP\nColourFX=CFX_NORMAL\n";

    writeFile(dir / "CFG/Encrypted/spells.cfg", packString(spellsTxt));
    writeFile(dir / "CFG/Encrypted/creature.cfg", packString(creatureTxt));
    writeFile(dir / "CFG/Encrypted/HTH.cfg", packString(hthTxt));
    writeFile(dir / "CFG/Encrypted/mitems.cfg", packString(mitemsTxt));
    writeFile(dir / "CFG/Encrypted/objects.cfg", packString(objectsTxt));
    writeFile(dir / "CFG/Encrypted/ai.cfg", packString(aiTxt));
    writeFile(dir / "CFG/Encrypted/tables.cfg", packString(tablesTxt));
    writeFile(dir / "CFG/Encrypted/effects.cfg", packString(effectsTxt));
    writeFile(dir / "CFG/Encrypted/printfx.cfg", packString(printfxTxt));

    auto st = AssetStore::create(dir);
    const auto& store = std::get<AssetStore>(st);

    auto grimRes = loadGrimoireCatalog(store);
    require(std::holds_alternative<GrimoireCatalog>(grimRes), "loadGrimoireCatalog ok");
    const auto& grim = std::get<GrimoireCatalog>(grimRes);
    require(grim.chapters[0].sorted && grim.chapters[0].sections[0].title == "Alpha 0", "C0 sorted");
    const auto* sec0 = grim.findSection(0, 1);
    require(sec0 && sec0->minLevel() == 0u && sec0->maxLevel() == 2u, "minLevel/maxLevel");
    require(grim.findByFlatIndex(sec0->flatIndex) == sec0, "findByFlatIndex hit");
    require(grim.findByFlatIndex(9999u) == nullptr, "findByFlatIndex miss");

    auto statSp1 = loadGrimoireStatTable(store, true);
    require(std::holds_alternative<GrimoireStatTable>(statSp1), "loadGrimoireStatTable sp1=true");
    const auto& stats = std::get<GrimoireStatTable>(statSp1);
    require(resolveGrimoireDynamicValue(stats, {"", GrimoireDynamicKind::manaCost, 1, 0, ""}) == 6,
            "SP1 manaCost resolved");
    require(resolveGrimoireDynamicValue(stats, {"", GrimoireDynamicKind::spellRange, 71, 0, ""}) == 12,
            "spellRange resolved");
    require(resolveGrimoireDynamicValue(stats, {"", GrimoireDynamicKind::health, 3, 0, ""}) == 75,
            "SP1 Elf health 75 resolved");
    require(resolveGrimoireDynamicValue(stats, {"", GrimoireDynamicKind::hth, 3, 4, ""}) == 5, "HTH");
    require(resolveGrimoireDynamicValue(stats, {"", GrimoireDynamicKind::lrc, 3, 2, ""}) == 3, "LRC");
    require(resolveGrimoireDynamicValue(stats, {"", GrimoireDynamicKind::fireRange, 3, 0, ""}) == 8, "fireRange");
    require(resolveGrimoireDynamicValue(stats, {"", GrimoireDynamicKind::magicResist, 3, 0, ""}) == 25, "magicResist");
    require(resolveGrimoireDynamicValue(stats, {"", GrimoireDynamicKind::intelligence, 3, 0, ""}) == 50, "intel");
    require(resolveGrimoireDynamicValue(stats, {"", GrimoireDynamicKind::bravery, 3, 0, ""}) == 60, "bravery");
    require(resolveGrimoireDynamicValue(stats, {"", GrimoireDynamicKind::viewRange, 3, 0, ""}) == 12, "viewRange");
    require(resolveGrimoireDynamicValue(stats, {"", GrimoireDynamicKind::weight, 3, 0, ""}) == 40, "weight");
    require(resolveGrimoireDynamicValue(stats, {"", GrimoireDynamicKind::groundSpeed, 3, 0, ""}) == 14, "groundSpeed");
    require(resolveGrimoireDynamicValue(stats, {"", GrimoireDynamicKind::flyingSpeed, 3, 0, ""}) == 0, "flyingSpeed");
    require(!resolveGrimoireDynamicValue(stats, {"", GrimoireDynamicKind::unknown, 0, 0, ""}).has_value(), "unknown nullopt");
    require(!resolveGrimoireDynamicValue(stats, {"", GrimoireDynamicKind::health, 99, 0, ""}).has_value(), "missing creature");
    require(!resolveGrimoireDynamicValue(stats, {"", GrimoireDynamicKind::hth, 99, 0, ""}).has_value(), "OOB HTH");

    // Malformed HTH / LRC matrix row rejected.
    require(std::holds_alternative<PersistenceError>(decodeGrimoireStatTable(
                parseCfg(spellsTxt), parseCfg(creatureTxt), parseCfg("[HTH_Matrix]\nCreat_00=1,2\n"))),
            "short HTH row rejected");
    require(std::holds_alternative<PersistenceError>(decodeGrimoireStatTable(
                parseCfg(spellsTxt), parseCfg(creatureTxt), parseCfg("[LRC_Matrix]\nCreat_00=bad\n"))),
            "bad LRC row rejected");

    // SpellRecipeCatalog load + lookup helpers + pe32LoadMItemsSpellTable(nullptr).
    require(pe32LoadMItemsSpellTable(parseCfg(mitemsTxt), nullptr), "null outTable succeeds");
    auto recRes = loadSpellRecipeCatalog(store, &grim, true);
    require(std::holds_alternative<SpellRecipeCatalog>(recRes), "loadSpellRecipeCatalog ok");
    const auto& recipes = std::get<SpellRecipeCatalog>(recRes);
    require(recipes.spellForRecipe(0, 0) == 1u && !recipes.spellForRecipe(99, 0).has_value(),
            "spellForRecipe valid/OOB");
    require(recipes.recipeForSpell(71u).has_value() && !recipes.recipeForSpell(999u).has_value(),
            "recipeForSpell hit/miss");
    require(recipes.findSpell(71u) != nullptr && recipes.findSpell(999u) == nullptr, "findSpell");

    // Encrypted game data bundle & enum name tables.
    auto bundleRes = loadEncryptedGameDataBundle(store);
    require(std::holds_alternative<EncryptedGameDataBundle>(bundleRes), "loadEncryptedGameDataBundle ok");
    for (int i = 0; i <= int(SpritePrintType::shadow) + 1; ++i)
        require(spritePrintTypeName(static_cast<SpritePrintType>(i))[0] != '\0', "spritePrintTypeName");
    for (int i = 0; i <= int(PrintFxEndCondition::callback) + 1; ++i)
        require(printFxEndConditionName(static_cast<PrintFxEndCondition>(i))[0] != '\0', "printFxEndConditionName");
    for (int i = 0; i <= int(PrintFxColorMode::blue) + 1; ++i)
        require(printFxColorModeName(static_cast<PrintFxColorMode>(i))[0] != '\0', "printFxColorModeName");
    for (int i = 0; i <= int(SkirmishRealmTheme::medieval) + 1; ++i)
        require(skirmishRealmThemeName(static_cast<SkirmishRealmTheme>(i))[0] != '\0', "skirmishRealmThemeName");
    for (int i = 0; i <= int(SkirmishMapSizeClass::large) + 1; ++i)
        require(skirmishMapSizeClassName(static_cast<SkirmishMapSizeClass>(i))[0] != '\0', "skirmishMapSizeClassName");

    // loadEffectLightingFields (valid & malformed packed profile).
    {
        auto f = std::get<std::unique_ptr<AssetFile>>(store.open("CFG/Encrypted/effects.cfg"));
        auto fxL = loadEffectLightingFields(*f);
        require(std::holds_alternative<EffectLightingFields>(fxL) &&
                    std::get<EffectLightingFields>(fxL).values[0][0] == "3",
                "loadEffectLightingFields valid");
    }
    writeFile(dir / "bad_fx.cfg", packString("[Unclosed\n"));
    {
        auto f = std::get<std::unique_ptr<AssetFile>>(store.open("bad_fx.cfg"));
        require(std::holds_alternative<PersistenceError>(loadEffectLightingFields(*f)),
                "loadEffectLightingFields malformed profile rejected");
    }

    // loadMap + MapAsset::cell + loadTerrainCatalog + version mismatch.
    Bytes mapPayload;
    writeLe32(mapPayload, 6u); // version 6
    writeLe32(mapPayload, 2u); // w
    writeLe32(mapPayload, 2u); // h
    writeLe32(mapPayload, 1u); // layers
    writeLe32(mapPayload, 4u); // plane
    writeLe32(mapPayload, 4u); // count
    for (int i = 0; i < 13; ++i) writeLe32(mapPayload, 0u);
    for (int i = 0; i < 4; ++i) {
        writeLe16(mapPayload, std::uint16_t(10 + i));
        for (int j = 0; j < 5; ++j) writeLe16(mapPayload, 0u);
    }
    writeFile(dir / "tiny.map", packMode0(mapPayload));
    {
        auto f = std::get<std::unique_ptr<AssetFile>>(store.open("tiny.map"));
        auto mRes = loadMap(*f);
        require(std::holds_alternative<MapAsset>(mRes), "loadMap valid");
        const auto& m = std::get<MapAsset>(mRes);
        require(m.cell(1, 1, 0).definition == 13u, "MapAsset::cell in-bounds");
        bool threw = false;
        try { (void)m.cell(2, 0, 0); } catch (const std::out_of_range&) { threw = true; }
        require(threw, "MapAsset::cell OOB throws");
    }

    Bytes ttd;
    ttd.insert(ttd.end(), {'T', 'T', 'D', 0});
    writeLe32(ttd, 16u + 356u);
    writeLe32(ttd, 4u);
    writeLe32(ttd, 1u);
    ttd.resize(16u + 356u, 0x5Au);
    writeFile(dir / "tiny.ttd", ttd);
    {
        auto f = std::get<std::unique_ptr<AssetFile>>(store.open("tiny.ttd"));
        auto tRes = loadTerrainCatalog(*f);
        require(std::holds_alternative<TerrainCatalog>(tRes) &&
                    std::get<TerrainCatalog>(tRes).records.size() == 1u,
                "loadTerrainCatalog valid");
    }
    Bytes badTtd = ttd;
    badTtd[8] = 5; // unsupported version
    require(std::holds_alternative<TerrainCatalogError>(decodeTerrainCatalog(badTtd)),
            "TTD unsupported version rejected");
}

} // namespace

int main() {
    try {
        const auto tmp =
            std::filesystem::temp_directory_path() / "mnm-assets-coverage-hardening-test";
        std::filesystem::remove_all(tmp);
        std::filesystem::create_directories(tmp);
        testPaletteLighting(tmp);
        testSp1Balance();
        testCreatureMovement();
        testProfileSnapshot(tmp);
        testEffectAnimationCatalog(tmp);
        testGrimoireAndEncryptedCfgAndMapTerrain(tmp);
        std::filesystem::remove_all(tmp);
        std::cout << "assets-coverage-hardening-test PASS\n";
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << ex.what() << '\n';
        return 1;
    }
}
