#include "realm_map.hpp"
#include "species.hpp"
#include "../../assets/mps.hpp"
#include "../command-session/native_geometry.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <set>
#include <stdexcept>
#include <tuple>
#include <unordered_map>

namespace mnm::encounter {
namespace {

void need(bool condition, const char *message) {
  if (!condition)
    throw std::invalid_argument(message);
}

void putWord(game::Bytes &out, unsigned value) {
  for (unsigned i = 0; i < 4; ++i)
    out.push_back(std::uint8_t(value >> (8 * i)));
}

unsigned takeWord(const game::Bytes &in, std::size_t &at) {
  need(at <= in.size() && in.size() - at >= 4, "realm map input word extent");
  unsigned value = 0;
  for (unsigned i = 0; i < 4; ++i)
    value |= unsigned(in[at++]) << (8 * i);
  return value;
}

void putBlob(game::Bytes &out, const game::Bytes &blob) {
  putWord(out, unsigned(blob.size()));
  out.insert(out.end(), blob.begin(), blob.end());
}

game::Bytes takeBlob(const game::Bytes &in, std::size_t &at) {
  const auto length = takeWord(in, at);
  need(length <= 16 * 1024 * 1024 && at <= in.size() && length <= in.size() - at,
       "realm map input blob extent");
  game::Bytes out(in.begin() + std::ptrdiff_t(at),
                  in.begin() + std::ptrdiff_t(at + length));
  at += length;
  return out;
}

game::Bytes readCaseInsensitive(const std::filesystem::path &requested) {
  auto path = requested;
  if (!std::filesystem::exists(path)) {
    const auto fold = [](std::string text) {
      for (auto &ch : text)
        if (ch >= 'A' && ch <= 'Z')
          ch = char(ch - 'A' + 'a');
      return text;
    };
    unsigned matches = 0;
    const auto parent = path.parent_path();
    need(std::filesystem::exists(parent), "realm map asset directory missing");
    for (const auto &entry : std::filesystem::directory_iterator(parent)) {
      if (fold(entry.path().filename().string()) ==
          fold(requested.filename().string())) {
        path = entry.path();
        ++matches;
      }
    }
    need(matches == 1, "realm map asset case match missing or ambiguous");
  }
  const auto length = std::filesystem::file_size(path);
  need(length <= 16 * 1024 * 1024, "realm map asset extent");
  std::ifstream input(path, std::ios::binary);
  need(bool(input), "realm map asset missing");
  game::Bytes bytes(length);
  input.read(reinterpret_cast<char *>(bytes.data()), std::streamsize(length));
  need(bool(input), "realm map asset read");
  return bytes;
}

assets::Config unpackConfig(const game::Bytes &bytes) {
  auto packed = assets::decodePackedContainer(bytes);
  need(std::holds_alternative<assets::PackedContainer>(packed),
       "realm map packed CFG");
  auto decoded =
      assets::decodeConfig(std::get<assets::PackedContainer>(packed).decoded);
  need(std::holds_alternative<assets::Config>(decoded), "realm map CFG");
  return std::get<assets::Config>(std::move(decoded));
}

assets::MapAsset tileMapToDimensions(const assets::MapAsset &source,
                                     unsigned targetW,
                                     unsigned targetH) {
  need(targetW >= 4 && targetW <= 256 && targetH >= 4 && targetH <= 256 &&
           std::uint64_t(targetW) * targetH * source.layers <= 524288,
       "tiled map dimensions outside budget");
  assets::MapAsset out;
  out.metadata = source.metadata;
  out.width = targetW;
  out.height = targetH;
  out.layers = source.layers;
  out.cells.resize(std::size_t(targetW) * targetH * source.layers);
  for (unsigned z = 0; z < out.layers; ++z) {
    for (unsigned y = 0; y < out.height; ++y) {
      const unsigned sy = y % source.height;
      for (unsigned x = 0; x < out.width; ++x) {
        const unsigned sx = x % source.width;
        out.cells[(std::size_t(z) * out.height + y) * out.width + x] =
            source.cell(sx, sy, z);
      }
    }
  }
  return out;
}

std::optional<cs::model::Cell> findStandNear(
    cs::NativeCreatureGeometry &geometry,
    const cs::model::AutonomousCreature &actor,
    cs::model::Cell center,
    cs::model::Extent dims,
    int maxRadius) {
  const int minX = 1;
  const int minY = 1;
  const int maxX = std::max(1, dims.x - int(actor.width));
  const int maxY = std::max(1, dims.y - int(actor.width));
  const int cx = std::clamp(center.x, minX, maxX);
  const int cy = std::clamp(center.y, minY, maxY);
  const int cz = std::clamp(center.z, 1, std::max(1, dims.z - 2));

  auto tryColumn = [&](int x, int y, int maxDz) -> std::optional<cs::model::Cell> {
    if (x < minX || x > maxX || y < minY || y > maxY)
      return std::nullopt;
    const int dzLimit = std::min(maxDz, dims.z - 1);
    for (int dz = 0; dz <= dzLimit; ++dz) {
      for (int sign : {1, -1}) {
        if (dz == 0 && sign == -1)
          continue;
        const int z = cz + sign * dz;
        if (z < 1 || z >= dims.z - 1)
          continue;
        const cs::model::Cell q{x, y, z};
        if (geometry.legal(actor, q) && geometry.ground(actor, q))
          return q;
      }
    }
    return std::nullopt;
  };

  auto search = [&](int radiusLimit, int maxDz) -> std::optional<cs::model::Cell> {
    const int rMax = std::min(maxRadius, radiusLimit);
    for (int radius = 0; radius <= rMax; ++radius) {
      for (int dy = -radius; dy <= radius; ++dy) {
        for (int dx = -radius; dx <= radius; ++dx) {
          if (std::max(std::abs(dx), std::abs(dy)) != radius)
            continue;
          if (auto found = tryColumn(cx + dx, cy + dy, maxDz))
            return found;
        }
      }
    }
    return std::nullopt;
  };

  // Prefer same elevation / single-step slope near the anchor before climbing
  // onto tree canopies or cliffs at arbitrary Z.
  if (auto samePlane = search(12, 1))
    return samePlane;
  if (auto nearPlane = search(maxRadius, 2))
    return nearPlane;
  return search(maxRadius, dims.z);
}

std::vector<cs::model::Cell> collectWalkableComponent(
    cs::NativeCreatureGeometry &geometry,
    const cs::model::AutonomousCreature &probe,
    cs::model::Cell start,
    cs::model::Extent dims,
    int maxRadius,
    std::size_t maxCells) {
  std::vector<cs::model::Cell> out;
  if (!geometry.legal(probe, start) || !geometry.ground(probe, start))
    return out;
  const int minX = 1;
  const int minY = 1;
  const int maxX = std::max(1, dims.x - int(probe.width));
  const int maxY = std::max(1, dims.y - int(probe.width));
  std::set<std::tuple<int, int, int>> seen;
  seen.emplace(start.x, start.y, start.z);
  out.push_back(start);
  for (std::size_t head = 0; head < out.size() && out.size() < maxCells; ++head) {
    const auto cur = out[head];
    for (int dy = -1; dy <= 1 && out.size() < maxCells; ++dy) {
      for (int dx = -1; dx <= 1 && out.size() < maxCells; ++dx) {
        if (dx == 0 && dy == 0)
          continue;
        const int nx = cur.x + dx;
        const int ny = cur.y + dy;
        if (nx < minX || nx > maxX || ny < minY || ny > maxY)
          continue;
        if (std::max(std::abs(nx - start.x), std::abs(ny - start.y)) > maxRadius)
          continue;
        for (int dz : {0, 1, -1}) {
          const int nz = cur.z + dz;
          if (nz < 1 || nz >= dims.z - 1)
            continue;
          if (seen.count({nx, ny, nz}) != 0)
            continue;
          const cs::model::Cell next{nx, ny, nz};
          if (geometry.legal(probe, next) && geometry.ground(probe, next)) {
            seen.emplace(nx, ny, nz);
            out.push_back(next);
            break;
          }
        }
      }
    }
  }
  return out;
}

} // namespace

bool isRealmMapSkirmish(const game::Bytes &inputs) {
  return inputs.size() >= 8 &&
         std::equal(inputs.begin(), inputs.begin() + 8, "MNMMAP01");
}

game::Bytes loadRealmMapSkirmishInputs(const std::filesystem::path &install,
                                       const RealmMapRequest &request,
                                       const std::vector<SkirmishUnitSpec> &units) {
  need(!request.realm.empty() && !request.section.empty(),
       "realm map request requires realm and section");
  need(units.size() >= 2 && units.size() <= 16, "realm map skirmish actor count");
  need((request.targetWidth == 0) == (request.targetHeight == 0),
       "realm map target dimensions must both be zero or nonzero");
  if (request.targetWidth != 0)
    need(!request.crop.has_value(), "realm map cannot combine crop and target tiling");

  std::set<unsigned> uniqueSpecies;
  for (const auto &unit : units) {
    need(isOrdinaryGroundSpecies(unit.type), "unsupported species in realm map skirmish");
    need(unit.owner < 8, "realm map skirmish owner out of range");
    uniqueSpecies.insert(unit.type);
  }

  const auto realmDir = install / "Realms" / request.realm;
  const auto mapBytes = readCaseInsensitive(realmDir / (request.section + ".map"));
  const auto ttdBytes = readCaseInsensitive(realmDir / "Terrain.ttd");
  game::Bytes mpsBytes;
  bool hasMps = false;
  if (request.loadMps) {
    const auto mpsPath = realmDir / (request.section + ".mps");
    mpsBytes = readCaseInsensitive(mpsPath);
    hasMps = true;
  }

  const std::string label = request.realm + "/" + request.section;
  need(label.size() <= 256, "realm map label too long");

  unsigned flags = 0;
  if (request.crop.has_value())
    flags |= 1u;
  if (request.sealBorder)
    flags |= 2u;
  if (hasMps)
    flags |= 4u;

  game::Bytes out{'M', 'N', 'M', 'M', 'A', 'P', '0', '1'};
  putWord(out, flags);
  const scene::MapCrop crop = request.crop.value_or(scene::MapCrop{0, 0, 0, 0});
  for (unsigned v : {crop.x, crop.y, crop.width, crop.height})
    putWord(out, v);
  putWord(out, request.targetWidth);
  putWord(out, request.targetHeight);
  putWord(out, unsigned(label.size()));
  out.insert(out.end(), label.begin(), label.end());
  putWord(out, unsigned(units.size()));
  for (const auto &unit : units) {
    putWord(out, unit.type);
    putWord(out, unit.owner);
  }
  putBlob(out, readCaseInsensitive(install / "CFG/Encrypted/creature.cfg"));
  putBlob(out, readCaseInsensitive(install / "CFG/Encrypted/HTH.cfg"));
  putBlob(out, mapBytes);
  putBlob(out, ttdBytes);
  putBlob(out, mpsBytes);
  putWord(out, unsigned(uniqueSpecies.size()));
  for (unsigned type : uniqueSpecies) {
    const auto meta = speciesMetadata(type);
    need(meta.has_value(), "missing metadata for species");
    putWord(out, type);
    putBlob(out, readCaseInsensitive(install / meta->animationPath));
  }
  return out;
}

Profile decodeRealmMapSkirmishInputs(game::Bytes bytes) {
  need(isRealmMapSkirmish(bytes), "realm map skirmish input version");
  std::size_t at = 8;
  const unsigned flags = takeWord(bytes, at);
  need((flags & ~7u) == 0, "realm map unknown flags");
  const bool hasCrop = (flags & 1u) != 0;
  const bool sealBorder = (flags & 2u) != 0;
  const bool hasMps = (flags & 4u) != 0;

  scene::MapCrop crop;
  crop.x = takeWord(bytes, at);
  crop.y = takeWord(bytes, at);
  crop.width = takeWord(bytes, at);
  crop.height = takeWord(bytes, at);
  const unsigned targetWidth = takeWord(bytes, at);
  const unsigned targetHeight = takeWord(bytes, at);
  need((targetWidth == 0) == (targetHeight == 0), "realm map target dimensions");
  need(!(hasCrop && targetWidth != 0), "realm map crop and tiling conflict");

  const unsigned labelLen = takeWord(bytes, at);
  need(labelLen > 0 && labelLen <= 256 && at <= bytes.size() && labelLen <= bytes.size() - at,
       "realm map label extent");
  std::string label(reinterpret_cast<const char *>(bytes.data() + at), labelLen);
  at += labelLen;

  const unsigned unitCount = takeWord(bytes, at);
  need(unitCount >= 2 && unitCount <= 16, "realm map skirmish actor count");
  std::vector<SkirmishUnitSpec> units;
  units.reserve(unitCount);
  std::set<unsigned> expectedSpecies;
  for (unsigned i = 0; i < unitCount; ++i) {
    const unsigned type = takeWord(bytes, at);
    const unsigned owner = takeWord(bytes, at);
    need(isOrdinaryGroundSpecies(type), "realm map unsupported species");
    need(owner < 8, "realm map skirmish owner out of range");
    units.push_back({type, owner});
    expectedSpecies.insert(type);
  }

  const auto cfgBytes = takeBlob(bytes, at);
  const auto hthBytes = takeBlob(bytes, at);
  const auto mapBytes = takeBlob(bytes, at);
  const auto ttdBytes = takeBlob(bytes, at);
  const auto mpsBytes = takeBlob(bytes, at);
  need(hasMps == !mpsBytes.empty(), "realm map MPS presence mismatch");

  const unsigned speciesCount = takeWord(bytes, at);
  need(speciesCount == expectedSpecies.size() && speciesCount <= 28,
       "realm map species animation count");

  const auto cfg = unpackConfig(cfgBytes);
  const auto hth = unpackConfig(hthBytes);
  auto mapDecoded = assets::decodeMap(mapBytes);
  auto ttdDecoded = assets::decodeTerrainCatalog(ttdBytes);
  need(std::holds_alternative<assets::MapAsset>(mapDecoded) &&
           std::holds_alternative<assets::TerrainCatalog>(ttdDecoded),
       "realm map MAP/TTD decode");

  Profile p;
  p.bytes = bytes;
  p.scenario = 0;
  p.realmLabel = std::move(label);

  if (hasMps) {
    auto mpsDecoded = assets::decodeMps(mpsBytes);
    need(std::holds_alternative<assets::MpsAsset>(mpsDecoded),
         "realm map MPS decode");
    const auto &mps = std::get<assets::MpsAsset>(mpsDecoded);
    MpsPlacementSummary summary;
    for (const auto &item : mps.placements) {
      const cs::model::Cell pos{item.position[0], item.position[1], item.position[2]};
      const int rawKind = static_cast<int>(item.kind);
      if (item.kind == assets::MpsKind::friendlyWizard ||
          item.kind == assets::MpsKind::enemyWizard ||
          item.kind == assets::MpsKind::multiplayerWizard) {
        summary.wizardAnchors.push_back(pos);
      } else if (item.kind == assets::MpsKind::creature) {
        summary.creatures.push_back({pos, unsigned(std::max(0, item.parameters[0])),
                                     unsigned(std::max(0, item.parameters[1])),
                                     unsigned(std::max(0, item.parameters[2]))});
      } else if (item.kind == assets::MpsKind::artifact) {
        summary.artifacts.push_back(pos);
      } else if (rawKind == 6) {
        summary.powerPoints.push_back(pos);
      }
    }
    p.mps = std::move(summary);
  }

  std::unordered_map<unsigned, LoadedSpecies> loaded;
  for (unsigned i = 0; i < speciesCount; ++i) {
    const unsigned type = takeWord(bytes, at);
    need(expectedSpecies.count(type) == 1 && loaded.count(type) == 0,
         "realm map unexpected or duplicate species");
    auto aniDecoded = assets::decodeAnimation(takeBlob(bytes, at));
    need(std::holds_alternative<assets::Animation>(aniDecoded),
         "realm map ANI decode");
    const unsigned assetIndex = unsigned(p.native.animation.size());
    p.native.animation.push_back(std::get<assets::Animation>(std::move(aniDecoded)));
    auto sp = loadOrdinarySpeciesProfile(cfg, hth, type, assetIndex,
                                         p.native.animation.back(),
                                         p.native.defaultScalar);
    p.native.types[type] = sp.nativeType;
    p.stun[type] = sp.stun;
    p.taskCredit[type] = sp.credit;
    p.maximum = std::max(p.maximum, sp.maximumHealth);
    loaded.emplace(type, std::move(sp));
  }
  need(at == bytes.size(), "realm map trailing data");

  auto sourceMap = std::get<assets::MapAsset>(std::move(mapDecoded));
  auto catalog = std::get<assets::TerrainCatalog>(std::move(ttdDecoded));
  if (targetWidth != 0)
    sourceMap = tileMapToDimensions(sourceMap, targetWidth, targetHeight);
  auto map = hasCrop
                 ? scene::projectMapNavigation(sourceMap, catalog, crop)
                 : scene::projectFullMapNavigation(sourceMap, catalog, sealBorder);

  p.navigationSeal = std::move(map.navigationSeal);
  p.projectedObjects = map.projectedObjects;
  p.projectedReferences = map.projectedReferences;
  p.native.terrain.resize(catalog.records.size());
  p.native.terrainPropertyA0.resize(catalog.records.size());
  for (unsigned i = 0; i < catalog.records.size(); ++i) {
    std::memcpy(&p.native.terrain[i], catalog.records[i].data(), 356);
    unsigned property = 0;
    std::memcpy(&property, catalog.records[i].data() + 0xa0, 4);
    p.native.terrainPropertyA0[i] = property != 0;
  }
  p.native.maintenance.localOwner = 0;
  p.native.maintenance.drainDivisor = 1;

  const auto &firstSp = loaded.at(units.front().type);
  p.melee.base = firstSp.hth[units.front().type];
  p.melee.stunThreshold = firstSp.stun[units.front().type];

  auto &c = p.initial;
  c.world.dimensions = {int(map.geometry.width), int(map.geometry.height),
                        int(map.geometry.layers)};
  c.world.creatures.resize(unitCount);
  c.execution.resize(unitCount);
  c.bindings.assign(unitCount, cs::model::CommandBehaviorBinding::idle);
  c.generations.assign(unitCount, 1);
  c.native.cells.resize(map.geometry.cells.size());
  for (std::size_t i = 0; i < c.native.cells.size(); ++i) {
    const auto &v = map.geometry.cells[i];
    c.native.cells[i] = {v.definition, 0xffff, v.flags10, v.flags8};
  }
  for (auto &rel : c.world.relation)
    rel.fill(0);
  for (unsigned i = 0; i < 8; ++i)
    c.world.relation[i][i] = 1;

  for (unsigned i = 0; i < unitCount; ++i) {
    const auto &spec = units[i];
    const auto &sp = loaded.at(spec.type);
    auto &actor = c.world.creatures[i];
    actor.ai.slot = i;
    actor.ai.type = spec.type;
    actor.ai.kind = 1;
    actor.ai.owner = int(spec.owner);
    actor.width = unsigned(sp.nativeType.width);
    actor.height = unsigned(sp.nativeType.height);
    actor.movementKind = unsigned(sp.nativeType.movementKind);
    actor.aimXY = actor.width == 1 ? 16 : 32;
    actor.aimZ = int(actor.height) * 8;
    actor.ai.health = actor.ai.maximumHealth = sp.maximumHealth;
    actor.ai.bravery = sp.bravery;
    actor.ai.hth = sp.hth;
    actor.ai.enemyRadius = sp.enemyRadius;
    actor.ai.allyRadius = sp.allyRadius;
    actor.ai.retaliateThreshold = sp.retaliateThreshold;
    c.execution[i].actionCallback = 15;
    c.execution[i].roamRange = sp.roamRange;
    c.execution[i].roamInterval = sp.roamInterval;
  }

  // Pick a battle anchor from MPS wizard/power-point placements when available,
  // falling back to map center, and place opposing teams cleanly within one
  // connected walkable ground component so no actor spawns stranded on a cliff
  // or forest canopy.
  cs::NativeCreatureGeometry geometry(c, p.native);
  const auto dims = c.world.dimensions;
  cs::model::AutonomousCreature probe = c.world.creatures[0];
  for (const auto &actor : c.world.creatures) {
    probe.width = std::max(probe.width, actor.width);
    probe.height = std::max(probe.height, actor.height);
  }

  std::vector<cs::model::Cell> candidates;
  auto pushCandidates = [&](const std::vector<cs::model::Cell> &pts) {
    for (const auto &pt : pts) {
      const cs::model::Cell q{hasCrop ? pt.x - int(crop.x) : pt.x,
                              hasCrop ? pt.y - int(crop.y) : pt.y, pt.z};
      if (q.x >= 2 && q.x < dims.x - 2 && q.y >= 2 && q.y < dims.y - 2 &&
          q.z >= 1 && q.z < dims.z - 1) {
        candidates.push_back(q);
      }
    }
  };
  if (p.mps) {
    pushCandidates(p.mps->wizardAnchors);
    pushCandidates(p.mps->powerPoints);
  }
  candidates.push_back({dims.x / 2, dims.y / 2, std::min(3, std::max(1, dims.z - 2))});

  cs::model::Cell anchor = candidates.front();
  std::vector<cs::model::Cell> arena;
  const std::size_t minArenaCells = std::size_t(unitCount) * 4 + 8;
  for (const auto &cand : candidates) {
    auto stand = findStandNear(geometry, probe, cand, dims, 8);
    if (!stand)
      continue;
    auto comp = collectWalkableComponent(geometry, probe, *stand, dims, 10, 256);
    if (comp.size() > arena.size()) {
      anchor = *stand;
      arena = std::move(comp);
      if (arena.size() >= minArenaCells)
        break;
    }
  }
  if (arena.empty()) {
    if (auto baseStand = findStandNear(geometry, c.world.creatures[0], anchor, dims,
                                       std::max(dims.x, dims.y))) {
      anchor = *baseStand;
      arena = collectWalkableComponent(geometry, c.world.creatures[0], anchor, dims, 10, 256);
    }
  }

  std::array<unsigned, 8> ownerRank{};
  for (unsigned i = 0; i < unitCount; ++i) {
    auto &actor = c.world.creatures[i];
    const unsigned rank = ownerRank[unsigned(actor.ai.owner)]++;
    const int offsetX = (actor.ai.owner % 2 == 0) ? -2 : 2;
    const int offsetY = int(rank) * 3 - 1;
    const cs::model::Cell desired{
        std::clamp(anchor.x + offsetX, 1, std::max(1, dims.x - 2)),
        std::clamp(anchor.y + offsetY, 1, std::max(1, dims.y - 2)), anchor.z};

    std::optional<cs::model::Cell> found;
    int bestScore = 1 << 30;
    for (const auto &cell : arena) {
      if (!geometry.legal(actor, cell) || !geometry.ground(actor, cell))
        continue;
      const int dx = cell.x - desired.x;
      const int dy = cell.y - desired.y;
      const int dz = cell.z - desired.z;
      const int score = dx * dx + dy * dy + dz * dz * 16;
      if (score < bestScore) {
        bestScore = score;
        found = cell;
      }
    }
    if (!found) {
      found = findStandNear(geometry, actor, desired, dims, std::max(dims.x, dims.y));
    }
    need(found.has_value(), "realm map has no legal stand for actor");
    actor.ai.position = *found;
    actor.destination = *found;
    actor.ai.home = *found;
    c.execution[i].roamHome = *found;
    geometry.snap(actor, *found);
    geometry.reserve(actor, *found, true);
  }

  cs::prepareNativeContinuation(c, p.native);
  c.backend.assign(8 + unitCount * 31 * 4 + 6 * 4, 0);
  std::copy_n("MNMECB01", 8, c.backend.begin());
  for (unsigned i = 0; i < unitCount; ++i) {
    const auto pos = 8 + i * 31 * 4;
    const auto hp = c.world.creatures[i].ai.maximumHealth;
    for (unsigned j = 0; j < 4; ++j) {
      c.backend[pos + j] = std::uint8_t(hp >> (j * 8));
      c.backend[pos + 4 + j] = std::uint8_t(14u >> (j * 8));
      c.backend[pos + 16 + j] = 255;
    }
  }
  return p;
}

} // namespace mnm::encounter
