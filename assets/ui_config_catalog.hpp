#pragma once

#include "asset_file.hpp"
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace mnm::assets {

enum class UiConfigErrorCode {
    invalidArgument,
    malformedData,
    limitExceeded,
    assetInput,
};

struct UiConfigError {
    UiConfigErrorCode code = UiConfigErrorCode::malformedData;
    std::size_t line = 0;
    std::string detail;
    std::optional<Error> input;
};

template <class T>
using UiConfigResult = std::variant<T, UiConfigError>;

struct UiConfigLimits {
    std::uint64_t inputBytes = 4u * 1024u * 1024u;
    std::uint32_t maxEntries = 4096u;
    std::uint32_t maxFramesPerCursor = 256u;
};

struct UiPoint {
    std::int32_t x = 0;
    std::int32_t y = 0;
};

struct UiSize {
    std::int32_t width = 0;
    std::int32_t height = 0;
};

struct UiRect {
    std::int32_t left = 0;
    std::int32_t top = 0;
    std::int32_t right = 0;
    std::int32_t bottom = 0;
};

// CFG/QuickBattleSetup.cfg: default rule sets for Quick Battle skirmishes.
struct QuickBattleDefaults {
    std::int32_t mana = 120;
    std::int32_t health = 400;
    std::int32_t magicItems = 15;
    std::int32_t selectionTime = 200;
    std::int32_t lawTalisman = 3;
    std::int32_t neutralTalisman = 3;
    std::int32_t chaosTalisman = 3;
    std::int32_t gameTime = 45;
    std::int32_t lives = 1;
    std::int32_t placesOfPower = 4;
    std::int32_t manaSprites = 5;
    std::int32_t artefacts = 5;
    std::int32_t controlLimit = 20;
    std::int32_t regionIndex = 1;
};

struct QuickBattleSetupConfig {
    QuickBattleDefaults singlePlayer;
    QuickBattleDefaults multiplayer;
};

// CFG/cursors.cfg: animated cursor sprite-sheet frames, hotspots and delays.
struct CursorAnimationDef {
    std::uint32_t id = 0;
    UiPoint hotspot{};
    std::vector<std::int32_t> frames;
    std::int32_t delay = 0;
};

struct CursorConfigCatalog {
    std::int32_t bitmapWidth = 0;
    std::int32_t bitmapHeight = 0;
    std::vector<CursorAnimationDef> cursors;

    const CursorAnimationDef* findById(std::uint32_t id) const;
};

// CFG/doors.cfg: door tile heights, open/close animation IDs, sound and key object.
struct DoorTypeDef {
    std::uint32_t id = 0;
    std::int32_t height = 0;
    std::int32_t openAnim = 0;
    std::int32_t closeAnim = 0;
    std::int32_t soundNum = 0;
    std::optional<std::int32_t> requiredObjectNum;
};

struct DoorConfigCatalog {
    bool validConfig = false;
    std::uint32_t declaredCount = 0;
    std::vector<DoorTypeDef> doors;

    const DoorTypeDef* findById(std::uint32_t id) const;
};

// CFG/speechbox.cfg: speech/dialogue box geometry, portrait positions and text budgets.
struct SpeechBoxDef {
    std::uint32_t id = 0;
    UiRect heading{};
    UiRect body{};
    UiPoint picturePos{};
    UiPoint boxPos{};
    UiSize size640{};
    UiSize size800{};
    std::optional<UiPoint> hotSpot;
    std::int32_t strLen = 0;
    std::optional<std::int32_t> titleStrLen;
};

struct SpeechBoxCatalog {
    std::uint32_t declaredCount = 0;
    std::vector<SpeechBoxDef> boxes;

    const SpeechBoxDef* findById(std::uint32_t id) const;
};

// Shared indexed STR_<N> string-table format used by battletooltip.cfg, messages.cfg,
// battle defeat messages.cfg, interface screens text.cfg, common dialog text.cfg,
// wizardface.cfg, Spell Summaries.cfg, and mitt.cfg.
struct CfgStringTable {
    bool validConfig = false;
    std::string language;
    std::map<std::uint32_t, std::string> strings;

    const std::string* find(std::uint32_t id) const;
    std::string textOrEmpty(std::uint32_t id) const;
};

// Aggregate of all 12 installed UI, gameplay-defaults, cursor, door, speechbox, and string CFGs.
struct UiConfigBundle {
    QuickBattleSetupConfig quickBattle;
    CursorConfigCatalog cursors;
    DoorConfigCatalog doors;
    SpeechBoxCatalog speechBoxes;
    CfgStringTable battleTooltips;
    CfgStringTable messages;
    CfgStringTable battleDefeatMessages;
    CfgStringTable interfaceScreensText;
    CfgStringTable commonDialogText;
    CfgStringTable wizardFace;
    CfgStringTable spellSummaries;
    CfgStringTable magicItems;
};

UiConfigResult<QuickBattleSetupConfig> decodeQuickBattleSetupConfig(
    const std::vector<std::uint8_t>& bytes,
    const UiConfigLimits& limits = {});
UiConfigResult<QuickBattleSetupConfig> loadQuickBattleSetupConfig(
    const AssetStore& store,
    const UiConfigLimits& limits = {});

// Exact 0x004ada70 / 0x004ba500 QuickBattleSetup.cfg path join & INI serializers:
// - buildQuickBattleSetupConfigPath replicates the empty-cwd and trailing '\\'/'/'
//   separator guards (0x004adab6..0x004adaf3, 0x004ba546..0x004ba583).
// - formatQuickBattleDefaultsSection writes all 14 keys in exact Chaos.exe order/casing.
// - encodeQuickBattleSetupConfig encodes both [DEFAULTS-SINGLE] and [DEFAULTS-MULTIPLAYER].
std::string buildQuickBattleSetupConfigPath(std::string_view baseDir);
std::string formatQuickBattleDefaultsSection(std::string_view sectionName,
                                             const QuickBattleDefaults& defaults);
std::vector<std::uint8_t> encodeQuickBattleSetupConfig(
    const QuickBattleSetupConfig& config);

UiConfigResult<CursorConfigCatalog> decodeCursorConfigCatalog(
    const std::vector<std::uint8_t>& bytes,
    const UiConfigLimits& limits = {});
UiConfigResult<CursorConfigCatalog> loadCursorConfigCatalog(
    const AssetStore& store,
    const UiConfigLimits& limits = {});

UiConfigResult<DoorConfigCatalog> decodeDoorConfigCatalog(
    const std::vector<std::uint8_t>& bytes,
    const UiConfigLimits& limits = {});
UiConfigResult<DoorConfigCatalog> loadDoorConfigCatalog(
    const AssetStore& store,
    const UiConfigLimits& limits = {});

UiConfigResult<SpeechBoxCatalog> decodeSpeechBoxCatalog(
    const std::vector<std::uint8_t>& bytes,
    const UiConfigLimits& limits = {});
UiConfigResult<SpeechBoxCatalog> loadSpeechBoxCatalog(
    const AssetStore& store,
    const UiConfigLimits& limits = {});

UiConfigResult<CfgStringTable> decodeCfgStringTable(
    const std::vector<std::uint8_t>& bytes,
    const UiConfigLimits& limits = {});
UiConfigResult<CfgStringTable> loadCfgStringTable(
    const AssetStore& store,
    std::string_view assetPath,
    const UiConfigLimits& limits = {});

UiConfigResult<UiConfigBundle> loadUiConfigBundle(
    const AssetStore& store,
    const UiConfigLimits& limits = {});

// Formats a defeat reason from CFG/battle defeat messages.cfg, replacing the first
// "%s" placeholder (e.g., STR_01 "You let %s die.") with wizardName without printf.
std::string formatBattleDefeatMessage(
    const CfgStringTable& defeatMessages,
    std::uint32_t defeatId,
    std::string_view wizardName = {});

} // namespace mnm::assets
