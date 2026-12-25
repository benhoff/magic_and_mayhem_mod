#pragma once
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace mnm::game::pe32_rules_detail {

inline std::string trimAscii(std::string_view sv) {
    std::size_t b = 0;
    while (b < sv.size() && std::isspace(static_cast<unsigned char>(sv[b])))
        ++b;
    std::size_t e = sv.size();
    while (e > b && std::isspace(static_cast<unsigned char>(sv[e - 1])))
        --e;
    return std::string(sv.substr(b, e - b));
}

inline std::string toUpperAscii(std::string s) {
    for (char& ch : s)
        ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    return s;
}

using IniSections = std::map<std::string, std::map<std::string, std::string>>;

inline IniSections parseIniText(std::string_view text) {
    IniSections sections;
    std::string current;
    std::size_t pos = 0;
    while (pos < text.size()) {
        const std::size_t nl = text.find('\n', pos);
        const std::size_t end = (nl == std::string_view::npos) ? text.size() : nl;
        std::string_view line = text.substr(pos, end - pos);
        pos = (nl == std::string_view::npos) ? text.size() : nl + 1;

        if (const std::size_t semi = line.find(';'); semi != std::string_view::npos)
            line = line.substr(0, semi);
        const std::string trimmed = trimAscii(line);
        if (trimmed.empty())
            continue;
        if (trimmed.front() == '[' && trimmed.back() == ']') {
            current = toUpperAscii(trimAscii(std::string_view(trimmed).substr(1, trimmed.size() - 2)));
            continue;
        }
        if (const std::size_t eq = trimmed.find('='); eq != std::string::npos) {
            const std::string key = toUpperAscii(trimAscii(std::string_view(trimmed).substr(0, eq)));
            const std::string val = trimAscii(std::string_view(trimmed).substr(eq + 1));
            if (!key.empty())
                sections[current][key] = val;
        }
    }
    return sections;
}

inline std::optional<std::int32_t> tryParseInt32(const std::string& s) {
    if (s.empty())
        return std::nullopt;
    try {
        std::size_t consumed = 0;
        const long long v = std::stoll(s, &consumed, 10);
        if (consumed == 0 || v < std::numeric_limits<std::int32_t>::min() ||
            v > std::numeric_limits<std::int32_t>::max()) {
            return std::nullopt;
        }
        return static_cast<std::int32_t>(v);
    } catch (...) {
        return std::nullopt;
    }
}

// Exact C atoi truncation matching PE32 creature.cfg parsing (e.g. "176.5" -> 176).
inline std::int32_t parseAtoiTrunc(const std::string& s) {
    if (s.empty())
        return 0;
    char* endPtr = nullptr;
    const long v = std::strtol(s.c_str(), &endPtr, 10);
    if (endPtr == s.c_str())
        return 0;
    if (v < std::numeric_limits<std::int32_t>::min())
        return std::numeric_limits<std::int32_t>::min();
    if (v > std::numeric_limits<std::int32_t>::max())
        return std::numeric_limits<std::int32_t>::max();
    return static_cast<std::int32_t>(v);
}

} // namespace mnm::game::pe32_rules_detail
