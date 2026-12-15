#include "realm_battle.hpp"
#include "region_stitch.hpp"
#include "species.hpp"
#include "spell_catalog.hpp"
#include "../../assets/dat.hpp"
#include "../../assets/effect_animation_catalog.hpp"
#include "../../assets/mps.hpp"
#include "../../assets/wizard.hpp"
#include "../../reconstruction/motion/creature_profile.hpp"
#include "../../reconstruction/rendering/effect_animation_selection.hpp"
#include "../command-session/native_geometry.hpp"
#include "../command-session/native_owner_planner.hpp"
#include "../command-session/native_owner_sources.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstring>
#include <fstream>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>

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
  need(at <= in.size() && in.size() - at >= 4, "realm battle input word extent");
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
       "realm battle input blob extent");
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
    need(std::filesystem::exists(parent), "realm battle asset directory missing");
    for (const auto &entry : std::filesystem::directory_iterator(parent)) {
      if (fold(entry.path().filename().string()) ==
          fold(requested.filename().string())) {
        path = entry.path();
        ++matches;
      }
    }
    need(matches == 1, "realm battle asset case match missing or ambiguous");
  }
  const auto length = std::filesystem::file_size(path);
  need(length <= 8 * 1024 * 1024, "realm battle asset extent");
  std::ifstream input(path, std::ios::binary);
  need(bool(input), "realm battle asset missing");
  game::Bytes bytes(length);
  input.read(reinterpret_cast<char *>(bytes.data()), std::streamsize(length));
  need(bool(input), "realm battle asset read");
  return bytes;
}

assets::Config unpackConfig(const game::Bytes &bytes) {
  auto packed = assets::decodePackedContainer(bytes);
  need(std::holds_alternative<assets::PackedContainer>(packed),
       "realm battle packed CFG");
  auto decoded =
      assets::decodeConfig(std::get<assets::PackedContainer>(packed).decoded);
  need(std::holds_alternative<assets::Config>(decoded), "realm battle CFG");
  return std::get<assets::Config>(std::move(decoded));
}

int parseInt(const std::string &text) {
  int value = 0;
  const auto result =
      std::from_chars(text.data(), text.data() + text.size(), value);
  need(result.ec == std::errc{} && result.ptr == text.data() + text.size(),
       "realm battle numeric config");
  return value;
}

int configInt(const assets::Config &cfg, const std::string &section,
              const char *key, int fallback = 0) {
  const auto *found = cfg.find(section, key);
  return found ? parseInt(*found) : fallback;
}

std::array<int, 28> matrixRow(const assets::Config &hth, const char *section,
                              unsigned type) {
  const auto *text =
      hth.find(section, "Creat_" + std::string(type < 10 ? "0" : "") +
                            std::to_string(type));
  need(text != nullptr, "realm battle combat matrix row");
  std::istringstream in(*text);
  std::array<int, 28> out{};
  std::string token;
  unsigned i = 0;
  while (std::getline(in, token, ',')) {
    need(i < 28, "realm battle matrix width");
    const auto first = token.find_first_not_of(" \t");
    const auto last = token.find_last_not_of(" \t");
    need(first != std::string::npos, "realm battle matrix value");
    out[i++] = parseInt(token.substr(first, last - first + 1));
  }
  need(i == 28, "realm battle matrix width");
  return out;
}

void parseMuzzleOffsets(const assets::Config &cfg, unsigned mtype,
                        std::array<cs::model::Cell, 8> &out) {
  const auto *text = cfg.find("CREATURE_" + std::to_string(mtype), "LRCOffsets");
  need(text != nullptr, "realm battle muzzle definition");
  std::istringstream values(*text);
  std::string token;
  unsigned n = 0;
  while (std::getline(values, token, ',')) {
    need(n < 24, "realm battle muzzle extent");
    const auto first = token.find_first_not_of(" \t");
    const auto last = token.find_last_not_of(" \t");
    need(first != std::string::npos, "realm battle muzzle value");
    const int val = parseInt(token.substr(first, last - first + 1));
    need(val >= -128 && val <= 128, "realm battle muzzle bound");
    if (n % 3 == 0)
      out[n / 3].x = val;
    else if (n % 3 == 1)
      out[n / 3].y = val;
    else
      out[n / 3].z = val;
    ++n;
  }
  need(n == 24, "realm battle muzzle count");
}

cs::model::BrainInferenceModel decodeOwnerModel(const game::Bytes &datBytes,
                                                unsigned kind) {
  auto result = assets::decodeBrainDat(datBytes);
  need(std::holds_alternative<assets::BrainDat>(result),
       "realm battle Brain.dat decode");
  const auto &models = std::get<assets::BrainDat>(result).models;
  const auto found = std::find_if(models.begin(), models.end(),
                                  [kind](const auto &v) { return v.key == kind; });
  need(found != models.end(), "realm battle owner planner model missing");
  cs::model::BrainInferenceModel model;
  model.key = found->key;
  model.dimension = found->dimension;
  auto asFloat = [](unsigned bits) {
    float f = 0.0f;
    std::memcpy(&f, &bits, 4);
    return f;
  };
  for (const auto &layer : found->layers) {
    cs::model::BrainInferenceLayer out;
    out.observations = asFloat(layer.scalarBits);
    out.outside = asFloat(layer.tailBits);
    for (const auto &node : layer.nodes) {
      std::array<float, 12> values{};
      for (unsigned i = 0; i < 12; ++i)
        values[i] = asFloat(node[i]);
      out.nodes.push_back(values);
    }
    for (unsigned v : layer.matrix)
      out.matrix.push_back(asFloat(v));
    model.layers.push_back(std::move(out));
  }
  return model;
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

void applySpeciesToActor(cs::Continuation &c, unsigned slot, int owner,
                         const LoadedSpecies &sp) {
  applyLoadedSpeciesToActor(c, slot, owner, sp);
}

} // namespace

bool isRealmBattle(const game::Bytes &inputs) {
  return inputs.size() >= 8 &&
         std::equal(inputs.begin(), inputs.begin() + 8, "MNMBAT01");
}

namespace {
bool hasCaseInsensitiveFile(const std::filesystem::path &requested) {
  if (std::filesystem::exists(requested))
    return true;
  const auto parent = requested.parent_path();
  if (!std::filesystem::exists(parent))
    return false;
  auto fold = [](std::string text) {
    for (auto &ch : text)
      if (ch >= 'A' && ch <= 'Z')
        ch = char(ch - 'A' + 'a');
    return text;
  };
  const std::string target = fold(requested.filename().string());
  unsigned matches = 0;
  for (const auto &entry : std::filesystem::directory_iterator(parent)) {
    if (fold(entry.path().filename().string()) == target)
      ++matches;
  }
  return matches == 1;
}
} // namespace

CampaignWizardPaths resolveCampaignWizardPaths(const std::filesystem::path &installRoot,
                                               const std::string &realm,
                                               unsigned regionId) {
  auto lower = [](std::string s) {
    for (char &c : s)
      if (c >= 'A' && c <= 'Z')
        c = char(c - 'A' + 'a');
    return s;
  };
  const std::string rlow = lower(realm);
  CampaignWizardPaths out;
  if (rlow == "greek" && hasCaseInsensitiveFile(installRoot / "Wizards/_startGREEK.wzd"))
    out.playerWizardPath = "Wizards/_startGREEK.wzd";
  else if (rlow == "medieval" && hasCaseInsensitiveFile(installRoot / "Wizards/_startMEDIEVAL.wzd"))
    out.playerWizardPath = "Wizards/_startMEDIEVAL.wzd";
  else if (hasCaseInsensitiveFile(installRoot / "Wizards/_start.wzd"))
    out.playerWizardPath = "Wizards/_start.wzd";
  else
    out.playerWizardPath = "Wizards/Greek41.wzd";

  const std::string bossRel =
      "Wizards/" + realm + std::to_string(regionId) + "1.wzd";
  if (hasCaseInsensitiveFile(installRoot / bossRel))
    out.enemyWizardPath = bossRel;
  else
    out.enemyWizardPath = "Wizards/Greek41.wzd";
  return out;
}

game::Bytes loadRealmBattleInputs(const std::filesystem::path &install,
                                  const RealmBattleRequest &request) {
  const bool stitchedRegion = request.regionId.has_value();
  need(!request.realm.empty(), "realm battle request requires realm");
  if (!stitchedRegion)
    need(!request.section.empty(), "realm battle request requires section");
  std::vector<unsigned> roster =
      request.summonRoster.empty() ? ordinaryGroundSpecies() : request.summonRoster;
  std::set<unsigned> uniqueRoster;
  for (unsigned sp : roster) {
    need(isSupportedSpecies(sp), "unsupported species in realm battle roster");
    uniqueRoster.insert(sp);
  }
  need(!uniqueRoster.empty() && uniqueRoster.size() <= 23,
       "realm battle summon roster count");
  roster.assign(uniqueRoster.begin(), uniqueRoster.end());

  std::vector<SkirmishUnitSpec> guards = request.initialGuards;
  if (guards.empty()) {
    guards.push_back({roster.front(), 0});
    guards.push_back({roster.back(), 1});
  }
  bool hasAiGuard = false;
  for (const auto &g : guards) {
    need(uniqueRoster.count(g.type) == 1,
         "realm battle initial guard species must be in summon roster");
    need(g.owner < 2, "realm battle guard owner must be 0 or 1");
    if (g.owner == 1)
      hasAiGuard = true;
  }
  need(hasAiGuard, "realm battle requires at least one AI owner-1 guard");
  need(request.poolCapacity >= 2 + guards.size() + 1 &&
           request.poolCapacity <= 32,
       "realm battle pool capacity out of range");
  need(request.startingMana <= 10000, "realm battle starting mana bound");

  const std::string label =
      stitchedRegion
          ? (request.realm + "/REGION" + std::to_string(*request.regionId))
          : (request.realm + "/" + request.section);
  need(label.size() <= 256, "realm battle label too long");

  const auto cfgBytes = readCaseInsensitive(install / "CFG/Encrypted/creature.cfg");
  const auto hthBytes = readCaseInsensitive(install / "CFG/Encrypted/HTH.cfg");
  const auto spellsBytes = readCaseInsensitive(install / "CFG/Encrypted/spells.cfg");
  const auto effectAniCfgBytes =
      readCaseInsensitive(install / "CFG/Encrypted/effectani.cfg");
  const bool hasWizardProfiles = !request.playerWizardPath.empty() ||
                                 !request.enemyWizardPath.empty() ||
                                 request.useAuthenticEnemySpellbook;
  const std::string playerWzdRel =
      request.playerWizardPath.empty() ? "Wizards/Greek41.wzd" : request.playerWizardPath;
  const std::string enemyWzdRel =
      request.enemyWizardPath.empty() ? "Wizards/Greek41.wzd" : request.enemyWizardPath;
  const auto wzdBytes = readCaseInsensitive(install / playerWzdRel);
  const auto enemyWzdBytes =
      hasWizardProfiles ? readCaseInsensitive(install / enemyWzdRel) : game::Bytes{};
  const auto wizardAniBytes =
      readCaseInsensitive(install / "Creatures/Greek Male.ani");
  const auto brainDatBytes = readCaseInsensitive(install / "AI/Brain.dat");
  game::Bytes mapBytes;
  game::Bytes ttdBytes;
  game::Bytes mpsBytes;
  std::optional<LoadedRegionBundle> stitchedBundle;
  if (stitchedRegion) {
    stitchedBundle = loadInstalledRegionBundle(install, request.realm,
                                               *request.regionId, false);
    ttdBytes = stitchedBundle->ttdBytes;
  } else {
    const auto realmDir = install / "Realms" / request.realm;
    mapBytes = readCaseInsensitive(realmDir / (request.section + ".map"));
    ttdBytes = readCaseInsensitive(realmDir / "Terrain.ttd");
    mpsBytes = readCaseInsensitive(realmDir / (request.section + ".mps"));
  }

  const auto recipes =
      assets::readEffectAnimationRecipes(unpackConfig(effectAniCfgBytes));
  need(recipes.fileCount >= 1 && recipes.fileCount <= 64,
       "realm battle effect animation count");

  unsigned flags = 0;
  if (request.humanPlayer)
    flags |= 1u;
  if (request.powerPointsOnly)
    flags |= 2u;
  if (request.sealBorder)
    flags |= 4u;
  if (request.enableFullSpellbook)
    flags |= 8u;
  if (request.enableStrategicAI)
    flags |= 16u;
  const bool hasPlayerLoadout =
      request.playerTalismanAssignments.has_value() || request.playerControlLimit > 0;
  if (hasPlayerLoadout)
    flags |= 32u;
  if (stitchedRegion)
    flags |= 64u;
  if (hasWizardProfiles)
    flags |= 128u;

  game::Bytes out{'M', 'N', 'M', 'B', 'A', 'T', '0', '1'};
  putWord(out, flags);
  putWord(out, request.poolCapacity);
  putWord(out, request.startingMana);
  putWord(out, unsigned(label.size()));
  out.insert(out.end(), label.begin(), label.end());
  putWord(out, unsigned(roster.size()));
  for (unsigned sp : roster)
    putWord(out, sp);
  putWord(out, unsigned(guards.size()));
  for (const auto &g : guards) {
    putWord(out, g.type);
    putWord(out, g.owner);
  }
  putBlob(out, cfgBytes);
  putBlob(out, hthBytes);
  putBlob(out, spellsBytes);
  putBlob(out, effectAniCfgBytes);
  putBlob(out, wzdBytes);
  putBlob(out, wizardAniBytes);
  putBlob(out, brainDatBytes);
  putBlob(out, mapBytes);
  putBlob(out, ttdBytes);
  putBlob(out, mpsBytes);
  putWord(out, recipes.fileCount);
  for (unsigned i = 0; i < recipes.fileCount; ++i) {
    putBlob(out, readCaseInsensitive(install /
                                     ("Sprites/EFFECTS" + std::to_string(i) + ".ani")));
  }
  for (unsigned sp : roster) {
    const auto meta = speciesMetadata(sp);
    need(meta.has_value(), "realm battle missing species metadata");
    putWord(out, sp);
    putBlob(out, readCaseInsensitive(install / meta->animationPath));
  }
  if (request.enableFullSpellbook || request.enableStrategicAI) {
    putBlob(out, readCaseInsensitive(install / "CFG/Encrypted/chaos.cfg"));
    putBlob(out, readCaseInsensitive(install / "CFG/Encrypted/mitems.cfg"));
    putWord(out, request.defaultCastWindup);
    for (unsigned a = 0; a < 3; ++a)
      putWord(out, request.talismans[a]);
    putWord(out, unsigned(request.extraSpells.size()));
    for (unsigned sp : request.extraSpells)
      putWord(out, sp);
    putWord(out, unsigned(request.grantIngredients.size()));
    for (unsigned item : request.grantIngredients)
      putWord(out, item);
  }
  if (hasPlayerLoadout) {
    putWord(out, request.playerControlLimit);
    putWord(out, request.playerTalismanAssignments.has_value() ? 1u : 0u);
    if (request.playerTalismanAssignments) {
      for (int ing : *request.playerTalismanAssignments) {
        need(ing >= -1 && ing < 21, "realm battle talisman assignment out of range");
        putWord(out, unsigned(ing + 1));
      }
    }
  }
  if (stitchedRegion) {
    putWord(out, *request.regionId);
    putWord(out, request.regionSeed);
    putWord(out, stitchedBundle->waterLevel);
    putBlob(out, stitchedBundle->realmCfgBytes);
    putWord(out, unsigned(stitchedBundle->sectionMapBytes.size()));
    for (const auto &[secId, secMap] : stitchedBundle->sectionMapBytes) {
      putWord(out, secId);
      putBlob(out, secMap);
      const auto mit = stitchedBundle->sectionMpsBytes.find(secId);
      putBlob(out, mit != stitchedBundle->sectionMpsBytes.end() ? mit->second : game::Bytes{});
    }
  }
  if (hasWizardProfiles) {
    const unsigned profileFlags = request.useAuthenticEnemySpellbook ? 1u : 0u;
    putWord(out, profileFlags);
    putBlob(out, enemyWzdBytes);
  }
  return out;
}

Profile decodeRealmBattleInputs(game::Bytes bytes) {
  need(isRealmBattle(bytes), "realm battle input version");
  std::size_t at = 8;
  const unsigned flags = takeWord(bytes, at);
  need((flags & ~255u) == 0, "realm battle unknown flags");
  const bool humanPlayer = (flags & 1u) != 0;
  const bool powerPointsOnly = (flags & 2u) != 0;
  const bool sealBorder = (flags & 4u) != 0;
  const bool enableFullSpellbook = (flags & 8u) != 0;
  const bool enableStrategicAI = (flags & 16u) != 0;
  const bool hasPlayerLoadout = (flags & 32u) != 0;
  const bool stitchedRegion = (flags & 64u) != 0;
  const bool hasWizardProfiles = (flags & 128u) != 0;

  const unsigned poolCapacity = takeWord(bytes, at);
  const unsigned startingMana = takeWord(bytes, at);
  need(startingMana <= 10000, "realm battle starting mana bound");

  const unsigned labelLen = takeWord(bytes, at);
  need(labelLen > 0 && labelLen <= 256 && at <= bytes.size() &&
           labelLen <= bytes.size() - at,
       "realm battle label extent");
  std::string label(reinterpret_cast<const char *>(bytes.data() + at), labelLen);
  at += labelLen;

  const unsigned rosterCount = takeWord(bytes, at);
  need(rosterCount >= 1 && rosterCount <= 23, "realm battle roster count");
  std::vector<unsigned> roster;
  roster.reserve(rosterCount);
  std::set<unsigned> rosterSet;
  for (unsigned i = 0; i < rosterCount; ++i) {
    const unsigned sp = takeWord(bytes, at);
    need(isSupportedSpecies(sp) && rosterSet.insert(sp).second,
         "realm battle roster species invalid or duplicate");
    roster.push_back(sp);
  }

  const unsigned guardCount = takeWord(bytes, at);
  need(guardCount >= 1 && guardCount <= 16 &&
           poolCapacity >= 2 + guardCount + 1 && poolCapacity <= 32,
       "realm battle guard/pool capacity mismatch");
  std::vector<SkirmishUnitSpec> guards;
  guards.reserve(guardCount);
  std::optional<unsigned> aiGuardSlot;
  for (unsigned i = 0; i < guardCount; ++i) {
    const unsigned type = takeWord(bytes, at);
    const unsigned owner = takeWord(bytes, at);
    need(rosterSet.count(type) == 1 && owner < 2,
         "realm battle guard spec invalid");
    if (owner == 1 && !aiGuardSlot)
      aiGuardSlot = 2u + i;
    guards.push_back({type, owner});
  }
  need(aiGuardSlot.has_value(), "realm battle requires an owner-1 AI guard");

  const auto cfgBytes = takeBlob(bytes, at);
  const auto hthBytes = takeBlob(bytes, at);
  const auto spellsBytes = takeBlob(bytes, at);
  const auto effectAniCfgBytes = takeBlob(bytes, at);
  const auto wzdBytes = takeBlob(bytes, at);
  const auto wizardAniBytes = takeBlob(bytes, at);
  const auto brainDatBytes = takeBlob(bytes, at);
  const auto mapBytes = takeBlob(bytes, at);
  const auto ttdBytes = takeBlob(bytes, at);
  const auto mpsBytes = takeBlob(bytes, at);

  const auto cfg = unpackConfig(cfgBytes);
  const auto hth = unpackConfig(hthBytes);
  const auto spells = unpackConfig(spellsBytes);
  const auto recipes =
      assets::readEffectAnimationRecipes(unpackConfig(effectAniCfgBytes));
  auto wizardResult = assets::decodeWizard(wzdBytes);
  need(std::holds_alternative<assets::WizardDefinition>(wizardResult),
       "realm battle WZD decode");
  const auto wizardDef =
      std::get<assets::WizardDefinition>(std::move(wizardResult));
  auto wizardAniDecoded = assets::decodeAnimation(wizardAniBytes);
  need(std::holds_alternative<assets::Animation>(wizardAniDecoded),
       "realm battle wizard ANI decode");
  auto brainModel = decodeOwnerModel(brainDatBytes, 6);
  auto ttdDecoded = assets::decodeTerrainCatalog(ttdBytes);
  need(std::holds_alternative<assets::TerrainCatalog>(ttdDecoded),
       "realm battle TTD decode");
  auto catalog = std::get<assets::TerrainCatalog>(std::move(ttdDecoded));
  assets::MapAsset sourceMap;
  assets::MpsAsset mps;
  if (!stitchedRegion) {
    auto mapDecoded = assets::decodeMap(mapBytes);
    auto mpsDecoded = assets::decodeMps(mpsBytes);
    need(std::holds_alternative<assets::MapAsset>(mapDecoded) &&
             std::holds_alternative<assets::MpsAsset>(mpsDecoded),
         "realm battle MAP/MPS decode");
    sourceMap = std::get<assets::MapAsset>(std::move(mapDecoded));
    mps = std::get<assets::MpsAsset>(std::move(mpsDecoded));
  } else {
    need(mapBytes.empty() && mpsBytes.empty(),
         "stitched realm battle must leave single-section MAP/MPS empty");
  }

  const unsigned effectCount = takeWord(bytes, at);
  need(effectCount == recipes.fileCount && effectCount <= 64,
       "realm battle effect ANI count");

  Profile p;
  p.bytes = bytes;
  p.scenario = 10;
  p.realmLabel = std::move(label);
  p.powerPointsOnly = powerPointsOnly;

  // Animation table: [0] wizard, [1..effectCount] effects, [1+effectCount..] species.
  p.native.animation.push_back(
      std::get<assets::Animation>(std::move(wizardAniDecoded)));
  const unsigned firstEffect = 1u;
  for (unsigned i = 0; i < effectCount; ++i) {
    auto ani = assets::decodeAnimation(takeBlob(bytes, at));
    need(std::holds_alternative<assets::Animation>(ani),
         "realm battle effect ANI decode");
    p.native.animation.push_back(std::get<assets::Animation>(std::move(ani)));
  }

  for (unsigned i = 0; i < rosterCount; ++i) {
    const unsigned spType = takeWord(bytes, at);
    need(spType == roster[i], "realm battle species ANI order mismatch");
    auto ani = assets::decodeAnimation(takeBlob(bytes, at));
    need(std::holds_alternative<assets::Animation>(ani),
         "realm battle species ANI decode");
    const unsigned assetIndex = unsigned(p.native.animation.size());
    p.native.animation.push_back(std::get<assets::Animation>(std::move(ani)));
    auto loaded = loadSpeciesProfile(cfg, hth, spType, assetIndex,
                                     p.native.animation.back(),
                                     p.native.defaultScalar);
    p.native.types[spType] = loaded.nativeType;
    p.stun[spType] = loaded.stun;
    p.taskCredit[spType] = loaded.credit;
    p.maximum = std::max(p.maximum, loaded.maximumHealth);
    p.dynamicSpecies.emplace(spType, std::move(loaded));
  }
  std::optional<assets::Config> chaosCfg, mitemsCfg;
  unsigned defaultCastWindup = 0;
  std::array<unsigned, 3> talismans{{4u, 4u, 4u}};
  std::vector<unsigned> extraSpells, grantIngredients;
  std::optional<std::array<int, 63>> playerTalismanAssignments;
  unsigned playerControlLimit = 0;
  if (enableFullSpellbook || enableStrategicAI) {
    chaosCfg = unpackConfig(takeBlob(bytes, at));
    mitemsCfg = unpackConfig(takeBlob(bytes, at));
    defaultCastWindup = takeWord(bytes, at);
    need(defaultCastWindup <= 1000, "realm battle cast windup bound");
    for (unsigned a = 0; a < 3; ++a) {
      talismans[a] = takeWord(bytes, at);
      need(talismans[a] <= 21, "realm battle talisman count bound");
    }
    const unsigned extraCount = takeWord(bytes, at);
    need(extraCount <= 104, "realm battle extra spell count bound");
    extraSpells.reserve(extraCount);
    for (unsigned i = 0; i < extraCount; ++i) {
      const unsigned sp = takeWord(bytes, at);
      need(sp < 104 && cs::isCatalogSpell(sp), "realm battle extra spell id");
      extraSpells.push_back(sp);
    }
    const unsigned grantCount = takeWord(bytes, at);
    need(grantCount <= 64, "realm battle grant ingredient count bound");
    grantIngredients.reserve(grantCount);
    for (unsigned i = 0; i < grantCount; ++i) {
      const unsigned item = takeWord(bytes, at);
      need(item < 21, "realm battle grant ingredient id");
      grantIngredients.push_back(item);
    }
  }
  if (hasPlayerLoadout) {
    playerControlLimit = takeWord(bytes, at);
    need(playerControlLimit <= 32, "realm battle player control limit bound");
    const unsigned hasAssignments = takeWord(bytes, at);
    need(hasAssignments <= 1, "realm battle talisman assignment flag");
    if (hasAssignments) {
      std::array<int, 63> assign{};
      for (unsigned i = 0; i < 63; ++i) {
        const unsigned encoded = takeWord(bytes, at);
        need(encoded <= 21, "realm battle talisman assignment value");
        assign[i] = int(encoded) - 1;
      }
      playerTalismanAssignments = assign;
    }
  }
  if (stitchedRegion) {
    const unsigned regionId = takeWord(bytes, at);
    const unsigned regionSeed = takeWord(bytes, at);
    const unsigned waterLevel = takeWord(bytes, at);
    need(waterLevel <= 32, "realm battle water level bound");
    const auto realmCfgBlob = takeBlob(bytes, at);
    const unsigned secCount = takeWord(bytes, at);
    need(secCount >= 1 && secCount <= 64, "realm battle stitched section count");
    std::map<unsigned, game::Bytes> secMaps;
    std::map<unsigned, game::Bytes> secMps;
    for (unsigned i = 0; i < secCount; ++i) {
      const unsigned secId = takeWord(bytes, at);
      need(secId <= 99 && !secMaps.count(secId),
           "realm battle stitched section id invalid or duplicate");
      secMaps.emplace(secId, takeBlob(bytes, at));
      secMps.emplace(secId, takeBlob(bytes, at));
    }
    const auto recipesRes = assets::decodeRegionRecipes(realmCfgBlob);
    need(std::holds_alternative<std::vector<assets::RegionRecipe>>(recipesRes),
         "realm battle stitched region recipe decode");
    const assets::RegionRecipe *matchedRecipe = nullptr;
    for (const auto &rec : std::get<std::vector<assets::RegionRecipe>>(recipesRes)) {
      if (rec.id == regionId) {
        matchedRecipe = &rec;
        break;
      }
    }
    need(matchedRecipe != nullptr, "realm battle stitched region ID missing");
    const auto sectionAssets = decodeRegionSectionAssets(secMaps, secMps);
    auto stitched = stitchCampaignRegion(*matchedRecipe, sectionAssets, catalog,
                                         regionSeed, waterLevel);
    sourceMap = std::move(stitched.map);
    mps = std::move(stitched.mps);
    p.waterLevel = stitched.waterLevel;
    p.regionPlan = std::move(stitched.plan);
  }
  assets::WizardDefinition enemyWizardDef = wizardDef;
  bool useAuthenticEnemySpellbook = false;
  if (hasWizardProfiles) {
    const unsigned profileFlags = takeWord(bytes, at);
    need((profileFlags & ~1u) == 0, "realm battle wizard profile flags");
    useAuthenticEnemySpellbook = (profileFlags & 1u) != 0;
    const auto enemyWzdBlob = takeBlob(bytes, at);
    auto enemyWzdRes = assets::decodeWizard(enemyWzdBlob);
    need(std::holds_alternative<assets::WizardDefinition>(enemyWzdRes),
         "realm battle enemy WZD decode");
    enemyWizardDef = std::get<assets::WizardDefinition>(std::move(enemyWzdRes));
  }
  need(at == bytes.size(), "realm battle trailing data");

  const std::array<const assets::WizardDefinition *, 2> wizardDefs{{&wizardDef, &enemyWizardDef}};
  std::array<unsigned, 2> wizardMaxHealth{};
  std::array<unsigned, 2> wizardMaxMana{};
  std::array<unsigned, 2> wizardStartMana{};
  for (unsigned w = 0; w < 2; ++w) {
    const auto &wd = *wizardDefs[w];
    const unsigned mh = unsigned(
        wd.stats.maxHealth.value_or(configInt(cfg, "CREATURE_0", "Health", 200)));
    const unsigned rawMm = unsigned(std::max(1, wd.stats.maxMana.value_or(100)));
    const unsigned mm = (w == 1 && hasWizardProfiles) ? rawMm : std::max(startingMana, rawMm);
    const unsigned sm = (w == 1 && hasWizardProfiles) ? std::min(startingMana, mm) : startingMana;
    need(mh > 0 && mh <= 100000 && mm > 0 && mm <= 0x7fffff,
         "realm battle wizard stats");
    wizardMaxHealth[w] = mh;
    wizardMaxMana[w] = mm;
    wizardStartMana[w] = sm;
    p.maximum = std::max(p.maximum, mh);
    p.wizardNames[w] = wd.stats.name.empty() ? (w == 0 ? "Player" : "Rival") : wd.stats.name;
    p.wizardAnimFiles[w] = wd.stats.animationFile.value_or("Greek Male");
  }
  p.stun[0] = matrixRow(hth, "Stun_Matrix", 0);
  {
    auto &wt = p.native.types[0];
    wt.bodyAsset = wt.regularOverlayAsset = wt.meleeOverlayAsset = 0;
    wt.width = configInt(cfg, "CREATURE_0", "TileSizeXY", 1);
    wt.height = configInt(cfg, "CREATURE_0", "TileHeight", 4);
    wt.movementKind = configInt(cfg, "CREATURE_0", "SwimmingAbility", 1);
    wt.periodicResistance =
        unsigned(configInt(cfg, "CREATURE_0", "ImmuneSystem", 0));
    wt.scalar.type_10 = configInt(cfg, "CREATURE_0", "Acceleration", 4);
    const unsigned slopeBits = 0x3f781062u;
    std::memcpy(&wt.scalar.slope_global, &slopeBits, 4);
    wt.scalar.type_d8 =
        reconstruction::groundMovementSamples(p.native.animation[0]);
    wt.scalar.type_3c = reconstruction::groundMovementMaximum(wt.scalar.type_d8);
    wt.scalar.default_scalar = p.native.defaultScalar;
    wt.routeCostFactor = std::max(1, int(wt.scalar.type_3c));
    wt.magicResist = unsigned(std::clamp(configInt(cfg, "CREATURE_0", "MagicResist", 50), 0, 100));
    wt.burnTime = unsigned(std::max(0, configInt(cfg, "CREATURE_0", "BurnTime", 100)));
    wt.burnDamage = unsigned(std::max(0, configInt(cfg, "CREATURE_0", "BurnDamage", 9)));
    wt.weight = unsigned(std::clamp(configInt(cfg, "CREATURE_0", "Weight", 4), 1, 100));
    wt.artifactUseMask =
        ArtifactUseEat | ArtifactUsePickup | ArtifactUseCollect | ArtifactUseOpenChest;
    wt.isPhysical = true;
    wt.isUndead = false;
  }
  {
    auto &wc = p.taskCredit[0];
    wc.kind = 0;
    wc.capacity = std::max(wizardMaxHealth[0], wizardMaxHealth[1]);
    wc.flag58 = 1;
    const auto lrc = matrixRow(hth, "LRC_Matrix", 0);
    const auto hth0 = matrixRow(hth, "HTH_Matrix", 0);
    for (unsigned i = 0; i < 28; ++i) {
      wc.first[i] = unsigned(lrc[i]);
      wc.second[i] = unsigned(hth0[i]);
    }
  }

  // MPS placement summary.
  {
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

  // Project full map navigation.
  auto map = scene::projectFullMapNavigation(sourceMap, catalog, sealBorder);
  p.navigationSeal = std::move(map.navigationSeal);
  p.projectedObjects = map.projectedObjects;
  p.projectedReferences = map.projectedReferences;
  p.native.terrain.resize(catalog.records.size());
  p.native.terrainPropertyA0.resize(catalog.records.size());
  for (unsigned i = 0; i < catalog.records.size(); ++i) {
    std::memcpy(&p.native.terrain[i], catalog.records[i].data(), 356);
    unsigned prop = 0;
    std::memcpy(&prop, catalog.records[i].data() + 0xa0, 4);
    p.native.terrainPropertyA0[i] = prop != 0;
  }
  p.native.maintenance.localOwner = 0;
  p.native.maintenance.drainDivisor = 1;
  if (enableFullSpellbook || enableStrategicAI) {
    p.native.maintenance.poisonInterval =
        unsigned(std::max(1, configInt(*chaosCfg, "POISON_POINTS", "PoisonDelay", 4)));
    p.native.maintenance.statusInterval = 10;
    p.native.maintenance.statusDamage = 10;
    p.native.maintenance.effectDamage = 4;
  }

  const auto &firstSp = p.dynamicSpecies.at(roster.front());
  p.melee.base = firstSp.hth[roster.front()];
  p.melee.stunThreshold = firstSp.stun[roster.front()];

  auto &c = p.initial;
  c.world.dimensions = {int(map.geometry.width), int(map.geometry.height),
                        int(map.geometry.layers)};
  c.world.creatures.resize(poolCapacity);
  c.execution.resize(poolCapacity);
  c.bindings.assign(poolCapacity, cs::model::CommandBehaviorBinding::idle);
  c.generations.assign(poolCapacity, 1);
  c.native.cells.resize(map.geometry.cells.size());
  for (std::size_t i = 0; i < c.native.cells.size(); ++i) {
    const auto &v = map.geometry.cells[i];
    c.native.cells[i] = {v.definition, 0xffff, v.flags10, v.flags8};
  }
  for (auto &rel : c.world.relation)
    rel.fill(0);
  for (unsigned i = 0; i < 8; ++i)
    c.world.relation[i][i] = 1;
  c.world.human[0] = humanPlayer;
  c.world.human[1] = false;
  c.world.localOwner = 0;

  // Wizard state & spell catalog.
  auto &ws = c.native.wizards.emplace();
  ws.dynamicSummonPool = true;
  ws.spells.resize(104);
  ws.admission.spells.resize(104);
  ws.admission.profiles.resize(8);
  ws.admission.resource.resize(poolCapacity);
  ws.admission.direction.resize(poolCapacity);
  ws.usedSummonSlots.assign(std::max<std::size_t>(8, poolCapacity), 0);
  ws.effects.resize(ws.effectCapacity);
  ws.regenerationRate = 5;
  ws.regenerationPeriod = 5;
  for (unsigned i = 0; i < 104; ++i) {
    const auto section = "SPELL_" + std::to_string(i);
    auto &v = ws.spells[i];
    v.magnitude =
        configInt(spells, section, i == 41 || i == 42 ? "SpellStrength" : "Damage");
    v.duration = configInt(spells, section, "Duration");
    v.range = configInt(spells, section, "Range");
    v.speed = configInt(spells, section, "Speed");
    auto &adm = ws.admission.spells[i];
    adm.cost = unsigned(configInt(spells, section, "ManaCost"));
    adm.resourceMode = 1;
    adm.resourceDelta = unsigned(configInt(spells, section, "BalanceAmount"));
  }
  parseMuzzleOffsets(cfg, 0, ws.admission.muzzle[0]);
  for (unsigned sp : roster) {
    parseMuzzleOffsets(cfg, sp, ws.admission.muzzle[sp]);
    need(ws.admission.spells[sp].cost > 0, "realm battle summon spell cost");
  }
  for (unsigned sp : {41u, 42u, 73u})
    need(ws.admission.spells[sp].cost > 0, "realm battle utility spell cost");
  if (enableFullSpellbook) {
    loadSpellCatalogMetadata(spells, *chaosCfg, *mitemsCfg, ws);
    if (defaultCastWindup > 0) {
      for (unsigned sp = 1; sp < 104; ++sp)
        if (cs::isCatalogSpell(sp))
          ws.spellMeta[sp].castWindup = defaultCastWindup;
    }
  }

  const auto cure = recipes.entries.at(
      reconstruction::selectEffectAnimation(77, 41, {}, UINT32_MAX, {}));
  ws.cureAsset = firstEffect + cure.assetIndex;
  ws.cureSequence = cure.sequence;
  const auto bloodLust = recipes.entries.at(
      reconstruction::selectEffectAnimation(77, 42, {}, UINT32_MAX, {}));
  ws.bloodLustAsset = firstEffect + bloodLust.assetIndex;
  ws.bloodLustSequence = bloodLust.sequence;
  const auto projectile = recipes.entries.at(
      reconstruction::selectEffectAnimation(3, 73, {}, UINT32_MAX, {}));
  ws.projectileAsset = firstEffect + projectile.assetIndex;
  ws.projectileSequence = projectile.sequence;

  // Populate wizards (slots 0 and 1).
  const auto hth0 = matrixRow(hth, "HTH_Matrix", 0);
  const auto enemy0 = matrixRow(hth, "FearHate_Matrix", 0);
  const auto ally0 = matrixRow(hth, "Assist_Matrix", 0);
  const auto retal0 = matrixRow(hth, "Evasion_Matrix", 0);
  const int wizBravery = configInt(cfg, "CREATURE_0", "Bravery", 100);
  for (unsigned w = 0; w < 2; ++w) {
    auto &a = c.world.creatures[w];
    a.ai.slot = w;
    a.ai.type = 0;
    a.ai.kind = 0;
    a.ai.owner = int(w);
    a.ai.active = true;
    a.width = unsigned(p.native.types[0].width);
    a.height = unsigned(p.native.types[0].height);
    a.movementKind = unsigned(p.native.types[0].movementKind);
    a.aimXY = a.width == 1 ? 16 : 32;
    a.aimZ = int(a.height) * 8;
    a.ai.health = a.ai.maximumHealth = wizardMaxHealth[w];
    a.ai.bravery = wizBravery;
    a.ai.physical = 1;
    a.configFlags |= 4u;
    a.ai.hth = hth0;
    a.ai.enemyRadius = enemy0;
    a.ai.allyRadius = ally0;
    a.ai.retaliateThreshold = retal0;
    c.execution[w].actionCallback = 15;
    c.execution[w].roamRange = 0;
    c.execution[w].roamInterval = 0;

    const auto &wd = *wizardDefs[w];
    cs::NativeWizardController ctrl;
    ctrl.actor = w;
    ctrl.maximumMana = wizardMaxMana[w];
    ctrl.producing = !powerPointsOnly;
    if (enableFullSpellbook) {
      const bool authenticEnemy =
          (w == 1 && useAuthenticEnemySpellbook &&
           (!wd.startSpells.empty() || !wd.startMagicItems.empty()));
      if (authenticEnemy) {
        initializeWizardSpellbook(ctrl, wd, ws.ingredientRecipes, {}, {},
                                  std::nullopt, true);
        // Filter out any summon spells for species not loaded in this battle's roster.
        for (unsigned sp = 1; sp <= 23; ++sp) {
          if (rosterSet.count(sp) == 0) {
            ctrl.spellbook.innateSpells[sp] = false;
            ctrl.learned[sp] = false;
          }
        }
      } else {
        std::vector<unsigned> innate = roster;
        innate.push_back(41u);
        innate.push_back(42u);
        innate.push_back(73u);
        for (unsigned sp : extraSpells)
          innate.push_back(sp);
        initializeWizardSpellbook(ctrl, wd, ws.ingredientRecipes, innate,
                                  grantIngredients, talismans,
                                  hasWizardProfiles && w == 0);
        if (hasWizardProfiles && w == 0) {
          for (unsigned sp = 1; sp <= 23; ++sp) {
            if (rosterSet.count(sp) == 0) {
              ctrl.spellbook.innateSpells[sp] = false;
              ctrl.learned[sp] = false;
            }
          }
        }
      }
      if (w == 0 && hasPlayerLoadout) {
        if (playerControlLimit > 0)
          ctrl.spellbook.controlLimit = playerControlLimit;
        if (playerTalismanAssignments) {
          ctrl.spellbook.assignments = *playerTalismanAssignments;
          // Ensure every explicitly slotted ingredient is counted and its
          // alignment-matched recipe spell is learned.
          for (unsigned align = 0; align < 3; ++align) {
            const unsigned slots = std::min(ctrl.spellbook.talismanCounts[align], 21u);
            for (unsigned s = 0; s < 21; ++s) {
              if (s >= slots) {
                ctrl.spellbook.assignments[align * 21u + s] = -1;
                continue;
              }
              const int ing = ctrl.spellbook.assignments[align * 21u + s];
              if (ing >= 0 && ing < 21) {
                ctrl.spellbook.ingredients[unsigned(ing)] =
                    std::max(1u, ctrl.spellbook.ingredients[unsigned(ing)]);
                if (unsigned(ing) < ws.ingredientRecipes.size()) {
                  const unsigned sp = ws.ingredientRecipes[unsigned(ing)].spell[align];
                  if (sp > 0 && sp < 104 && cs::isWizardSpell(sp))
                    ctrl.learned[sp] = true;
                }
              }
            }
          }
        }
      }
    } else {
      for (unsigned sp : roster)
        ctrl.learned[sp] = true;
      for (unsigned sp : {41u, 42u, 73u})
        ctrl.learned[sp] = true;
    }
    ws.controllers.push_back(ctrl);
    ws.admission.resource[w] = wizardStartMana[w] * 256u;
  }

  // Populate initial active guards.
  for (unsigned i = 0; i < guardCount; ++i) {
    const unsigned slot = 2u + i;
    applySpeciesToActor(c, slot, int(guards[i].owner),
                        p.dynamicSpecies.at(guards[i].type));
    c.world.creatures[slot].ai.active = true;
  }

  // Populate dormant shared dynamic summon pool slots.
  for (unsigned slot = 2u + guardCount; slot < poolCapacity; ++slot) {
    applySpeciesToActor(c, slot, 0, firstSp);
    c.world.creatures[slot].ai.active = false;
    c.world.creatures[slot].ai.health = 0;
  }

  // Pick a connected walkable arena near an MPS wizard anchor / power point.
  cs::NativeCreatureGeometry geometry(c, p.native);
  const auto dims = c.world.dimensions;
  cs::model::AutonomousCreature probe = c.world.creatures[0];
  for (const auto &[typeId, sp] : p.dynamicSpecies) {
    (void)typeId;
    probe.width = std::max(probe.width, unsigned(sp.nativeType.width));
    probe.height = std::max(probe.height, unsigned(sp.nativeType.height));
  }

  std::vector<cs::model::Cell> candidates;
  auto pushCandidates = [&](const std::vector<cs::model::Cell> &pts, int margin) {
    for (const auto &pt : pts) {
      if (pt.x >= margin && pt.x < dims.x - margin &&
          pt.y >= margin && pt.y < dims.y - margin &&
          pt.z >= 1 && pt.z < dims.z - 1) {
        candidates.push_back(pt);
      }
    }
  };
  if (p.mps) {
    pushCandidates(p.mps->powerPoints, 6);
    pushCandidates(p.mps->wizardAnchors, 6);
    if (candidates.empty()) {
      pushCandidates(p.mps->powerPoints, 2);
      pushCandidates(p.mps->wizardAnchors, 2);
    }
  }
  candidates.push_back(
      {dims.x / 2, dims.y / 2, std::min(3, std::max(1, dims.z - 2))});

  cs::model::Cell anchor = candidates.front();
  std::vector<cs::model::Cell> arena;
  const std::size_t minArenaCells = std::size_t(poolCapacity) * 4 + 16;
  for (const auto &cand : candidates) {
    auto stand = findStandNear(geometry, probe, cand, dims, 8);
    if (!stand)
      continue;
    auto comp = collectWalkableComponent(geometry, probe, *stand, dims, 10, 320);
    if (comp.size() > arena.size()) {
      anchor = *stand;
      arena = std::move(comp);
      if (arena.size() >= minArenaCells)
        break;
    }
  }
  if (arena.empty()) {
    if (auto baseStand = findStandNear(geometry, c.world.creatures[0], anchor,
                                       dims, std::max(dims.x, dims.y))) {
      anchor = *baseStand;
      arena = collectWalkableComponent(geometry, c.world.creatures[0], anchor,
                                       dims, 10, 320);
    }
  }

  // Place Wizard 0, Wizard 1, and initial guards cleanly in the arena.
  auto placeActor = [&](unsigned slot, int offsetX, int offsetY) {
    auto &actor = c.world.creatures[slot];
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
    if (!found)
      found = findStandNear(geometry, actor, desired, dims,
                            std::max(dims.x, dims.y));
    need(found.has_value(), "realm battle has no legal stand for actor");
    actor.ai.position = *found;
    actor.destination = *found;
    actor.ai.home = *found;
    c.execution[slot].roamHome = *found;
    geometry.snap(actor, *found);
    geometry.reserve(actor, *found, true);
  };

  placeActor(0, -4, 0);
  placeActor(1, 4, 0);
  std::array<unsigned, 2> guardRank{};
  for (unsigned i = 0; i < guardCount; ++i) {
    const unsigned slot = 2u + i;
    const unsigned owner = guards[i].owner;
    const unsigned rank = guardRank[owner]++;
    const int offsetX = owner == 0 ? -2 : 2;
    const int offsetY = int(rank) * 3 - 1;
    placeActor(slot, offsetX, offsetY);
  }
  for (unsigned slot = 2u + guardCount; slot < poolCapacity; ++slot) {
    auto &actor = c.world.creatures[slot];
    actor.ai.position = anchor;
    actor.destination = anchor;
    actor.ai.home = anchor;
    c.execution[slot].roamHome = anchor;
    geometry.snap(actor, anchor);
  }

  // Initialize MNMECB01 -> MNMECB02 backend before regional/planner setup.
  c.backend.assign(8 + poolCapacity * 31 * 4 + 6 * 4, 0);
  std::copy_n("MNMECB01", 8, c.backend.begin());
  for (unsigned i = 0; i < poolCapacity; ++i) {
    const auto pos = 8 + i * 31 * 4;
    const auto hp = c.world.creatures[i].ai.active
                        ? c.world.creatures[i].ai.maximumHealth
                        : 0u;
    for (unsigned j = 0; j < 4; ++j) {
      c.backend[pos + j] = std::uint8_t(hp >> (j * 8));
      c.backend[pos + 4 + j] = std::uint8_t(14u >> (j * 8));
      c.backend[pos + 16 + j] = 255;
    }
  }
  initializeVeterancy(c);

  // Prepare native continuation, regional navigation, visibility, and mixed
  // wizard + dynamic summon pool planner.
  cs::prepareNativeContinuation(c, p.native);
  const unsigned mapArea =
      unsigned(map.geometry.width) * unsigned(map.geometry.height);
  const unsigned regionalCapacity =
      mapArea <= 1600u ? 1024u : (mapArea <= 6400u ? 2048u : 4096u);
  enableRegionalNavigation(p, regionalCapacity);
  enableOwnerVisibility(p);
  cs::prepareNativeOwnerPlanner(p.initial, std::move(brainModel), 1,
                                *aiGuardSlot, 17);
  p.initial.native.wizards->mixed.emplace();
  p.initial.native.mixedSummonSources.emplace();
  const auto slotCapacity =
      std::max<std::size_t>(8, p.initial.world.creatures.size());
  auto &generations =
      p.initial.native.worldSummonGenerations.emplace(slotCapacity, 0u);
  for (unsigned slot = 2u + guardCount; slot < poolCapacity; ++slot)
    generations.at(slot) = p.initial.generations.at(slot);
  if (enableStrategicAI) {
    cs::prepareNativeMixedAutomaticSources(p.initial, true, true);
    auto &strat = p.initial.native.wizards->strategic;
    strat.enabled = true;
    if (p.mps) {
      for (const auto &pt : p.mps->powerPoints) {
        if (pt.x >= 0 && pt.x < dims.x && pt.y >= 0 && pt.y < dims.y &&
            pt.z >= 0 && pt.z < dims.z && strat.powerPoints.size() < 128)
          strat.powerPoints.push_back(pt);
      }
      unsigned idx = 0;
      for (const auto &art : p.mps->artifacts) {
        if (art.x >= 0 && art.x < dims.x && art.y >= 0 && art.y < dims.y &&
            art.z >= 0 && art.z < dims.z && strat.items.size() < 128) {
          cs::NativeMapItem item;
          item.position = art;
          item.active = true;
          item.kind = (idx % 2 == 0) ? cs::NativeMapItemKind::manaShard
                                     : cs::NativeMapItemKind::ingredient;
          item.itemId = idx % 21u;
          item.magnitude = 30u;
          strat.items.push_back(item);
          ++idx;
        }
      }
    }
    // Ensure at least one nearby collectible mana shard & ingredient inside the arena
    // if the section MPS has no artifacts near the battle arena.
    if (strat.items.empty() && arena.size() >= 6) {
      cs::NativeMapItem shard;
      shard.position = arena[arena.size() / 3];
      shard.active = true;
      shard.kind = cs::NativeMapItemKind::manaShard;
      shard.magnitude = 35u;
      strat.items.push_back(shard);

      cs::NativeMapItem ing;
      ing.position = arena[(arena.size() * 2) / 3];
      ing.active = true;
      ing.kind = cs::NativeMapItemKind::ingredient;
      ing.itemId = 1u; // Cure / Fireball / Raise Dead ingredient
      ing.magnitude = 1u;
      strat.items.push_back(ing);
    }
  }
  cs::updateNativeWorldPlannerSources(p.initial);
  cs::validate(p.initial);
  return p;
}

game::State newRealmBattle(const std::filesystem::path &install,
                           const RealmBattleRequest &request,
                           std::uint32_t seed) {
  auto profile = decodeInputs(loadRealmBattleInputs(install, request));
  return createLive(profile, seed).exportState();
}

} // namespace mnm::encounter
