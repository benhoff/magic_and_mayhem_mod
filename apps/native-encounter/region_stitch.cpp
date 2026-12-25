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

std::int32_t terrainAniFirstFrameSafe(const assets::Animation &anim, std::uint32_t seq) {
  if (anim.starts.size() < 2u || seq + 1u >= anim.starts.size())
    return -1;
  const std::uint32_t first = anim.starts[seq];
  const std::uint32_t end = anim.starts[seq + 1u];
  if (first >= end || end > anim.records.size())
    return -1;
  for (std::uint32_t at = first; at < end; ++at) {
    const auto &rec = anim.records[at];
    if (rec.opcode == 0u)
      return rec.argument;
    if (rec.opcode == 6u)
      return -1;
  }
  return -1;
}

std::uint32_t ttdWord32(const std::array<std::uint8_t, 356> &rec, unsigned at) {
  return std::uint32_t(rec[at]) | (std::uint32_t(rec[at + 1]) << 8) |
         (std::uint32_t(rec[at + 2]) << 16) | (std::uint32_t(rec[at + 3]) << 24);
}

// Exact Chaos.exe 0x004ef6b0 linked-terrain rotation (flags10 & 8) with safe bounds
// clamping to terrain.ani sequence count so retail maps never throw near-end.
bool rotateLinkedTerrainCell(assets::MapCell &cell,
                             const assets::Animation &anim,
                             const assets::TerrainCatalog &catalog,
                             unsigned rotation) {
  if ((cell.flags10 & 8u) == 0u || rotation == 0u)
    return true;
  if (anim.starts.size() < 2u)
    return false;
  const std::size_t seqCount = anim.starts.size() - 1u;
  if (cell.definition >= seqCount)
    return false;
  const std::int32_t srcFrame = terrainAniFirstFrameSafe(anim, cell.definition);
  if (srcFrame < 0 || static_cast<std::size_t>(srcFrame) >= catalog.records.size())
    return false;
  const std::uint32_t targetFrame =
      ttdWord32(catalog.records[static_cast<std::size_t>(srcFrame)], 0x94u - 4u * rotation);
  const std::size_t first = cell.definition < 3u ? 0u : static_cast<std::size_t>(cell.definition) - 3u;
  const std::size_t last = std::min<std::size_t>(
      static_cast<std::size_t>(cell.definition) + 3u, seqCount - 1u);
  for (std::size_t cand = first; cand <= last; ++cand) {
    const std::int32_t candFrame = terrainAniFirstFrameSafe(anim, static_cast<std::uint32_t>(cand));
    if (candFrame >= 0 && static_cast<std::uint32_t>(candFrame) == targetFrame) {
      cell.definition = static_cast<std::uint16_t>(cand);
      break;
    }
  }
  return true;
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
    unsigned maxSeedRetries,
    const assets::Animation *terrainAni) {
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

  // Restore animated terrain tiles (flags10 & 8: campfires, torches, braziers,
  // waterfalls, windmills, cauldrons) from raw source sections using terrain.ani.
  // assembleFixedTerrainRegion strips flags10 & 8 and rotates raw sequence indices
  // as static TTD records; overwrite those cells here with authentic rotated
  // terrain.ani sequence IDs + their initial TTD frames (exact Chaos.exe 0x004ef6b0).
  if (terrainAni != nullptr && terrainAni->starts.size() >= 2u && out.projectedObjects > 0u) {
    const unsigned blkSide = out.plan.side;
    for (const auto &b : out.plan.blocks) {
      if (b.source >= mapSources.size())
        continue;
      const auto &src = *mapSources[b.source];
      const unsigned rot = b.rotation % 4u;
      for (unsigned z = 0u; z < src.layers && z < out.map.layers; ++z) {
        for (unsigned y = 0u; y < blkSide; ++y) {
          for (unsigned x = 0u; x < blkSide; ++x) {
            auto c = src.cells[(std::size_t(z) * src.height + (b.sourceY + y)) * src.width +
                               (b.sourceX + x)];
            if ((c.flags10 & 8u) == 0u)
              continue;
            unsigned tx = x;
            unsigned ty = y;
            if (rot == 1u) {
              tx = blkSide - 1u - y;
              ty = x;
            } else if (rot == 2u) {
              tx = blkSide - 1u - x;
              ty = blkSide - 1u - y;
            } else if (rot == 3u) {
              tx = y;
              ty = blkSide - 1u - x;
            }
            const std::size_t dstIdx =
                (std::size_t(z) * out.map.height + (b.row * blkSide + ty)) * out.map.width +
                (b.column * blkSide + tx);
            if (dstIdx >= out.map.cells.size())
              continue;
            auto &dst = out.map.cells[dstIdx];
            if (!rotateLinkedTerrainCell(c, *terrainAni, catalog, rot)) {
              dst.definition = 0u;
              dst.flags10 &= 0xfe64u;
              dst.flags8 &= 0x80fcu;
              continue;
            }
            const std::uint16_t seqId = c.definition;
            const std::int32_t firstFrame = terrainAniFirstFrameSafe(*terrainAni, seqId);
            if (firstFrame < 0 || static_cast<std::size_t>(firstFrame) >= catalog.records.size()) {
              dst.definition = 0u;
              dst.flags10 &= 0xfe64u;
              dst.flags8 &= 0x80fcu;
              continue;
            }
            dst.definition = static_cast<std::uint16_t>(firstFrame);
            out.linkedTerrainAnimations.emplace_back(dstIdx, seqId);
          }
        }
      }
    }
  }

  // Verify stitched map fits within CMD1 v33 / MapLimits cell budget (524,288 cells).
  const std::uint64_t totalCells =
      std::uint64_t(out.map.width) * std::uint64_t(out.map.height) * std::uint64_t(out.map.layers);
  need(out.map.width >= 4 && out.map.width <= 128 &&
           out.map.height >= 4 && out.map.height <= 128 &&
           out.map.layers >= 1 && out.map.layers <= 32 &&
           totalCells <= 524288u,
       "stitched campaign region exceeds simulation map cell budget");

  // Stitch MPS placements across every placed section in FixedRegionPlan.
  // Exact Chaos.exe 0x004ede51..0x004ee5ce + 0x004eefc0..0x004ef244:
  //   - Walk destination blocks column-first (for col, for row).
  //   - Only when block.sourceX == 0 && block.sourceY == 0, emit the ENTIRE
  //     section's .mps records at once (including all 40x40 sub-blocks),
  //     rotating around the (0, 0) anchor block (side x side) and wrapping
  //     modulo (map.width, map.height).
  //   - Ignore any placement whose destination cell has terrain class 0x10
  //     ("Deployment Rotation error, Object ignored", 0x004ef1b5..0x004ef1ea).
  //   - Adjust 2x2 creature anchor corners on rotated sections (0x004ef1ec..0x004ef23a).
  out.mps.version = 1u;
  const unsigned side = out.plan.side;
  const auto mapW = static_cast<std::int32_t>(out.map.width);
  const auto mapH = static_cast<std::int32_t>(out.map.height);
  const auto mapL = static_cast<std::int32_t>(out.map.layers);
  auto wrapCoord = [](std::int32_t v, std::int32_t limit) -> std::int32_t {
    if (limit <= 0)
      return 0;
    while (v < 0)
      v += limit;
    while (v >= limit)
      v -= limit;
    return v;
  };
  auto isTwoByTwoSpecies = [](std::int32_t sp) -> bool {
    switch (sp) {
    case 2:
    case 4:
    case 7:
    case 8:
    case 9:
    case 17:
    case 18:
      return true;
    default:
      return false;
    }
  };
  std::vector<const reconstruction::RegionBlock *> mpsOrder;
  mpsOrder.reserve(out.plan.blocks.size());
  for (const auto &block : out.plan.blocks)
    mpsOrder.push_back(&block);
  std::stable_sort(mpsOrder.begin(), mpsOrder.end(),
                   [](const reconstruction::RegionBlock *a,
                      const reconstruction::RegionBlock *b) {
                     return (a->column != b->column) ? (a->column < b->column)
                                                     : (a->row < b->row);
                   });
  for (const auto *blockPtr : mpsOrder) {
    const auto &block = *blockPtr;
    if (block.sourceX != 0u || block.sourceY != 0u)
      continue;
    const unsigned secId = sourceSectionId(recipe, block.source);
    const auto it = sections.find(secId);
    if (it == sections.end() || !it->second.mps)
      continue;
    const auto &srcMps = *it->second.mps;
    const auto dstOriginX = static_cast<std::int32_t>(block.column * side);
    const auto dstOriginY = static_cast<std::int32_t>(block.row * side);
    const unsigned rotCode = block.rotation % 4u;

    for (const auto &p : srcMps.placements) {
      if (p.position[0] < 0 || p.position[1] < 0)
        continue;
      const auto rot = rotateSectionXY(p.position[0], p.position[1], side, side, rotCode);
      std::int32_t wx = wrapCoord(dstOriginX + rot[0], mapW);
      std::int32_t wy = wrapCoord(dstOriginY + rot[1], mapH);
      const std::int32_t wz = std::clamp(p.position[2], 0, std::max(0, mapL - 1));

      // Exact Chaos.exe 0x004ef175..0x004ef1ea: skip MPS record if destination
      // cell has terrain definition class 0x10 (solid/blocked).
      const auto &cell = out.map.cell(static_cast<unsigned>(wx),
                                      static_cast<unsigned>(wy),
                                      static_cast<unsigned>(wz));
      if (cell.definition != 0u && cell.definition < catalog.records.size()) {
        const auto &rec = catalog.records[cell.definition];
        if (rec.size() >= 0x98u && rec[0x94] == 0x10u && rec[0x95] == 0u &&
            rec[0x96] == 0u && rec[0x97] == 0u) {
          continue;
        }
      }

      // Exact Chaos.exe 0x004ef1ec..0x004ef23a + 0x004f0437..0x004f0464:
      // 2x2 creatures shift anchor corner under section rotation.
      if (p.kind == assets::MpsKind::creature && isTwoByTwoSpecies(p.parameters[0])) {
        if (rotCode == 1u) {
          wx = wrapCoord(wx - 1, mapW);
        } else if (rotCode == 2u) {
          wx = wrapCoord(wx - 1, mapW);
          wy = wrapCoord(wy - 1, mapH);
        } else if (rotCode == 3u) {
          wy = wrapCoord(wy - 1, mapH);
        }
      }

      assets::MpsPlacement worldP = p;
      worldP.position[0] = wx;
      worldP.position[1] = wy;
      worldP.position[2] = wz;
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
  const int mapCols = static_cast<int>(plan.columns);
  const int mapRows = static_cast<int>(plan.rows);
  const int mapW = mapCols * static_cast<int>(side);
  const int mapH = mapRows * static_cast<int>(side);
  areas.setMapDimensions(mapW, mapH);
  auto wrapCoord = [](int v, int limit) -> int {
    if (limit <= 0)
      return v;
    while (v < 0)
      v += limit;
    while (v >= limit)
      v -= limit;
    return v;
  };
  auto addWrappedEvt = [&](const assets::EvtAsset &evt,
                           int orgX,
                           int orgY,
                           unsigned rot,
                           unsigned secW,
                           unsigned secH) {
    for (const auto &area : evt.areas) {
      std::string name;
      for (std::uint8_t b : area.nameBytes) {
        if (b == 0u)
          break;
        name.push_back(static_cast<char>(b));
      }
      if (name.empty())
        continue;
      const auto r1 = rotateSectionXY(area.first[0], area.first[1], secW, secH, rot);
      const auto r2 = rotateSectionXY(area.second[0], area.second[1], secW, secH, rot);
      // Exact Chaos.exe 0x004ef2c0: reorder unwrapped endpoints on every axis BEFORE
      // applying toroidal X/Y wrap so seam-crossing areas preserve x0 > x1 / y0 > y1
      // for 0x0056ba90 ScriptManager::FindLocationCenter.
      const int ux1 = orgX + r1[0];
      const int uy1 = orgY + r1[1];
      const int ux2 = orgX + r2[0];
      const int uy2 = orgY + r2[1];
      const game::Point p1{wrapCoord(std::min(ux1, ux2), mapW),
                           wrapCoord(std::min(uy1, uy2), mapH),
                           std::min(area.first[2], area.second[2])};
      const game::Point p2{wrapCoord(std::max(ux1, ux2), mapW),
                           wrapCoord(std::max(uy1, uy2), mapH),
                           std::max(area.first[2], area.second[2])};
      areas.addWrappedArea(name, p1, p2, static_cast<int>(rot));
    }
  };

  // Exact Chaos.exe 0x004ee3f8..0x004ee572: load each section's .evt ONCE at its
  // (sourceX == 0, sourceY == 0) anchor block, computing the rotated multi-block
  // top-left origin with torus wrap around (mapCols, mapRows).
  for (const auto &b : plan.blocks) {
    if (b.sourceX != 0u || b.sourceY != 0u)
      continue;
    const unsigned secId = sourceSectionId(recipe, b.source);
    const auto it = sections.find(secId);
    if (it == sections.end() || !it->second.evt || it->second.evt->areas.empty())
      continue;
    const unsigned secW = it->second.map.width;
    const unsigned secH = it->second.map.height;
    const int blkCols = std::max(1, static_cast<int>(secW / side));
    const int blkRows = std::max(1, static_cast<int>(secH / side));
    const unsigned rot = b.rotation % 4u;
    int orgCol = static_cast<int>(b.column);
    int orgRow = static_cast<int>(b.row);
    if (blkCols > 1 || blkRows > 1) {
      if (rot == 1u) {
        orgCol = static_cast<int>(b.column) - blkRows + 1;
      } else if (rot == 2u) {
        orgCol = static_cast<int>(b.column) - blkCols + 1;
        orgRow = static_cast<int>(b.row) - blkRows + 1;
      } else if (rot == 3u) {
        orgRow = static_cast<int>(b.row) - blkCols + 1;
      }
      orgCol = wrapCoord(orgCol, mapCols);
      orgRow = wrapCoord(orgRow, mapRows);
    }
    addWrappedEvt(*it->second.evt,
                  orgCol * static_cast<int>(side),
                  orgRow * static_cast<int>(side),
                  rot,
                  secW,
                  secH);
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
  if (auto aniAtSection = resolveCaseInsensitive(sectionDir / "terrain.ani")) {
    out.terrainAniBytes = readFileBytes(*aniAtSection);
  } else if (auto aniAtSprite = resolveCaseInsensitive(spriteDir / "terrain.ani")) {
    out.terrainAniBytes = readFileBytes(*aniAtSprite);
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
    std::filesystem::path resolvedDir = sectionDir;
    auto mapPath = resolveCaseInsensitive(sectionDir / mapName);
    if (!mapPath && spriteDir != sectionDir) {
      mapPath = resolveCaseInsensitive(spriteDir / mapName);
      if (mapPath)
        resolvedDir = spriteDir;
    }
    out.sectionMapBytes[secId] = readFileBytes(mapPath ? *mapPath : (sectionDir / mapName));

    auto resolveCompanion = [&](const std::string &name) -> std::optional<std::filesystem::path> {
      if (auto p = resolveCaseInsensitive(resolvedDir / name))
        return p;
      if (resolvedDir != spriteDir)
        return resolveCaseInsensitive(spriteDir / name);
      return std::nullopt;
    };

    const auto mpsName = formatSectionFilename(matchedRecipe->prefix, secId, ".mps");
    if (auto mpsPath = resolveCompanion(mpsName))
      out.sectionMpsBytes[secId] = readFileBytes(*mpsPath);

    if (loadEvt) {
      const auto evtName = formatSectionFilename(matchedRecipe->prefix, secId, ".evt");
      if (auto evtPath = resolveCompanion(evtName))
        out.sectionEvtBytes[secId] = readFileBytes(*evtPath);
    }

    const auto nodName = formatSectionFilename(matchedRecipe->prefix, secId, ".nod");
    if (auto nodPath = resolveCompanion(nodName))
      out.sectionNodBytes[secId] = readFileBytes(*nodPath);
  }
  return out;
}

std::unordered_map<unsigned, StitchedSectionAssets> decodeRegionSectionAssets(
    const std::map<unsigned, game::Bytes> &mapBlobs,
    const std::map<unsigned, game::Bytes> &mpsBlobs,
    const std::map<unsigned, game::Bytes> &evtBlobs,
    const std::map<unsigned, game::Bytes> &nodBlobs) {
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
    if (const auto nit = nodBlobs.find(secId); nit != nodBlobs.end() && !nit->second.empty()) {
      auto nodRes = assets::decodeNod(nit->second);
      need(std::holds_alternative<assets::NodAsset>(nodRes),
           "failed to decode section NOD asset in region stitch");
      entry.nod.emplace(std::get<assets::NodAsset>(std::move(nodRes)));
    }
  }
  return out;
}

} // namespace mnm::encounter
