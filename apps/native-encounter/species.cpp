#include "species.hpp"
#include "../../game/simulation/pe32_ai_loadout_deploy.hpp"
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

bool parseBoolField(const std::string &text) {
  std::string upper = text;
  for (auto &ch : upper)
    if (ch >= 'a' && ch <= 'z')
      ch = char(ch - 'a' + 'A');
  if (upper == "TRUE" || upper == "1")
    return true;
  if (upper == "FALSE" || upper == "0")
    return false;
  throw std::invalid_argument("species CFG boolean");
}

unsigned parseArtifactUseMask(const assets::Config &cfg,
                              const std::string &section) {
  const auto *found = cfg.find(section, "ArtifactUse");
  if (!found)
    return 0;
  std::string upper = *found;
  for (auto &ch : upper)
    if (ch >= 'a' && ch <= 'z')
      ch = char(ch - 'a' + 'A');
  unsigned mask = 0;
  if (upper.find("EAT") != std::string::npos)
    mask |= ArtifactUseEat;
  if (upper.find("PICKUP") != std::string::npos)
    mask |= ArtifactUsePickup;
  if (upper.find("COLLECT") != std::string::npos)
    mask |= ArtifactUseCollect;
  if (upper.find("OPENCHEST") != std::string::npos)
    mask |= ArtifactUseOpenChest;
  return mask;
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
    {27, "Hermes", "Creatures/Hermes.ani"},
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
  return cs::isOrdinaryGroundCombatType(type);
}

std::vector<unsigned> ordinaryGroundSpecies() {
  return {1u, 2u, 3u, 5u, 7u, 16u, 17u, 19u, 21u};
}

bool isSupportedSpecies(unsigned type) {
  return cs::isOrdinaryCombatType(type);
}

std::vector<unsigned> allCreatureSpecies() {
  std::vector<unsigned> out;
  out.reserve(23);
  for (unsigned i = 1; i <= 23; ++i)
    out.push_back(i);
  return out;
}

unsigned speciesRangedSpell(unsigned type) {
  // Exact Chaos.exe CreatureType::Load ranged spell jump table (0x00503456 / 0x00504c3c):
  //   1 Brownie -> 94 (0x5e Stone), 2 Centaur -> 95 (0x5f Spear), 3 Elf -> 93 (0x5d Arrow),
  //   8 Black Dog -> 97 (0x61 Hypnotic Gaze), 9 Manticore -> 96 (0x60 Quill),
  //   10 Redcap -> 94 (0x5e Stone), 18 Dragon -> 99 (0x63 Fire Attack),
  //   20 Champion of Law -> 101 (0x65 Paralysis Ray), 23 Champion of Chaos -> 102 (0x66 Pestilence Bolt).
  switch (type) {
  case 1:  // Brownie -> Stone
    return 94;
  case 2:  // Centaur -> Spear
    return 95;
  case 3:  // Elf -> Arrow
    return 93;
  case 8:  // Black Dog -> Hypnotic Gaze
    return 97;
  case 9:  // Manticore -> Quill
    return 96;
  case 10: // Redcap -> Stone
    return 94;
  case 18: // Dragon -> Fire Attack
    return 99;
  case 20: // Champion of Law -> Paralysis Ray (0x65)
    return 101;
  case 23: // Champion of Chaos -> Pestilence Bolt (0x66)
    return 102;
  default:
    return 0;
  }
}

bool isSpeciesSkirmish(const game::Bytes &inputs) {
  return inputs.size() >= 8 &&
         std::equal(inputs.begin(), inputs.begin() + 8, "MNMSPC01");
}

LoadedSpecies loadSpeciesProfile(const assets::Config &cfg,
                                 const assets::Config &hth,
                                 unsigned type,
                                 unsigned assetIndex,
                                 const assets::Animation &animation,
                                 unsigned defaultScalar) {
  need(isSupportedSpecies(type) || type == 27u,
       "species is not a supported combatant (1..23) or Hermes (27)");
  const auto section = "CREATURE_" + std::to_string(type);
  const auto rawMovement = assets::creatureMovementConfig(cfg, type);
  const auto movement = reconstruction::normalizeCreatureMovementConfig(rawMovement);
  need((movement.width == 1 || movement.width == 2) &&
           movement.height >= 1 && movement.height <= 5 &&
           movement.swimming >= 0 && movement.swimming <= 3,
       "species movement profile outside supported domain");
  // Exact Chaos.exe CreatureType::Load clamps (0x502fcb..0x503019): Health in [1, 500].
  const auto rawHealth = parseInt(requireField(cfg, section, "Health"));
  need(rawHealth > 0 && rawHealth <= 100000, "species health limit");
  const auto maxHealth = unsigned(std::clamp(rawHealth, 1, 500));
  const bool isPhysical = parseBoolField(requireField(cfg, section, "IsPhysical"));
  const bool isUndead = parseBoolField(requireField(cfg, section, "IsUndead"));
  const int fireRate = std::max(0, optionalFieldInt(cfg, section, "FireRate", 0));
  const int fireRange = std::max(0, optionalFieldInt(cfg, section, "FireRange", 0));
  const unsigned rangedSpell = fireRange > 0 ? speciesRangedSpell(type) : 0u;
  const unsigned magicResist =
      unsigned(std::clamp(optionalFieldInt(cfg, section, "MagicResist", 0), 0, 100));
  const unsigned intelligence =
      unsigned(std::clamp(optionalFieldInt(cfg, section, "Intelligence", 50), 0, 100));
  const unsigned burnTime =
      unsigned(std::max(0, optionalFieldInt(cfg, section, "BurnTime", 0)));
  const unsigned burnDamage =
      unsigned(std::max(0, optionalFieldInt(cfg, section, "BurnDamage", 0)));
  const unsigned weight =
      unsigned(std::clamp(optionalFieldInt(cfg, section, "Weight", 1), 1, 100));
  const unsigned flyingHeight =
      unsigned(std::clamp(optionalFieldInt(cfg, section, "FlyingHeight", 6), 1, 16));
  const unsigned artifactUseMask = parseArtifactUseMask(cfg, section);
  const std::uint32_t aiRoleFlags = [&]() -> std::uint32_t {
    if (const auto *v = cfg.find(section, "AI_CreatureCategory"))
      return game::pe32ParseAiCreatureCategory(*v);
    return 0u;
  }();

  LoadedSpecies out;
  out.type = type;
  out.maximumHealth = maxHealth;
  out.bravery = parseInt(requireField(cfg, section, "Bravery"));
  out.roamRange = parseInt(requireField(cfg, section, "WanderDist"));
  out.roamInterval = parseInt(requireField(cfg, section, "WanderDelay"));
  out.canFly = movement.canFly;
  out.flyingHeight = flyingHeight;
  out.fireRate = unsigned(fireRate);
  out.fireRange = fireRange;
  out.rangedSpell = rangedSpell;
  out.isPhysical = isPhysical;
  out.isUndead = isUndead;
  out.magicResist = magicResist;
  out.intelligence = intelligence;
  out.burnTime = burnTime;
  out.burnDamage = burnDamage;
  out.weight = weight;
  out.artifactUseMask = artifactUseMask;
  out.aiRoleFlags = aiRoleFlags;

  auto &nt = out.nativeType;
  nt.bodyAsset = assetIndex;
  nt.regularOverlayAsset = assetIndex;
  nt.meleeOverlayAsset = assetIndex;
  nt.width = movement.width;
  nt.height = movement.height;
  nt.movementKind = movement.swimming;
  // Exact Chaos.exe CreatureType::Load clamp (0x5031c4..0x503203): ImmuneSystem in [1, 100].
  nt.periodicResistance =
      unsigned(std::clamp(optionalFieldInt(cfg, section, "ImmuneSystem", 1), 1, 100));
  nt.scalar.type_10 = movement.acceleration;
  // Pinned original initial slope coefficient at 0x5e15f0 (float bits).
  const unsigned slopeBits = 0x3f781062u;
  std::memcpy(&nt.scalar.slope_global, &slopeBits, 4);
  nt.scalar.type_d8 = reconstruction::creatureMovementSamples(animation, movement.canFly);
  nt.scalar.type_3c = reconstruction::creatureMovementMaximum(nt.scalar.type_d8, movement.canFly);
  nt.scalar.default_scalar = defaultScalar;
  nt.routeCostFactor = std::max(1, int(nt.scalar.type_3c));
  nt.routeFlagPenalty = (burnDamage != 0u);
  nt.regionalFlightClearance = movement.canFly ? flyingHeight : 0u;
  nt.canFly = movement.canFly;
  nt.isUndead = isUndead;
  nt.isPhysical = isPhysical;
  nt.rangedSpell = rangedSpell;
  nt.rangedRecovery = unsigned(fireRate);
  nt.magicResist = magicResist;
  nt.intelligence = intelligence;
  nt.burnTime = burnTime;
  nt.burnDamage = burnDamage;
  nt.weight = weight;
  nt.artifactUseMask = artifactUseMask;
  auto parseMarker8 = [&](const char *key, std::size_t dstOffset) {
    const auto *raw = cfg.find(section, key);
    if (!raw || raw->empty())
      return;
    std::istringstream ss(*raw);
    std::string tok;
    std::size_t idx = 0u;
    while (idx < 8u && std::getline(ss, tok, ',')) {
      const auto first = tok.find_first_not_of(" \t");
      const auto last = tok.find_last_not_of(" \t");
      if (first == std::string::npos)
        continue;
      nt.markerOffsets[dstOffset + idx] =
          parseInt(tok.substr(first, last - first + 1));
      ++idx;
    }
  };
  parseMarker8("MarkerHoriz", 0u);
  parseMarker8("MarkerVert", 8u);
  parseMarker8("MarkerDiag", 16u);
  // Exact Chaos.exe CreatureType::Load (0x00502cf9..0x005034c0) +0x00..+0x74
  // 30 int32 header words immediately preceding MarkerHoriz (+0x78).
  nt.headerWords = {};
  nt.headerWords[1] = movement.height;
  nt.headerWords[2] = movement.width;
  nt.headerWords[3] = movement.height;
  nt.headerWords[4] = int(movement.acceleration);
  nt.headerWords[5] = int(intelligence);
  nt.headerWords[6] = int(maxHealth);
  nt.headerWords[7] = optionalFieldInt(cfg, section, "Stamina", 0);
  nt.headerWords[8] = optionalFieldInt(cfg, section, "Defense", 0);
  nt.headerWords[10] = int(magicResist);
  nt.headerWords[11] = int(nt.periodicResistance);
  nt.headerWords[12] = fireRate;
  nt.headerWords[13] = fireRange;
  nt.headerWords[14] = parseInt(requireField(cfg, section, "ViewRange"));
  nt.headerWords[15] = movement.canFly ? 1 : 0;
  nt.headerWords[16] = int(flyingHeight);
  nt.headerWords[17] = movement.swimming;
  nt.headerWords[21] = isPhysical ? 1 : 0;
  nt.headerWords[22] = isUndead ? 1 : 0;
  nt.headerWords[29] = rangedSpell > 0u ? int(rangedSpell) : -1;
  nt.hasHeaderWords = true;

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
  nt.muzzleOffsets = out.sight.offsets;

  out.hth = matrixRow(hth, "HTH_Matrix", type);
  out.lrc = matrixRow(hth, "LRC_Matrix", type);
  out.stun = matrixRow(hth, "Stun_Matrix", type);
  out.enemyRadius = matrixRow(hth, "FearHate_Matrix", type);
  out.allyRadius = matrixRow(hth, "Assist_Matrix", type);
  // Chaos.exe 0x004f3a2e..0x004f3aa3: CreatureDef+0x440 (retaliateThreshold) loads
  // ResponsetoLRC_Matrix (signed -10..+10), not Evasion_Matrix (+0x4b0, 30..100).
  const std::string hthKey =
      "Creat_" + std::string(type < 10 ? "0" : "") + std::to_string(type);
  if (hth.find("ResponsetoLRC_Matrix", hthKey)) {
    out.lrcResponse = matrixRow(hth, "ResponsetoLRC_Matrix", type);
    out.retaliateThreshold = out.lrcResponse;
  } else {
    out.retaliateThreshold = matrixRow(hth, "Evasion_Matrix", type);
  }
  if (hth.find("Taunt_Matrix", hthKey)) {
    out.taunt = matrixRow(hth, "Taunt_Matrix", type);
    nt.gestureScores = out.taunt;
  }
  auto parseAtoiField = [&](const char *key) -> std::int32_t {
    const auto *val = cfg.find(section, key);
    if (!val || val->empty())
      return 0;
    char *endPtr = nullptr;
    const long parsed = std::strtol(val->c_str(), &endPtr, 10);
    if (endPtr == val->c_str() || parsed <= 0)
      return 0;
    return static_cast<std::int32_t>(parsed);
  };
  out.lordXpThreshold = parseAtoiField("LordExperienceLevel");
  out.kingXpThreshold = parseAtoiField("KingExperienceLevel");
  nt.lrc = out.lrc;
  nt.gestureScores = out.taunt;

  out.credit.kind = 1;
  out.credit.capacity = maxHealth;
  out.credit.flag58 = 1;
  for (unsigned i = 0; i < 28; ++i) {
    out.credit.first[i] = unsigned(std::max(0, out.lrc[i]));
    out.credit.second[i] = unsigned(std::max(0, out.hth[i]));
  }
  return out;
}

LoadedSpecies loadOrdinarySpeciesProfile(const assets::Config &cfg,
                                         const assets::Config &hth,
                                         unsigned type,
                                         unsigned assetIndex,
                                         const assets::Animation &animation,
                                         unsigned defaultScalar) {
  need(isOrdinaryGroundSpecies(type), "species is not an ordinary ground combatant");
  return loadSpeciesProfile(cfg, hth, type, assetIndex, animation, defaultScalar);
}

void applyLoadedSpeciesToActor(cs::Continuation &c,
                               unsigned slot,
                               int owner,
                               const LoadedSpecies &sp) {
  auto &actor = c.world.creatures.at(slot);
  actor.ai.slot = slot;
  actor.ai.type = sp.type;
  actor.ai.kind = 1;
  actor.ai.owner = owner;
  actor.width = unsigned(sp.nativeType.width);
  actor.height = unsigned(sp.nativeType.height);
  actor.movementKind = unsigned(sp.nativeType.movementKind);
  actor.aimXY = actor.width == 1 ? 16 : 32;
  actor.aimZ = int(actor.height) * 8;
  actor.ai.health = actor.ai.maximumHealth = sp.maximumHealth;
  actor.ai.bravery = sp.bravery;
  actor.intelligence = sp.intelligence;
  // Exact Chaos.exe 0x00502f41..0x00502f67: CreatureDef+0x58 -> actor+0xf8
  // (model::AiCreature::physical) stores IsUndead, while CreatureDef+0x54
  // (NativeCreatureType::isPhysical) stores IsPhysical.
  actor.ai.physical = sp.isUndead ? 1u : 0u;
  // Exact Chaos.exe 0x006a652d + type * 0x5c9 (CreatureDef.BurnDamage): non-zero
  // enables fire/hazard avoidance in coarse_route, full_segment_setup, and localHazard (beh=11).
  actor.hazardSensitive = sp.burnDamage != 0u ? 1u : 0u;
  actor.ai.ranged = sp.rangedSpell != 0 ? 1u : 0u;
  actor.rangedDistance = sp.rangedSpell != 0 ? sp.fireRange : 0;
  actor.flag104 = sp.canFly ? 1u : 0u;
  actor.formCapability = sp.canFly ? 1u : 0u;
  actor.ai.flying = 0;
  // Exact Chaos.exe 0x0050652e..0x00506542 (Creature::Activate): Wraith (species 13)
  // spawns with initial invisibility +0x8c = 100 (0x64).
  actor.specialVision = sp.type == 13 ? 100u : 0u;
  // Exact Chaos.exe 0x00504447..0x00504459 & 0x0051d81b (ChooseInteraction):
  // CreatureDef +0x580 bit 0x4 corresponds specifically to ArtifactUse=PICKUP
  // (not EAT/COLLECT/OPENCHEST).
  if ((sp.artifactUseMask & ArtifactUsePickup) != 0u)
    actor.configFlags |= 4u;
  else
    actor.configFlags &= ~4u;
  actor.ai.hth = sp.hth;
  actor.ai.enemyRadius = sp.enemyRadius;
  actor.ai.allyRadius = sp.allyRadius;
  actor.ai.retaliateThreshold = sp.retaliateThreshold;
  c.execution.at(slot).actionCallback = 15;
  // Exact Chaos.exe Creature::Init (0x0050659e) & EVT DEPLOYMENT (0x00569133..0x00569171):
  // roamRange (+0xbdb) defaults to 0 (enabled only by EVT WanderRange +0x3b0 or MPS
  // Wandering +0x1c); CreatureDef.WanderDist (+0x6a6501) populates roamAnnulus (+0xbe3),
  // CreatureDef.WanderDelay (+0x6a6505) populates roamInterval (+0xbe7), and
  // roamCooldown (+0xbeb) starts at 0.
  c.execution.at(slot).roamRange = 0;
  c.execution.at(slot).roamAnnulus = sp.roamRange;
  c.execution.at(slot).roamInterval = sp.roamInterval;
  c.execution.at(slot).roamCooldown = 0;
  c.execution.at(slot).power84 = sp.magicResist;
  if (slot < c.native.animation.size())
    c.native.animation[slot] = {};
}

game::Bytes loadSpeciesSkirmishInputs(const std::filesystem::path &install,
                                      scene::MapCrop crop,
                                      const std::vector<SkirmishUnitSpec> &units) {
  need(units.size() >= 2 && units.size() <= 16, "species skirmish actor count");
  std::set<unsigned> uniqueSpecies;
  for (const auto &unit : units) {
    need(isSupportedSpecies(unit.type), "unsupported species in skirmish");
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
    need(isSupportedSpecies(type), "species skirmish unsupported type");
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
    auto sp = loadSpeciesProfile(cfg, hth, type, assetIndex,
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
  p.native.corpseLifetime = 200u; // Retail chaos.cfg [GLOBAL_OPTIONS] CreatureDieTime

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
    applyLoadedSpeciesToActor(c, i, int(spec.owner), sp);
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
