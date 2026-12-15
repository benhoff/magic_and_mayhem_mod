#include "encrypted_cfg_catalog.hpp"
#include "persistence_internal.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdlib>

namespace mnm::assets {
namespace {

using namespace persistence_detail;

std::string lowerAscii(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

std::string upperAscii(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        if (c >= 'a' && c <= 'z')
            c = static_cast<char>(c - 'a' + 'A');
    }
    return out;
}

std::string stripCommentAndTrim(std::string_view raw) {
    const auto semi = raw.find(';');
    if (semi != std::string_view::npos)
        raw = raw.substr(0, semi);
    const auto first = raw.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos)
        return {};
    const auto last = raw.find_last_not_of(" \t\r\n");
    return std::string(raw.substr(first, last - first + 1));
}

std::vector<std::string> splitCsv(std::string_view raw) {
    const std::string clean = stripCommentAndTrim(raw);
    std::vector<std::string> out;
    if (clean.empty())
        return out;
    std::size_t start = 0;
    while (start <= clean.size()) {
        const auto comma = clean.find(',', start);
        const auto piece = (comma == std::string::npos)
                               ? std::string_view(clean).substr(start)
                               : std::string_view(clean).substr(start, comma - start);
        out.push_back(stripCommentAndTrim(piece));
        if (comma == std::string::npos)
            break;
        start = comma + 1;
    }
    return out;
}

std::int32_t parseInt32(std::string_view raw, const std::string& context) {
    const std::string clean = stripCommentAndTrim(raw);
    if (clean.empty())
        fail(PersistenceErrorCode::malformedData, 0, "empty integer for " + context);
    std::int32_t value = 0;
    const auto r = std::from_chars(clean.data(), clean.data() + clean.size(), value);
    if (r.ec != std::errc{} || r.ptr != clean.data() + clean.size())
        fail(PersistenceErrorCode::malformedData, 0, "invalid integer '" + clean + "' for " + context);
    return value;
}

std::uint32_t parseUint32(std::string_view raw, const std::string& context) {
    const std::string clean = stripCommentAndTrim(raw);
    if (clean.empty())
        fail(PersistenceErrorCode::malformedData, 0, "empty unsigned integer for " + context);
    std::uint32_t value = 0;
    const auto r = std::from_chars(clean.data(), clean.data() + clean.size(), value);
    if (r.ec != std::errc{} || r.ptr != clean.data() + clean.size())
        fail(PersistenceErrorCode::malformedData, 0,
             "invalid unsigned integer '" + clean + "' for " + context);
    return value;
}

double parseDouble(std::string_view raw, const std::string& context) {
    const std::string clean = stripCommentAndTrim(raw);
    if (clean.empty())
        fail(PersistenceErrorCode::malformedData, 0, "empty number for " + context);
    char* end = nullptr;
    const double value = std::strtod(clean.c_str(), &end);
    if (!end || end != clean.c_str() + clean.size() || !std::isfinite(value))
        fail(PersistenceErrorCode::malformedData, 0, "invalid number '" + clean + "' for " + context);
    return value;
}

bool parseBool(std::string_view raw, const std::string& context) {
    const std::string upper = upperAscii(stripCommentAndTrim(raw));
    if (upper == "TRUE" || upper == "1")
        return true;
    if (upper == "FALSE" || upper == "0")
        return false;
    fail(PersistenceErrorCode::malformedData, 0, "invalid boolean '" + upper + "' for " + context);
}

const std::string& requireKey(const std::map<std::string, std::string>& sec,
                              const std::string& sectionName,
                              const std::string& key) {
    const auto it = sec.find(key);
    if (it == sec.end())
        fail(PersistenceErrorCode::malformedData, 0, "missing " + sectionName + "/" + key);
    return it->second;
}

PersistenceResult<Config> loadEncryptedConfig(const AssetStore& store, const char* path) {
    auto opened = store.open(path);
    if (auto* err = std::get_if<Error>(&opened))
        return PersistenceError{PersistenceErrorCode::assetInput, 0, err->detail, *err};
    auto packed = loadPackedContainer(*std::get<std::unique_ptr<AssetFile>>(opened));
    if (auto* err = std::get_if<PersistenceError>(&packed))
        return *err;
    return decodeConfig(std::get<PackedContainer>(packed).decoded);
}

ObjectUser parseObjectUser(std::string_view raw, const std::string& context) {
    const std::string u = upperAscii(stripCommentAndTrim(raw));
    if (u == "CREATURE")
        return ObjectUser::creature;
    if (u == "WIZARD")
        return ObjectUser::wizard;
    if (u == "NONE")
        return ObjectUser::none;
    fail(PersistenceErrorCode::malformedData, 0, "unknown UsedBy '" + u + "' for " + context);
}

SpritePrintType parseSpritePrintType(std::string_view raw, const std::string& context) {
    const std::string u = upperAscii(stripCommentAndTrim(raw));
    if (u == "PRT_NONE") return SpritePrintType::none;
    if (u == "PRT_NORMAL") return SpritePrintType::normal;
    if (u == "PRT_TRANS25") return SpritePrintType::trans25;
    if (u == "PRT_TRANS50") return SpritePrintType::trans50;
    if (u == "PRT_TRANS75") return SpritePrintType::trans75;
    if (u == "PRT_WATER") return SpritePrintType::water;
    if (u == "PRT_OUTLINE_BLUE") return SpritePrintType::outlineBlue;
    if (u == "PRT_OUTLINE_GOLD") return SpritePrintType::outlineGold;
    if (u == "PRT_OUTLINE_PINK") return SpritePrintType::outlinePink;
    if (u == "PRT_SHIMMER_2") return SpritePrintType::shimmer2;
    if (u == "PRT_SHIMMER_3") return SpritePrintType::shimmer3;
    if (u == "PRT_SHIMMER_6") return SpritePrintType::shimmer6;
    if (u == "PRT_SHIMMER_8") return SpritePrintType::shimmer8;
    if (u == "PRT_INC") return SpritePrintType::inc;
    if (u == "PRT_SHADOW") return SpritePrintType::shadow;
    fail(PersistenceErrorCode::malformedData, 0, "unknown PrintType '" + u + "' for " + context);
}

PrintFxEndCondition parseEndCondition(std::string_view raw, const std::string& context) {
    const std::string u = upperAscii(stripCommentAndTrim(raw));
    if (u == "END") return PrintFxEndCondition::end;
    if (u == "LOOP") return PrintFxEndCondition::loop;
    if (u == "CALLBACK") return PrintFxEndCondition::callback;
    fail(PersistenceErrorCode::malformedData, 0, "unknown EndCondition '" + u + "' for " + context);
}

PrintFxColorMode parseColorMode(std::string_view raw, const std::string& context) {
    const std::string u = upperAscii(stripCommentAndTrim(raw));
    if (u == "CFX_NORMAL") return PrintFxColorMode::normal;
    if (u == "CFX_BLUE") return PrintFxColorMode::blue;
    fail(PersistenceErrorCode::malformedData, 0, "unknown ColourFX '" + u + "' for " + context);
}

template <typename T>
T stepAt(const std::vector<T>& values, std::size_t idx) {
    return idx < values.size() ? values[idx] : values.back();
}

} // namespace

const char* objectUserName(ObjectUser user) {
    switch (user) {
    case ObjectUser::creature: return "CREATURE";
    case ObjectUser::wizard:   return "WIZARD";
    case ObjectUser::none:     return "NONE";
    }
    return "NONE";
}

const ObjectSpec* ObjectCatalog::find(std::uint32_t objectId) const {
    const auto it = std::lower_bound(
        objects.begin(), objects.end(), objectId,
        [](const ObjectSpec& a, std::uint32_t id) { return a.id < id; });
    return (it != objects.end() && it->id == objectId) ? &*it : nullptr;
}

PersistenceResult<ObjectCatalog> decodeObjectCatalog(const Config& objectsCfg) {
    return guarded<ObjectCatalog>([&] {
        const auto headerIt = objectsCfg.sections.find("header");
        if (headerIt == objectsCfg.sections.end())
            fail(PersistenceErrorCode::malformedData, 0, "objects.cfg missing [HEADER]");
        if (!parseBool(requireKey(headerIt->second, "header", "validconfig"), "header/validconfig"))
            fail(PersistenceErrorCode::malformedData, 0, "objects.cfg ValidConfig is not TRUE");

        ObjectCatalog cat;
        cat.declaredCount =
            parseUint32(requireKey(headerIt->second, "header", "numberofobjects"),
                        "header/numberofobjects");
        if (cat.declaredCount == 0 || cat.declaredCount > 1024)
            fail(PersistenceErrorCode::limitExceeded, 0, "objects.cfg NumberOfObjects out of range");

        constexpr std::string_view kPrefix = "object_";
        for (const auto& [secName, kv] : objectsCfg.sections) {
            if (secName.rfind(kPrefix, 0) != 0)
                continue;
            const std::uint32_t id = parseUint32(secName.substr(kPrefix.size()), secName);
            ObjectSpec spec;
            spec.id = id;
            spec.data[0] = parseDouble(requireKey(kv, secName, "data1"), secName + "/data1");
            spec.data[1] = parseDouble(requireKey(kv, secName, "data2"), secName + "/data2");
            spec.data[2] = parseDouble(requireKey(kv, secName, "data3"), secName + "/data3");
            spec.data[3] = parseDouble(requireKey(kv, secName, "data4"), secName + "/data4");
            spec.occurrence = parseInt32(requireKey(kv, secName, "occurance"), secName + "/occurance");
            spec.usedBy = parseObjectUser(requireKey(kv, secName, "usedby"), secName + "/usedby");
            spec.animNum = parseInt32(requireKey(kv, secName, "animnum"), secName + "/animnum");
            spec.weighting = parseInt32(requireKey(kv, secName, "weighting"), secName + "/weighting");
            cat.objects.push_back(spec);
        }

        std::sort(cat.objects.begin(), cat.objects.end(),
                  [](const ObjectSpec& a, const ObjectSpec& b) { return a.id < b.id; });
        if (cat.objects.size() != cat.declaredCount)
            fail(PersistenceErrorCode::malformedData, 0,
                 "objects.cfg section count does not match NumberOfObjects");
        return cat;
    });
}

PersistenceResult<ObjectCatalog> loadObjectCatalog(const AssetStore& store) {
    auto cfg = loadEncryptedConfig(store, "CFG/Encrypted/objects.cfg");
    if (auto* err = std::get_if<PersistenceError>(&cfg))
        return *err;
    return decodeObjectCatalog(std::get<Config>(cfg));
}

const AiDecisionParameter* AiDecisionCatalog::find(std::string_view key) const {
    const auto it = parameters.find(lowerAscii(key));
    return it == parameters.end() ? nullptr : &it->second;
}

std::optional<double> AiDecisionCatalog::normalizedScore(std::string_view key, double value) const {
    const auto* param = find(key);
    if (!param || !param->threshold.has_value() || !param->scale.has_value() || *param->scale == 0)
        return std::nullopt;
    const double raw = (value - double(*param->threshold)) / double(*param->scale);
    return std::clamp(raw, -1.0, 1.0);
}

PersistenceResult<AiDecisionCatalog> decodeAiDecisionCatalog(const Config& aiCfg) {
    return guarded<AiDecisionCatalog>([&] {
        const auto secIt = aiCfg.sections.find("empirical_decision_data");
        if (secIt == aiCfg.sections.end())
            fail(PersistenceErrorCode::malformedData, 0, "ai.cfg missing [EMPIRICAL_DECISION_DATA]");

        AiDecisionCatalog cat;
        for (const auto& [key, rawVal] : secIt->second) {
            AiDecisionParameter param;
            param.key = upperAscii(key);
            const auto parts = splitCsv(rawVal);
            if (parts.empty()) {
                // Shipped ai.cfg leaves e.g. OG_MANA_INCOME intentionally blank.
            } else if (parts.size() == 2 && !parts[0].empty() && !parts[1].empty()) {
                param.threshold = parseInt32(parts[0], key + "[threshold]");
                param.scale = parseInt32(parts[1], key + "[scale]");
            } else {
                fail(PersistenceErrorCode::malformedData, 0,
                     "ai.cfg expected empty or 'threshold, scale' pair for " + key);
            }
            cat.parameters.emplace(key, std::move(param));
        }
        if (cat.parameters.empty())
            fail(PersistenceErrorCode::malformedData, 0, "ai.cfg contains no decision parameters");
        return cat;
    });
}

PersistenceResult<AiDecisionCatalog> loadAiDecisionCatalog(const AssetStore& store) {
    auto cfg = loadEncryptedConfig(store, "CFG/Encrypted/ai.cfg");
    if (auto* err = std::get_if<PersistenceError>(&cfg))
        return *err;
    return decodeAiDecisionCatalog(std::get<Config>(cfg));
}

PersistenceResult<ColorTableCatalog> decodeColorTableCatalog(const Config& tablesCfg) {
    return guarded<ColorTableCatalog>([&] {
        ColorTableCatalog cat;
        const auto stoneIt = tablesCfg.sections.find("stone_effect");
        if (stoneIt == tablesCfg.sections.end())
            fail(PersistenceErrorCode::malformedData, 0, "tables.cfg missing [STONE_EFFECT]");
        cat.stone.reducer =
            parseDouble(requireKey(stoneIt->second, "stone_effect", "reducer"), "stone_effect/reducer");
        cat.stone.speckleValue =
            parseInt32(requireKey(stoneIt->second, "stone_effect", "specalvalue"),
                       "stone_effect/specalvalue");
        cat.stone.darkest =
            parseInt32(requireKey(stoneIt->second, "stone_effect", "darkest"), "stone_effect/darkest");

        const auto metalIt = tablesCfg.sections.find("metal_effect");
        if (metalIt == tablesCfg.sections.end())
            fail(PersistenceErrorCode::malformedData, 0, "tables.cfg missing [METAL_EFFECT]");
        cat.metal.reducer =
            parseDouble(requireKey(metalIt->second, "metal_effect", "reducer"), "metal_effect/reducer");
        cat.metal.speckleValue =
            parseInt32(requireKey(metalIt->second, "metal_effect", "specalvalue"),
                       "metal_effect/specalvalue");
        cat.metal.darkest =
            parseInt32(requireKey(metalIt->second, "metal_effect", "darkest"), "metal_effect/darkest");
        cat.metal.blueTint =
            parseInt32(requireKey(metalIt->second, "metal_effect", "bluetint"), "metal_effect/bluetint");
        cat.metal.contrast =
            parseInt32(requireKey(metalIt->second, "metal_effect", "contrast"), "metal_effect/contrast");

        const auto redIt = tablesCfg.sections.find("redtint_effect");
        if (redIt == tablesCfg.sections.end())
            fail(PersistenceErrorCode::malformedData, 0, "tables.cfg missing [REDTINT_EFFECT]");
        cat.redTint.reducer =
            parseDouble(requireKey(redIt->second, "redtint_effect", "reducer"), "redtint_effect/reducer");

        cat.hasPaleSection = tablesCfg.sections.find("pale_effect") != tablesCfg.sections.end();
        return cat;
    });
}

PersistenceResult<ColorTableCatalog> loadColorTableCatalog(const AssetStore& store) {
    auto cfg = loadEncryptedConfig(store, "CFG/Encrypted/tables.cfg");
    if (auto* err = std::get_if<PersistenceError>(&cfg))
        return *err;
    return decodeColorTableCatalog(std::get<Config>(cfg));
}

const EffectTypeSpec* EffectTypeCatalog::find(std::uint32_t effectId) const {
    const auto it = std::lower_bound(
        effects.begin(), effects.end(), effectId,
        [](const EffectTypeSpec& a, std::uint32_t id) { return a.id < id; });
    return (it != effects.end() && it->id == effectId) ? &*it : nullptr;
}

PersistenceResult<EffectTypeCatalog> decodeEffectTypeCatalog(const Config& effectsCfg) {
    return guarded<EffectTypeCatalog>([&] {
        const auto headerIt = effectsCfg.sections.find("header");
        if (headerIt == effectsCfg.sections.end())
            fail(PersistenceErrorCode::malformedData, 0, "effects.cfg missing [HEADER]");
        if (!parseBool(requireKey(headerIt->second, "header", "validconfig"), "header/validconfig"))
            fail(PersistenceErrorCode::malformedData, 0, "effects.cfg ValidConfig is not TRUE");

        EffectTypeCatalog cat;
        constexpr std::string_view kPrefix = "fxa_";
        for (const auto& [secName, kv] : effectsCfg.sections) {
            if (secName.rfind(kPrefix, 0) != 0)
                continue;
            EffectTypeSpec spec;
            spec.id = parseUint32(secName.substr(kPrefix.size()), secName);
            spec.lightSourceDiameter =
                parseInt32(requireKey(kv, secName, "lightsourcediameter"),
                           secName + "/lightsourcediameter");
            spec.lightSourceAffected =
                parseBool(requireKey(kv, secName, "lightsourceaffected"),
                          secName + "/lightsourceaffected");
            spec.clippedToHeight =
                parseBool(requireKey(kv, secName, "clippedtoheight"), secName + "/clippedtoheight");
            cat.effects.push_back(spec);
        }

        std::sort(cat.effects.begin(), cat.effects.end(),
                  [](const EffectTypeSpec& a, const EffectTypeSpec& b) { return a.id < b.id; });
        if (cat.effects.empty())
            fail(PersistenceErrorCode::malformedData, 0, "effects.cfg contains no [FXA_*] entries");
        return cat;
    });
}

PersistenceResult<EffectTypeCatalog> loadEffectTypeCatalog(const AssetStore& store) {
    auto cfg = loadEncryptedConfig(store, "CFG/Encrypted/effects.cfg");
    if (auto* err = std::get_if<PersistenceError>(&cfg))
        return *err;
    return decodeEffectTypeCatalog(std::get<Config>(cfg));
}

const char* spritePrintTypeName(SpritePrintType type) {
    switch (type) {
    case SpritePrintType::none:        return "PRT_NONE";
    case SpritePrintType::normal:      return "PRT_NORMAL";
    case SpritePrintType::trans25:     return "PRT_TRANS25";
    case SpritePrintType::trans50:     return "PRT_TRANS50";
    case SpritePrintType::trans75:     return "PRT_TRANS75";
    case SpritePrintType::water:       return "PRT_WATER";
    case SpritePrintType::outlineBlue: return "PRT_OUTLINE_BLUE";
    case SpritePrintType::outlineGold: return "PRT_OUTLINE_GOLD";
    case SpritePrintType::outlinePink: return "PRT_OUTLINE_PINK";
    case SpritePrintType::shimmer2:    return "PRT_SHIMMER_2";
    case SpritePrintType::shimmer3:    return "PRT_SHIMMER_3";
    case SpritePrintType::shimmer6:    return "PRT_SHIMMER_6";
    case SpritePrintType::shimmer8:    return "PRT_SHIMMER_8";
    case SpritePrintType::inc:         return "PRT_INC";
    case SpritePrintType::shadow:      return "PRT_SHADOW";
    }
    return "PRT_NONE";
}

const char* printFxEndConditionName(PrintFxEndCondition cond) {
    switch (cond) {
    case PrintFxEndCondition::end:      return "END";
    case PrintFxEndCondition::loop:     return "LOOP";
    case PrintFxEndCondition::callback: return "CALLBACK";
    }
    return "LOOP";
}

const char* printFxColorModeName(PrintFxColorMode mode) {
    switch (mode) {
    case PrintFxColorMode::normal: return "CFX_NORMAL";
    case PrintFxColorMode::blue:   return "CFX_BLUE";
    }
    return "CFX_NORMAL";
}

const PrintFxProgram* PrintFxCatalog::find(std::uint32_t fxId) const {
    const auto it = std::lower_bound(
        programs.begin(), programs.end(), fxId,
        [](const PrintFxProgram& a, std::uint32_t id) { return a.id < id; });
    return (it != programs.end() && it->id == fxId) ? &*it : nullptr;
}

PersistenceResult<PrintFxCatalog> decodePrintFxCatalog(const Config& printFxCfg) {
    return guarded<PrintFxCatalog>([&] {
        const auto headerIt = printFxCfg.sections.find("header");
        if (headerIt == printFxCfg.sections.end())
            fail(PersistenceErrorCode::malformedData, 0, "printfx.cfg missing [HEADER]");

        PrintFxCatalog cat;
        cat.declaredCount =
            parseUint32(requireKey(headerIt->second, "header", "numberoffx"), "header/numberoffx");
        if (cat.declaredCount == 0 || cat.declaredCount > 256)
            fail(PersistenceErrorCode::limitExceeded, 0, "printfx.cfg NumberOfFX out of range");

        constexpr std::string_view kPrefix = "printfx_";
        for (const auto& entry : printFxCfg.sections) {
            const auto& secName = entry.first;
            const auto& kv = entry.second;
            if (secName.rfind(kPrefix, 0) != 0)
                continue;
            PrintFxProgram prog;
            prog.id = parseUint32(secName.substr(kPrefix.size()), secName);
            prog.endCondition =
                parseEndCondition(requireKey(kv, secName, "endcondition"), secName + "/endcondition");

            const auto parsePrintList = [&](const std::string& key) {
                const auto tokens = splitCsv(requireKey(kv, secName, key));
                if (tokens.empty() || tokens.size() > 10)
                    fail(PersistenceErrorCode::malformedData, 0,
                         secName + "/" + key + " must contain 1..10 entries");
                std::vector<SpritePrintType> list;
                list.reserve(tokens.size());
                for (const auto& t : tokens)
                    list.push_back(parseSpritePrintType(t, secName + "/" + key));
                return list;
            };

            const auto p1 = parsePrintList("printtype1");
            const auto p2 = parsePrintList("printtype2");
            const auto p3 = parsePrintList("printtype3");
            const auto sh = parsePrintList("shadowprinttype");

            const auto frameTokens = splitCsv(requireKey(kv, secName, "framesteps"));
            if (frameTokens.empty() || frameTokens.size() > 10)
                fail(PersistenceErrorCode::malformedData, 0,
                     secName + "/framesteps must contain 1..10 entries");
            std::vector<std::int32_t> frames;
            for (const auto& t : frameTokens)
                frames.push_back(parseInt32(t, secName + "/framesteps"));

            const auto lightTokens = splitCsv(requireKey(kv, secName, "lightadjuster"));
            if (lightTokens.empty() || lightTokens.size() > 10)
                fail(PersistenceErrorCode::malformedData, 0,
                     secName + "/lightadjuster must contain 1..10 entries");
            std::vector<std::int32_t> lights;
            for (const auto& t : lightTokens)
                lights.push_back(parseInt32(t, secName + "/lightadjuster"));

            const auto colorTokens = splitCsv(requireKey(kv, secName, "colourfx"));
            if (colorTokens.empty() || colorTokens.size() > 10)
                fail(PersistenceErrorCode::malformedData, 0,
                     secName + "/colourfx must contain 1..10 entries");
            std::vector<PrintFxColorMode> colors;
            for (const auto& t : colorTokens)
                colors.push_back(parseColorMode(t, secName + "/colourfx"));

            // PrintType1 length defines step count (1..10); shorter lists repeat their final entry.
            prog.steps.reserve(p1.size());
            for (std::size_t i = 0; i < p1.size(); ++i) {
                PrintFxStep step;
                step.pass1 = p1[i];
                step.pass2 = stepAt(p2, i);
                step.pass3 = stepAt(p3, i);
                step.shadow = stepAt(sh, i);
                step.frameSteps = stepAt(frames, i);
                step.lightAdjuster = stepAt(lights, i);
                step.colorFx = stepAt(colors, i);
                prog.steps.push_back(step);
            }
            cat.programs.push_back(std::move(prog));
        }

        std::sort(cat.programs.begin(), cat.programs.end(),
                  [](const PrintFxProgram& a, const PrintFxProgram& b) { return a.id < b.id; });
        if (cat.programs.size() != cat.declaredCount)
            fail(PersistenceErrorCode::malformedData, 0,
                 "printfx.cfg section count does not match NumberOfFX");
        return cat;
    });
}

PersistenceResult<PrintFxCatalog> loadPrintFxCatalog(const AssetStore& store) {
    auto cfg = loadEncryptedConfig(store, "CFG/Encrypted/printfx.cfg");
    if (auto* err = std::get_if<PersistenceError>(&cfg))
        return *err;
    return decodePrintFxCatalog(std::get<Config>(cfg));
}

PersistenceResult<EncryptedGameDataBundle> loadEncryptedGameDataBundle(const AssetStore& store) {
    EncryptedGameDataBundle bundle;
    if (auto r = loadObjectCatalog(store); auto* err = std::get_if<PersistenceError>(&r))
        return *err;
    else
        bundle.objects = std::move(std::get<ObjectCatalog>(r));

    if (auto r = loadAiDecisionCatalog(store); auto* err = std::get_if<PersistenceError>(&r))
        return *err;
    else
        bundle.ai = std::move(std::get<AiDecisionCatalog>(r));

    if (auto r = loadColorTableCatalog(store); auto* err = std::get_if<PersistenceError>(&r))
        return *err;
    else
        bundle.colorTables = std::move(std::get<ColorTableCatalog>(r));

    if (auto r = loadEffectTypeCatalog(store); auto* err = std::get_if<PersistenceError>(&r))
        return *err;
    else
        bundle.effects = std::move(std::get<EffectTypeCatalog>(r));

    if (auto r = loadPrintFxCatalog(store); auto* err = std::get_if<PersistenceError>(&r))
        return *err;
    else
        bundle.printFx = std::move(std::get<PrintFxCatalog>(r));

    return bundle;
}

} // namespace mnm::assets
