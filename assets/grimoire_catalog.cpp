#include "grimoire_catalog.hpp"
#include "sp1_balance.hpp"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <sstream>

namespace mnm::assets {
namespace {

PersistenceError makeError(PersistenceErrorCode code, std::size_t offset, std::string detail) {
    return PersistenceError{code, offset, std::move(detail), std::nullopt};
}

std::string trim(std::string_view sv) {
    std::size_t a = 0;
    while (a < sv.size() && (sv[a] == ' ' || sv[a] == '\t' || sv[a] == '\r' || sv[a] == '\n'))
        ++a;
    std::size_t b = sv.size();
    while (b > a && (sv[b - 1] == ' ' || sv[b - 1] == '\t' || sv[b - 1] == '\r' || sv[b - 1] == '\n'))
        --b;
    return std::string(sv.substr(a, b - a));
}

std::string asciiUpper(std::string_view sv) {
    std::string out(sv);
    for (char& c : out) {
        if (c >= 'a' && c <= 'z')
            c = static_cast<char>(c - 'a' + 'A');
    }
    return out;
}

std::string asciiLower(std::string_view sv) {
    std::string out(sv);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

std::optional<std::uint32_t> parseUint(std::string_view raw) {
    const std::string s = trim(raw);
    if (s.empty())
        return std::nullopt;
    std::uint64_t v = 0;
    for (char c : s) {
        if (c < '0' || c > '9')
            return std::nullopt;
        v = v * 10u + static_cast<std::uint64_t>(c - '0');
        if (v > 0xffffffffu)
            return std::nullopt;
    }
    return static_cast<std::uint32_t>(v);
}

std::optional<std::int32_t> parseInt(std::string_view raw) {
    const std::string s = trim(raw);
    if (s.empty())
        return std::nullopt;
    std::size_t i = 0;
    bool neg = false;
    if (s[i] == '+' || s[i] == '-') {
        neg = (s[i] == '-');
        ++i;
    }
    if (i == s.size())
        return std::nullopt;
    std::int64_t v = 0;
    for (; i < s.size(); ++i) {
        if (s[i] < '0' || s[i] > '9')
            return std::nullopt;
        v = v * 10 + (s[i] - '0');
        if (v > 0x7fffffffLL)
            return std::nullopt;
    }
    return static_cast<std::int32_t>(neg ? -v : v);
}

bool parseQuotedHeader(const std::string& line,
                       char prefix,
                       std::uint32_t& idOut,
                       std::uint32_t& iconOut,
                       std::string& titleOut) {
    // Format: ~C<id>-<icon>-"<title>" or ~S<id>-<icon>-"<title>"
    if (line.size() < 9 || line[0] != '~' || line[1] != prefix)
        return false;
    const auto d1 = line.find('-', 2);
    if (d1 == std::string::npos)
        return false;
    const auto d2 = line.find('-', d1 + 1);
    if (d2 == std::string::npos || d2 + 2 >= line.size() || line[d2 + 1] != '"' ||
        line.back() != '"') {
        return false;
    }
    const auto id = parseUint(std::string_view(line).substr(2, d1 - 2));
    const auto icon = parseUint(std::string_view(line).substr(d1 + 1, d2 - (d1 + 1)));
    if (!id || !icon)
        return false;
    titleOut = line.substr(d2 + 2, line.size() - (d2 + 3));
    if (titleOut.empty() || titleOut.size() > 256u)
        return false;
    idOut = *id;
    iconOut = *icon;
    return true;
}

GrimoireDynamicKind parseDynamicKind(const std::string& tok) {
    const std::string up = asciiUpper(tok);
    if (up == "MANA_COST") return GrimoireDynamicKind::manaCost;
    if (up == "SPELL_RANGE") return GrimoireDynamicKind::spellRange;
    if (up == "HEALTH") return GrimoireDynamicKind::health;
    if (up == "HTH") return GrimoireDynamicKind::hth;
    if (up == "LRC") return GrimoireDynamicKind::lrc;
    if (up == "FIRE_RANGE") return GrimoireDynamicKind::fireRange;
    if (up == "MAGIC_RESIST") return GrimoireDynamicKind::magicResist;
    if (up == "INTELLIGENCE") return GrimoireDynamicKind::intelligence;
    if (up == "BRAVERY") return GrimoireDynamicKind::bravery;
    if (up == "VIEW_RANGE") return GrimoireDynamicKind::viewRange;
    if (up == "WEIGHT") return GrimoireDynamicKind::weight;
    if (up == "GROUND_SPEED") return GrimoireDynamicKind::groundSpeed;
    if (up == "FLYING_SPEED") return GrimoireDynamicKind::flyingSpeed;
    return GrimoireDynamicKind::unknown;
}

bool parseDynamicDirective(const std::string& line, GrimoireDynamicField& out) {
    // Format: ~D "<label>" <w>x<h> <w>x<h> <r>-<g>-<b> <r>-<g>-<b> <OP> <ARG>
    if (line.size() < 6 || line[0] != '~' || line[1] != 'D')
        return false;
    const auto q1 = line.find('"', 2);
    if (q1 == std::string::npos)
        return false;
    const auto q2 = line.find('"', q1 + 1);
    if (q2 == std::string::npos || q2 <= q1 + 1)
        return false;
    out.label = trim(std::string_view(line).substr(q1 + 1, q2 - q1 - 1));
    out.rawDirective = line;
    if (out.label.empty() || out.label.size() > 128u)
        return false;

    std::istringstream iss(line.substr(q2 + 1));
    std::vector<std::string> tokens;
    std::string tok;
    while (iss >> tok)
        tokens.push_back(tok);
    if (tokens.size() < 2u)
        return false;

    // Locate the known op token (typically tokens[tokens.size() - 2]).
    const std::string& opTok = tokens[tokens.size() - 2];
    const std::string& argTok = tokens[tokens.size() - 1];
    out.kind = parseDynamicKind(opTok);
    if (out.kind == GrimoireDynamicKind::unknown)
        return false;

    if (out.kind == GrimoireDynamicKind::hth || out.kind == GrimoireDynamicKind::lrc) {
        const auto vpos = argTok.find_first_of("vV");
        if (vpos == std::string::npos)
            return false;
        const auto a = parseUint(std::string_view(argTok).substr(0, vpos));
        const auto b = parseUint(std::string_view(argTok).substr(vpos + 1));
        if (!a || !b)
            return false;
        out.primaryId = *a;
        out.secondaryId = *b;
    } else {
        const auto id = parseUint(argTok);
        if (!id)
            return false;
        out.primaryId = *id;
        out.secondaryId = 0;
    }
    return true;
}

PersistenceResult<std::string> stripGrimoireComments(const Bytes& bytes,
                                                     const GrimoireCatalogLimits& limits) {
    if (bytes.size() > limits.inputBytes)
        return makeError(PersistenceErrorCode::limitExceeded, bytes.size(),
                         "Grimoire.txt exceeds size limit");
    std::string out;
    out.reserve(bytes.size());
    int depth = 0;
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        const char c = static_cast<char>(bytes[i]);
        if (c == '\0')
            return makeError(PersistenceErrorCode::malformedData, i, "NUL byte in Grimoire.txt");
        if (c == '~' && i + 1 < bytes.size() && static_cast<char>(bytes[i + 1]) == '[') {
            ++depth;
            ++i;
            if (depth > 16)
                return makeError(PersistenceErrorCode::limitExceeded, i,
                                 "Grimoire comment nesting limit exceeded");
            continue;
        }
        if (depth > 0 && c == '[') {
            ++depth;
            if (depth > 16)
                return makeError(PersistenceErrorCode::limitExceeded, i,
                                 "Grimoire comment nesting limit exceeded");
            continue;
        }
        if (depth > 0 && c == ']') {
            --depth;
            continue;
        }
        if (depth == 0 || c == '\n')
            out.push_back(c);
    }
    if (depth != 0)
        return makeError(PersistenceErrorCode::malformedData, bytes.size(),
                         "Unterminated Grimoire comment");
    return out;
}

bool parseMatrixRow(const std::string& csv, std::array<std::int32_t, 28>& rowOut) {
    rowOut.fill(0);
    std::size_t col = 0;
    std::size_t pos = 0;
    while (pos <= csv.size() && col < rowOut.size()) {
        const auto comma = csv.find(',', pos);
        const std::string_view part =
            comma == std::string::npos
                ? std::string_view(csv).substr(pos)
                : std::string_view(csv).substr(pos, comma - pos);
        const std::string trimmed = trim(part);
        if (!trimmed.empty()) {
            const auto v = parseInt(trimmed);
            if (!v)
                return false;
            rowOut[col] = *v;
        }
        ++col;
        if (comma == std::string::npos)
            break;
        pos = comma + 1;
    }
    return col >= 24u;
}

const char* defaultIngredientName(std::uint32_t id) {
    static constexpr std::array<const char*, kIngredientCount> kNames{{
        "Alectorius", "Brimstone", "Tincal", "Mandrake", "Holly",
        "Laurel", "Phosphorus", "Hemlock", "Belladonna", "Clover",
        "Galactides", "Bloodstone", "Blue Zircon", "Valerian", "Salamanders Feather",
        "Calundronius", "Silver", "Mistletoe", "Iron", "Sardonyx",
        "Diamond",
    }};
    return id < kNames.size() ? kNames[id] : "Unknown";
}

PersistenceResult<Config> loadConfigFromStore(const AssetStore& store,
                                              const std::string& path,
                                              bool packed) {
    auto opened = store.open(path);
    if (auto* err = std::get_if<Error>(&opened))
        return PersistenceError{PersistenceErrorCode::assetInput, 0, err->detail, *err};
    return loadConfig(*std::get<std::unique_ptr<AssetFile>>(opened), packed);
}

} // namespace

const char* grimoireDynamicKindName(GrimoireDynamicKind kind) {
    switch (kind) {
    case GrimoireDynamicKind::manaCost:     return "MANA_COST";
    case GrimoireDynamicKind::spellRange:   return "SPELL_RANGE";
    case GrimoireDynamicKind::health:       return "HEALTH";
    case GrimoireDynamicKind::hth:          return "HTH";
    case GrimoireDynamicKind::lrc:          return "LRC";
    case GrimoireDynamicKind::fireRange:    return "FIRE_RANGE";
    case GrimoireDynamicKind::magicResist:  return "MAGIC_RESIST";
    case GrimoireDynamicKind::intelligence: return "INTELLIGENCE";
    case GrimoireDynamicKind::bravery:      return "BRAVERY";
    case GrimoireDynamicKind::viewRange:    return "VIEW_RANGE";
    case GrimoireDynamicKind::weight:       return "WEIGHT";
    case GrimoireDynamicKind::groundSpeed:  return "GROUND_SPEED";
    case GrimoireDynamicKind::flyingSpeed:  return "FLYING_SPEED";
    case GrimoireDynamicKind::unknown:      return "UNKNOWN";
    }
    return "UNKNOWN";
}

std::uint8_t GrimoireSection::minLevel() const {
    return levels.empty() ? 0u : levels.begin()->first;
}

std::uint8_t GrimoireSection::maxLevel() const {
    return levels.empty() ? 0u : levels.rbegin()->first;
}

const GrimoireSection* GrimoireCatalog::findSection(std::uint8_t chapter,
                                                    std::uint16_t section) const {
    if (chapter >= kGrimoireChapterCount)
        return nullptr;
    for (const auto& s : chapters[chapter].sections) {
        if (s.section == section)
            return &s;
    }
    return nullptr;
}

const GrimoireSection* GrimoireCatalog::findByFlatIndex(std::uint16_t flatIndex) const {
    const std::uint32_t ch = flatIndex / kGrimoireSectionStride;
    const std::uint32_t sec = flatIndex % kGrimoireSectionStride;
    if (ch >= kGrimoireChapterCount || sec == 0)
        return nullptr;
    return findSection(static_cast<std::uint8_t>(ch), static_cast<std::uint16_t>(sec));
}

std::size_t GrimoireCatalog::sectionCount() const {
    std::size_t total = 0;
    for (const auto& ch : chapters)
        total += ch.sections.size();
    return total;
}

std::size_t GrimoireCatalog::dynamicFieldCount() const {
    std::size_t total = 0;
    for (const auto& ch : chapters) {
        for (const auto& s : ch.sections) {
            for (const auto& [lvl, content] : s.levels)
                total += content.dynamicFields.size();
        }
    }
    return total;
}

PersistenceResult<GrimoireCatalog> decodeGrimoireCatalog(const Bytes& grimoireTxtBytes,
                                                         const Config* grimoireCfg,
                                                         const GrimoireCatalogLimits& limits) {
    auto stripped = stripGrimoireComments(grimoireTxtBytes, limits);
    if (auto* err = std::get_if<PersistenceError>(&stripped))
        return *err;

    GrimoireCatalog catalog;
    for (std::uint8_t i = 0; i < kGrimoireChapterCount; ++i)
        catalog.chapters[i].index = i;

    int curChapter = -1;
    int curSectionIdx = -1;
    int curLevel = -1;
    std::uint32_t totalSections = 0;

    std::istringstream stream(std::get<std::string>(stripped));
    std::string rawLine;
    std::size_t lineNo = 0;
    while (std::getline(stream, rawLine)) {
        ++lineNo;
        const std::string line = trim(rawLine);
        if (line.empty())
            continue;

        std::uint32_t id = 0;
        std::uint32_t icon = 0;
        std::string title;
        if (parseQuotedHeader(line, 'C', id, icon, title)) {
            if (id >= kGrimoireChapterCount)
                return makeError(PersistenceErrorCode::malformedData, lineNo,
                                 "Grimoire chapter index out of range");
            if (!catalog.chapters[id].title.empty())
                return makeError(PersistenceErrorCode::malformedData, lineNo,
                                 "Duplicate Grimoire chapter");
            catalog.chapters[id].icon = icon;
            catalog.chapters[id].title = std::move(title);
            curChapter = static_cast<int>(id);
            curSectionIdx = -1;
            curLevel = -1;
            continue;
        }

        if (parseQuotedHeader(line, 'S', id, icon, title)) {
            if (curChapter < 0)
                return makeError(PersistenceErrorCode::malformedData, lineNo,
                                 "Grimoire section before chapter");
            if (id == 0 || id >= kGrimoireSectionStride)
                return makeError(PersistenceErrorCode::malformedData, lineNo,
                                 "Grimoire section ID out of range 1..123");
            if (++totalSections > limits.maxSections)
                return makeError(PersistenceErrorCode::limitExceeded, lineNo,
                                 "Grimoire section count limit exceeded");
            auto& secs = catalog.chapters[static_cast<std::size_t>(curChapter)].sections;
            for (const auto& existing : secs) {
                if (existing.section == id)
                    return makeError(PersistenceErrorCode::malformedData, lineNo,
                                     "Duplicate Grimoire section ID");
            }
            GrimoireSection sec;
            sec.chapter = static_cast<std::uint8_t>(curChapter);
            sec.section = static_cast<std::uint16_t>(id);
            sec.flatIndex = static_cast<std::uint16_t>(
                static_cast<std::uint32_t>(curChapter) * kGrimoireSectionStride + id);
            sec.icon = icon;
            sec.title = std::move(title);
            secs.push_back(std::move(sec));
            curSectionIdx = static_cast<int>(secs.size() - 1);
            curLevel = -1;
            continue;
        }

        if (line.size() == 3 && line[0] == '~' && line[1] == 'L' &&
            line[2] >= '0' && line[2] <= '4') {
            if (curChapter < 0 || curSectionIdx < 0)
                return makeError(PersistenceErrorCode::malformedData, lineNo,
                                 "Grimoire level before section");
            const auto lvl = static_cast<std::uint8_t>(line[2] - '0');
            auto& levels =
                catalog.chapters[static_cast<std::size_t>(curChapter)]
                    .sections[static_cast<std::size_t>(curSectionIdx)]
                    .levels;
            if (levels.find(lvl) != levels.end())
                return makeError(PersistenceErrorCode::malformedData, lineNo,
                                 "Duplicate Grimoire knowledge level");
            GrimoireLevelContent content;
            content.level = lvl;
            content.pages.emplace_back();
            levels.emplace(lvl, std::move(content));
            curLevel = static_cast<int>(lvl);
            continue;
        }

        if (curChapter < 0 || curSectionIdx < 0 || curLevel < 0)
            return makeError(PersistenceErrorCode::malformedData, lineNo,
                             "Grimoire content before level");

        auto& content =
            catalog.chapters[static_cast<std::size_t>(curChapter)]
                .sections[static_cast<std::size_t>(curSectionIdx)]
                .levels.at(static_cast<std::uint8_t>(curLevel));

        if (line.size() >= 2 && line[0] == '~' && line[1] == 'D') {
            GrimoireDynamicField dyn;
            if (!parseDynamicDirective(line, dyn))
                return makeError(PersistenceErrorCode::malformedData, lineNo,
                                 "Malformed Grimoire ~D dynamic directive");
            if (content.dynamicFields.size() >= limits.maxDynamicPerLevel)
                return makeError(PersistenceErrorCode::limitExceeded, lineNo,
                                 "Grimoire dynamic field limit exceeded");
            content.dynamicFields.push_back(std::move(dyn));
            continue;
        }

        if (line == "~NP") {
            if (content.pages.size() >= limits.maxPagesPerLevel)
                return makeError(PersistenceErrorCode::limitExceeded, lineNo,
                                 "Grimoire page limit exceeded");
            content.pages.emplace_back();
            continue;
        }
        if (line == "~NL" || line == "~NB") {
            content.pages.back() += "\n\n";
            continue;
        }
        if (line.find('~') != std::string::npos)
            return makeError(PersistenceErrorCode::malformedData, lineNo,
                             "Unsupported Grimoire directive");

        auto& page = content.pages.back();
        if (!page.empty() && page.back() != '\n')
            page.push_back(' ');
        page += line;
        if (page.size() > limits.maxPageBytes)
            return makeError(PersistenceErrorCode::limitExceeded, lineNo,
                             "Grimoire page byte limit exceeded");
    }

    for (std::uint8_t i = 0; i < kGrimoireChapterCount; ++i) {
        auto& ch = catalog.chapters[i];
        if (ch.title.empty() || ch.sections.empty())
            return makeError(PersistenceErrorCode::malformedData, i,
                             "Missing Grimoire chapter or sections");
        for (auto& sec : ch.sections) {
            if (sec.levels.empty())
                return makeError(PersistenceErrorCode::malformedData, sec.flatIndex,
                                 "Grimoire section missing knowledge level");
            for (auto& [lvl, content] : sec.levels) {
                for (auto& page : content.pages)
                    page = trim(page);
            }
        }
        if (grimoireCfg) {
            const std::string key = "C" + std::to_string(i) + "_SORTED";
            if (const auto* val = grimoireCfg->find("CHAPTERS", key)) {
                const std::string up = asciiUpper(trim(*val));
                ch.sorted = (up == "TRUE");
            }
        }
        if (ch.sorted) {
            std::stable_sort(ch.sections.begin(), ch.sections.end(),
                             [](const GrimoireSection& a, const GrimoireSection& b) {
                                 return asciiLower(a.title) < asciiLower(b.title);
                             });
        }
    }

    return catalog;
}

PersistenceResult<GrimoireCatalog> loadGrimoireCatalog(const AssetStore& store,
                                                       const GrimoireCatalogLimits& limits) {
    auto opened = store.open("Interface/Grimoire/Grimoire.txt");
    if (auto* err = std::get_if<Error>(&opened))
        return PersistenceError{PersistenceErrorCode::assetInput, 0, err->detail, *err};
    auto bytes = readWhole(*std::get<std::unique_ptr<AssetFile>>(opened), limits.inputBytes);
    if (auto* err = std::get_if<Error>(&bytes))
        return PersistenceError{PersistenceErrorCode::assetInput, 0, err->detail, *err};

    std::optional<Config> cfg;
    if (auto cfgRes = loadConfigFromStore(store, "Interface/Grimoire/Grimoire.cfg", false);
        std::holds_alternative<Config>(cfgRes)) {
        cfg = std::get<Config>(std::move(cfgRes));
    }
    return decodeGrimoireCatalog(std::get<Bytes>(bytes), cfg ? &*cfg : nullptr, limits);
}

PersistenceResult<GrimoireStatTable> decodeGrimoireStatTable(const Config& spellsCfg,
                                                             const Config& creatureCfg,
                                                             const Config& hthCfg) {
    GrimoireStatTable table;

    for (std::uint32_t sp = 0; sp <= 103u; ++sp) {
        const std::string sec = "SPELL_" + std::to_string(sp);
        if (const auto* mc = spellsCfg.find(sec, "ManaCost")) {
            if (const auto v = parseInt(*mc))
                table.spellManaCost[sp] = *v;
        }
        if (const auto* rg = spellsCfg.find(sec, "Range")) {
            if (const auto v = parseInt(*rg))
                table.spellRange[sp] = *v;
        }
    }

    for (std::uint32_t cr = 0; cr < 28u; ++cr) {
        const std::string sec = "CREATURE_" + std::to_string(cr);
        if (creatureCfg.find(sec, "Health") == nullptr)
            continue;
        GrimoireCreatureStats st;
        auto readField = [&](const char* key, std::int32_t& dst) {
            if (const auto* s = creatureCfg.find(sec, key)) {
                if (const auto v = parseInt(*s))
                    dst = *v;
            }
        };
        readField("Health", st.health);
        readField("FireRange", st.fireRange);
        readField("ViewRange", st.viewRange);
        readField("MagicResist", st.magicResist);
        readField("Intelligence", st.intelligence);
        readField("Weight", st.weight);
        readField("GroundSpeed", st.groundSpeed);
        readField("FlyingSpeed", st.flyingSpeed);
        readField("Bravery", st.bravery);
        table.creatures[cr] = st;
    }

    bool anyHth = false;
    bool anyLrc = false;
    for (std::uint32_t cr = 0; cr < 28u; ++cr) {
        char key[32];
        std::snprintf(key, sizeof(key), "Creat_%02u", cr);
        if (const auto* row = hthCfg.find("HTH_Matrix", key)) {
            if (!parseMatrixRow(*row, table.hthMatrix[cr]))
                return makeError(PersistenceErrorCode::malformedData, cr,
                                 "Malformed HTH_Matrix row");
            anyHth = true;
        }
        if (const auto* row = hthCfg.find("LRC_Matrix", key)) {
            if (!parseMatrixRow(*row, table.lrcMatrix[cr]))
                return makeError(PersistenceErrorCode::malformedData, cr,
                                 "Malformed LRC_Matrix row");
            anyLrc = true;
        }
    }
    table.hasHthMatrix = anyHth;
    table.hasLrcMatrix = anyLrc;

    return table;
}

PersistenceResult<GrimoireStatTable> loadGrimoireStatTable(const AssetStore& store,
                                                           bool sp1Balance) {
    auto sp = loadConfigFromStore(store, "CFG/Encrypted/spells.cfg", true);
    if (auto* err = std::get_if<PersistenceError>(&sp))
        return *err;
    auto cr = loadConfigFromStore(store, "CFG/Encrypted/creature.cfg", true);
    if (auto* err = std::get_if<PersistenceError>(&cr))
        return *err;
    auto hth = loadConfigFromStore(store, "CFG/Encrypted/HTH.cfg", true);
    if (auto* err = std::get_if<PersistenceError>(&hth))
        return *err;
    auto& spellsCfg = std::get<Config>(sp);
    auto& creatureCfg = std::get<Config>(cr);
    if (sp1Balance) {
        applySp1SpellBalance(spellsCfg);
        applySp1CreatureBalance(creatureCfg);
    }
    return decodeGrimoireStatTable(spellsCfg, creatureCfg, std::get<Config>(hth));
}

std::optional<std::int32_t> resolveGrimoireDynamicValue(const GrimoireStatTable& stats,
                                                        const GrimoireDynamicField& field) {
    switch (field.kind) {
    case GrimoireDynamicKind::manaCost: {
        const auto it = stats.spellManaCost.find(field.primaryId);
        return it != stats.spellManaCost.end() ? std::optional<std::int32_t>(it->second) : std::nullopt;
    }
    case GrimoireDynamicKind::spellRange: {
        const auto it = stats.spellRange.find(field.primaryId);
        return it != stats.spellRange.end() ? std::optional<std::int32_t>(it->second) : std::nullopt;
    }
    case GrimoireDynamicKind::hth:
        if (!stats.hasHthMatrix || field.primaryId >= 28u || field.secondaryId >= 28u)
            return std::nullopt;
        return stats.hthMatrix[field.primaryId][field.secondaryId];
    case GrimoireDynamicKind::lrc:
        if (!stats.hasLrcMatrix || field.primaryId >= 28u || field.secondaryId >= 28u)
            return std::nullopt;
        return stats.lrcMatrix[field.primaryId][field.secondaryId];
    case GrimoireDynamicKind::health:
    case GrimoireDynamicKind::fireRange:
    case GrimoireDynamicKind::magicResist:
    case GrimoireDynamicKind::intelligence:
    case GrimoireDynamicKind::bravery:
    case GrimoireDynamicKind::viewRange:
    case GrimoireDynamicKind::weight:
    case GrimoireDynamicKind::groundSpeed:
    case GrimoireDynamicKind::flyingSpeed: {
        const auto it = stats.creatures.find(field.primaryId);
        if (it == stats.creatures.end())
            return std::nullopt;
        const auto& c = it->second;
        switch (field.kind) {
        case GrimoireDynamicKind::health:       return c.health;
        case GrimoireDynamicKind::fireRange:    return c.fireRange;
        case GrimoireDynamicKind::magicResist:  return c.magicResist;
        case GrimoireDynamicKind::intelligence: return c.intelligence;
        case GrimoireDynamicKind::bravery:      return c.bravery;
        case GrimoireDynamicKind::viewRange:    return c.viewRange;
        case GrimoireDynamicKind::weight:       return c.weight;
        case GrimoireDynamicKind::groundSpeed:  return c.groundSpeed;
        case GrimoireDynamicKind::flyingSpeed:  return c.flyingSpeed;
        default: break;
        }
        return std::nullopt;
    }
    case GrimoireDynamicKind::unknown:
    default:
        return std::nullopt;
    }
}

std::optional<std::uint32_t> SpellRecipeCatalog::spellForRecipe(std::uint32_t ingredientId,
                                                                std::uint32_t alignment) const {
    if (ingredientId >= kIngredientCount || alignment >= 3u)
        return std::nullopt;
    return ingredients[ingredientId].spells[alignment];
}

std::optional<std::pair<std::uint32_t, std::uint32_t>> SpellRecipeCatalog::recipeForSpell(
    std::uint32_t spellId) const {
    for (std::uint32_t ing = 0; ing < kIngredientCount; ++ing) {
        for (std::uint32_t al = 0; al < 3u; ++al) {
            if (ingredients[ing].spells[al] == spellId)
                return std::make_pair(ing, al);
        }
    }
    return std::nullopt;
}

const SpellCatalogEntry* SpellRecipeCatalog::findSpell(std::uint32_t spellId) const {
    const auto it = spells.find(spellId);
    return it != spells.end() ? &it->second : nullptr;
}

bool pe32LoadMItemsSpellTable(
    const Config& mitemsCfg,
    std::array<std::array<std::uint32_t, 3>, kPe32MitemTableSlots>* outTable) {
    // Exact Chaos.exe 0x00574d96 (G02): null output table skips INI reads for all slots.
    if (!outTable)
        return true;
    static constexpr std::array<const char*, 3> kKeys = {
        "LawSpell", "NeutralSpell", "ChaosSpell"
    };
    // Exact Chaos.exe 0x00574e74 (G07): loop all 25 slots [Item_0..Item_24].
    for (std::uint32_t i = 0; i < kPe32MitemTableSlots; ++i) {
        const std::string sec = "Item_" + std::to_string(i);
        for (std::uint32_t a = 0; a < 3u; ++a) {
            // Exact Chaos.exe 0x00574dbe (G03): missing or empty key preserves existing slot value.
            const auto* raw = mitemsCfg.find(sec, kKeys[a]);
            if (!raw)
                continue;
            const std::string trimmed = trim(*raw);
            if (trimmed.empty())
                continue;
            const auto parsed = parseInt(trimmed);
            const std::int32_t v = parsed ? *parsed : 0;
            // Exact Chaos.exe 0x00574dd0..0x00574dd5 (G04..G06): <= -1 or >= 92 -> 92 (NO_SPELL).
            (*outTable)[i][a] = (v <= -1 || v >= static_cast<std::int32_t>(kPe32MitemNoSpell))
                                    ? kPe32MitemNoSpell
                                    : static_cast<std::uint32_t>(v);
        }
    }
    return true;
}

PersistenceResult<SpellRecipeCatalog> decodeSpellRecipeCatalog(const Config& mitemsCfg,
                                                               const Config& spellsCfg,
                                                               const Config* summariesCfg,
                                                               const GrimoireCatalog* grimoire) {
    SpellRecipeCatalog catalog;
    for (auto& row : catalog.pe32MitemSpellTable)
        row.fill(kPe32MitemNoSpell);
    (void)pe32LoadMItemsSpellTable(mitemsCfg, &catalog.pe32MitemSpellTable);
    for (std::uint32_t i = 0; i < kIngredientCount; ++i) {
        const std::string sec = "Item_" + std::to_string(i);
        const auto* lawS = mitemsCfg.find(sec, "LawSpell");
        const auto* neuS = mitemsCfg.find(sec, "NeutralSpell");
        const auto* chaS = mitemsCfg.find(sec, "ChaosSpell");
        if (!lawS || !neuS || !chaS)
            return makeError(PersistenceErrorCode::malformedData, i,
                             "mitems.cfg missing Law/Neutral/Chaos spell for ingredient");
        const auto law = parseUint(*lawS);
        const auto neu = parseUint(*neuS);
        const auto cha = parseUint(*chaS);
        if (!law || !neu || !cha || *law > 103u || *neu > 103u || *cha > 103u)
            return makeError(PersistenceErrorCode::malformedData, i,
                             "mitems.cfg spell ID out of bounds 0..103");

        IngredientRecipe rec;
        rec.ingredientId = i;
        rec.name = defaultIngredientName(i);
        if (grimoire) {
            if (const auto* gsec = grimoire->findSection(6, static_cast<std::uint16_t>(i + 1)))
                rec.name = gsec->title;
        }
        if (const auto* wt = mitemsCfg.find(sec, "SelectionWeight")) {
            if (const auto wv = parseInt(*wt)) {
                // Exact Chaos.exe 0x00575007: clamp SelectionWeight to [0, 100]
                // (clamping Brimstone 150, Mandrake 200, Holly 150 -> 100; total = 1,490).
                rec.selectionWeight = std::clamp(*wv, 0, 100);
            }
        }
        // Exact Chaos.exe 0x00574dd5: clamp spell IDs >= 92 to NO_SPELL sentinel 92 (0x5c).
        auto clampMitemSpell = [](std::uint32_t sp) -> std::uint32_t {
            return sp >= 92u ? 92u : sp;
        };
        rec.spells = {clampMitemSpell(*law), clampMitemSpell(*neu), clampMitemSpell(*cha)};
        catalog.ingredients[i] = std::move(rec);
    }

    for (std::uint32_t sp = 1; sp <= 103u; ++sp) {
        const std::string sec = "SPELL_" + std::to_string(sp);
        const auto* namePtr = spellsCfg.find(sec, "TextName");
        const auto* manaPtr = spellsCfg.find(sec, "ManaCost");
        if (!namePtr && !manaPtr)
            continue;
        SpellCatalogEntry entry;
        entry.spellId = sp;
        entry.name = namePtr ? trim(*namePtr) : ("Spell " + std::to_string(sp));
        if (manaPtr) {
            if (const auto v = parseInt(*manaPtr))
                entry.manaCost = *v;
        }
        if (const auto* rg = spellsCfg.find(sec, "Range")) {
            if (const auto v = parseInt(*rg))
                entry.range = *v;
        }
        if (const auto* al = spellsCfg.find(sec, "Alignment")) {
            const std::string up = asciiUpper(trim(*al));
            if (up == "LAW") entry.alignment = 0;
            else if (up == "CHAOS") entry.alignment = 2;
            else entry.alignment = 1;
        }
        if (const auto* bal = spellsCfg.find(sec, "BalanceAmount")) {
            if (const auto v = parseInt(*bal))
                entry.balanceAmount = *v;
        }
        if (const auto* boxSfx = spellsCfg.find(sec, "SpellBoxSound")) {
            if (const auto v = parseInt(*boxSfx); v && *v > 0 && *v < 9999)
                entry.spellBoxSound = *v;
        }
        if (sp >= 1u && sp <= 23u)
            entry.summonSpeciesId = sp;

        if (summariesCfg) {
            char key[32];
            std::snprintf(key, sizeof(key), "STR_%02u", sp);
            if (const auto* sum = summariesCfg->find("STRINGS", key))
                entry.summary = trim(*sum);
        }
        catalog.spells[sp] = std::move(entry);
    }

    return catalog;
}

PersistenceResult<SpellRecipeCatalog> loadSpellRecipeCatalog(const AssetStore& store,
                                                             const GrimoireCatalog* grimoire,
                                                             bool sp1Balance) {
    auto mi = loadConfigFromStore(store, "CFG/Encrypted/mitems.cfg", true);
    if (auto* err = std::get_if<PersistenceError>(&mi))
        return *err;
    auto sp = loadConfigFromStore(store, "CFG/Encrypted/spells.cfg", true);
    if (auto* err = std::get_if<PersistenceError>(&sp))
        return *err;
    auto& spellsCfg = std::get<Config>(sp);
    if (sp1Balance)
        applySp1SpellBalance(spellsCfg);
    std::optional<Config> summaries;
    if (auto sumRes = loadConfigFromStore(store, "CFG/Spell Summaries.cfg", false);
        std::holds_alternative<Config>(sumRes)) {
        summaries = std::get<Config>(std::move(sumRes));
    }
    return decodeSpellRecipeCatalog(std::get<Config>(mi), spellsCfg,
                                    summaries ? &*summaries : nullptr, grimoire);
}

Pe32SpellMagicItemsNeeded parsePe32SpellMagicItemsNeeded(
    const Config& spellsCfg,
    std::uint32_t spellId) {
    Pe32SpellMagicItemsNeeded out{};
    const std::string sec = "SPELL_" + std::to_string(spellId);
    if (const auto* raw = spellsCfg.find(sec, "MagicItemsNeeded")) {
        std::size_t pos = 0;
        while (pos <= raw->size()) {
            const std::size_t comma = raw->find(',', pos);
            const std::size_t end = (comma == std::string::npos) ? raw->size() : comma;
            const std::string tok = trim(std::string_view(*raw).substr(pos, end - pos));
            if (!tok.empty() && asciiUpper(tok) != "NONE")
                out.itemTokens.push_back(tok);
            if (comma == std::string::npos)
                break;
            pos = comma + 1u;
        }
    }
    if (const auto* req = spellsCfg.find(sec, "NoRequired")) {
        if (const auto v = parseInt(*req))
            out.noRequired = std::max<std::int32_t>(0, *v);
    } else {
        out.noRequired = static_cast<std::int32_t>(out.itemTokens.size());
    }
    return out;
}

} // namespace mnm::assets
