#include "../../assets/creature_movement.hpp"
#include "../../assets/effect_animation_catalog.hpp"
#include "../../assets/wizard.hpp"
#include "../../reconstruction/motion/creature_profile.hpp"
#include "../../reconstruction/rendering/effect_animation_selection.hpp"
#include "../command-session/native_geometry.hpp"
#include "wizards.hpp"
#include <algorithm>
#include <charconv>
#include <cstring>
#include <fstream>
#include <sstream>
#include <stdexcept>
namespace mnm::encounter {
namespace {
void need(bool b, const char *why) {
  if (!b)
    throw std::invalid_argument(why);
}
void putWord(game::Bytes &b, unsigned v) {
  for (unsigned i = 0; i < 4; ++i)
    b.push_back(std::uint8_t(v >> (8 * i)));
}
unsigned word(const game::Bytes &b, std::size_t &at) {
  need(at <= b.size() && b.size() - at >= 4, "wizard input word");
  unsigned n = 0;
  for (unsigned i = 0; i < 4; ++i)
    n |= unsigned(b[at++]) << (8 * i);
  return n;
}
void blob(game::Bytes &out, const game::Bytes &v) {
  putWord(out, unsigned(v.size()));
  out.insert(out.end(), v.begin(), v.end());
}
game::Bytes blob(const game::Bytes &b, std::size_t &at) {
  const auto n = word(b, at);
  need(n <= 8 * 1024 * 1024 && at <= b.size() && n <= b.size() - at,
       "wizard input blob");
  game::Bytes v(b.begin() + at, b.begin() + at + n);
  at += n;
  return v;
}
game::Bytes read(const std::filesystem::path &requested) {
  auto path = requested;
  if (!std::filesystem::exists(path)) {
    const auto fold = [](std::string v) {
      for (auto &c : v)
        if (c >= 'A' && c <= 'Z')
          c = char(c - 'A' + 'a');
      return v;
    };
    unsigned matches = 0;
    for (const auto &entry :
         std::filesystem::directory_iterator(path.parent_path()))
      if (fold(entry.path().filename().string()) ==
          fold(requested.filename().string())) {
        path = entry.path();
        ++matches;
      }
    need(matches == 1, "wizard asset case match missing or ambiguous");
  }
  const auto n = std::filesystem::file_size(path);
  need(n <= 8 * 1024 * 1024, "wizard asset extent");
  std::ifstream f(path, std::ios::binary);
  need(bool(f), "wizard asset missing");
  game::Bytes b(n);
  f.read(reinterpret_cast<char *>(b.data()), std::streamsize(n));
  need(bool(f), "wizard asset read");
  return b;
}
assets::Config unpack(const game::Bytes &b) {
  auto packed = assets::decodePackedContainer(b);
  need(std::holds_alternative<assets::PackedContainer>(packed),
       "wizard packed configuration");
  auto decoded =
      assets::decodeConfig(std::get<assets::PackedContainer>(packed).decoded);
  need(std::holds_alternative<assets::Config>(decoded), "wizard configuration");
  return std::get<assets::Config>(std::move(decoded));
}
int number(const assets::Config &c, const std::string &section, const char *key,
           int fallback = 0) {
  const auto p = c.find(section, key);
  if (!p)
    return fallback;
  int n = 0;
  const auto result = std::from_chars(p->data(), p->data() + p->size(), n);
  need(result.ec == std::errc{} && result.ptr == p->data() + p->size(),
       "wizard numeric configuration");
  return n;
}
std::array<int, 28> matrix(const assets::Config &c, const char *section,
                           unsigned type = 0) {
  const auto p = c.find(section, "Creat_" + std::string(type < 10 ? "0" : "") +
                                     std::to_string(type));
  need(p, "wizard combat row");
  std::istringstream in(*p);
  std::array<int, 28> out{};
  std::string v;
  unsigned i = 0;
  while (std::getline(in, v, ',')) {
    need(i < 28, "wizard combat row extent");
    const auto first = v.find_first_not_of(" \t"),
               last = v.find_last_not_of(" \t");
    need(first != v.npos, "wizard combat row value");
    const auto text = v.substr(first, last - first + 1);
    const auto q =
        std::from_chars(text.data(), text.data() + text.size(), out[i++]);
    need(q.ec == std::errc{} && q.ptr == text.data() + text.size(),
         "wizard combat row integer");
  }
  need(i == 28, "wizard combat row width");
  return out;
}
} // namespace
game::Bytes loadWizardInputs(game::Bytes base,
                             const std::filesystem::path &root,
                             bool roster) {
  game::Bytes out{'M', 'N', 'M', 'W', 'I', 'Z', '0', '1'};
  if (roster)
    std::copy_n("MNMROS01", 8, out.begin());
  blob(out, base);
  for (const char *path :
       {"Wizards/Greek41.wzd", "Creatures/Greek Male.ani",
        "CFG/Encrypted/spells.cfg", "CFG/Encrypted/effectani.cfg"})
    blob(out, read(root / path));
  const auto recipes = assets::readEffectAnimationRecipes(
      unpack(read(root / "CFG/Encrypted/effectani.cfg")));
  putWord(out, recipes.fileCount);
  for (unsigned i = 0; i < recipes.fileCount; ++i)
    blob(out, read(root / ("Sprites/EFFECTS" + std::to_string(i) + ".ani")));
  if (roster)
    blob(out, read(root / "Creatures/faun.ani"));
  return out;
}
Profile decodeWizardInputs(game::Bytes bytes) {
  need(isManaBattle(bytes) || (bytes.size() >= 8 &&
           std::equal(bytes.begin(), bytes.begin() + 8, "MNMWIZ01")),
       "wizard input version");
  const bool roster = isRosterBattle(bytes);
  std::size_t at = 8;
  auto base = blob(bytes, at);
  auto p = decodeInputs(base);
  need(p.scenario == 10 && p.initial.world.creatures.size() == 8,
       "wizard base encounter");
  auto wizardResult = assets::decodeWizard(blob(bytes, at));
  need(std::holds_alternative<assets::WizardDefinition>(wizardResult),
       "wizard definition decode");
  const auto wizard =
      std::get<assets::WizardDefinition>(std::move(wizardResult));
  auto animation = assets::decodeAnimation(blob(bytes, at));
  need(std::holds_alternative<assets::Animation>(animation),
       "wizard animation decode");
  p.native.animation.push_back(
      std::get<assets::Animation>(std::move(animation)));
  const auto spells = unpack(blob(bytes, at));
  const auto recipes =
      assets::readEffectAnimationRecipes(unpack(blob(bytes, at)));
  const auto count = word(bytes, at);
  need(count == recipes.fileCount && count <= 64,
       "wizard effect animation count");
  const unsigned firstEffect = unsigned(p.native.animation.size());
  for (unsigned i = 0; i < count; ++i) {
    auto a = assets::decodeAnimation(blob(bytes, at));
    need(std::holds_alternative<assets::Animation>(a),
         "wizard effect ANI decode");
    p.native.animation.push_back(std::get<assets::Animation>(std::move(a)));
  }
  unsigned faunAsset = 0;
  if (roster) {
    auto faunAni = assets::decodeAnimation(blob(bytes, at));
    need(std::holds_alternative<assets::Animation>(faunAni),
         "roster faun ANI decode");
    faunAsset = unsigned(p.native.animation.size());
    p.native.animation.push_back(std::get<assets::Animation>(std::move(faunAni)));
  }
  need(at == bytes.size(), "wizard input trailing data");
  // Reuse immutable encrypted creature/HTH inputs from the inner profile.
  std::size_t inner = 8;
  word(base, inner);
  for (unsigned i = 0; i < 4; ++i)
    word(base, inner);
  const auto cfg = unpack(blob(base, inner)), hth = unpack(blob(base, inner));
  p.stun[0] = matrix(hth, "Stun_Matrix", 0);
  p.stun[17] = matrix(hth, "Stun_Matrix", 17);
  auto &type = p.native.types[0];
  type = p.native.types[17];
  type.bodyAsset = type.regularOverlayAsset = type.meleeOverlayAsset = 1;
  type.width = number(cfg, "CREATURE_0", "TileSizeXY");
  type.height = number(cfg, "CREATURE_0", "TileHeight");
  type.movementKind = number(cfg, "CREATURE_0", "SwimmingAbility");
  type.periodicResistance = unsigned(number(cfg, "CREATURE_0", "ImmuneSystem"));
  type.scalar.type_10 = number(cfg, "CREATURE_0", "Acceleration");
  type.scalar.type_d8 =
      reconstruction::groundMovementSamples(p.native.animation[1]);
  type.scalar.type_3c =
      reconstruction::groundMovementMaximum(type.scalar.type_d8);
  unsigned faunHealth = 0;
  if (roster) {
    auto rawFaun = assets::creatureMovementConfig(cfg, 19);
    auto faunMove = reconstruction::normalizeCreatureMovementConfig(rawFaun);
    need(faunMove.width == 1 && faunMove.height == 4 && !faunMove.canFly &&
             faunMove.swimming == 1,
         "roster faun movement profile");
    faunHealth = unsigned(number(cfg, "CREATURE_19", "Health"));
    const auto *phys = cfg.find("CREATURE_19", "IsPhysical");
    const auto *undead = cfg.find("CREATURE_19", "IsUndead");
    need(faunHealth > 0 && faunHealth <= 100000 && phys && *phys == "TRUE" &&
             undead && *undead == "FALSE" &&
             number(cfg, "CREATURE_19", "FireRate") == 0,
         "roster faun physical profile");
    p.stun[19] = matrix(hth, "Stun_Matrix", 19);
    auto &faunType = p.native.types[19];
    faunType = p.native.types[17];
    faunType.bodyAsset = faunType.regularOverlayAsset =
        faunType.meleeOverlayAsset = faunAsset;
    faunType.width = faunMove.width;
    faunType.height = faunMove.height;
    faunType.movementKind = faunMove.swimming;
    faunType.periodicResistance =
        unsigned(number(cfg, "CREATURE_19", "ImmuneSystem"));
    faunType.scalar.type_10 = faunMove.acceleration;
    faunType.scalar.type_d8 =
        reconstruction::groundMovementSamples(p.native.animation[faunAsset]);
    faunType.scalar.type_3c =
        reconstruction::groundMovementMaximum(faunType.scalar.type_d8);
    // Populate original CreatureType+0x589 speed for OwnerKnowledge tracking.
    for (unsigned species : {0u, 17u, 19u})
      p.native.types[species].routeCostFactor =
          std::max(1, int(p.native.types[species].scalar.type_3c));
    auto &credit = p.taskCredit[19];
    credit.kind = 1;
    credit.capacity = faunHealth;
    credit.flag58 = 1;
    const auto first = matrix(hth, "LRC_Matrix", 19),
               second = matrix(hth, "HTH_Matrix", 19);
    for (unsigned i = 0; i < 28; ++i) {
      credit.first[i] = unsigned(first[i]);
      credit.second[i] = unsigned(second[i]);
    }
  }
  auto &c = p.initial;
  const unsigned actors = roster ? 10u : 8u;
  if (roster) {
    c.world.creatures.resize(actors, c.world.creatures[1]);
    c.execution.resize(actors, c.execution[1]);
    c.bindings.resize(actors, cs::model::CommandBehaviorBinding::idle);
    c.generations.resize(actors, 1);
    for (unsigned i = 8; i < actors; ++i)
      c.world.creatures[i].ai.slot = i;
  }
  auto &state = c.native.wizards.emplace();
  state.spells.resize(104);
  state.admission.spells.resize(104);
  state.admission.profiles.resize(8);
  state.admission.resource.resize(actors);
  state.admission.direction.resize(actors);
  state.usedSummonSlots.assign(actors, 0);
  state.effects.resize(state.effectCapacity);
  // Explicit native producer fixture, using the pinned file defaults5/5.
  state.regenerationRate = 5;
  state.regenerationPeriod = 5;
  for (unsigned i = 0; i < 104; ++i) {
    const auto section = "SPELL_" + std::to_string(i);
    auto &v = state.spells[i];
    // Exact Chaos.exe SpellTable::Load (0x0057a550) clamps:
    //   Range [0, 100], ManaCost [0, 300], SpellStrength [0, 500],
    //   Speed [1, 32], Damage [0, 255], Duration [0, 20000], BalanceAmount [0, 100].
    v.magnitude = (i == 41 || i == 42)
                      ? std::clamp(number(spells, section, "SpellStrength"), 0, 500)
                      : std::clamp(number(spells, section, "Damage"), 0, 255);
    v.duration = std::clamp(number(spells, section, "Duration"), 0, 20000);
    v.range = std::clamp(number(spells, section, "Range"), 0, 100);
    v.speed = std::clamp(number(spells, section, "Speed"), 1, 32);
    auto &admission = state.admission.spells[i];
    admission.cost = unsigned(std::clamp(number(spells, section, "ManaCost"), 0, 300));
    admission.resourceMode = 1;
    admission.resourceDelta =
        unsigned(std::clamp(number(spells, section, "BalanceAmount"), 0, 100));
  }
  const std::vector<unsigned> muzzleTypes =
      roster ? std::vector<unsigned>{0u, 17u, 19u} : std::vector<unsigned>{0u, 17u};
  for (unsigned mtype : muzzleTypes) {
    const auto *text = cfg.find("CREATURE_"+std::to_string(mtype), "LRCOffsets");
    need(text, "wizard cast muzzle definition");
    std::istringstream values(*text);
    std::string token;
    unsigned n=0;
    while (std::getline(values, token, ',')) {
      need(n<24, "wizard cast muzzle extent");
      std::istringstream value(token);
      int number=0;
      need(bool(value>>number) && (value>>std::ws).eof(), "wizard cast muzzle integer");
      need(number>=-128 && number<=128, "wizard cast muzzle bound");
      auto &p=state.admission.muzzle[mtype][n/3];
      if(n%3==0)p.x=number;else if(n%3==1)p.y=number;else p.z=number;
      ++n;
    }
    need(n==24, "wizard cast muzzle width");
  }
  // Selected Cure/direct summon inputs are stationary-delivery host bindings;
  // Magic Sphere's distinct admission arm constructs actual type3 motion.
  for (unsigned spell : {17u, 41u, 73u})
    need(state.admission.spells[spell].cost > 0, "wizard selected spell cost");
  if (roster) {
    for (unsigned spell : {19u, 42u})
      need(state.admission.spells[spell].cost > 0, "roster selected spell cost");
    need(state.spells[42].duration > 0 && state.spells[42].range > 0,
         "roster Blood Lust spell parameters");
    const auto bloodLust = recipes.entries.at(
        reconstruction::selectEffectAnimation(77, 42, {}, UINT32_MAX, {}));
    state.bloodLustAsset = firstEffect + bloodLust.assetIndex;
    state.bloodLustSequence = bloodLust.sequence;
  }
  const auto cure = recipes.entries.at(
      reconstruction::selectEffectAnimation(77, 41, {}, UINT32_MAX, {}));
  state.cureAsset = firstEffect + cure.assetIndex;
  state.cureSequence = cure.sequence;
  const auto projectile = recipes.entries.at(
      reconstruction::selectEffectAnimation(3, 73, {}, UINT32_MAX, {}));
  state.projectileAsset = firstEffect + projectile.assetIndex;
  state.projectileSequence = projectile.sequence;
  const auto maximumHealth = unsigned(
      wizard.stats.maxHealth.value_or(number(cfg, "CREATURE_0", "Health")));
  const auto maximumMana = unsigned(wizard.stats.maxMana.value_or(100));
  need(maximumHealth > 0 && maximumHealth <= 100000 && maximumMana > 0 &&
           maximumMana <= 0x7fffff,
       "wizard installed stats");
  for (auto &cell : c.native.cells)
    cell.occupant = 0xffff;
  for (unsigned i = 0; i < actors; ++i) {
    auto &a = c.world.creatures[i];
    if (roster)
      a.ai.owner = (i < 3 || i == 6 || i == 7) ? 0 : 1;
    else
      a.ai.owner = i < 3 || i == 6 ? 0 : 1;
    if (i == 0 || i == 3) {
      a.ai.type = 0;
      a.ai.kind = 0;
      a.width = unsigned(type.width);
      a.height = unsigned(type.height);
      a.movementKind = unsigned(type.movementKind);
      a.ai.health = a.ai.maximumHealth = maximumHealth;
      a.ai.bravery = number(cfg, "CREATURE_0", "Bravery");
      a.ai.hth = matrix(hth, "HTH_Matrix");
      a.ai.enemyRadius = matrix(hth, "FearHate_Matrix");
      a.ai.allyRadius = matrix(hth, "Assist_Matrix");
      a.ai.retaliateThreshold = matrix(hth, "Evasion_Matrix");
      c.execution[i].roamRange = c.execution[i].roamInterval = 0;
      cs::NativeWizardController v;
      v.actor = i;
      v.maximumMana = maximumMana;
      for (unsigned spell : {17u, 41u, 73u})
        v.learned[spell] = true; // Authored mid-game knowledge fixture,
                                 // independent of WZD start-spells.
      if (roster) {
        v.learned[19] = true;
        v.learned[42] = true;
      }
      state.controllers.push_back(v);
      state.admission.resource[i] = maximumMana * 256u;
    } else if (roster && (i == 2 || i == 5 || i == 7 || i == 9)) {
      const auto &faunType = p.native.types[19];
      a.ai.type = 19;
      a.ai.kind = 1;
      a.width = unsigned(faunType.width);
      a.height = unsigned(faunType.height);
      a.movementKind = unsigned(faunType.movementKind);
      a.ai.health = a.ai.maximumHealth = faunHealth;
      a.ai.bravery = number(cfg, "CREATURE_19", "Bravery");
      a.ai.hth = matrix(hth, "HTH_Matrix", 19);
      a.ai.enemyRadius = matrix(hth, "FearHate_Matrix", 19);
      a.ai.allyRadius = matrix(hth, "Assist_Matrix", 19);
      a.ai.retaliateThreshold = matrix(hth, "Evasion_Matrix", 19);
      c.execution[i].roamRange = number(cfg, "CREATURE_19", "WanderDist");
      c.execution[i].roamInterval = number(cfg, "CREATURE_19", "WanderDelay");
    }
    a.aimXY = a.width == 1 ? 16 : 32;
    a.aimZ = int(a.height) * 8;
    if (i >= 6) {
      a.ai.active = false;
      a.ai.health = 0;
    }
  }
  if (roster) {
    c.backend.assign(8 + actors * 31 * 4 + 6 * 4, 0);
    std::copy_n("MNMECB01", 8, c.backend.begin());
    for (unsigned i = 0; i < actors; ++i) {
      const auto pos = 8 + i * 31 * 4;
      const auto hp = c.world.creatures[i].ai.maximumHealth;
      for (unsigned j = 0; j < 4; ++j) {
        c.backend[pos + j] = std::uint8_t(hp >> (j * 8));
        c.backend[pos + 4 + j] = std::uint8_t(14u >> (j * 8));
        c.backend[pos + 16 + j] = 255;
      }
    }
  }
  cs::NativeCreatureGeometry geometry(c, p.native);
  for (auto &a : c.world.creatures)
    if (a.ai.active) {
      bool found = false;
      const auto origin = a.ai.position;
      for (int radius = 0; radius <= 12 && !found; ++radius)
        for (int dx = -radius; dx <= radius && !found; ++dx)
          for (int dy = -radius; dy <= radius && !found; ++dy) {
            cs::model::Cell q{origin.x + dx, origin.y + dy, origin.z};
            if (q.x < 0 || q.y < 0 || q.x >= c.world.dimensions.x ||
                q.y >= c.world.dimensions.y)
              continue;
            if (geometry.legal(a, q) && geometry.ground(a, q)) {
              a.ai.position = q;
              a.ai.home = a.destination = q;
              c.execution[a.ai.slot].roamHome = q;
              geometry.snap(a, q);
              geometry.reserve(a, q, true);
              found = true;
            }
          }
      need(found, "wizard encounter legal stand");
    }
  if (isManaBattle(bytes)) {
    need(c.world.dimensions.x == 32 && c.world.dimensions.y == 32 &&
             geometry.legal(c.world.creatures[6], ManaSite::center) &&
             geometry.ground(c.world.creatures[6], ManaSite::center) &&
             (!roster || (geometry.legal(c.world.creatures[7], ManaSite::center) &&
                          geometry.ground(c.world.creatures[7], ManaSite::center))),
         "mana battle requires the open Plains stand");
    c.world.human[0] = true;
    if (isVeterancyBattle(bytes))
      initializeVeterancy(c);
  }
  cs::prepareNativeContinuation(c, p.native);
  p.bytes = std::move(bytes);
  return p;
}
} // namespace mnm::encounter
