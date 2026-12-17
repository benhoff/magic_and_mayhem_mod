#include "region_stitch.hpp"
#include <algorithm>
#include <fstream>
#include <iomanip>
#include <set>
#include <sstream>
#include <stdexcept>

namespace mnm::encounter {
namespace {

void need(bool cond, const char *why) {
  if (!cond)
    throw std::invalid_argument(why);
}

std::string asciiLower(std::string_view sv) {
  std::string out(sv);
  for (char &c : out) {
    if (c >= 'A' && c <= 'Z')
      c = char(c - 'A' + 'a');
  }
  return out;
}

std::string normalizePathSlashes(std::string s) {
  for (char &c : s) {
    if (c == '\\')
      c = '/';
  }
  return s;
}

std::optional<std::filesystem::path> resolveCaseInsensitive(const std::filesystem::path &requested) {
  if (std::filesystem::exists(requested))
    return requested;
  const auto parent = requested.parent_path();
  if (!std::filesystem::exists(parent))
    return std::nullopt;
  const std::string target = asciiLower(requested.filename().string());
  std::filesystem::path match;
  unsigned count = 0;
  for (const auto &entry : std::filesystem::directory_iterator(parent)) {
    if (asciiLower(entry.path().filename().string()) == target) {
      match = entry.path();
      ++count;
    }
  }
  if (count == 1)
    return match;
  return std::nullopt;
}

game::Bytes readFileBytes(const std::filesystem::path &requested) {
  const auto resolved = resolveCaseInsensitive(requested);
  need(resolved.has_value(), "region stitch asset file not found");
  const auto len = std::filesystem::file_size(*resolved);
  need(len <= 16u * 1024u * 1024u, "region stitch asset file exceeds limit");
  std::ifstream in(*resolved, std::ios::binary);
  need(bool(in), "failed to open region stitch asset file");
  game::Bytes bytes(len);
  in.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(len));
  need(bool(in), "failed to read region stitch asset file");
  return bytes;
}

unsigned sourceSectionId(const assets::RegionRecipe &recipe, unsigned sourceIdx) {
  if (sourceIdx < recipe.specific.size())
    return recipe.specific[sourceIdx].section;
  const std::size_t rnd = sourceIdx - recipe.specific.size();
  need(rnd < recipe.random.size(), "region plan source index out of range");
  return recipe.random[rnd].section;
}

std::string formatSectionFilename(const std::string &prefix, unsigned sectionId, const char *ext) {
  std::ostringstream oss;
  oss << prefix << std::setfill('0') << std::setw(2) << sectionId << ext;
  return oss.str();
}

} // namespace

std::array<std::int32_t, 2> rotateSectionXY(std::int32_t x,
                                            std::int32_t y,
                                            unsigned width,
                                            unsigned height,
                                            unsigned rotation) {
  const unsigned rot = rotation % 4u;
  const auto w = static_cast<std::int32_t>(width);
  const auto h = static_cast<std::int32_t>(height);
  switch (rot) {
  case 1u:
    return {(h - 1) - y, x};
  case 2u:
    return {(w - 1) - x, (h - 1) - y};
  case 3u:
    return {y, (w - 1) - x};
  case 0u:
  default:
    return {x, y};
  }
}

StitchedRegionResult stitchCampaignRegion(
    const assets::RegionRecipe &recipe,
    const std::unordered_map<unsigned, StitchedSectionAssets> &sections,
    const assets::TerrainCatalog &catalog,
    std::uint32_t seed,
    unsigned waterLevel,
    unsigned maxSeedRetries) {
  need(!recipe.specific.empty() || !recipe.random.empty(),
       "region recipe has no Specific or Random sections");
  need(maxSeedRetries >= 1u && maxSeedRetries <= 64u,
       "region stitch retry count out of bounds");

  // Build source map pointers in exact Specific-followed-by-Random order expected
  // by reconstruction::buildTerrainRegionCatalog.
  std::vector<const assets::MapAsset *> mapSources;
  mapSources.reserve(recipe.specific.size() + recipe.random.size());
  for (const auto &s : recipe.specific) {
    const auto it = sections.find(s.section);
    need(it != sections.end(), "missing Specific section MAP asset for region stitch");
    mapSources.push_back(&it->second.map);
  }
  for (const auto &r : recipe.random) {
    const auto it = sections.find(r.section);
    need(it != sections.end(), "missing Random section MAP asset for region stitch");
    mapSources.push_back(&it->second.map);
  }

  std::optional<reconstruction::GeneratedTerrainRegion> generated;
  std::uint32_t usedSeed = seed;
  for (unsigned attempt = 0; attempt < maxSeedRetries; ++attempt) {
    const std::uint32_t candidateSeed = seed + attempt * 5003u;
    auto trial = reconstruction::generateTerrainRegion(recipe, mapSources, catalog, candidateSeed);
    if (trial.generated.plan && trial.assembly) {
      usedSeed = candidateSeed;
      generated = std::move(trial);
      break;
    }
  }
  need(generated.has_value() && generated->generated.plan && generated->assembly,
       "failed to solve and stitch multi-section campaign region layout");

  StitchedRegionResult out;
  out.plan = *generated->generated.plan;
  out.map = std::move(generated->assembly->map);
  out.projectedObjects = generated->assembly->projectedObjects;
  out.projectedReferences = generated->assembly->projectedReferences;
  out.usedSeed = usedSeed;
  out.waterLevel = waterLevel;

  // Verify stitched map fits within CMD1 v33 / MapLimits cell budget (524,288 cells).
  const std::uint64_t totalCells =
      std::uint64_t(out.map.width) * std::uint64_t(out.map.height) * std::uint64_t(out.map.layers);
  need(out.map.width >= 4 && out.map.width <= 128 &&
           out.map.height >= 4 && out.map.height <= 128 &&
           out.map.layers >= 1 && out.map.layers <= 32 &&
           totalCells <= 524288u,
       "stitched campaign region exceeds simulation map cell budget");

  // Stitch MPS placements across every placed block in FixedRegionPlan.
  out.mps.version = 1u;
  const unsigned side = out.plan.side;
  for (const auto &block : out.plan.blocks) {
    const unsigned secId = sourceSectionId(recipe, block.source);
    const auto it = sections.find(secId);
    if (it == sections.end() || !it->second.mps)
      continue;
    const auto &srcMps = *it->second.mps;
    const auto minX = static_cast<std::int32_t>(block.sourceX);
    const auto minY = static_cast<std::int32_t>(block.sourceY);
    const auto maxX = minX + static_cast<std::int32_t>(side);
    const auto maxY = minY + static_cast<std::int32_t>(side);
    const auto dstOriginX = static_cast<std::int32_t>(block.column * side);
    const auto dstOriginY = static_cast<std::int32_t>(block.row * side);

    for (const auto &p : srcMps.placements) {
      if (p.position[0] < minX || p.position[0] >= maxX ||
          p.position[1] < minY || p.position[1] >= maxY)
        continue;
      const std::int32_t lx = p.position[0] - minX;
      const std::int32_t ly = p.position[1] - minY;
      const auto rot = rotateSectionXY(lx, ly, side, side, block.rotation);
      assets::MpsPlacement worldP = p;
      worldP.position[0] = dstOriginX + rot[0];
      worldP.position[1] = dstOriginY + rot[1];
      worldP.position[2] = std::clamp(
          p.position[2], 0, std::max(0, static_cast<std::int32_t>(out.map.layers) - 1));
      out.mps.placements.push_back(worldP);
    }
  }

  return out;
}

game::ScenarioAreaIndex buildStitchedEvtAreas(
    const reconstruction::FixedRegionPlan &plan,
    const assets::RegionRecipe &recipe,
    const std::unordered_map<unsigned, StitchedSectionAssets> &sections) {
  game::ScenarioAreaIndex areas;
  const unsigned side = plan.side;
  if (side == 0)
    return areas;

  // Group blocks by source index so multi-block sections (e.g. 40x40 = 2x2 blocks)
  // are indexed once at their solved bounding top-left origin with full source width/height.
  struct SourceGroup {
    unsigned sectionId = 0;
    unsigned rotation = 0;
    unsigned minCol = UINT32_MAX;
    unsigned minRow = UINT32_MAX;
    unsigned width = 0;
    unsigned height = 0;
  };
  std::map<unsigned, SourceGroup> groups;
  for (const auto &b : plan.blocks) {
    const unsigned secId = sourceSectionId(recipe, b.source);
    const auto it = sections.find(secId);
    if (it == sections.end() || !it->second.evt || it->second.evt->areas.empty())
      continue;
    const bool isMultiBlock = (it->second.map.width > side || it->second.map.height > side);
    if (!isMultiBlock) {
      // Single-block section: index directly at this block's exact origin & rotation.
      areas.addEvtAsset(*it->second.evt,
                        {static_cast<std::int32_t>(b.column * side),
                         static_cast<std::int32_t>(b.row * side), 0},
                        static_cast<int>(b.rotation),
                        static_cast<int>(side),
                        static_cast<int>(side));
      continue;
    }
    auto &g = groups[b.source];
    g.sectionId = secId;
    g.rotation = b.rotation;
    g.minCol = std::min(g.minCol, b.column);
    g.minRow = std::min(g.minRow, b.row);
    g.width = it->second.map.width;
    g.height = it->second.map.height;
  }

  for (const auto &[srcIdx, g] : groups) {
    (void)srcIdx;
    const auto it = sections.find(g.sectionId);
    if (it == sections.end() || !it->second.evt)
      continue;
    areas.addEvtAsset(*it->second.evt,
                      {static_cast<std::int32_t>(g.minCol * side),
                       static_cast<std::int32_t>(g.minRow * side), 0},
                      static_cast<int>(g.rotation),
                      static_cast<int>(g.width),
                      static_cast<int>(g.height));
  }
  return areas;
}

LoadedRegionBundle loadInstalledRegionBundle(const std::filesystem::path &installRoot,
                                             const std::string &realm,
                                             unsigned regionId,
                                             bool loadEvt) {
  need(!realm.empty(), "region stitch requires realm name");
  const std::filesystem::path realmDir = installRoot / "Realms" / realm;
  const auto cfgBytes = readFileBytes(realmDir / (realm + ".cfg"));

  const auto recipesRes = assets::decodeRegionRecipes(cfgBytes);
  need(std::holds_alternative<std::vector<assets::RegionRecipe>>(recipesRes),
       "failed to decode region recipes from realm CFG");
  const auto &recipes = std::get<std::vector<assets::RegionRecipe>>(recipesRes);
  const assets::RegionRecipe *matchedRecipe = nullptr;
  for (const auto &r : recipes) {
    if (r.id == regionId) {
      matchedRecipe = &r;
      break;
    }
  }
  need(matchedRecipe != nullptr, "requested region ID not found in realm CFG");

  LoadedRegionBundle out;
  out.recipe = *matchedRecipe;
  out.realmCfgBytes = cfgBytes;
  out.sectionDirRel = normalizePathSlashes(matchedRecipe->path);
  out.spriteDirRel = normalizePathSlashes(
      matchedRecipe->spritePath.empty() ? matchedRecipe->path : matchedRecipe->spritePath);

  if (const auto catRes = assets::decodeRealmScenarioCatalog(cfgBytes);
      std::holds_alternative<assets::RealmScenarioCatalog>(catRes)) {
    for (const auto &sr : std::get<assets::RealmScenarioCatalog>(catRes).regions) {
      if (sr.id == regionId) {
        out.scenarioRegion = sr;
        if (sr.waterLevel && *sr.waterLevel > 0)
          out.waterLevel = static_cast<unsigned>(*sr.waterLevel);
        break;
      }
    }
  }

  const std::filesystem::path sectionDir = installRoot / out.sectionDirRel;
  const std::filesystem::path spriteDir = installRoot / out.spriteDirRel;
  if (auto ttdAtSection = resolveCaseInsensitive(sectionDir / "Terrain.ttd")) {
    out.ttdBytes = readFileBytes(*ttdAtSection);
  } else {
    out.ttdBytes = readFileBytes(spriteDir / "Terrain.ttd");
  }

  std::set<unsigned> uniqueSections;
  for (const auto &s : matchedRecipe->specific)
    uniqueSections.insert(s.section);
  for (const auto &r : matchedRecipe->random)
    uniqueSections.insert(r.section);
  need(!uniqueSections.empty() && uniqueSections.size() <= 64u,
       "region stitch unique section count out of bounds");

  for (unsigned secId : uniqueSections) {
    const auto mapName = formatSectionFilename(matchedRecipe->prefix, secId, ".map");
    out.sectionMapBytes[secId] = readFileBytes(sectionDir / mapName);

    const auto mpsName = formatSectionFilename(matchedRecipe->prefix, secId, ".mps");
    if (auto mpsPath = resolveCaseInsensitive(sectionDir / mpsName))
      out.sectionMpsBytes[secId] = readFileBytes(*mpsPath);

    if (loadEvt) {
      const auto evtName = formatSectionFilename(matchedRecipe->prefix, secId, ".evt");
      if (auto evtPath = resolveCaseInsensitive(sectionDir / evtName))
        out.sectionEvtBytes[secId] = readFileBytes(*evtPath);
    }
  }
  return out;
}

std::unordered_map<unsigned, StitchedSectionAssets> decodeRegionSectionAssets(
    const std::map<unsigned, game::Bytes> &mapBlobs,
    const std::map<unsigned, game::Bytes> &mpsBlobs,
    const std::map<unsigned, game::Bytes> &evtBlobs) {
  std::unordered_map<unsigned, StitchedSectionAssets> out;
  for (const auto &[secId, bytes] : mapBlobs) {
    auto mapRes = assets::decodeMap(bytes);
    need(std::holds_alternative<assets::MapAsset>(mapRes),
         "failed to decode section MAP asset in region stitch");
    auto [it, inserted] = out.try_emplace(secId);
    (void)inserted;
    StitchedSectionAssets &entry = it->second;
    entry.sectionId = secId;
    entry.map = std::get<assets::MapAsset>(std::move(mapRes));

    if (const auto mit = mpsBlobs.find(secId); mit != mpsBlobs.end() && !mit->second.empty()) {
      auto mpsRes = assets::decodeMps(mit->second);
      need(std::holds_alternative<assets::MpsAsset>(mpsRes),
           "failed to decode section MPS asset in region stitch");
      entry.mps.emplace(std::get<assets::MpsAsset>(std::move(mpsRes)));
    }
    if (const auto eit = evtBlobs.find(secId); eit != evtBlobs.end() && !eit->second.empty()) {
      auto evtRes = assets::decodeEvt(eit->second);
      need(std::holds_alternative<assets::EvtAsset>(evtRes),
           "failed to decode section EVT asset in region stitch");
      entry.evt.emplace(std::get<assets::EvtAsset>(std::move(evtRes)));
    }
  }
  return out;
}

} // namespace mnm::encounter
