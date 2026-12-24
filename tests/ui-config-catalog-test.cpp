#include "ui_config_catalog.hpp"
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <unistd.h>
#include <vector>

namespace {
using namespace mnm::assets;
namespace fs = std::filesystem;

void require(bool cond, const char* msg) {
    if (!cond)
        throw std::runtime_error(msg);
}

std::vector<std::uint8_t> toBytes(const std::string& text) {
    return std::vector<std::uint8_t>(text.begin(), text.end());
}

void writeFile(const fs::path& path, const std::vector<std::uint8_t>& bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    require(out.good(), "open synthetic fixture file for write");
    if (!bytes.empty())
        out.write(reinterpret_cast<const char*>(bytes.data()),
                  static_cast<std::streamsize>(bytes.size()));
    require(out.good(), "write synthetic fixture bytes");
}

void writeText(const fs::path& path, const std::string& text) {
    writeFile(path, toBytes(text));
}

struct TempDirGuard {
    fs::path path;
    explicit TempDirGuard(const char* tag) {
        path = fs::temp_directory_path() /
               (std::string("mnm-ui-cfg-") + tag + "-" + std::to_string(getpid()));
        fs::remove_all(path);
        fs::create_directories(path);
    }
    ~TempDirGuard() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

void testQuickBattleSetupDecoder() {
    const std::string valid =
        "\xEF\xBB\xBF"
        "; QuickBattle defaults\r\n"
        "[DEFAULTS-SINGLE]\r\n"
        "mana=120 ; comment\r\n"
        "health=400\r\n"
        "magicItems=15\r\n"
        "selectionTime=200\r\n"
        "lawTalisman=3\r\n"
        "neutralTalisman=3\r\n"
        "chaosTalisman=3\r\n"
        "gameTime=45\r\n"
        "lives=1\r\n"
        "placesOfPower=4\r\n"
        "manaSprites=5\r\n"
        "Artefacts=5\r\n"
        "ControlLimit=20\r\n"
        "regionIndex=1\r\n"
        "\r\n"
        "[DEFAULTS-MULTIPLAYER]\r\n"
        "mana=150\r\n"
        "health=350\r\n"
        "magicItems=10\r\n"
        "selectionTime=100\r\n"
        "lawTalisman=2\r\n"
        "neutralTalisman=2\r\n"
        "chaosTalisman=2\r\n"
        "gameTime=30\r\n"
        "lives=2\r\n"
        "placesOfPower=3\r\n"
        "manaSprites=4\r\n"
        "Artefacts=6\r\n"
        "ControlLimit=15\r\n"
        "regionIndex=7\r\n";

    auto ok = decodeQuickBattleSetupConfig(toBytes(valid));
    require(std::holds_alternative<QuickBattleSetupConfig>(ok), "decode valid QuickBattleSetup");
    const auto& cfg = std::get<QuickBattleSetupConfig>(ok);
    require(cfg.singlePlayer.mana == 120 && cfg.singlePlayer.controlLimit == 20 &&
                cfg.multiplayer.mana == 150 && cfg.multiplayer.regionIndex == 7,
            "QuickBattleSetup values mismatch");

    // Negative controls: missing section, missing key, NUL byte, size limit.
    auto missingSec = decodeQuickBattleSetupConfig(toBytes("[DEFAULTS-SINGLE]\nmana=120\n"));
    require(std::holds_alternative<UiConfigError>(missingSec), "missing section must fail");

    std::vector<std::uint8_t> nulBytes = {'[', 'A', 0u, ']'};
    auto nulErr = decodeQuickBattleSetupConfig(nulBytes);
    require(std::holds_alternative<UiConfigError>(nulErr) &&
                std::get<UiConfigError>(nulErr).code == UiConfigErrorCode::malformedData,
            "NUL byte must fail closed");

    UiConfigLimits tiny{};
    tiny.inputBytes = 16;
    auto tooBig = decodeQuickBattleSetupConfig(toBytes(valid), tiny);
    require(std::holds_alternative<UiConfigError>(tooBig) &&
                std::get<UiConfigError>(tooBig).code == UiConfigErrorCode::limitExceeded,
            "input byte limit must fail with limitExceeded");

    // Exact 0x004addc0 / 0x004ba850 lenient decoder preserves fallback defaults for omitted keys/sections.
    QuickBattleSetupConfig fb{};
    fb.singlePlayer = {111, 222, 13, 140, 2, 3, 4, 50, 2, 3, 4, 5, 19, 2};
    fb.multiplayer = {333, 444, 9, 95, 1, 1, 2, 25, 3, 2, 3, 4, 14, 6};
    auto partial = decodeQuickBattleSetupConfigLenient(
        toBytes("[DEFAULTS-SINGLE]\nmana=250\nControlLimit=30\n"), fb);
    require(std::holds_alternative<QuickBattleSetupConfig>(partial),
            "lenient QuickBattleSetup decoder accepts partial keys and missing section");
    const auto& pCfg = std::get<QuickBattleSetupConfig>(partial);
    require(pCfg.singlePlayer.mana == 250 && pCfg.singlePlayer.health == 222 &&
                pCfg.singlePlayer.controlLimit == 30 && pCfg.singlePlayer.regionIndex == 2 &&
                pCfg.multiplayer.mana == 333 && pCfg.multiplayer.regionIndex == 6,
            "lenient QuickBattleSetup preserves fallback values for omitted keys/sections");

    auto badVal = decodeQuickBattleSetupConfigLenient(
        toBytes("[DEFAULTS-SINGLE]\nmana=not_an_int\n"), fb);
    require(std::holds_alternative<UiConfigError>(badVal),
            "lenient QuickBattleSetup still fails closed on malformed integers");
}

void testCursorsDoorsSpeechBoxesAndStrings() {
    // 1. Cursors
    const std::string cursorsCfg =
        "[HEADER]\n"
        "BitmapWidth = 400 ; px\n"
        "BitmapHeight = 280\n"
        "[CURSOR_2]\n"
        "Hotspotx = 19\n"
        "Hotspoty = 0\n"
        "Frames = 3\n"
        "Delay = 0; ; static cursor\n"
        "[CURSOR_0]\n"
        "Hotspotx = 0\n"
        "Hotspoty = 0\n"
        "Frames = 36,37,38\n"
        "Delay = 2;\n";
    auto curOk = decodeCursorConfigCatalog(toBytes(cursorsCfg));
    require(std::holds_alternative<CursorConfigCatalog>(curOk), "decode valid cursors.cfg");
    const auto& cur = std::get<CursorConfigCatalog>(curOk);
    require(cur.bitmapWidth == 400 && cur.bitmapHeight == 280 && cur.cursors.size() == 2 &&
                cur.cursors[0].id == 0 && cur.cursors[1].id == 2 &&
                cur.findById(0)->frames.size() == 3 && cur.findById(2)->hotspot.x == 19 &&
                cur.findById(99) == nullptr,
            "cursor catalog decode/sort/lookup mismatch");

    auto badCur = decodeCursorConfigCatalog(toBytes(
        "[HEADER]\nBitmapWidth=400\nBitmapHeight=280\n"
        "[CURSOR_0]\nHotspotx=0\nHotspoty=0\nFrames=-1\nDelay=1\n"));
    require(std::holds_alternative<UiConfigError>(badCur), "negative cursor frame must fail");

    // 2. Doors
    const std::string doorsCfg =
        "[HEADER]\n"
        "ValidConfig=TRUE\n"
        "NumberOfDoors=2;\n"
        "[DOOR_1]\n"
        "Height = 4\n"
        "OpenAnims = 98\n"
        "CloseAnims = 102\n"
        "SoundNum = 1012\n"
        "ObjectNum = 7\n"
        "[DOOR_0]\n"
        "Height = 4\n"
        "OpenAnims = 32\n"
        "CloseAnims = 38\n"
        "SoundNum = 1012\n"
        "ObjectNum = NONE\n";
    auto doorOk = decodeDoorConfigCatalog(toBytes(doorsCfg));
    require(std::holds_alternative<DoorConfigCatalog>(doorOk), "decode valid doors.cfg");
    const auto& doors = std::get<DoorConfigCatalog>(doorOk);
    require(doors.declaredCount == 2 && doors.doors.size() == 2 &&
                !doors.findById(0)->requiredObjectNum.has_value() &&
                doors.findById(1)->requiredObjectNum == 7,
            "door catalog values mismatch");

    auto badDoorCount = decodeDoorConfigCatalog(toBytes(
        "[HEADER]\nValidConfig=TRUE\nNumberOfDoors=3\n"
        "[DOOR_0]\nHeight=4\nOpenAnims=1\nCloseAnims=2\nSoundNum=3\nObjectNum=NONE\n"));
    require(std::holds_alternative<UiConfigError>(badDoorCount), "door count mismatch must fail");

    // 3. Speech boxes
    const std::string speechCfg =
        "[HEADER]\n"
        "NumberBoxes = 2;\n"
        "[SPEECHBOX_1]\n"
        "Heading = 100,10,400,45 ; rect\n"
        "Body = 100,45,400,145\n"
        "PicturePos = 10,10\n"
        "BoxPos = 215,220\n"
        "Size640 = 328,128\n"
        "Size800 = 410,160\n"
        "StrLen = 110\n"
        "[SPEECHBOX_2]\n"
        "Heading = 10,10,200,40\n"
        "Body = 10,40,200,120\n"
        "PicturePos = 0,0\n"
        "BoxPos = 50,60\n"
        "Size640 = 320,120m\n"
        "Size800 = 400,150\n"
        "HotSpot = 165,0\n"
        "StrLen = 200\n"
        "TitleStrLen = 16\n";
    auto spOk = decodeSpeechBoxCatalog(toBytes(speechCfg));
    require(std::holds_alternative<SpeechBoxCatalog>(spOk), "decode valid speechbox.cfg");
    const auto& sp = std::get<SpeechBoxCatalog>(spOk);
    require(sp.boxes.size() == 2 && !sp.findById(1)->hotSpot.has_value() &&
                sp.findById(2)->size640.width == 320 && sp.findById(2)->size640.height == 120 &&
                sp.findById(2)->hotSpot.has_value() && sp.findById(2)->hotSpot->x == 165 &&
                sp.findById(2)->titleStrLen == 16,
            "speechbox catalog values mismatch");

    auto badSpeech = decodeSpeechBoxCatalog(toBytes(
        "[HEADER]\nNumberBoxes=1\n[SPEECHBOX_1]\nHeading=0,0,10,10\nBody=0,10,10,20\n"
        "PicturePos=1,1\nBoxPos=2,2\nSize640=320,abc\nSize800=400,150\nStrLen=80\n"));
    require(std::holds_alternative<UiConfigError>(badSpeech), "malformed Size640 must fail");

    // 4. String tables & defeat message formatting
    const std::string strCfg =
        "; strings\n"
        "[HEADER]\n"
        "ValidConfig=TRUE\n"
        "Language=English\n"
        "[STRINGS]\n"
        "STR_00 = You were killed.\n"
        "STR_01 = You let %s die.\n";
    auto strOk = decodeCfgStringTable(toBytes(strCfg));
    require(std::holds_alternative<CfgStringTable>(strOk), "decode valid string table");
    const auto& tbl = std::get<CfgStringTable>(strOk);
    require(tbl.validConfig && tbl.language == "English" && tbl.strings.size() == 2 &&
                tbl.textOrEmpty(0) == "You were killed." &&
                formatBattleDefeatMessage(tbl, 0, "Ignored") == "You were killed." &&
                formatBattleDefeatMessage(tbl, 1, "Cornelius") == "You let Cornelius die." &&
                formatBattleDefeatMessage(tbl, 99, "Nobody").empty(),
            "string table or defeat message formatting mismatch");

    auto dupStr = decodeCfgStringTable(toBytes(
        "[HEADER]\nValidConfig=TRUE\n[STRINGS]\nSTR_01 = A\nSTR_1 = B\n"));
    require(std::holds_alternative<UiConfigError>(dupStr), "duplicate STR_ id must fail");
}

void testSyntheticBundleAndMissingFile() {
    TempDirGuard tmp("bundle");
    const fs::path cfgDir = tmp.path / "CFG";
    writeText(cfgDir / "QuickBattleSetup.cfg",
              "[DEFAULTS-SINGLE]\nmana=120\nhealth=400\nmagicItems=15\nselectionTime=200\n"
              "lawTalisman=3\nneutralTalisman=3\nchaosTalisman=3\ngameTime=45\nlives=1\n"
              "placesOfPower=4\nmanaSprites=5\nArtefacts=5\nControlLimit=20\nregionIndex=1\n"
              "[DEFAULTS-MULTIPLAYER]\nmana=120\nhealth=400\nmagicItems=10\nselectionTime=100\n"
              "lawTalisman=2\nneutralTalisman=2\nchaosTalisman=2\ngameTime=45\nlives=1\n"
              "placesOfPower=4\nmanaSprites=5\nArtefacts=5\nControlLimit=15\nregionIndex=1\n");
    writeText(cfgDir / "cursors.cfg",
              "[HEADER]\nBitmapWidth=400\nBitmapHeight=280\n"
              "[CURSOR_0]\nHotspotx=0\nHotspoty=0\nFrames=1,2\nDelay=2\n");
    writeText(cfgDir / "doors.cfg",
              "[HEADER]\nValidConfig=TRUE\nNumberOfDoors=1\n"
              "[DOOR_0]\nHeight=4\nOpenAnims=32\nCloseAnims=38\nSoundNum=1012\nObjectNum=NONE\n");
    writeText(cfgDir / "speechbox.cfg",
              "[HEADER]\nNumberBoxes=1\n[SPEECHBOX_1]\nHeading=0,0,10,10\nBody=0,10,10,20\n"
              "PicturePos=1,1\nBoxPos=2,2\nSize640=100,50\nSize800=120,60\nStrLen=80\n");

    const char* tables[] = {
        "battletooltip.cfg", "messages.cfg", "battle defeat messages.cfg",
        "interface screens text.cfg", "common dialog text.cfg",
        "wizardface.cfg", "Spell Summaries.cfg", "mitt.cfg",
    };
    for (const char* name : tables) {
        writeText(cfgDir / name, "[HEADER]\nValidConfig=TRUE\n[STRINGS]\nSTR_00 = Sample\n");
    }

    auto storeRes = AssetStore::create(tmp.path);
    require(std::holds_alternative<AssetStore>(storeRes), "create synthetic AssetStore");
    const auto& store = std::get<AssetStore>(storeRes);

    auto bundleRes = loadUiConfigBundle(store);
    require(std::holds_alternative<UiConfigBundle>(bundleRes), "load synthetic UiConfigBundle");

    fs::remove(cfgDir / "doors.cfg");
    auto missingRes = loadUiConfigBundle(store);
    require(std::holds_alternative<UiConfigError>(missingRes) &&
                std::get<UiConfigError>(missingRes).code == UiConfigErrorCode::assetInput,
            "missing CFG file in bundle must fail with assetInput");
}

void testInstalledUiConfigBundle(const fs::path& installRoot) {
    auto storeRes = AssetStore::create(installRoot);
    require(std::holds_alternative<AssetStore>(storeRes), "open installed AssetStore");
    const auto& store = std::get<AssetStore>(storeRes);

    auto res = loadUiConfigBundle(store);
    if (auto* err = std::get_if<UiConfigError>(&res))
        throw std::runtime_error("installed loadUiConfigBundle failed: " + err->detail);
    const auto& b = std::get<UiConfigBundle>(res);

    // QuickBattleSetup.cfg
    require(b.quickBattle.singlePlayer.mana == 120 &&
                b.quickBattle.singlePlayer.health == 400 &&
                b.quickBattle.singlePlayer.magicItems == 15 &&
                b.quickBattle.singlePlayer.selectionTime == 200 &&
                b.quickBattle.singlePlayer.lawTalisman == 3 &&
                b.quickBattle.singlePlayer.neutralTalisman == 3 &&
                b.quickBattle.singlePlayer.chaosTalisman == 3 &&
                b.quickBattle.singlePlayer.gameTime == 45 &&
                b.quickBattle.singlePlayer.lives == 1 &&
                b.quickBattle.singlePlayer.placesOfPower == 4 &&
                b.quickBattle.singlePlayer.manaSprites == 5 &&
                b.quickBattle.singlePlayer.artefacts == 5 &&
                b.quickBattle.singlePlayer.controlLimit == 20 &&
                b.quickBattle.singlePlayer.regionIndex == 1,
            "installed QuickBattleSetup single-player defaults mismatch");
    require(b.quickBattle.multiplayer.magicItems == 10 &&
                b.quickBattle.multiplayer.selectionTime == 100 &&
                b.quickBattle.multiplayer.lawTalisman == 2 &&
                b.quickBattle.multiplayer.controlLimit == 15,
            "installed QuickBattleSetup multiplayer defaults mismatch");

    // cursors.cfg
    require(b.cursors.bitmapWidth == 400 && b.cursors.bitmapHeight == 280 &&
                b.cursors.cursors.size() == 22,
            "installed cursors.cfg header or count mismatch");
    const auto* c0 = b.cursors.findById(0);
    const auto* c4 = b.cursors.findById(4);
    const auto* c6 = b.cursors.findById(6);
    require(c0 && c0->frames.size() == 12 && c0->frames.front() == 36 && c0->frames.back() == 47 &&
                c0->delay == 2,
            "installed CURSOR_0 mismatch");
    require(c4 && c4->frames.size() == 1 && c4->frames[0] == 1 && c4->delay == 0,
            "installed CURSOR_4 mismatch");
    require(c6 && c6->hotspot.x == 19 && c6->hotspot.y == 0, "installed CURSOR_6 mismatch");

    // doors.cfg
    require(b.doors.validConfig && b.doors.declaredCount == 4 && b.doors.doors.size() == 4,
            "installed doors.cfg count mismatch");
    const auto* d0 = b.doors.findById(0);
    const auto* d3 = b.doors.findById(3);
    require(d0 && d0->height == 4 && d0->openAnim == 32 && d0->closeAnim == 38 &&
                d0->soundNum == 1012 && !d0->requiredObjectNum.has_value(),
            "installed DOOR_0 mismatch");
    require(d3 && d3->openAnim == 98 && d3->closeAnim == 102, "installed DOOR_3 mismatch");

    // speechbox.cfg
    require(b.speechBoxes.declaredCount == 33 && b.speechBoxes.boxes.size() == 33,
            "installed speechbox.cfg count mismatch");
    const auto* sb1 = b.speechBoxes.findById(1);
    const auto* sb33 = b.speechBoxes.findById(33);
    require(sb1 && sb1->size640.width == 328 && sb1->size640.height == 128 &&
                sb1->size800.width == 410 && sb1->size800.height == 160 && sb1->strLen == 110,
            "installed SPEECHBOX_1 mismatch");
    require(sb33 && sb33->size640.width == 448 && sb33->size640.height == 184 &&
                sb33->size800.width == 560 && sb33->size800.height == 230,
            "installed SPEECHBOX_33 448,184m quirk mismatch");
    std::size_t hotSpotCount = 0;
    std::size_t titleLenCount = 0;
    for (const auto& box : b.speechBoxes.boxes) {
        if (box.hotSpot) ++hotSpotCount;
        if (box.titleStrLen) ++titleLenCount;
    }
    require(hotSpotCount == 24 && titleLenCount == 8,
            "installed speechbox optional HotSpot/TitleStrLen counts mismatch");

    // All 8 installed STR_* tables
    require(b.battleTooltips.strings.size() == 255 &&
                b.battleTooltips.textOrEmpty(0) == "Toggle spell list" &&
                b.battleTooltips.textOrEmpty(254) == "Toggle roof removal",
            "installed battletooltip.cfg mismatch");
    require(b.messages.strings.size() == 36 &&
                b.messages.textOrEmpty(34) == "Battle has run out of time" &&
                b.messages.textOrEmpty(35) == "Experience Points",
            "installed messages.cfg mismatch");
    require(b.battleDefeatMessages.strings.size() == 4 &&
                b.battleDefeatMessages.textOrEmpty(0) == "You were killed." &&
                formatBattleDefeatMessage(b.battleDefeatMessages, 1, "Cornelius") ==
                    "You let Cornelius die.",
            "installed battle defeat messages.cfg mismatch");
    require(b.interfaceScreensText.strings.size() == 95,
            "installed interface screens text.cfg count mismatch");
    require(b.commonDialogText.strings.size() == 27 &&
                b.commonDialogText.language == "English" &&
                b.commonDialogText.textOrEmpty(0) == "Yes",
            "installed common dialog text.cfg mismatch");
    require(b.wizardFace.strings.size() == 4 &&
                b.wizardFace.textOrEmpty(0) == "Health" &&
                b.wizardFace.textOrEmpty(3) == "Current Mana",
            "installed wizardface.cfg mismatch");
    require(b.spellSummaries.strings.size() == 104 &&
                b.spellSummaries.textOrEmpty(1).rfind("An intelligent creature", 0) == 0,
            "installed Spell Summaries.cfg mismatch");
    require(b.magicItems.strings.size() == 21 &&
                b.magicItems.textOrEmpty(0) == "Alectorius" &&
                b.magicItems.textOrEmpty(20) == "Diamond",
            "installed mitt.cfg mismatch");

    const std::size_t totalStrings =
        b.battleTooltips.strings.size() + b.messages.strings.size() +
        b.battleDefeatMessages.strings.size() + b.interfaceScreensText.strings.size() +
        b.commonDialogText.strings.size() + b.wizardFace.strings.size() +
        b.spellSummaries.strings.size() + b.magicItems.strings.size();
    std::cout << "installed UI config bundle verified: QuickBattleSetup (2 profiles), "
              << b.cursors.cursors.size() << " cursors, " << b.doors.doors.size() << " doors, "
              << b.speechBoxes.boxes.size() << " speechboxes, " << totalStrings
              << " strings across 8 CFG tables\n";
}

void testQuickBattleSetupEncoderAndPathJoin() {
    // Exact 0x004adab6..0x004adaf3 / 0x004ba546..0x004ba583 path-separator guards.
    require(buildQuickBattleSetupConfigPath("") == "cfg\\QuickBattleSetup.cfg",
            "empty cwd skips trailing separator");
    require(buildQuickBattleSetupConfigPath("C:\\MnM\\") == "C:\\MnM\\cfg\\QuickBattleSetup.cfg",
            "trailing backslash preserved without duplication");
    require(buildQuickBattleSetupConfigPath("/opt/mnm/") == "/opt/mnm/cfg\\QuickBattleSetup.cfg",
            "trailing forward slash skips backslash append");
    require(buildQuickBattleSetupConfigPath("C:\\MnM") == "C:\\MnM\\cfg\\QuickBattleSetup.cfg",
            "non-empty cwd without trailing slash appends backslash");

    // Exact 14-key round-trip for both [DEFAULTS-SINGLE] and [DEFAULTS-MULTIPLAYER].
    QuickBattleSetupConfig cfg{};
    cfg.singlePlayer = {150, 500, 18, 180, 4, 5, 6, 60, 2, 6, 8, 7, 25, 3};
    cfg.multiplayer = {90, 350, 12, 120, 1, 2, 3, 30, 3, 2, 4, 3, 12, 5};
    const auto encoded = encodeQuickBattleSetupConfig(cfg);
    const std::string text(encoded.begin(), encoded.end());
    require(text.find("[DEFAULTS-SINGLE]\r\n") != std::string::npos &&
                text.find("[DEFAULTS-MULTIPLAYER]\r\n") != std::string::npos &&
                text.find("Artefacts=7\r\n") != std::string::npos &&
                text.find("ControlLimit=12\r\n") != std::string::npos,
            "encoded QuickBattleSetup.cfg preserves exact Chaos.exe section & key casing");

    auto decodedRes = decodeQuickBattleSetupConfig(encoded);
    require(std::holds_alternative<QuickBattleSetupConfig>(decodedRes),
            "encoded QuickBattleSetup.cfg must decode cleanly");
    const auto& dec = std::get<QuickBattleSetupConfig>(decodedRes);
    require(dec.singlePlayer.mana == 150 && dec.singlePlayer.health == 500 &&
                dec.singlePlayer.magicItems == 18 && dec.singlePlayer.selectionTime == 180 &&
                dec.singlePlayer.lawTalisman == 4 && dec.singlePlayer.neutralTalisman == 5 &&
                dec.singlePlayer.chaosTalisman == 6 && dec.singlePlayer.gameTime == 60 &&
                dec.singlePlayer.lives == 2 && dec.singlePlayer.placesOfPower == 6 &&
                dec.singlePlayer.manaSprites == 8 && dec.singlePlayer.artefacts == 7 &&
                dec.singlePlayer.controlLimit == 25 && dec.singlePlayer.regionIndex == 3,
            "singlePlayer round-trip mismatch");
    require(dec.multiplayer.mana == 90 && dec.multiplayer.health == 350 &&
                dec.multiplayer.magicItems == 12 && dec.multiplayer.selectionTime == 120 &&
                dec.multiplayer.lawTalisman == 1 && dec.multiplayer.neutralTalisman == 2 &&
                dec.multiplayer.chaosTalisman == 3 && dec.multiplayer.gameTime == 30 &&
                dec.multiplayer.lives == 3 && dec.multiplayer.placesOfPower == 2 &&
                dec.multiplayer.manaSprites == 4 && dec.multiplayer.artefacts == 3 &&
                dec.multiplayer.controlLimit == 12 && dec.multiplayer.regionIndex == 5,
            "multiplayer round-trip mismatch");
}

void testInstallTypeAndChaosDebugConfig() {
    // GAP-14 0x004e454d / 0x004e4563: Install Type.cfg decoding.
    require(decodeInstallTypeConfig("", Pe32InstallType::standard) == Pe32InstallType::standard,
            "missing Install Type key preserves default");
    require(decodeInstallTypeConfig("[INSTALL]\nInstall Type = Full\n") == Pe32InstallType::full,
            "Install Type = Full -> 0");
    require(decodeInstallTypeConfig("Install Type = Standard\n") == Pe32InstallType::standard,
            "Install Type = Standard -> 1");
    require(decodeInstallTypeConfig("Install Type = Minimum\n") == Pe32InstallType::minimal,
            "Install Type != Full/Standard -> 2");

    // GAP-14 0x004e5590: chaos.cfg [DEBUG] AI_timesystem & budget loader.
    const std::string dbgIni =
        "[GLOBAL_OPTIONS]\nAI_timesystem = REAL_TIME\n"
        "[DEBUG]\n"
        "AI_timesystem = REAL_TIME\n"
        "AI_timelimit = 120\n"
        "AI_div_plan = 3\n"
        "AI_div_exec = 4\n"
        "OUTCOME_FRACTIONS = 0.50, 1.80\n"
        "ValidateScripts = TRUE\n"
        "MapGenLog = 1\n";
    const auto cfg = decodeChaosDebugConfig(dbgIni);
    require(cfg.aiTimeSystem == Pe32AiTimeSystem::realTime && cfg.aiTimeLimit == 120 &&
                cfg.aiDivPlan == 3 && cfg.aiDivExec == 4 &&
                cfg.validateScripts && cfg.mapGenLog &&
                cfg.outcomeFractions[0] > 0.49f && cfg.outcomeFractions[1] > 1.79f,
            "0x004e5590 [DEBUG] REAL_TIME & debug knobs parsed");

    const auto notional = decodeChaosDebugConfig("[DEBUG]\nAI_timesystem = NOTIONAL_TIME\n");
    require(notional.aiTimeSystem == Pe32AiTimeSystem::notionalTime && !notional.validateScripts,
            "0x004e5590 [DEBUG] NOTIONAL_TIME default & mode");
}

} // namespace

int main(int argc, char** argv) try {
    testQuickBattleSetupDecoder();
    testQuickBattleSetupEncoderAndPathJoin();
    testInstallTypeAndChaosDebugConfig();
    testCursorsDoorsSpeechBoxesAndStrings();
    testSyntheticBundleAndMissingFile();
    if (argc >= 2)
        testInstalledUiConfigBundle(argv[1]);
    std::cout << "ui-config-catalog-test: all checks passed\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << "ui-config-catalog-test failed: " << error.what() << '\n';
    return 1;
}
