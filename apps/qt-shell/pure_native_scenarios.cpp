#include "pure_native_scenarios.hpp"
#include "../../assets/multiplayer_catalog.hpp"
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
  const char *customId; // nullptr -> "<realm>/<section>"
  const char *realm;
  const char *section;
  const char *title;
  std::vector<unsigned> roster;
  bool fullSpellbook;
};

const std::vector<FeaturedPreset> &featuredPresets() {
  static const std::vector<FeaturedPreset> kPresets = {
      {"spellbook:CFsec01", "Celtic/Forest", "CFsec01",
       "Celtic Forest — Full S5+S6 Spellbook (All 23 Species)",
       encounter::allCreatureSpecies(), true},
      {"spellbook:GPsec01", "Greek/Plains", "GPsec01",
       "Greek Plains — Full S5+S6 Spellbook",
       {1, 2, 4, 6, 8, 11, 12, 13, 18, 20, 22, 23}, true},
      {"spellbook:MCsec00", "Medieval/Camelot", "MCsec00",
       "Medieval Camelot — Full S5+S6 Spellbook",
       {1, 2, 4, 5, 6, 12, 18, 20, 21, 23}, true},
      {nullptr, "Celtic/Forest", "CFsec01", "Celtic Forest — Corned Woods (All 9 Species)", {}, false},
      {nullptr, "Celtic/Plains", "CPsec01", "Celtic Plains — Standing Stones (All 9 Species)", {}, false},
      {nullptr, "Celtic/Swamp", "CSsec00", "Celtic Swamp — Mire Crossing", {3, 16, 17, 19, 21}, false},
      {nullptr, "Greek/Plains", "GPsec01", "Greek Plains — Sunlit Steppe", {2, 5, 7, 16, 19}, false},
      {nullptr, "Medieval/Camelot", "MCsec00", "Medieval Camelot — Citadel Approach", {1, 2, 5, 7, 21}, false},
      {nullptr, "Medieval/Forest", "MFsec01", "Medieval Forest — Sherwood Glade", {1, 3, 5, 16, 19}, false},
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
    sc.id = preset.customId ? std::string(preset.customId)
                            : std::string(preset.realm) + "/" + preset.section;
    sc.displayName = preset.title;
    sc.isRealmBattle = true;
    sc.realm = preset.realm;
    sc.section = preset.section;
    sc.summonRoster = preset.roster;
    sc.fullSpellbook = preset.fullSpellbook;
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

  // 2b. Installed Multiplayer.cfg skirmish maps (stitched multi-section arenas).
  if (auto storeRes = assets::AssetStore::create(assetsRoot);
      std::holds_alternative<assets::AssetStore>(storeRes)) {
    assets::MultiplayerCatalogOptions mpOpts;
    mpOpts.loadRegionNames = true;
    mpOpts.loadTraining = true;
    mpOpts.loadScripts = false;
    mpOpts.verifySectionAssets = true;
    if (auto catRes = assets::loadMultiplayerCatalog(std::get<assets::AssetStore>(storeRes), mpOpts);
        std::holds_alternative<assets::MultiplayerCatalog>(catRes)) {
      for (const auto &entry : std::get<assets::MultiplayerCatalog>(catRes).maps) {
        if (!entry.hasTerrainAssets || entry.missingSectionAssets > 0)
          continue;
        const std::string fullId = "multiplayer:REGION" + std::to_string(entry.id);
        if (!seenLowerIds.insert(lowerAscii(fullId)).second)
          continue;
        PureNativeScenario sc;
        sc.id = fullId;
        const std::string title =
            !entry.displayName.empty() ? entry.displayName : ("Multiplayer Region " + std::to_string(entry.id));
        const char *theme = assets::skirmishRealmThemeName(entry.realmTheme);
        sc.displayName = "MP — " + title + " (" + std::to_string(entry.columns) + "x" +
                         std::to_string(entry.rows) + ", " + (theme ? theme : "Realm") + ")";
        sc.isRealmBattle = true;
        sc.isMultiplayerMap = true;
        sc.multiplayerRegionId = unsigned(entry.id);
        sc.realm = "Multiplayer";
        sc.featured = false;
        out.push_back(std::move(sc));
      }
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
    if (sc.isMultiplayerMap && sc.multiplayerRegionId) {
      const std::string shortMp = "mp:" + std::to_string(*sc.multiplayerRegionId);
      const std::string regMp = "multiplayer/region" + std::to_string(*sc.multiplayerRegionId);
      if (needle == shortMp || needle == regMp)
        return sc;
    }
    if (sc.isRealmBattle && !sc.fullSpellbook && !sc.section.empty() &&
        lowerAscii(sc.section) == needle)
      return sc;
    if (!sc.isRealmBattle && lowerAscii(sc.id) == "legacy:" + needle)
      return sc;
  }
  for (const auto &sc : scenarios) {
    if (sc.isRealmBattle && lowerAscii(sc.section) == needle)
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
  if (folded == "all23")
    return encounter::allCreatureSpecies();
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
    if (!encounter::isSupportedSpecies(id))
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
  if (scenario.isMultiplayerMap && scenario.multiplayerRegionId) {
    req.realm = "Multiplayer";
    req.section.clear();
    req.regionId = *scenario.multiplayerRegionId;
  }
  req.summonRoster =
      !speciesOverride.empty() ? speciesOverride : scenario.summonRoster;
  req.humanPlayer = true;
  if (scenario.fullSpellbook) {
    req.enableFullSpellbook = true;
    req.enableStrategicAI = true;
    req.poolCapacity = 24;
    req.startingMana = 300;
    req.defaultCastWindup = 4;
    req.talismans = {5u, 5u, 5u};
    req.grantIngredients = {1, 2, 5, 6, 7, 8, 12, 13, 14, 15, 16, 17, 18};
    req.extraSpells = {33, 34, 38, 43, 46, 52, 54, 55, 58, 65, 69, 70,
                       71, 72, 74, 78, 80, 82, 83, 84, 85, 86, 87, 88, 91};
  } else {
    req.poolCapacity = 12;
    req.startingMana = 120;
  }
  return req;
}

} // namespace mnm::shell
