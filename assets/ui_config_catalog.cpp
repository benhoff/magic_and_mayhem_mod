#include "ui_config_catalog.hpp"
#include <algorithm>
#include <cctype>
#include <charconv>
#include <limits>
#include <set>

namespace mnm::assets {
namespace {

std::string lowerAscii(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (char ch : text)
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    return out;
}

std::string trimAscii(std::string_view text) {
    const std::size_t first = text.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos)
        return {};
    const std::size_t last = text.find_last_not_of(" \t\r\n");
    return std::string(text.substr(first, last - first + 1u));
}

std::string stripInlineComment(std::string_view text) {
    const std::size_t semi = text.find(';');
    if (semi != std::string_view::npos)
        text = text.substr(0, semi);
    return trimAscii(text);
}

UiConfigError makeError(UiConfigErrorCode code, std::size_t line, std::string detail) {
    return UiConfigError{code, line, std::move(detail), std::nullopt};
}

UiConfigResult<std::string> validateRawText(
    const std::vector<std::uint8_t>& bytes,
    const UiConfigLimits& limits,
    std::string_view context) {
    if (bytes.size() > limits.inputBytes)
        return makeError(UiConfigErrorCode::limitExceeded, 0,
                         std::string(context) + ": input exceeds byte limit");
    std::size_t start = 0;
    if (bytes.size() >= 3 && bytes[0] == 0xEFu && bytes[1] == 0xBBu && bytes[2] == 0xBFu)
        start = 3;
    std::string text;
    text.reserve(bytes.size() - start);
    for (std::size_t i = start; i < bytes.size(); ++i) {
        if (bytes[i] == 0u)
            return makeError(UiConfigErrorCode::malformedData, 0,
                             std::string(context) + ": unexpected NUL byte");
        text.push_back(static_cast<char>(bytes[i]));
    }
    return text;
}

UiConfigResult<std::vector<std::uint8_t>> readAssetBytes(
    const AssetStore& store,
    std::string_view assetPath,
    const UiConfigLimits& limits) {
    if (limits.inputBytes > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
        return makeError(UiConfigErrorCode::invalidArgument, 0, "input limit exceeds file API range");
    auto opened = store.open(assetPath);
    if (auto* err = std::get_if<Error>(&opened))
        return UiConfigError{UiConfigErrorCode::assetInput, 0,
                             std::string(assetPath) + ": " + err->detail, *err};
    auto& file = *std::get<std::unique_ptr<AssetFile>>(opened);
    auto bytes = readWhole(file, static_cast<std::int64_t>(limits.inputBytes));
    if (auto* err = std::get_if<Error>(&bytes))
        return UiConfigError{UiConfigErrorCode::assetInput, 0,
                             std::string(assetPath) + ": " + err->detail, *err};
    return std::get<std::vector<std::uint8_t>>(std::move(bytes));
}

struct ParsedLine {
    std::size_t lineNumber = 0;
    std::string keyLower;
    std::string rawValue;
};

struct ParsedSection {
    std::string nameLower;
    std::size_t lineNumber = 0;
    std::vector<ParsedLine> entries;
};

UiConfigResult<std::vector<ParsedSection>> parseIniSections(
    std::string_view text,
    bool stripValueComments,
    std::uint32_t maxEntries,
    std::string_view context) {
    std::vector<ParsedSection> sections;
    std::set<std::string> seenSections;
    std::size_t pos = 0;
    std::size_t lineNum = 0;
    std::size_t totalEntries = 0;

    while (pos <= text.size()) {
        const std::size_t nl = text.find('\n', pos);
        const std::size_t end = (nl == std::string_view::npos) ? text.size() : nl;
        ++lineNum;
        std::string_view rawLine = text.substr(pos, end - pos);
        if (!rawLine.empty() && rawLine.back() == '\r')
            rawLine.remove_suffix(1);

        const std::string trimmed = trimAscii(rawLine);
        if (!trimmed.empty() && trimmed[0] != ';') {
            if (trimmed[0] == '[') {
                const std::string noComment = stripInlineComment(trimmed);
                if (noComment.size() < 3 || noComment.back() != ']')
                    return makeError(UiConfigErrorCode::malformedData, lineNum,
                                     std::string(context) + ": malformed section header");
                const std::string secName = lowerAscii(trimAscii(
                    std::string_view(noComment).substr(1, noComment.size() - 2)));
                if (secName.empty())
                    return makeError(UiConfigErrorCode::malformedData, lineNum,
                                     std::string(context) + ": empty section header");
                if (!seenSections.insert(secName).second)
                    return makeError(UiConfigErrorCode::malformedData, lineNum,
                                     std::string(context) + ": duplicate section [" + secName + "]");
                if (sections.size() >= maxEntries)
                    return makeError(UiConfigErrorCode::limitExceeded, lineNum,
                                     std::string(context) + ": section count exceeds limit");
                sections.push_back(ParsedSection{secName, lineNum, {}});
            } else {
                const std::size_t eq = trimmed.find('=');
                if (eq == std::string::npos)
                    return makeError(UiConfigErrorCode::malformedData, lineNum,
                                     std::string(context) + ": expected key=value entry");
                if (sections.empty())
                    return makeError(UiConfigErrorCode::malformedData, lineNum,
                                     std::string(context) + ": key=value before first section");
                const std::string key = lowerAscii(trimAscii(std::string_view(trimmed).substr(0, eq)));
                if (key.empty())
                    return makeError(UiConfigErrorCode::malformedData, lineNum,
                                     std::string(context) + ": empty key name");
                std::string_view valView = std::string_view(trimmed).substr(eq + 1);
                const bool stripHere = stripValueComments || (sections.back().nameLower == "header");
                const std::string val = stripHere ? stripInlineComment(valView) : trimAscii(valView);
                if (++totalEntries > static_cast<std::size_t>(maxEntries) * 32u)
                    return makeError(UiConfigErrorCode::limitExceeded, lineNum,
                                     std::string(context) + ": key-value entry limit exceeded");
                sections.back().entries.push_back(ParsedLine{lineNum, key, val});
            }
        }

        if (nl == std::string_view::npos)
            break;
        pos = nl + 1;
    }

    return sections;
}

std::optional<std::int32_t> parseInt32(std::string_view text) {
    const std::string s = trimAscii(text);
    if (s.empty())
        return std::nullopt;
    std::int32_t value = 0;
    const char* begin = s.data();
    const char* end = begin + s.size();
    const auto res = std::from_chars(begin, end, value);
    if (res.ec != std::errc{} || res.ptr != end)
        return std::nullopt;
    return value;
}

std::optional<std::uint32_t> parseUInt32(std::string_view text) {
    const std::string s = trimAscii(text);
    if (s.empty())
        return std::nullopt;
    std::uint32_t value = 0;
    const char* begin = s.data();
    const char* end = begin + s.size();
    const auto res = std::from_chars(begin, end, value);
    if (res.ec != std::errc{} || res.ptr != end)
        return std::nullopt;
    return value;
}

std::optional<bool> parseBool(std::string_view text) {
    const std::string s = lowerAscii(trimAscii(text));
    if (s == "true" || s == "1" || s == "yes")
        return true;
    if (s == "false" || s == "0" || s == "no")
        return false;
    return std::nullopt;
}

std::optional<std::vector<std::int32_t>> parseIntList(
    std::string_view text,
    std::size_t maxCount) {
    std::vector<std::int32_t> out;
    std::size_t pos = 0;
    while (pos <= text.size()) {
        const std::size_t comma = text.find(',', pos);
        const std::size_t end = (comma == std::string_view::npos) ? text.size() : comma;
        const auto token = parseInt32(text.substr(pos, end - pos));
        if (!token)
            return std::nullopt;
        if (out.size() >= maxCount)
            return std::nullopt;
        out.push_back(*token);
        if (comma == std::string_view::npos)
            break;
        pos = comma + 1;
    }
    return out;
}

std::optional<std::uint32_t> parseIndexedSectionId(
    std::string_view sectionLower,
    std::string_view prefixLower) {
    if (sectionLower.size() <= prefixLower.size())
        return std::nullopt;
    if (sectionLower.substr(0, prefixLower.size()) != prefixLower)
        return std::nullopt;
    return parseUInt32(sectionLower.substr(prefixLower.size()));
}

UiConfigResult<QuickBattleDefaults> decodeQuickBattleSection(
    const ParsedSection& sec,
    QuickBattleDefaults baseDefaults = {},
    bool requireAllKeys = true) {
    QuickBattleDefaults out = baseDefaults;
    std::set<std::string> seenKeys;
    for (const auto& entry : sec.entries) {
        if (!seenKeys.insert(entry.keyLower).second)
            return makeError(UiConfigErrorCode::malformedData, entry.lineNumber,
                             "QuickBattleSetup.cfg: duplicate key " + entry.keyLower);
        const auto val = parseInt32(entry.rawValue);
        if (!val)
            return makeError(UiConfigErrorCode::malformedData, entry.lineNumber,
                             "QuickBattleSetup.cfg: invalid integer for " + entry.keyLower);
        if (entry.keyLower == "mana") out.mana = *val;
        else if (entry.keyLower == "health") out.health = *val;
        else if (entry.keyLower == "magicitems") out.magicItems = *val;
        else if (entry.keyLower == "selectiontime") out.selectionTime = *val;
        else if (entry.keyLower == "lawtalisman") out.lawTalisman = *val;
        else if (entry.keyLower == "neutraltalisman") out.neutralTalisman = *val;
        else if (entry.keyLower == "chaostalisman") out.chaosTalisman = *val;
        else if (entry.keyLower == "gametime") out.gameTime = *val;
        else if (entry.keyLower == "lives") out.lives = *val;
        else if (entry.keyLower == "placesofpower") out.placesOfPower = *val;
        else if (entry.keyLower == "manasprites") out.manaSprites = *val;
        else if (entry.keyLower == "artefacts") out.artefacts = *val;
        else if (entry.keyLower == "controllimit") out.controlLimit = *val;
        else if (entry.keyLower == "regionindex") out.regionIndex = *val;
        else
            return makeError(UiConfigErrorCode::malformedData, entry.lineNumber,
                             "QuickBattleSetup.cfg: unknown key " + entry.keyLower);
    }

    if (requireAllKeys) {
        static constexpr const char* kRequiredKeys[] = {
            "mana", "health", "magicitems", "selectiontime", "lawtalisman",
            "neutraltalisman", "chaostalisman", "gametime", "lives",
            "placesofpower", "manasprites", "artefacts", "controllimit", "regionindex",
        };
        for (const char* req : kRequiredKeys) {
            if (!seenKeys.count(req))
                return makeError(UiConfigErrorCode::malformedData, sec.lineNumber,
                                 std::string("QuickBattleSetup.cfg: missing required key ") + req);
        }
    }
    return out;
}

} // namespace

const CursorAnimationDef* CursorConfigCatalog::findById(std::uint32_t id) const {
    for (const auto& c : cursors) {
        if (c.id == id)
            return &c;
    }
    return nullptr;
}

const DoorTypeDef* DoorConfigCatalog::findById(std::uint32_t id) const {
    for (const auto& d : doors) {
        if (d.id == id)
            return &d;
    }
    return nullptr;
}

const SpeechBoxDef* SpeechBoxCatalog::findById(std::uint32_t id) const {
    for (const auto& b : boxes) {
        if (b.id == id)
            return &b;
    }
    return nullptr;
}

const std::string* CfgStringTable::find(std::uint32_t id) const {
    const auto it = strings.find(id);
    return (it == strings.end()) ? nullptr : &it->second;
}

std::string CfgStringTable::textOrEmpty(std::uint32_t id) const {
    const auto* found = find(id);
    return found ? *found : std::string{};
}

UiConfigResult<QuickBattleSetupConfig> decodeQuickBattleSetupConfig(
    const std::vector<std::uint8_t>& bytes,
    const UiConfigLimits& limits) {
    auto textRes = validateRawText(bytes, limits, "QuickBattleSetup.cfg");
    if (auto* err = std::get_if<UiConfigError>(&textRes))
        return *err;
    auto secsRes = parseIniSections(std::get<std::string>(textRes), true,
                                    limits.maxEntries, "QuickBattleSetup.cfg");
    if (auto* err = std::get_if<UiConfigError>(&secsRes))
        return *err;

    bool hasSingle = false;
    bool hasMulti = false;
    QuickBattleSetupConfig out{};
    for (const auto& sec : std::get<std::vector<ParsedSection>>(secsRes)) {
        if (sec.nameLower == "defaults-single") {
            auto decoded = decodeQuickBattleSection(sec);
            if (auto* err = std::get_if<UiConfigError>(&decoded))
                return *err;
            out.singlePlayer = std::get<QuickBattleDefaults>(decoded);
            hasSingle = true;
        } else if (sec.nameLower == "defaults-multiplayer") {
            auto decoded = decodeQuickBattleSection(sec);
            if (auto* err = std::get_if<UiConfigError>(&decoded))
                return *err;
            out.multiplayer = std::get<QuickBattleDefaults>(decoded);
            hasMulti = true;
        } else {
            return makeError(UiConfigErrorCode::malformedData, sec.lineNumber,
                             "QuickBattleSetup.cfg: unexpected section [" + sec.nameLower + "]");
        }
    }
    if (!hasSingle || !hasMulti)
        return makeError(UiConfigErrorCode::malformedData, 0,
                         "QuickBattleSetup.cfg: missing [DEFAULTS-SINGLE] or [DEFAULTS-MULTIPLAYER]");
    return out;
}

UiConfigResult<QuickBattleSetupConfig> decodeQuickBattleSetupConfigLenient(
    const std::vector<std::uint8_t>& bytes,
    const QuickBattleSetupConfig& fallback,
    const UiConfigLimits& limits) {
    auto textRes = validateRawText(bytes, limits, "QuickBattleSetup.cfg");
    if (auto* err = std::get_if<UiConfigError>(&textRes))
        return *err;
    auto secsRes = parseIniSections(std::get<std::string>(textRes), true,
                                    limits.maxEntries, "QuickBattleSetup.cfg");
    if (auto* err = std::get_if<UiConfigError>(&secsRes))
        return *err;

    QuickBattleSetupConfig out = fallback;
    for (const auto& sec : std::get<std::vector<ParsedSection>>(secsRes)) {
        if (sec.nameLower == "defaults-single") {
            auto decoded = decodeQuickBattleSection(sec, out.singlePlayer, /*requireAllKeys=*/false);
            if (auto* err = std::get_if<UiConfigError>(&decoded))
                return *err;
            out.singlePlayer = std::get<QuickBattleDefaults>(decoded);
        } else if (sec.nameLower == "defaults-multiplayer") {
            auto decoded = decodeQuickBattleSection(sec, out.multiplayer, /*requireAllKeys=*/false);
            if (auto* err = std::get_if<UiConfigError>(&decoded))
                return *err;
            out.multiplayer = std::get<QuickBattleDefaults>(decoded);
        }
    }
    return out;
}

UiConfigResult<QuickBattleSetupConfig> loadQuickBattleSetupConfig(
    const AssetStore& store,
    const UiConfigLimits& limits) {
    auto bytes = readAssetBytes(store, "CFG/QuickBattleSetup.cfg", limits);
    if (auto* err = std::get_if<UiConfigError>(&bytes))
        return *err;
    return decodeQuickBattleSetupConfig(std::get<std::vector<std::uint8_t>>(bytes), limits);
}

std::string buildQuickBattleSetupConfigPath(std::string_view baseDir) {
    // Exact 0x004adab6..0x004adaf3 (SP) / 0x004ba546..0x004ba583 (MP):
    // Skip appending '\\' when baseDir is empty or already ends with '\\' or '/'.
    std::string path(baseDir);
    if (!path.empty() && path.back() != '\\' && path.back() != '/') {
        path.push_back('\\');
    }
    path.append("cfg\\QuickBattleSetup.cfg");
    return path;
}

std::string formatQuickBattleDefaultsSection(std::string_view sectionName,
                                             const QuickBattleDefaults& defaults) {
    // Exact 14 keys written by 0x004ada70 (0x5e093c) & 0x004ba500 (0x5e10fc).
    std::string out;
    out.reserve(256u);
    out.push_back('[');
    out.append(sectionName);
    out.append("]\r\n");
    out.append("mana=" + std::to_string(defaults.mana) + "\r\n");
    out.append("health=" + std::to_string(defaults.health) + "\r\n");
    out.append("magicItems=" + std::to_string(defaults.magicItems) + "\r\n");
    out.append("selectionTime=" + std::to_string(defaults.selectionTime) + "\r\n");
    out.append("lawTalisman=" + std::to_string(defaults.lawTalisman) + "\r\n");
    out.append("neutralTalisman=" + std::to_string(defaults.neutralTalisman) + "\r\n");
    out.append("chaosTalisman=" + std::to_string(defaults.chaosTalisman) + "\r\n");
    out.append("gameTime=" + std::to_string(defaults.gameTime) + "\r\n");
    out.append("lives=" + std::to_string(defaults.lives) + "\r\n");
    out.append("placesOfPower=" + std::to_string(defaults.placesOfPower) + "\r\n");
    out.append("manaSprites=" + std::to_string(defaults.manaSprites) + "\r\n");
    out.append("Artefacts=" + std::to_string(defaults.artefacts) + "\r\n");
    out.append("ControlLimit=" + std::to_string(defaults.controlLimit) + "\r\n");
    out.append("regionIndex=" + std::to_string(defaults.regionIndex) + "\r\n");
    return out;
}

std::vector<std::uint8_t> encodeQuickBattleSetupConfig(
    const QuickBattleSetupConfig& config) {
    std::string text = formatQuickBattleDefaultsSection("DEFAULTS-SINGLE", config.singlePlayer);
    text.append("\r\n");
    text.append(formatQuickBattleDefaultsSection("DEFAULTS-MULTIPLAYER", config.multiplayer));
    return std::vector<std::uint8_t>(text.begin(), text.end());
}

UiConfigResult<CursorConfigCatalog> decodeCursorConfigCatalog(
    const std::vector<std::uint8_t>& bytes,
    const UiConfigLimits& limits) {
    auto textRes = validateRawText(bytes, limits, "cursors.cfg");
    if (auto* err = std::get_if<UiConfigError>(&textRes))
        return *err;
    auto secsRes = parseIniSections(std::get<std::string>(textRes), true,
                                    limits.maxEntries, "cursors.cfg");
    if (auto* err = std::get_if<UiConfigError>(&secsRes))
        return *err;

    CursorConfigCatalog out{};
    bool hasHeader = false;
    std::set<std::uint32_t> seenIds;

    for (const auto& sec : std::get<std::vector<ParsedSection>>(secsRes)) {
        if (sec.nameLower == "header") {
            hasHeader = true;
            for (const auto& entry : sec.entries) {
                const auto val = parseInt32(entry.rawValue);
                if (!val || *val <= 0)
                    return makeError(UiConfigErrorCode::malformedData, entry.lineNumber,
                                     "cursors.cfg: invalid positive integer for " + entry.keyLower);
                if (entry.keyLower == "bitmapwidth") out.bitmapWidth = *val;
                else if (entry.keyLower == "bitmapheight") out.bitmapHeight = *val;
                else
                    return makeError(UiConfigErrorCode::malformedData, entry.lineNumber,
                                     "cursors.cfg: unknown header key " + entry.keyLower);
            }
            continue;
        }

        const auto id = parseIndexedSectionId(sec.nameLower, "cursor_");
        if (!id)
            return makeError(UiConfigErrorCode::malformedData, sec.lineNumber,
                             "cursors.cfg: unexpected section [" + sec.nameLower + "]");
        if (!seenIds.insert(*id).second)
            return makeError(UiConfigErrorCode::malformedData, sec.lineNumber,
                             "cursors.cfg: duplicate cursor id");

        CursorAnimationDef def{};
        def.id = *id;
        bool hasHotX = false, hasHotY = false, hasFrames = false, hasDelay = false;

        for (const auto& entry : sec.entries) {
            if (entry.keyLower == "hotspotx") {
                const auto val = parseInt32(entry.rawValue);
                if (!val)
                    return makeError(UiConfigErrorCode::malformedData, entry.lineNumber,
                                     "cursors.cfg: invalid Hotspotx");
                def.hotspot.x = *val;
                hasHotX = true;
            } else if (entry.keyLower == "hotspoty") {
                const auto val = parseInt32(entry.rawValue);
                if (!val)
                    return makeError(UiConfigErrorCode::malformedData, entry.lineNumber,
                                     "cursors.cfg: invalid Hotspoty");
                def.hotspot.y = *val;
                hasHotY = true;
            } else if (entry.keyLower == "frames") {
                auto frames = parseIntList(entry.rawValue, limits.maxFramesPerCursor);
                if (!frames || frames->empty())
                    return makeError(UiConfigErrorCode::malformedData, entry.lineNumber,
                                     "cursors.cfg: invalid or oversized Frames list");
                for (std::int32_t f : *frames) {
                    if (f < 0)
                        return makeError(UiConfigErrorCode::malformedData, entry.lineNumber,
                                         "cursors.cfg: negative cursor frame index");
                }
                def.frames = std::move(*frames);
                hasFrames = true;
            } else if (entry.keyLower == "delay") {
                const auto val = parseInt32(entry.rawValue);
                if (!val || *val < 0)
                    return makeError(UiConfigErrorCode::malformedData, entry.lineNumber,
                                     "cursors.cfg: invalid Delay");
                def.delay = *val;
                hasDelay = true;
            } else {
                return makeError(UiConfigErrorCode::malformedData, entry.lineNumber,
                                 "cursors.cfg: unknown cursor key " + entry.keyLower);
            }
        }

        if (!hasHotX || !hasHotY || !hasFrames || !hasDelay)
            return makeError(UiConfigErrorCode::malformedData, sec.lineNumber,
                             "cursors.cfg: incomplete cursor definition");
        out.cursors.push_back(std::move(def));
    }

    if (!hasHeader || out.bitmapWidth <= 0 || out.bitmapHeight <= 0 || out.cursors.empty())
        return makeError(UiConfigErrorCode::malformedData, 0,
                         "cursors.cfg: missing [HEADER] bitmap dimensions or cursor entries");

    std::sort(out.cursors.begin(), out.cursors.end(),
              [](const CursorAnimationDef& a, const CursorAnimationDef& b) { return a.id < b.id; });
    return out;
}

UiConfigResult<CursorConfigCatalog> loadCursorConfigCatalog(
    const AssetStore& store,
    const UiConfigLimits& limits) {
    auto bytes = readAssetBytes(store, "CFG/cursors.cfg", limits);
    if (auto* err = std::get_if<UiConfigError>(&bytes))
        return *err;
    return decodeCursorConfigCatalog(std::get<std::vector<std::uint8_t>>(bytes), limits);
}

UiConfigResult<DoorConfigCatalog> decodeDoorConfigCatalog(
    const std::vector<std::uint8_t>& bytes,
    const UiConfigLimits& limits) {
    auto textRes = validateRawText(bytes, limits, "doors.cfg");
    if (auto* err = std::get_if<UiConfigError>(&textRes))
        return *err;
    auto secsRes = parseIniSections(std::get<std::string>(textRes), true,
                                    limits.maxEntries, "doors.cfg");
    if (auto* err = std::get_if<UiConfigError>(&secsRes))
        return *err;

    DoorConfigCatalog out{};
    bool hasHeader = false;
    bool hasCount = false;
    std::set<std::uint32_t> seenIds;

    for (const auto& sec : std::get<std::vector<ParsedSection>>(secsRes)) {
        if (sec.nameLower == "header") {
            hasHeader = true;
            for (const auto& entry : sec.entries) {
                if (entry.keyLower == "validconfig") {
                    const auto b = parseBool(entry.rawValue);
                    if (!b)
                        return makeError(UiConfigErrorCode::malformedData, entry.lineNumber,
                                         "doors.cfg: invalid ValidConfig");
                    out.validConfig = *b;
                } else if (entry.keyLower == "numberofdoors") {
                    const auto n = parseUInt32(entry.rawValue);
                    if (!n || *n > limits.maxEntries)
                        return makeError(UiConfigErrorCode::malformedData, entry.lineNumber,
                                         "doors.cfg: invalid NumberOfDoors");
                    out.declaredCount = *n;
                    hasCount = true;
                } else {
                    return makeError(UiConfigErrorCode::malformedData, entry.lineNumber,
                                     "doors.cfg: unknown header key " + entry.keyLower);
                }
            }
            continue;
        }

        const auto id = parseIndexedSectionId(sec.nameLower, "door_");
        if (!id)
            return makeError(UiConfigErrorCode::malformedData, sec.lineNumber,
                             "doors.cfg: unexpected section [" + sec.nameLower + "]");
        if (!seenIds.insert(*id).second)
            return makeError(UiConfigErrorCode::malformedData, sec.lineNumber,
                             "doors.cfg: duplicate door id");

        DoorTypeDef def{};
        def.id = *id;
        bool hasHeight = false, hasOpen = false, hasClose = false, hasSound = false, hasObj = false;

        for (const auto& entry : sec.entries) {
            if (entry.keyLower == "height") {
                const auto v = parseInt32(entry.rawValue);
                if (!v || *v <= 0)
                    return makeError(UiConfigErrorCode::malformedData, entry.lineNumber,
                                     "doors.cfg: invalid Height");
                def.height = *v;
                hasHeight = true;
            } else if (entry.keyLower == "openanims" || entry.keyLower == "openanim") {
                const auto v = parseInt32(entry.rawValue);
                if (!v || *v < 0)
                    return makeError(UiConfigErrorCode::malformedData, entry.lineNumber,
                                     "doors.cfg: invalid OpenAnims");
                def.openAnim = *v;
                hasOpen = true;
            } else if (entry.keyLower == "closeanims" || entry.keyLower == "closeanim") {
                const auto v = parseInt32(entry.rawValue);
                if (!v || *v < 0)
                    return makeError(UiConfigErrorCode::malformedData, entry.lineNumber,
                                     "doors.cfg: invalid CloseAnims");
                def.closeAnim = *v;
                hasClose = true;
            } else if (entry.keyLower == "soundnum") {
                const auto v = parseInt32(entry.rawValue);
                if (!v || *v < 0)
                    return makeError(UiConfigErrorCode::malformedData, entry.lineNumber,
                                     "doors.cfg: invalid SoundNum");
                def.soundNum = *v;
                hasSound = true;
            } else if (entry.keyLower == "objectnum") {
                if (lowerAscii(entry.rawValue) == "none") {
                    def.requiredObjectNum = std::nullopt;
                } else {
                    const auto v = parseInt32(entry.rawValue);
                    if (!v || *v < 0)
                        return makeError(UiConfigErrorCode::malformedData, entry.lineNumber,
                                         "doors.cfg: invalid ObjectNum");
                    def.requiredObjectNum = *v;
                }
                hasObj = true;
            } else {
                return makeError(UiConfigErrorCode::malformedData, entry.lineNumber,
                                 "doors.cfg: unknown door key " + entry.keyLower);
            }
        }

        if (!hasHeight || !hasOpen || !hasSound || !hasObj)
            return makeError(UiConfigErrorCode::malformedData, sec.lineNumber,
                             "doors.cfg: incomplete door definition");
        if (!hasClose)
            def.closeAnim = def.openAnim;
        out.doors.push_back(def);
    }

    if (!hasHeader || !out.validConfig || !hasCount)
        return makeError(UiConfigErrorCode::malformedData, 0,
                         "doors.cfg: missing valid [HEADER] or NumberOfDoors");
    if (out.doors.size() != out.declaredCount)
        return makeError(UiConfigErrorCode::malformedData, 0,
                         "doors.cfg: door section count does not match NumberOfDoors");

    std::sort(out.doors.begin(), out.doors.end(),
              [](const DoorTypeDef& a, const DoorTypeDef& b) { return a.id < b.id; });
    return out;
}

UiConfigResult<DoorConfigCatalog> loadDoorConfigCatalog(
    const AssetStore& store,
    const UiConfigLimits& limits) {
    auto bytes = readAssetBytes(store, "CFG/doors.cfg", limits);
    if (auto* err = std::get_if<UiConfigError>(&bytes))
        return *err;
    return decodeDoorConfigCatalog(std::get<std::vector<std::uint8_t>>(bytes), limits);
}

UiConfigResult<SpeechBoxCatalog> decodeSpeechBoxCatalog(
    const std::vector<std::uint8_t>& bytes,
    const UiConfigLimits& limits) {
    auto textRes = validateRawText(bytes, limits, "speechbox.cfg");
    if (auto* err = std::get_if<UiConfigError>(&textRes))
        return *err;
    auto secsRes = parseIniSections(std::get<std::string>(textRes), true,
                                    limits.maxEntries, "speechbox.cfg");
    if (auto* err = std::get_if<UiConfigError>(&secsRes))
        return *err;

    SpeechBoxCatalog out{};
    bool hasHeader = false;
    bool hasCount = false;
    std::set<std::uint32_t> seenIds;

    for (const auto& sec : std::get<std::vector<ParsedSection>>(secsRes)) {
        if (sec.nameLower == "header") {
            hasHeader = true;
            for (const auto& entry : sec.entries) {
                if (entry.keyLower == "numberboxes") {
                    const auto n = parseUInt32(entry.rawValue);
                    if (!n || *n > limits.maxEntries)
                        return makeError(UiConfigErrorCode::malformedData, entry.lineNumber,
                                         "speechbox.cfg: invalid NumberBoxes");
                    out.declaredCount = *n;
                    hasCount = true;
                } else {
                    return makeError(UiConfigErrorCode::malformedData, entry.lineNumber,
                                     "speechbox.cfg: unknown header key " + entry.keyLower);
                }
            }
            continue;
        }

        const auto id = parseIndexedSectionId(sec.nameLower, "speechbox_");
        if (!id)
            return makeError(UiConfigErrorCode::malformedData, sec.lineNumber,
                             "speechbox.cfg: unexpected section [" + sec.nameLower + "]");
        if (!seenIds.insert(*id).second)
            return makeError(UiConfigErrorCode::malformedData, sec.lineNumber,
                             "speechbox.cfg: duplicate speechbox id");

        SpeechBoxDef def{};
        def.id = *id;
        bool hasHeading = false, hasBody = false, hasPic = false, hasBox = false;
        bool has640 = false, has800 = false, hasStrLen = false;

        for (const auto& entry : sec.entries) {
            if (entry.keyLower == "heading" || entry.keyLower == "body") {
                const auto nums = parseIntList(entry.rawValue, 4);
                if (!nums || nums->size() != 4)
                    return makeError(UiConfigErrorCode::malformedData, entry.lineNumber,
                                     "speechbox.cfg: expected 4-tuple rect for " + entry.keyLower);
                UiRect rect{(*nums)[0], (*nums)[1], (*nums)[2], (*nums)[3]};
                if (entry.keyLower == "heading") {
                    def.heading = rect;
                    hasHeading = true;
                } else {
                    def.body = rect;
                    hasBody = true;
                }
            } else if (entry.keyLower == "picturepos" || entry.keyLower == "boxpos" ||
                       entry.keyLower == "hotspot") {
                const auto nums = parseIntList(entry.rawValue, 2);
                if (!nums || nums->size() != 2)
                    return makeError(UiConfigErrorCode::malformedData, entry.lineNumber,
                                     "speechbox.cfg: expected 2-tuple point for " + entry.keyLower);
                UiPoint pt{(*nums)[0], (*nums)[1]};
                if (entry.keyLower == "picturepos") {
                    def.picturePos = pt;
                    hasPic = true;
                } else if (entry.keyLower == "boxpos") {
                    def.boxPos = pt;
                    hasBox = true;
                } else {
                    def.hotSpot = pt;
                }
            } else if (entry.keyLower == "size640" || entry.keyLower == "size800") {
                // Shipped 1998 CFG/speechbox.cfg [SPEECHBOX_33] line 362 has a typo
                // "Size640 = 448,184m" that original CHAOS.EXE sscanf("%d,%d") accepts as 448x184.
                std::string_view sizeVal = entry.rawValue;
                if (entry.keyLower == "size640" && sizeVal.size() >= 2 &&
                    sizeVal.back() == 'm' &&
                    std::isdigit(static_cast<unsigned char>(sizeVal[sizeVal.size() - 2]))) {
                    sizeVal.remove_suffix(1);
                }
                const auto nums = parseIntList(sizeVal, 2);
                if (!nums || nums->size() != 2 || (*nums)[0] <= 0 || (*nums)[1] <= 0)
                    return makeError(UiConfigErrorCode::malformedData, entry.lineNumber,
                                     "speechbox.cfg: expected positive 2-tuple size for " + entry.keyLower);
                UiSize sz{(*nums)[0], (*nums)[1]};
                if (entry.keyLower == "size640") {
                    def.size640 = sz;
                    has640 = true;
                } else {
                    def.size800 = sz;
                    has800 = true;
                }
            } else if (entry.keyLower == "strlen") {
                const auto v = parseInt32(entry.rawValue);
                if (!v || *v <= 0)
                    return makeError(UiConfigErrorCode::malformedData, entry.lineNumber,
                                     "speechbox.cfg: invalid StrLen");
                def.strLen = *v;
                hasStrLen = true;
            } else if (entry.keyLower == "titlestrlen") {
                const auto v = parseInt32(entry.rawValue);
                if (!v || *v <= 0)
                    return makeError(UiConfigErrorCode::malformedData, entry.lineNumber,
                                     "speechbox.cfg: invalid TitleStrLen");
                def.titleStrLen = *v;
            } else {
                return makeError(UiConfigErrorCode::malformedData, entry.lineNumber,
                                 "speechbox.cfg: unknown key " + entry.keyLower);
            }
        }

        if (!hasHeading || !hasBody || !hasPic || !hasBox || !has640 || !has800 || !hasStrLen)
            return makeError(UiConfigErrorCode::malformedData, sec.lineNumber,
                             "speechbox.cfg: incomplete speechbox definition");
        out.boxes.push_back(def);
    }

    if (!hasHeader || !hasCount)
        return makeError(UiConfigErrorCode::malformedData, 0,
                         "speechbox.cfg: missing [HEADER] NumberBoxes");
    if (out.boxes.size() != out.declaredCount)
        return makeError(UiConfigErrorCode::malformedData, 0,
                         "speechbox.cfg: speechbox count does not match NumberBoxes");

    std::sort(out.boxes.begin(), out.boxes.end(),
              [](const SpeechBoxDef& a, const SpeechBoxDef& b) { return a.id < b.id; });
    return out;
}

UiConfigResult<SpeechBoxCatalog> loadSpeechBoxCatalog(
    const AssetStore& store,
    const UiConfigLimits& limits) {
    auto bytes = readAssetBytes(store, "CFG/speechbox.cfg", limits);
    if (auto* err = std::get_if<UiConfigError>(&bytes))
        return *err;
    return decodeSpeechBoxCatalog(std::get<std::vector<std::uint8_t>>(bytes), limits);
}

UiConfigResult<CfgStringTable> decodeCfgStringTable(
    const std::vector<std::uint8_t>& bytes,
    const UiConfigLimits& limits) {
    auto textRes = validateRawText(bytes, limits, "CFG string table");
    if (auto* err = std::get_if<UiConfigError>(&textRes))
        return *err;
    auto secsRes = parseIniSections(std::get<std::string>(textRes), false,
                                    limits.maxEntries, "CFG string table");
    if (auto* err = std::get_if<UiConfigError>(&secsRes))
        return *err;

    CfgStringTable out{};
    bool hasHeader = false;
    bool hasStrings = false;

    for (const auto& sec : std::get<std::vector<ParsedSection>>(secsRes)) {
        if (sec.nameLower == "header") {
            hasHeader = true;
            for (const auto& entry : sec.entries) {
                if (entry.keyLower == "validconfig") {
                    const auto b = parseBool(entry.rawValue);
                    if (!b)
                        return makeError(UiConfigErrorCode::malformedData, entry.lineNumber,
                                         "CFG string table: invalid ValidConfig");
                    out.validConfig = *b;
                } else if (entry.keyLower == "language") {
                    out.language = entry.rawValue;
                } else {
                    return makeError(UiConfigErrorCode::malformedData, entry.lineNumber,
                                     "CFG string table: unknown header key " + entry.keyLower);
                }
            }
        } else if (sec.nameLower == "strings") {
            hasStrings = true;
            for (const auto& entry : sec.entries) {
                const auto id = parseIndexedSectionId(entry.keyLower, "str_");
                if (!id)
                    return makeError(UiConfigErrorCode::malformedData, entry.lineNumber,
                                     "CFG string table: expected STR_<N> key, got " + entry.keyLower);
                if (out.strings.size() >= limits.maxEntries)
                    return makeError(UiConfigErrorCode::limitExceeded, entry.lineNumber,
                                     "CFG string table: entry limit exceeded");
                if (!out.strings.emplace(*id, entry.rawValue).second)
                    return makeError(UiConfigErrorCode::malformedData, entry.lineNumber,
                                     "CFG string table: duplicate string id STR_" +
                                         std::to_string(*id));
            }
        } else {
            return makeError(UiConfigErrorCode::malformedData, sec.lineNumber,
                             "CFG string table: unexpected section [" + sec.nameLower + "]");
        }
    }

    if (!hasHeader || !out.validConfig || !hasStrings || out.strings.empty())
        return makeError(UiConfigErrorCode::malformedData, 0,
                         "CFG string table: missing valid [HEADER] or non-empty [STRINGS]");
    return out;
}

UiConfigResult<CfgStringTable> loadCfgStringTable(
    const AssetStore& store,
    std::string_view assetPath,
    const UiConfigLimits& limits) {
    auto bytes = readAssetBytes(store, assetPath, limits);
    if (auto* err = std::get_if<UiConfigError>(&bytes))
        return *err;
    return decodeCfgStringTable(std::get<std::vector<std::uint8_t>>(bytes), limits);
}

UiConfigResult<UiConfigBundle> loadUiConfigBundle(
    const AssetStore& store,
    const UiConfigLimits& limits) {
    UiConfigBundle out{};

    auto qb = loadQuickBattleSetupConfig(store, limits);
    if (auto* err = std::get_if<UiConfigError>(&qb))
        return *err;
    out.quickBattle = std::get<QuickBattleSetupConfig>(std::move(qb));

    auto cursors = loadCursorConfigCatalog(store, limits);
    if (auto* err = std::get_if<UiConfigError>(&cursors))
        return *err;
    out.cursors = std::get<CursorConfigCatalog>(std::move(cursors));

    auto doors = loadDoorConfigCatalog(store, limits);
    if (auto* err = std::get_if<UiConfigError>(&doors))
        return *err;
    out.doors = std::get<DoorConfigCatalog>(std::move(doors));

    auto boxes = loadSpeechBoxCatalog(store, limits);
    if (auto* err = std::get_if<UiConfigError>(&boxes))
        return *err;
    out.speechBoxes = std::get<SpeechBoxCatalog>(std::move(boxes));

    struct TableTarget {
        const char* path;
        CfgStringTable* dest;
    };
    const TableTarget targets[] = {
        {"CFG/battletooltip.cfg", &out.battleTooltips},
        {"CFG/messages.cfg", &out.messages},
        {"CFG/battle defeat messages.cfg", &out.battleDefeatMessages},
        {"CFG/interface screens text.cfg", &out.interfaceScreensText},
        {"CFG/common dialog text.cfg", &out.commonDialogText},
        {"CFG/wizardface.cfg", &out.wizardFace},
        {"CFG/Spell Summaries.cfg", &out.spellSummaries},
        {"CFG/mitt.cfg", &out.magicItems},
    };
    for (const auto& t : targets) {
        auto res = loadCfgStringTable(store, t.path, limits);
        if (auto* err = std::get_if<UiConfigError>(&res))
            return *err;
        *t.dest = std::get<CfgStringTable>(std::move(res));
    }
    return out;
}

std::string formatBattleDefeatMessage(
    const CfgStringTable& defeatMessages,
    std::uint32_t defeatId,
    std::string_view wizardName) {
    const auto* tmpl = defeatMessages.find(defeatId);
    if (!tmpl)
        return {};
    const std::size_t placeholder = tmpl->find("%s");
    if (placeholder == std::string::npos)
        return *tmpl;
    std::string out;
    out.reserve(tmpl->size() - 2u + wizardName.size());
    out.append(*tmpl, 0, placeholder);
    out.append(wizardName);
    out.append(*tmpl, placeholder + 2u, std::string::npos);
    return out;
}

Pe32InstallType decodeInstallTypeConfig(
    std::string_view iniText,
    Pe32InstallType defaultType) {
    // Exact Chaos.exe 0x004e454d..0x004e458b (G01/G02):
    // Missing "Install Type" key keeps defaultType; "Full" -> 0, "Standard" -> 1, else 2.
    std::size_t pos = 0;
    while (pos < iniText.size()) {
        const std::size_t nl = iniText.find('\n', pos);
        const std::string_view rawLine =
            (nl == std::string_view::npos) ? iniText.substr(pos) : iniText.substr(pos, nl - pos);
        const std::string cleaned = stripInlineComment(rawLine);
        if (!cleaned.empty() && cleaned.front() != '[') {
            const std::size_t eq = cleaned.find('=');
            if (eq != std::string::npos) {
                const std::string key = lowerAscii(trimAscii(std::string_view(cleaned).substr(0, eq)));
                if (key == "install type" || key == "installtype") {
                    const std::string val =
                        lowerAscii(trimAscii(std::string_view(cleaned).substr(eq + 1)));
                    if (val == "full")
                        return Pe32InstallType::full;
                    if (val == "standard")
                        return Pe32InstallType::standard;
                    return Pe32InstallType::minimal;
                }
            }
        }
        if (nl == std::string_view::npos)
            break;
        pos = nl + 1;
    }
    return defaultType;
}

Pe32ChaosDebugConfig decodeChaosDebugConfig(std::string_view iniText) {
    // Exact Chaos.exe 0x004e5590 (G07): parse chaos.cfg [DEBUG] section.
    Pe32ChaosDebugConfig out{};
    std::string currentSection;
    std::size_t pos = 0;
    while (pos < iniText.size()) {
        const std::size_t nl = iniText.find('\n', pos);
        const std::string_view rawLine =
            (nl == std::string_view::npos) ? iniText.substr(pos) : iniText.substr(pos, nl - pos);
        const std::string cleaned = stripInlineComment(rawLine);
        if (!cleaned.empty()) {
            if (cleaned.front() == '[' && cleaned.back() == ']') {
                currentSection = lowerAscii(trimAscii(
                    std::string_view(cleaned).substr(1, cleaned.size() - 2)));
            } else if (currentSection == "debug") {
                const std::size_t eq = cleaned.find('=');
                if (eq != std::string::npos) {
                    const std::string key =
                        lowerAscii(trimAscii(std::string_view(cleaned).substr(0, eq)));
                    const std::string val =
                        trimAscii(std::string_view(cleaned).substr(eq + 1));
                    const std::string valLower = lowerAscii(val);
                    if (key == "ai_timesystem") {
                        if (valLower == "notional_time")
                            out.aiTimeSystem = Pe32AiTimeSystem::notionalTime;
                        else if (valLower == "real_time")
                            out.aiTimeSystem = Pe32AiTimeSystem::realTime;
                    } else if (key == "ai_timelimit") {
                        if (const auto v = parseInt32(val))
                            out.aiTimeLimit = std::max<std::int32_t>(1, *v);
                    } else if (key == "ai_div_plan") {
                        if (const auto v = parseInt32(val))
                            out.aiDivPlan = std::max<std::int32_t>(1, *v);
                    } else if (key == "ai_div_exec") {
                        if (const auto v = parseInt32(val))
                            out.aiDivExec = std::max<std::int32_t>(1, *v);
                    } else if (key == "validatescripts") {
                        if (const auto b = parseBool(val))
                            out.validateScripts = *b;
                    } else if (key == "mapgenlog") {
                        if (const auto b = parseBool(val))
                            out.mapGenLog = *b;
                    } else if (key == "outcome_fractions") {
                        const std::size_t comma = val.find(',');
                        if (comma != std::string::npos) {
                            try {
                                const float f0 = std::stof(trimAscii(std::string_view(val).substr(0, comma)));
                                const float f1 = std::stof(trimAscii(std::string_view(val).substr(comma + 1)));
                                if (f0 > 0.0f && f1 > f0)
                                    out.outcomeFractions = {{f0, f1}};
                            } catch (...) {
                            }
                        }
                    }
                }
            }
        }
        if (nl == std::string_view::npos)
            break;
        pos = nl + 1;
    }
    return out;
}

} // namespace mnm::assets
