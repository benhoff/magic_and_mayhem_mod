#include "pure_native_scenarios.hpp"
#include <algorithm>
#include <cctype>
#include <charconv>
#include <set>

namespace mnm::shell {
namespace {

namespace fs = std::filesystem;

std::string lowerAscii(std::string_view text) {
  std::string out;
  out.reserve(text.size());
  for (char ch : text)
    out.push_back(char(std::tolower(static_cast<unsigned char>(ch))));
  return out;
}

bool hasFileCaseInsensitive(const fs::path &dir, std::string_view wanted) {
  std::error_code ec;
  if (!fs::is_directory(dir, ec))
    return false;
  const std::string target = lowerAscii(wanted);
  for (const auto &entry : fs::directory_iterator(dir, ec)) {
    if (!entry.is_regular_file(ec))
      continue;
    if (lowerAscii(entry.path().filename().string()) == target)
      return true;
  }
  return false;
}

bool realmAssetsPresent(const fs::path &assetsRoot, std::string_view realm,
                        std::string_view section) {
  const fs::path dir = assetsRoot / "Realms" / fs::path(realm);
  return hasFileCaseInsensitive(dir, std::string(section) + ".map") &&
         hasFileCaseInsensitive(dir, std::string(section) + ".mps") &&
         hasFileCaseInsensitive(dir, "Terrain.spr") &&
         hasFileCaseInsensitive(dir, "Terrain.ttd") &&
         hasFileCaseInsensitive(dir, "terrain.ani");
}

struct FeaturedPreset {
  const char *realm;
  const char *section;
  const char *title;
  std::vector<unsigned> roster;
};

const std::vector<FeaturedPreset> &featuredPresets() {
  static const std::vector<FeaturedPreset> kPresets = {
      {"Celtic/Forest", "CFsec01", "Celtic Forest — Corned Woods (All 9 Species)", {}},
      {"Celtic/Plains", "CPsec01", "Celtic Plains — Standing Stones (All 9 Species)", {}},
      {"Celtic/Swamp", "CSsec00", "Celtic Swamp — Mire Crossing", {3, 16, 17, 19, 21}},
      {"Greek/Plains", "GPsec01", "Greek Plains — Sunlit Steppe", {2, 5, 7, 16, 19}},
      {"Medieval/Camelot", "MCsec00", "Medieval Camelot — Citadel Approach", {1, 2, 5, 7, 21}},
      {"Medieval/Forest", "MFsec01", "Medieval Forest — Sherwood Glade", {1, 3, 5, 16, 19}},
  };
  return kPresets;
}

} // namespace

std::vector<PureNativeScenario> discoverPureNativeScenarios(const fs::path &assetsRoot) {
  std::vector<PureNativeScenario> out;
  std::set<std::string> seenLowerIds;

  // 1. Curated featured realm scenarios (only those present in assetsRoot).
  for (const auto &preset : featuredPresets()) {
    if (!realmAssetsPresent(assetsRoot, preset.realm, preset.section))
      continue;
    PureNativeScenario sc;
    sc.id = std::string(preset.realm) + "/" + preset.section;
    sc.displayName = preset.title;
    sc.isRealmBattle = true;
    sc.realm = preset.realm;
    sc.section = preset.section;
    sc.summonRoster = preset.roster;
    sc.featured = true;
    seenLowerIds.insert(lowerAscii(sc.id));
    out.push_back(std::move(sc));
  }

  // 2. Auto-discover additional playable realm sections under Realms/<Region>/<Theme>/.
  const fs::path realmsRoot = assetsRoot / "Realms";
  std::error_code ec;
  if (fs::is_directory(realmsRoot, ec)) {
    std::vector<std::tuple<std::string, std::string, std::string>> discovered;
    for (const auto &regionEntry : fs::directory_iterator(realmsRoot, ec)) {
      if (!regionEntry.is_directory(ec))
        continue;
      const std::string region = regionEntry.path().filename().string();
      for (const auto &themeEntry : fs::directory_iterator(regionEntry.path(), ec)) {
        if (!themeEntry.is_directory(ec))
          continue;
        const std::string theme = themeEntry.path().filename().string();
        const std::string realmRel = region + "/" + theme;
        if (!hasFileCaseInsensitive(themeEntry.path(), "Terrain.spr") ||
            !hasFileCaseInsensitive(themeEntry.path(), "Terrain.ttd") ||
            !hasFileCaseInsensitive(themeEntry.path(), "terrain.ani"))
          continue;
        for (const auto &fileEntry : fs::directory_iterator(themeEntry.path(), ec)) {
          if (!fileEntry.is_regular_file(ec))
            continue;
          const std::string ext = lowerAscii(fileEntry.path().extension().string());
          if (ext != ".map")
            continue;
          const std::string section = fileEntry.path().stem().string();
          if (!hasFileCaseInsensitive(themeEntry.path(), section + ".mps"))
            continue;
          const std::string fullId = realmRel + "/" + section;
          if (seenLowerIds.count(lowerAscii(fullId)) != 0)
            continue;
          discovered.emplace_back(realmRel, section, fullId);
        }
      }
    }
    std::sort(discovered.begin(), discovered.end());
    for (const auto &[realmRel, section, fullId] : discovered) {
      if (!seenLowerIds.insert(lowerAscii(fullId)).second)
        continue;
      PureNativeScenario sc;
      sc.id = fullId;
      sc.displayName = realmRel + " — " + section;
      sc.isRealmBattle = true;
      sc.realm = realmRel;
      sc.section = section;
      sc.featured = false;
      out.push_back(std::move(sc));
    }
  }

  // 3. Legacy bounded 32x32 CPsec01 battle modes.
  struct LegacyEntry {
    const char *id;
    const char *label;
    encounter::BattleMode mode;
  };
  static constexpr LegacyEntry kLegacy[] = {
      {"legacy:roster", "Legacy 32x32 — Celtic Plains (Roster)", encounter::BattleMode::roster},
      {"legacy:veterancy", "Legacy 32x32 — Celtic Plains (Veterancy)", encounter::BattleMode::veterancy},
      {"legacy:power", "Legacy 32x32 — Celtic Plains (Place of Power)", encounter::BattleMode::power},
      {"legacy:standard", "Legacy 32x32 — Celtic Plains (Standard)", encounter::BattleMode::standard},
  };
  for (const auto &entry : kLegacy) {
    PureNativeScenario sc;
    sc.id = entry.id;
    sc.displayName = entry.label;
    sc.isRealmBattle = false;
    sc.legacyMode = entry.mode;
    out.push_back(std::move(sc));
  }

  return out;
}

std::optional<PureNativeScenario> findPureNativeScenario(
    const std::vector<PureNativeScenario> &scenarios,
    std::string_view selector) {
  const std::string needle = lowerAscii(selector);
  if (needle.empty())
    return std::nullopt;
  for (const auto &sc : scenarios) {
    if (lowerAscii(sc.id) == needle)
      return sc;
  }
  for (const auto &sc : scenarios) {
    if (sc.isRealmBattle && lowerAscii(sc.section) == needle)
      return sc;
    if (!sc.isRealmBattle && lowerAscii(sc.id) == "legacy:" + needle)
      return sc;
  }
  if (needle == "mana") {
    for (const auto &sc : scenarios) {
      if (!sc.isRealmBattle && sc.legacyMode == encounter::BattleMode::power)
        return sc;
    }
  }
  return std::nullopt;
}

std::optional<std::vector<unsigned>> parseBattleSpeciesCsv(std::string_view spec) {
  const std::string folded = lowerAscii(spec);
  if (folded.empty() || folded == "all")
    return std::vector<unsigned>{};
  std::vector<unsigned> out;
  std::set<unsigned> seen;
  std::size_t pos = 0;
  while (pos <= spec.size()) {
    const auto comma = spec.find(',', pos);
    const auto token =
        spec.substr(pos, comma == std::string_view::npos ? comma : comma - pos);
    if (token.empty())
      return std::nullopt;
    unsigned id = 0;
    const auto res = std::from_chars(token.data(), token.data() + token.size(), id);
    if (res.ec != std::errc{} || res.ptr != token.data() + token.size())
      return std::nullopt;
    if (!encounter::isOrdinaryGroundSpecies(id))
      return std::nullopt;
    if (seen.insert(id).second)
      out.push_back(id);
    if (comma == std::string_view::npos)
      break;
    pos = comma + 1;
  }
  return out;
}

encounter::RealmBattleRequest buildRealmBattleRequest(
    const PureNativeScenario &scenario,
    const std::vector<unsigned> &speciesOverride) {
  encounter::RealmBattleRequest req;
  req.realm = scenario.realm;
  req.section = scenario.section;
  req.summonRoster =
      !speciesOverride.empty() ? speciesOverride : scenario.summonRoster;
  req.poolCapacity = 12;
  req.startingMana = 120;
  req.humanPlayer = true;
  return req;
}

} // namespace mnm::shell
