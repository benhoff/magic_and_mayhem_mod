#include "species.hpp"
#include "../../assets/creature_movement.hpp"
#include "../../reconstruction/motion/creature_profile.hpp"
#include "../command-session/native_geometry.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstring>
#include <fstream>
#include <set>
#include <sstream>
#include <stdexcept>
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
  need(at <= in.size() && in.size() - at >= 4, "species input word extent");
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
  need(length <= 8 * 1024 * 1024 && at <= in.size() && length <= in.size() - at,
       "species input blob extent");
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
    need(std::filesystem::exists(parent), "species asset directory missing");
    for (const auto &entry : std::filesystem::directory_iterator(parent)) {
      if (fold(entry.path().filename().string()) ==
          fold(requested.filename().string())) {
        path = entry.path();
        ++matches;
      }
    }
    need(matches == 1, "species asset case match missing or ambiguous");
  }
  const auto length = std::filesystem::file_size(path);
  need(length <= 8 * 1024 * 1024, "species asset extent");
  std::ifstream input(path, std::ios::binary);
  need(bool(input), "species asset missing");
  game::Bytes bytes(length);
  input.read(reinterpret_cast<char *>(bytes.data()), std::streamsize(length));
  need(bool(input), "species asset read");
  return bytes;
}

assets::Config unpackConfig(const game::Bytes &bytes) {
  auto packed = assets::decodePackedContainer(bytes);
  need(std::holds_alternative<assets::PackedContainer>(packed),
       "species packed CFG");
  auto decoded =
      assets::decodeConfig(std::get<assets::PackedContainer>(packed).decoded);
  need(std::holds_alternative<assets::Config>(decoded), "species CFG");
  return std::get<assets::Config>(std::move(decoded));
}

int parseInt(const std::string &text) {
  int value = 0;
  const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
  need(result.ec == std::errc{} && result.ptr == text.data() + text.size(),
       "species CFG integer");
  return value;
}

const std::string &requireField(const assets::Config &cfg,
                                const std::string &section,
                                const char *key) {
  const auto *found = cfg.find(section, key);
  need(found != nullptr, "species CFG field missing");
  return *found;
}

int optionalFieldInt(const assets::Config &cfg,
                     const std::string &section,
                     const char *key,
                     int fallback = 0) {
  const auto *found = cfg.find(section, key);
  return found ? parseInt(*found) : fallback;
}

std::array<int, 28> matrixRow(const assets::Config &hth,
                              const char *section,
                              unsigned type) {
  const std::string key =
      "Creat_" + std::string(type < 10 ? "0" : "") + std::to_string(type);
  const auto *text = hth.find(section, key);
  need(text != nullptr, "species HTH matrix row missing");
  std::istringstream stream(*text);
  std::array<int, 28> out{};
  std::string token;
  unsigned index = 0;
  while (std::getline(stream, token, ',')) {
    need(index < 28, "species HTH matrix width");
    const auto first = token.find_first_not_of(" \t");
    const auto last = token.find_last_not_of(" \t");
    need(first != std::string::npos, "species HTH matrix value");
    out[index++] = parseInt(token.substr(first, last - first + 1));
  }
  need(index == 28, "species HTH matrix width");
  return out;
}

constexpr SpeciesMetadata kSpeciesCatalog[] = {
    {0, "Wizard", "Creatures/Greek Male.ani"},
    {1, "Brownie", "Creatures/brownie.ani"},
    {2, "Centaur", "Creatures/centaur.ani"},
    {3, "Elf", "Creatures/elf.ani"},
    {4, "Griffin", "Creatures/griffin.ani"},
    {5, "Hero", "Creatures/hero.ani"},
    {6, "Phoenix", "Creatures/phoenix.ani"},
    {7, "Unicorn", "Creatures/unicorn.ani"},
    {8, "Black Dog", "Creatures/dog.ani"},
    {9, "Manticore", "Creatures/manticore.ani"},
    {10, "Redcap", "Creatures/redcap.ani"},
    {11, "Skeleton", "Creatures/skeleton.ani"},
    {12, "Vampire", "Creatures/vampire.ani"},
    {13, "Wraith", "Creatures/wraith.ani"},
    {14, "Zombie", "Creatures/zombie.ani"},
    {15, "Bat", "Creatures/bat.ani"},
    {16, "Basilisk", "Creatures/basilisk.ani"},
    {17, "Crocodile", "Creatures/crocodile.ani"},
    {18, "Dragon", "Creatures/dragon.ani"},
    {19, "Faun", "Creatures/faun.ani"},
    {20, "Champion of Law", "Creatures/Law.ani"},
    {21, "Troll", "Creatures/troll.ani"},
    {22, "Eye", "Creatures/eye.ani"},
    {23, "Champion of Chaos", "Creatures/Chaos.ani"},
    {24, "Wizard", "Creatures/wizard1.ani"},
    {25, "Wizard", "Creatures/wizard2.ani"},
    {26, "Wizard", "Creatures/wizard3.ani"},
};

} // namespace

std::optional<SpeciesMetadata> speciesMetadata(unsigned type) {
  if (type >= std::size(kSpeciesCatalog))
    return std::nullopt;
  return kSpeciesCatalog[type];
}

const char *creatureName(unsigned type) {
  if (type == 0)
    return "wizard";
  if (const auto meta = speciesMetadata(type))
    return meta->name;
  return "Creature";
}

bool isOrdinaryGroundSpecies(unsigned type) {
  return cs::isOrdinaryCombatType(type);
}

std::vector<unsigned> ordinaryGroundSpecies() {
  return {1u, 2u, 3u, 5u, 7u, 16u, 17u, 19u, 21u};
}

bool isSpeciesSkirmish(const game::Bytes &inputs) {
  return inputs.size() >= 8 &&
         std::equal(inputs.begin(), inputs.begin() + 8, "MNMSPC01");
}

LoadedSpecies loadOrdinarySpeciesProfile(const assets::Config &cfg,
                                         const assets::Config &hth,
                                         unsigned type,
                                         unsigned assetIndex,
                                         const assets::Animation &animation,
                                         unsigned defaultScalar) {
  need(isOrdinaryGroundSpecies(type), "species is not an ordinary ground combatant");
  const auto section = "CREATURE_" + std::to_string(type);
  const auto rawMovement = assets::creatureMovementConfig(cfg, type);
  const auto movement = reconstruction::normalizeCreatureMovementConfig(rawMovement);
  need(!movement.canFly &&
           (movement.width == 1 || movement.width == 2) &&
           movement.height >= 1 && movement.height <= 5 &&
           movement.swimming >= 1 && movement.swimming <= 3,
       "species movement profile outside ordinary ground domain");
  const auto maxHealth = unsigned(parseInt(requireField(cfg, section, "Health")));
  need(maxHealth > 0 && maxHealth <= 100000, "species health limit");
  need(requireField(cfg, section, "IsPhysical") == "TRUE" &&
           requireField(cfg, section, "IsUndead") == "FALSE" &&
           parseInt(requireField(cfg, section, "FireRate")) == 0,
       "species physical melee profile mismatch");

  LoadedSpecies out;
  out.type = type;
  out.maximumHealth = maxHealth;
  out.bravery = parseInt(requireField(cfg, section, "Bravery"));
  out.roamRange = parseInt(requireField(cfg, section, "WanderDist"));
  out.roamInterval = parseInt(requireField(cfg, section, "WanderDelay"));

  auto &nt = out.nativeType;
  nt.bodyAsset = assetIndex;
  nt.regularOverlayAsset = assetIndex;
  nt.meleeOverlayAsset = assetIndex;
  nt.width = movement.width;
  nt.height = movement.height;
  nt.movementKind = movement.swimming;
  nt.periodicResistance = unsigned(optionalFieldInt(cfg, section, "ImmuneSystem", 0));
  nt.scalar.type_10 = movement.acceleration;
  // Pinned original initial slope coefficient at 0x5e15f0 (float bits).
  const unsigned slopeBits = 0x3f781062u;
  std::memcpy(&nt.scalar.slope_global, &slopeBits, 4);
  nt.scalar.type_d8 = reconstruction::groundMovementSamples(animation);
  nt.scalar.type_3c = reconstruction::groundMovementMaximum(nt.scalar.type_d8);
  nt.scalar.default_scalar = defaultScalar;
  nt.routeCostFactor = std::max(1, int(nt.scalar.type_3c));

  out.sight.range = parseInt(requireField(cfg, section, "ViewRange"));
  out.sight.aimXY = movement.width == 1 ? 16 : 32;
  out.sight.aimZ = int(movement.height) * 8;
  {
    std::istringstream offsetsStream(requireField(cfg, section, "LRCOffsets"));
    std::string token;
    unsigned count = 0;
    while (std::getline(offsetsStream, token, ',')) {
      need(count < 24, "species sight offset extent");
      const auto first = token.find_first_not_of(" \t");
      const auto last = token.find_last_not_of(" \t");
      need(first != std::string::npos, "species sight offset value");
      const int val = parseInt(token.substr(first, last - first + 1));
      auto &offset = out.sight.offsets[count / 3];
      if (count % 3 == 0)
        offset.x = val;
      else if (count % 3 == 1)
        offset.y = val;
      else
        offset.z = val;
      ++count;
    }
    need(count == 24, "species sight offset count");
  }

  out.hth = matrixRow(hth, "HTH_Matrix", type);
  out.stun = matrixRow(hth, "Stun_Matrix", type);
  out.enemyRadius = matrixRow(hth, "FearHate_Matrix", type);
  out.allyRadius = matrixRow(hth, "Assist_Matrix", type);
  out.retaliateThreshold = matrixRow(hth, "Evasion_Matrix", type);

  out.credit.kind = 1;
  out.credit.capacity = maxHealth;
  out.credit.flag58 = 1;
  const auto lrc = matrixRow(hth, "LRC_Matrix", type);
  for (unsigned i = 0; i < 28; ++i) {
    out.credit.first[i] = unsigned(lrc[i]);
    out.credit.second[i] = unsigned(out.hth[i]);
  }
  return out;
}

game::Bytes loadSpeciesSkirmishInputs(const std::filesystem::path &install,
                                      scene::MapCrop crop,
                                      const std::vector<SkirmishUnitSpec> &units) {
  need(units.size() >= 2 && units.size() <= 16, "species skirmish actor count");
  std::set<unsigned> uniqueSpecies;
  for (const auto &unit : units) {
    need(isOrdinaryGroundSpecies(unit.type), "unsupported species in skirmish");
    need(unit.owner < 8, "species skirmish owner out of range");
    uniqueSpecies.insert(unit.type);
  }
  game::Bytes out{'M', 'N', 'M', 'S', 'P', 'C', '0', '1'};
  for (unsigned v : {crop.x, crop.y, crop.width, crop.height})
    putWord(out, v);
  putWord(out, unsigned(units.size()));
  for (const auto &unit : units) {
    putWord(out, unit.type);
    putWord(out, unit.owner);
  }
  for (const char *rel :
       {"CFG/Encrypted/creature.cfg", "CFG/Encrypted/HTH.cfg",
        "Realms/Celtic/Plains/CPsec01.map", "Realms/Celtic/Plains/Terrain.ttd"}) {
    putBlob(out, readCaseInsensitive(install / rel));
  }
  putWord(out, unsigned(uniqueSpecies.size()));
  for (unsigned type : uniqueSpecies) {
    const auto meta = speciesMetadata(type);
    need(meta.has_value(), "missing metadata for species");
    putWord(out, type);
    putBlob(out, readCaseInsensitive(install / meta->animationPath));
  }
  return out;
}

Profile decodeSpeciesSkirmishInputs(game::Bytes bytes) {
  need(isSpeciesSkirmish(bytes), "species skirmish input version");
  std::size_t at = 8;
  scene::MapCrop crop;
  crop.x = takeWord(bytes, at);
  crop.y = takeWord(bytes, at);
  crop.width = takeWord(bytes, at);
  crop.height = takeWord(bytes, at);
  const unsigned unitCount = takeWord(bytes, at);
  need(unitCount >= 2 && unitCount <= 16, "species skirmish actor count");
  std::vector<SkirmishUnitSpec> units;
  units.reserve(unitCount);
  std::set<unsigned> expectedSpecies;
  for (unsigned i = 0; i < unitCount; ++i) {
    const unsigned type = takeWord(bytes, at);
    const unsigned owner = takeWord(bytes, at);
    need(isOrdinaryGroundSpecies(type), "species skirmish unsupported type");
    need(owner < 8, "species skirmish owner out of range");
    units.push_back({type, owner});
    expectedSpecies.insert(type);
  }
  const auto cfgBytes = takeBlob(bytes, at);
  const auto hthBytes = takeBlob(bytes, at);
  const auto mapBytes = takeBlob(bytes, at);
  const auto ttdBytes = takeBlob(bytes, at);
  const unsigned speciesCount = takeWord(bytes, at);
  need(speciesCount == expectedSpecies.size() && speciesCount <= 28,
       "species skirmish animation count");

  const auto cfg = unpackConfig(cfgBytes);
  const auto hth = unpackConfig(hthBytes);
  auto mapDecoded = assets::decodeMap(mapBytes);
  auto ttdDecoded = assets::decodeTerrainCatalog(ttdBytes);
  need(std::holds_alternative<assets::MapAsset>(mapDecoded) &&
           std::holds_alternative<assets::TerrainCatalog>(ttdDecoded),
       "species skirmish MAP/TTD decode");

  Profile p;
  p.bytes = bytes;
  p.scenario = 0;

  std::unordered_map<unsigned, LoadedSpecies> loaded;
  for (unsigned i = 0; i < speciesCount; ++i) {
    const unsigned type = takeWord(bytes, at);
    need(expectedSpecies.count(type) == 1 && loaded.count(type) == 0,
         "species skirmish unexpected or duplicate species");
    auto aniDecoded = assets::decodeAnimation(takeBlob(bytes, at));
    need(std::holds_alternative<assets::Animation>(aniDecoded),
         "species skirmish ANI decode");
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
  need(at == bytes.size(), "species skirmish trailing data");

  auto catalog = std::get<assets::TerrainCatalog>(std::move(ttdDecoded));
  auto map = scene::projectMapNavigation(
      std::get<assets::MapAsset>(mapDecoded), catalog, crop);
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
  for (unsigned i = 0; i < c.native.cells.size(); ++i) {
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

  // Place each actor on a legal ground stand for its exact footprint, keeping
  // teams separated so melee combat begins promptly without overlapping cells.
  cs::NativeCreatureGeometry geometry(c, p.native);
  std::array<unsigned, 8> ownerRank{};
  const int dimX = c.world.dimensions.x;
  const int dimY = c.world.dimensions.y;
  const int midX = dimX / 2;
  const int spreadX = std::clamp(dimX / 6, 2, 3);
  for (unsigned i = 0; i < unitCount; ++i) {
    auto &actor = c.world.creatures[i];
    const unsigned rank = ownerRank[unsigned(actor.ai.owner)]++;
    const int targetX = (actor.ai.owner % 2 == 0)
                            ? std::max(1, midX - spreadX)
                            : std::min(dimX - 2, midX + spreadX);
    const int targetY = std::clamp(2 + int(rank) * 3, 1, std::max(1, dimY - 2));
    const auto stands = geometry.initialStands(i);
    bool chosen = false;
    long bestScore = 0;
    cs::model::Cell bestCell{};
    for (const auto &q : stands) {
      if (!geometry.legal(actor, q) || !geometry.ground(actor, q))
        continue;
      const long dx = long(q.x) - targetX;
      const long dy = long(q.y) - targetY;
      const long dz = long(q.z) - 3;
      const long score = dx * dx + dy * dy + 20 * dz * dz;
      if (!chosen || score < bestScore) {
        chosen = true;
        bestScore = score;
        bestCell = q;
      }
    }
    need(chosen, "species skirmish crop has no legal stand for actor");
    actor.ai.position = bestCell;
    actor.destination = bestCell;
    actor.ai.home = bestCell;
    c.execution[i].roamHome = bestCell;
    geometry.snap(actor, bestCell);
    geometry.reserve(actor, bestCell, true);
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
