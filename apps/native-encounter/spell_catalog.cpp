#include "spell_catalog.hpp"
#include "../../game/simulation/pe32_spell_handlers.hpp"
#include "../../reconstruction/animation/controller.hpp"
#include "../../reconstruction/creature-ai/ownership_helpers.hpp"
#include "../../reconstruction/rendering/creature_footprint.hpp"
#include "../../reconstruction/rendering/effect_motion_initializer.hpp"
#include "../command-session/native_geometry.hpp"
#include "../command-session/native_owner_sources.hpp"
#include "../command-session/native_regional.hpp"
#include "../command-session/native_regional_graph.hpp"
#include "../command-session/native_wizard_state.hpp"
#include <algorithm>
#include <charconv>
#include <climits>
#include <cmath>
#include <cstring>
#include <sstream>
#include <stdexcept>

namespace mnm::encounter {
namespace {
namespace m = cs::model;
namespace r = reconstruction;
namespace cast = reconstruction::casting;

void need(bool ok, const char *why) {
  if (!ok)
    throw std::invalid_argument(why);
}

unsigned increment(unsigned &n) {
  need(n != UINT32_MAX, "spell catalog counter exhausted");
  return ++n;
}

bool living(const m::AutonomousCreature &a) {
  return a.ai.active && a.ai.health != 0;
}

int parseInt(const std::string &text, int fallback = 0) {
  const auto first = text.find_first_not_of(" \t\r\n");
  if (first == std::string::npos)
    return fallback;
  const auto last = text.find_last_not_of(" \t\r\n");
  const auto trimmed = text.substr(first, last - first + 1);
  int value = fallback;
  const auto res = std::from_chars(trimmed.data(), trimmed.data() + trimmed.size(), value);
  return (res.ec == std::errc{} && res.ptr == trimmed.data() + trimmed.size())
             ? value
             : fallback;
}

int cfgInt(const assets::Config &cfg, const std::string &section,
           const char *key, int fallback = 0) {
  const auto *v = cfg.find(section, key);
  return v ? parseInt(*v, fallback) : fallback;
}

bool cfgBool(const assets::Config &cfg, const std::string &section,
             const char *key, bool fallback = false) {
  const auto *v = cfg.find(section, key);
  if (!v)
    return fallback;
  std::string s = *v;
  std::transform(s.begin(), s.end(), s.begin(),
                 [](unsigned char ch) { return char(std::toupper(ch)); });
  return s.find("TRUE") != std::string::npos;
}

unsigned cellChebyshev(m::Cell a, m::Cell b) {
  return unsigned(std::max(std::abs(a.x - b.x), std::abs(a.y - b.y)));
}

bool withinRadius(m::Cell a, m::Cell b, unsigned radius) {
  const int dx = a.x - b.x;
  const int dy = a.y - b.y;
  return dx * dx + dy * dy <= int(radius * radius) && std::abs(a.z - b.z) <= 3;
}

bool isAllied(const cs::Continuation &c, int ownerA, int ownerB) {
  if (ownerA < 0 || ownerA >= 8 || ownerB < 0 || ownerB >= 8)
    return false;
  return c.world.relation[unsigned(ownerA)][unsigned(ownerB)] != 0;
}

const cs::NativeSpellMetadata &spellMetaFor(const cs::NativeWizardState &s,
                                            unsigned spell) {
  static const cs::NativeSpellMetadata kEmpty{};
  if (spell < s.spellMeta.size())
    return s.spellMeta[spell];
  return kEmpty;
}

void addWizardMana(cs::NativeWizardState &s, unsigned actor, unsigned deltaFixed) {
  auto it = std::find_if(s.controllers.begin(), s.controllers.end(),
                         [actor](const auto &v) { return v.actor == actor; });
  if (it == s.controllers.end())
    return;
  auto &value = s.admission.resource.at(actor);
  value = game::pe32AddManaFp8(static_cast<std::int32_t>(value),
                               static_cast<std::int32_t>(deltaFixed),
                               it->maximumMana);
}

unsigned targetMagicResistFor(const cs::Continuation &c, const Profile &profile,
                              unsigned slot) {
  if (slot >= c.world.creatures.size())
    return 0u;
  const auto &a = c.world.creatures[slot];
  if (m::isWizardKind(a.ai.kind) && c.native.wizards) {
    for (const auto &ctrl : c.native.wizards->controllers) {
      if (ctrl.actor == slot)
        return ctrl.spellbook.magicResistance;
    }
  }
  unsigned baseMr =
      a.ai.type < profile.native.types.size() ? profile.native.types[a.ai.type].magicResist : 0u;
  if (isCombatCreature(a.ai.type)) {
    const unsigned rank = pe32CreatureRank(c, profile, {slot, c.generations.at(slot)});
    if (rank > 0u) {
      baseMr = unsigned(std::max<std::int32_t>(
          0, game::pe32ApplyCreatureRankBooster(int(baseMr), rank, profile.pe32ManaSystemRules)));
    }
    if (slot < c.execution.size() && c.execution[slot].power84 > 0u)
      return std::max(baseMr, c.execution[slot].power84);
  }
  return baseMr;
}

int targetMagicResist(const cs::Continuation &c, const Profile &profile,
                      const m::AutonomousCreature &target) {
  return int(targetMagicResistFor(c, profile, target.ai.slot));
}

int targetFireDamage(const Profile &profile, const m::AutonomousCreature &target) {
  if (target.ai.type < profile.native.types.size())
    return int(profile.native.types[target.ai.type].burnDamage);
  return 0;
}

bool targetCanFly(const Profile &profile, const m::AutonomousCreature &target) {
  return target.ai.type < profile.native.types.size() &&
         profile.native.types[target.ai.type].canFly;
}

int spellManaCost(const cs::NativeWizardState &s, unsigned spell) {
  if (spell < s.admission.spells.size())
    return int(s.admission.spells[spell].cost);
  return 0;
}

bool isWizardCaster(const cs::Continuation &c, unsigned actor) {
  return actor < c.world.creatures.size() &&
         m::isWizardKind(c.world.creatures.at(actor).ai.kind);
}

bool isTargetMagicImmune(const cs::Continuation &c, unsigned slot,
                         const Profile *profile = nullptr) {
  if (slot >= c.maintenance.size() || slot >= c.execution.size())
    return false;
  // Exact PE32 IsMagicImmune (0x004937b0): Hex Pendant (+0x821).
  // Excalibur (spell 83) pairs status821 with valueScale8ed > baseCombat, so check both
  // active Hex Pendant artifact tracking (object 17) and un-boosted status821.
  if (hasActiveArtifactEffect(c, slot, 17u))
    return true;
  const unsigned baseCombat =
      (profile && slot < c.world.creatures.size() &&
       m::isWizardKind(c.world.creatures[slot].ai.kind))
          ? profile->wizardBaseCombatRating(slot)
          : 0u;
  return c.maintenance[slot].status821 > 0u &&
         c.execution[slot].valueScale8ed == baseCombat;
}

game::Pe32WizardEquipMode activeEquipModeFor(const cs::Continuation &c,
                                             const Profile &profile,
                                             const m::AutonomousCreature &target,
                                             const r::combat::CreatureExecution &exec,
                                             const r::combat::CreatureMaintenance &maint,
                                             game::Pe32WizardEquipMode requested) {
  // Check whether the exact requested equipment mode is already active on target.
  const unsigned baseCombat =
      m::isWizardKind(target.ai.kind) ? profile.wizardBaseCombatRating(target.ai.slot) : 0u;
  if (requested == game::Pe32WizardEquipMode::excalibur &&
      maint.status821 > 0 && exec.valueScale8ed > baseCombat)
    return game::Pe32WizardEquipMode::excalibur;
  if (requested == game::Pe32WizardEquipMode::scythianBow &&
      maint.status8c5 > 0 && target.rangedDistance > 0 &&
      !hasActiveArtifactEffect(c, target.ai.slot, 21u))
    return game::Pe32WizardEquipMode::scythianBow;
  if (requested == game::Pe32WizardEquipMode::ornithopter && maint.flight809 > 0)
    return game::Pe32WizardEquipMode::ornithopter;
  return game::Pe32WizardEquipMode::none;
}

std::optional<m::Cell> findLegalStandNear(cs::NativeCreatureGeometry &geometry,
                                          const m::AutonomousCreature &probe,
                                          m::Cell center, m::Extent dims,
                                          int maxRadius) {
  const int maxX = std::max(1, dims.x - int(probe.width));
  const int maxY = std::max(1, dims.y - int(probe.width));
  for (int radius = 0; radius <= maxRadius; ++radius) {
    for (int dy = -radius; dy <= radius; ++dy) {
      for (int dx = -radius; dx <= radius; ++dx) {
        if (std::max(std::abs(dx), std::abs(dy)) != radius)
          continue;
        const int nx = center.x + dx;
        const int ny = center.y + dy;
        if (nx < 1 || nx > maxX || ny < 1 || ny > maxY)
          continue;
        for (int dz : {0, 1, -1, 2, -2}) {
          const int nz = center.z + dz;
          if (nz < 1 || nz >= dims.z - 1)
            continue;
          const m::Cell q{nx, ny, nz};
          if (geometry.legal(probe, q) && geometry.ground(probe, q))
            return q;
        }
      }
    }
  }
  return std::nullopt;
}

void notifySpellAttackRetaliation(cs::Continuation &c,
                                  m::AutonomousCreature &victim,
                                  unsigned sourceSlot) {
  // Exact Chaos.exe 0x00493790: record attacker slot (+1) and age=100 so
  // selectRetaliation (0x005194e6) responds on subsequent AI ticks.
  if (!living(victim) || sourceSlot >= c.world.creatures.size() ||
      sourceSlot == victim.ai.slot)
    return;
  victim.ai.recent = sourceSlot + 1u;
  victim.ai.age = 100;
}

void applyAreaDamageWithCallback(
    cs::Continuation &c,
    const std::function<void(m::AutonomousCreature &, int, int, unsigned)> &applyDmg,
    cs::NativeWizardState &s, unsigned source, unsigned owner,
    m::Cell center, unsigned radius, int damage,
    bool affectAllies, bool affectWizards, bool applyBurn,
    bool applyPoison, bool applyFear) {
  for (auto &a : c.world.creatures) {
    if (!living(a))
      continue;
    if (!affectWizards && m::isWizardKind(a.ai.kind))
      continue;
    if (!affectAllies && isAllied(c, int(owner), a.ai.owner))
      continue;
    if (!withinRadius(a.ai.position, center, radius))
      continue;
    const unsigned slot = a.ai.slot;
    if (isTargetMagicImmune(c, slot))
      continue;
    if (damage > 0) {
      if (!(applyBurn && a.protection8c9 > 0)) {
        applyDmg(a, damage, int(owner), source);
        increment(s.impacts);
        notifySpellAttackRetaliation(c, a, source);
      }
    }
    if (!living(a))
      continue;
    auto &maint = c.maintenance.at(slot);
    if (applyBurn && a.protection8c9 == 0) {
      // Exact PE32 finite on-fire timer (+0x744/+0x748/+0x74c); never status78c (Lucifer's Farewell).
      maint.status744 = std::max(maint.status744, 30u);
      maint.status748 = 0u;
      maint.status74c = owner;
    }
    if (applyPoison) {
      maint.status8d5 = std::min(100u, maint.status8d5 + 6u);
      maint.status8d9 = c.native.tick + 4u;
      maint.status8dd = owner;
    }
    if (applyFear && !m::isWizardKind(a.ai.kind)) {
      maint.status780 = std::max(maint.status780, 60u);
    }
  }
}

void applyAreaDamage(cs::Continuation &c, const cs::NativeConsequences &fx,
                     cs::NativeWizardState &s, unsigned source, unsigned owner,
                     m::Cell center, unsigned radius, int damage,
                     bool affectAllies, bool affectWizards, bool applyBurn,
                     bool applyPoison, bool applyFear) {
  applyAreaDamageWithCallback(c, fx.damage, s, source, owner, center, radius,
                              damage, affectAllies, affectWizards, applyBurn,
                              applyPoison, applyFear);
}

void pushFleeMove(cs::Continuation &c, const Profile &profile,
                  m::OwnedCreatureCommands &commands, m::AutonomousCreature &a,
                  m::Cell awayFrom) {
  if (!living(a) || a.ai.motion || a.block7c || a.block723 || a.block71c)
    return;
  cs::NativeCreatureGeometry geometry(c, profile.native);
  const int dx = a.ai.position.x - awayFrom.x;
  const int dy = a.ai.position.y - awayFrom.y;
  const int stepX = dx == 0 ? 1 : (dx > 0 ? 1 : -1);
  const int stepY = dy == 0 ? 0 : (dy > 0 ? 1 : -1);
  const auto dims = c.world.dimensions;
  const m::Cell goal{
      std::clamp(a.ai.position.x + stepX * 4, 1, std::max(1, dims.x - 2)),
      std::clamp(a.ai.position.y + stepY * 4, 1, std::max(1, dims.y - 2)),
      a.ai.position.z};
  if (auto stand = findLegalStandNear(geometry, a, goal, dims, 4))
    commands.move(a, *stand);
}

void applyDisenchant(cs::Continuation &c, const Profile &profile,
                     const cs::NativeConsequences &fx,
                     cs::NativeWizardState &s, unsigned owner, m::Cell center,
                     unsigned radius, unsigned currentEffectSlot) {
  const auto &disMeta = spellMetaFor(s, 43u);
  const unsigned disStrength =
      disMeta.strength > 0 ? unsigned(disMeta.strength) : game::kPe32DefaultDisenchantStrength;
  bool anyDispelled = false;
  for (auto &a : c.world.creatures) {
    if (!living(a) || !withinRadius(a.ai.position, center, radius))
      continue;
    // Exact 0x0048ba74..0x0048bb67 hyperbolic MR check on hostile creatures (DoMRCheck = TRUE).
    if (s.economy.originalRules && !isAllied(c, int(owner), a.ai.owner)) {
      const unsigned targetMr = targetMagicResistFor(c, profile, a.ai.slot);
      if (!game::pe32DisenchantStripsTarget(m::nextRandom(s.random), targetMr, disStrength))
        continue;
    }
    const unsigned slot = a.ai.slot;
    auto &maint = c.maintenance.at(slot);
    auto &exec = c.execution.at(slot);
    bool stripped = false;
    auto clearU = [&](unsigned &field) {
      if (field) {
        field = 0;
        stripped = true;
      }
    };
    clearU(exec.mitigation90);
    clearU(maint.timer94);
    if (a.ai.bloodLust) {
      a.ai.bloodLust = false;
      stripped = true;
    }
    clearU(maint.status778);
    clearU(maint.status77c);
    clearU(maint.status780);
    clearU(maint.status78c);
    if (maint.damageEffect.has_value()) {
      maint.damageEffect.reset();
      stripped = true;
    }
    clearU(maint.status821);
    clearU(maint.status8c5);
    clearU(maint.status8d5);
    clearU(maint.status744);
    clearU(maint.status114);
    clearU(maint.flight110);
    clearU(maint.flight809);
    clearU(maint.status819);
    clearU(maint.status81d);
    if (maint.status8cd != 0) {
      maint.status8cd = 0;
      stripped = true;
    }
    clearActorArtifactEffects(c, slot);
    if (a.specialVision && a.ai.type != 13) {
      a.specialVision = 0;
      stripped = true;
    }
    if (a.protection8c9) {
      a.protection8c9 = 0;
      stripped = true;
    }
    if (a.block723) {
      a.block723 = 0;
      stripped = true;
    }
    if (a.block71c) {
      a.block71c = 0;
      stripped = true;
    }
    const unsigned baseCombat =
        m::isWizardKind(a.ai.kind) ? profile.wizardBaseCombatRating(slot) : 0u;
    if (exec.valueScale8ed != baseCombat) {
      exec.valueScale8ed = baseCombat;
      stripped = true;
    }
    if (!a.ai.ranged && a.rangedDistance) {
      a.rangedDistance = 0;
      stripped = true;
    }
    if (a.flag104) {
      a.flag104 = 0;
      stripped = true;
    }
    // Banish Illusions (creatures with finite lifespan).
    if (maint.lifespan > 0 && !m::isWizardKind(a.ai.kind)) {
      maint.lifespan = 0;
      fx.maintenance.health(a, -int(a.ai.health), int(owner), true);
      stripped = true;
    }
    if (stripped) {
      exec.dirtyValue = 1;
      anyDispelled = true;
    }
  }
  // Cancel active persistent spell effects (totems, clouds, hazards, storms) in radius.
  for (unsigned i = 0; i < s.effects.size(); ++i) {
    if (i == currentEffectSlot)
      continue;
    auto &other = s.effects[i];
    if (!other.active || !other.extended)
      continue;
    const auto k = other.extended->kind;
    if ((k == cs::NativeExtendedEffectKind::persistentZone ||
         k == cs::NativeExtendedEffectKind::totem ||
         k == cs::NativeExtendedEffectKind::bombardment) &&
        withinRadius(other.extended->aim, center, radius)) {
      other.active = false;
      other.extended.reset();
      anyDispelled = true;
    }
  }
  if (anyDispelled)
    increment(s.dispels);
}

std::vector<m::Cell> applyBuryTerrainEdit(cs::Continuation &c,
                                          const Profile &profile,
                                          const cs::NativeConsequences &fx,
                                          unsigned source, unsigned owner,
                                          m::Cell aim, unsigned radius,
                                          int damage) {
  const auto dims = c.world.dimensions;
  std::vector<cs::NativeTerrainEdit> edits;
  std::vector<m::Cell> editedCells;

  auto hasLivingActorAt = [&](int x, int y, int z) -> bool {
    for (const auto &actor : c.world.creatures) {
      if (!actor.ai.active || actor.ai.health <= 0)
        continue;
      const int w = std::max(1, int(actor.width));
      const int h = std::max(1, int(actor.height));
      if (x >= actor.ai.position.x && x < actor.ai.position.x + w &&
          y >= actor.ai.position.y && y < actor.ai.position.y + w &&
          z >= actor.ai.position.z && z < actor.ai.position.z + h) {
        return true;
      }
    }
    return false;
  };

  auto isFullSolid = [&](std::uint16_t k) -> bool {
    return k != 0 && k < profile.native.terrain.size() &&
           profile.native.terrain[k].classification_94 == 16;
  };
  std::uint16_t fallbackSolidKind = 0;
  bool searchedFallback = false;
  auto getFallbackSolidKind = [&]() -> std::uint16_t {
    if (searchedFallback)
      return fallbackSolidKind;
    searchedFallback = true;
    // Prefer the nearest visible full-height solid block near ground level so
    // raised Bury earth always uses authentic terrain art from this realm.
    const int maxZ = std::clamp(aim.z + 1, 0, std::max(0, dims.z - 1));
    int bestDist = std::numeric_limits<int>::max();
    for (int z = 0; z <= maxZ; ++z) {
      for (int y = 0; y < dims.y; ++y) {
        for (int x = 0; x < dims.x; ++x) {
          const std::size_t idx =
              (std::size_t(z) * unsigned(dims.y) + unsigned(y)) * unsigned(dims.x) +
              unsigned(x);
          const auto &cell = c.native.cells[idx];
          if (isFullSolid(cell.kind) && !(cell.flags & 0x4000u) &&
              !(cell.links & 0x80u)) {
            const int d = std::abs(x - aim.x) + std::abs(y - aim.y) +
                          std::abs(z - aim.z) * 4;
            if (d < bestDist) {
              bestDist = d;
              fallbackSolidKind = cell.kind;
            }
          }
        }
      }
    }
    if (fallbackSolidKind != 0)
      return fallbackSolidKind;
    for (const auto &cell : c.native.cells) {
      if (isFullSolid(cell.kind) && !(cell.flags & 0x4000u) &&
          !(cell.links & 0x80u)) {
        fallbackSolidKind = cell.kind;
        return fallbackSolidKind;
      }
    }
    for (std::size_t k = 1; k < profile.native.terrain.size(); ++k) {
      if (profile.native.terrain[k].classification_94 == 16) {
        fallbackSolidKind = std::uint16_t(k);
        return fallbackSolidKind;
      }
    }
    return 0;
  };

  for (int dy = -1; dy <= 1; ++dy) {
    for (int dx = -1; dx <= 1; ++dx) {
      const int nx = aim.x + dx;
      const int ny = aim.y + dy;
      if (nx < 1 || nx >= dims.x - 1 || ny < 1 || ny >= dims.y - 1)
        continue;
      // Locate the highest terrain surface tile in this column (either a full
      // solid block h==16 or a flat ground carpet 0 < h < 16) so Bury raises
      // authentic 3D solid earthen blocks from the realm's own terrain art.
      const int scanTop = std::clamp(aim.z, 0, std::max(0, dims.z - 2));
      int surfaceZ = -1;
      std::uint16_t surfaceKind = 0;
      int surfaceH = 0;
      for (int z = scanTop; z >= 0; --z) {
        const std::size_t gIdx =
            (std::size_t(z) * unsigned(dims.y) + unsigned(ny)) * unsigned(dims.x) +
            unsigned(nx);
        if (gIdx >= c.native.cells.size())
          continue;
        const std::uint16_t k = c.native.cells[gIdx].kind;
        if (k != 0 && k < profile.native.terrain.size() &&
            profile.native.terrain[k].classification_94 > 0) {
          surfaceZ = z;
          surfaceKind = k;
          surfaceH = profile.native.terrain[k].classification_94;
          break;
        }
      }
      if (surfaceZ < 0)
        continue;
      const int raiseZ = (surfaceH >= 16) ? (surfaceZ + 1) : surfaceZ;
      if (raiseZ < 0 || raiseZ >= dims.z - 1)
        continue;
      const std::size_t rIdx =
          (std::size_t(raiseZ) * unsigned(dims.y) + unsigned(ny)) * unsigned(dims.x) +
          unsigned(nx);
      if (rIdx >= c.native.cells.size())
        continue;
      const std::uint16_t rk = c.native.cells[rIdx].kind;
      const bool alreadySolid =
          rk != 0 && rk < profile.native.terrain.size() &&
          profile.native.terrain[rk].classification_94 >= 16;
      const std::uint16_t blockKind =
          (surfaceH >= 16) ? surfaceKind : getFallbackSolidKind();
      if (blockKind != 0 && !alreadySolid &&
          c.native.cells[rIdx].occupant == 0xffff &&
          !hasLivingActorAt(nx, ny, raiseZ)) {
        // Place a visible solid ground block (clearing 0x4000 hidden/blocked flag);
        // classification_94 == 16 makes it a genuine 3D raised mound and obstacle.
        edits.push_back({{nx, ny, raiseZ}, blockKind, 0x4000u, 0u});
        editedCells.push_back({nx, ny, raiseZ});
        // If raiseZ held a shallow surface topper (e.g. grass carpet, height < 16),
        // lift it onto the top of the newly raised earth block when free.
        const std::uint16_t topperKind =
            (rk != 0 && rk < profile.native.terrain.size() &&
             profile.native.terrain[rk].classification_94 < 16)
                ? rk
                : std::uint16_t(0);
        if (topperKind != 0 && raiseZ + 1 < dims.z - 1) {
          const int capZ = raiseZ + 1;
          const std::size_t capIdx =
              (std::size_t(capZ) * unsigned(dims.y) + unsigned(ny)) *
                  unsigned(dims.x) +
              unsigned(nx);
          if (capIdx < c.native.cells.size() &&
              c.native.cells[capIdx].kind == 0 &&
              c.native.cells[capIdx].occupant == 0xffff &&
              !hasLivingActorAt(nx, ny, capZ)) {
            edits.push_back({{nx, ny, capZ}, topperKind, 0x4000u, 0u});
          }
        }
        continue;
      }
    }
  }

  // Fallback for crowded or flat-ceiling columns so Bury always edits terrain cleanly.
  if (edits.empty()) {
    for (int dy = -1; dy <= 1; ++dy) {
      for (int dx = -1; dx <= 1; ++dx) {
        const int nx = aim.x + dx;
        const int ny = aim.y + dy;
        if (nx < 1 || nx >= dims.x - 1 || ny < 1 || ny >= dims.y - 1)
          continue;
        const int nz = std::clamp(aim.z, 1, std::max(1, dims.z - 2));
        const std::size_t idx =
            (std::size_t(nz) * unsigned(dims.y) + unsigned(ny)) * unsigned(dims.x) +
            unsigned(nx);
        if (idx >= c.native.cells.size())
          continue;
        const auto occupant = c.native.cells[idx].occupant;
        if (occupant != 0xffff &&
            m::isWizardKind(c.world.creatures.at(occupant - 1).ai.kind))
          continue;
        edits.push_back({{nx, ny, nz}, c.native.cells[idx].kind, 0x4000u, 0x4000u});
        editedCells.push_back({nx, ny, nz});
      }
    }
  }

  if (!edits.empty()) {
    cs::editNativeTerrain(c, profile.native, edits);
    // editNativeTerrain move-assigns c; re-acquire wizards state afterwards.
    increment(c.native.wizards->terrainEdits);
  }
  // Exact PE32 Bury creature hit (0x0048d35c..0x0048d3ea + 0x00515f30 Creature::Bury):
  // SPELL_38.Damage (35) is strictly the terrain fissure parameter; creature resist
  // uses SPELL_38.SpellStrength (0) and Creature::Bury deals zero HP damage, instead
  // setting sink countdown (+0x750 = 0, +0xcff = (TileHeight + 3) * 10).
  (void)fx;
  (void)source;
  (void)damage;
  auto &ws = *c.native.wizards;
  const auto &buryMeta = spellMetaFor(ws, 38u);
  const int buryStrength = buryMeta.strength;
  for (auto &a : c.world.creatures) {
    if (!living(a) || m::isWizardKind(a.ai.kind) ||
        isAllied(c, int(owner), a.ai.owner) ||
        !withinRadius(a.ai.position, aim, radius) ||
        isTargetMagicImmune(c, a.ai.slot))
      continue;
    const auto buryRes = game::pe32EvaluateBuryTarget(
        m::nextRandom(ws.random), buryStrength, int(a.ai.type),
        targetMagicResist(c, profile, a), buryMeta.checkMR);
    if (buryRes.buried) {
      auto &maint = c.maintenance.at(a.ai.slot);
      maint.marker750 = 0u;
      maint.lifespan = int(a.height + 3u) * 10;
      a.block723 = 1u;
      increment(ws.impacts);
    }
  }
  return editedCells;
}

void executeChainLightning(cs::Continuation &c, const cs::NativeConsequences &fx,
                           cs::NativeWizardState &s,
                           cs::NativeExtendedEffect &ex) {
  unsigned current = ex.target;
  unsigned maxHops = std::max(1u, ex.hopsRemaining);
  int baseDamage = std::max(1, ex.damage);
  for (unsigned hop = 0; hop < maxHops; ++hop) {
    if (current >= c.world.creatures.size())
      break;
    auto &victim = c.world.creatures.at(current);
    if (!living(victim))
      break;
    ex.visitedActors.push_back(current);
    ex.trailCells.push_back(victim.ai.position);
    if (!isTargetMagicImmune(c, victim.ai.slot)) {
      const int hopDamage = s.economy.originalRules
                                ? baseDamage
                                : std::max(1, (baseDamage * int(maxHops - hop)) / int(maxHops));
      fx.damage(victim, hopDamage, int(ex.owner), ex.source);
      increment(s.impacts);
      ++ex.appliedCount;
    }
    notifySpellAttackRetaliation(c, victim, ex.source);

    // Select nearest unvisited living actor within jump range (6 cells).
    unsigned nextTarget = UINT32_MAX;
    unsigned bestDist = UINT32_MAX;
    const m::Cell fromPos = victim.ai.position;
    for (const auto &cand : c.world.creatures) {
      if (!living(cand))
        continue;
      if (cand.ai.slot == ex.source)
        continue;
      if (std::find(ex.visitedActors.begin(), ex.visitedActors.end(),
                    cand.ai.slot) != ex.visitedActors.end())
        continue;
      const unsigned d = cellChebyshev(fromPos, cand.ai.position);
      if (d <= 6u && d < bestDist) {
        bestDist = d;
        nextTarget = cand.ai.slot;
      }
    }
    if (nextTarget == UINT32_MAX)
      break;
    current = nextTarget;
  }
  ex.hopsRemaining = 0;
  ex.resolved = true;
}

void executeDirectLightning(cs::Continuation &c, const Profile &profile,
                            const cs::NativeConsequences &fx,
                            cs::NativeWizardState &s,
                            cs::NativeExtendedEffect &ex) {
  // Record Bresenham-like cell trail from origin to aim and strike target/ray.
  const m::Cell from = ex.origin;
  const m::Cell to = ex.target < c.world.creatures.size()
                         ? c.world.creatures.at(ex.target).ai.position
                         : ex.aim;
  const int steps = std::max({1, std::abs(to.x - from.x), std::abs(to.y - from.y)});
  const unsigned cap = std::min(unsigned(steps), 32u);
  for (unsigned k = 0; k <= cap && ex.trailCells.size() < 64; ++k) {
    const int x = from.x + ((to.x - from.x) * int(k)) / int(std::max(1u, cap));
    const int y = from.y + ((to.y - from.y) * int(k)) / int(std::max(1u, cap));
    const int z = from.z + ((to.z - from.z) * int(k)) / int(std::max(1u, cap));
    ex.trailCells.push_back({x, y, z});
  }
  if (ex.target < c.world.creatures.size()) {
    auto &victim = c.world.creatures.at(ex.target);
    if (living(victim)) {
      if (!isTargetMagicImmune(c, victim.ai.slot)) {
        fx.damage(victim, std::max(1, ex.damage), int(ex.owner), ex.source);
        increment(s.impacts);
        ++ex.appliedCount;
      }
      // Chaos.exe 0x0048dcd9..0x0048dcf1 -> 0x00493790: notify target of spell attacker.
      notifySpellAttackRetaliation(c, victim, ex.source);
    }
  }
  // Exact Chaos.exe 0x0048dd00..0x0048dd6a: roll prng(0..99); on non-water tiles,
  // if roll >= SPELL[72].Duration (1, i.e. 99% chance), morph to SPELL_58 Fire
  // which ignites the struck target (+0x744 = species.burnTime) when not fire-immune.
  bool isWaterTile = false;
  const auto dims = c.world.dimensions;
  if (to.x >= 0 && to.x < dims.x && to.y >= 0 && to.y < dims.y &&
      to.z >= 0 && to.z < dims.z) {
    const std::size_t idx =
        (std::size_t(to.z) * unsigned(dims.y) + unsigned(to.y)) *
            unsigned(dims.x) +
        unsigned(to.x);
    if (idx < c.native.cells.size())
      isWaterTile = (c.native.cells[idx].flags & 0x10u) != 0u;
  }
  const unsigned roll = m::nextRandom(s.random) % 100u;
  const unsigned fireThreshold =
      (72u < s.spells.size() && s.spells[72u].duration > 0)
          ? unsigned(s.spells[72u].duration)
          : 1u;
  if (!isWaterTile && roll >= fireThreshold &&
      ex.target < c.world.creatures.size()) {
    auto &victim = c.world.creatures.at(ex.target);
    if (living(victim) && !isTargetMagicImmune(c, victim.ai.slot) &&
        victim.protection8c9 == 0u) {
      const unsigned burnTime =
          victim.ai.type < profile.native.types.size()
              ? profile.native.types[victim.ai.type].burnTime
              : 0u;
      if (burnTime > 0u) {
        auto &maint = c.maintenance.at(victim.ai.slot);
        maint.status744 = std::max(maint.status744, burnTime);
        maint.status748 = 0u;
        maint.status74c = ex.owner;
      }
    }
  }
  ex.resolved = true;
}

void applyTargetedStatus(cs::Continuation &c, const Profile &profile,
                         m::OwnedCreatureCommands &commands,
                         const cs::NativeConsequences &fx,
                         cs::NativeWizardState &s, unsigned spell,
                         cs::NativeExtendedEffect &ex) {
  const bool wizCaster = isWizardCaster(c, ex.source);
  const int manaCost = spellManaCost(s, spell);
  const bool targetInBounds = ex.target < c.world.creatures.size();
  const bool targetAlive = targetInBounds && living(c.world.creatures.at(ex.target)) &&
                           !c.world.creatures.at(ex.target).block7c;
  if (!targetAlive) {
    // Exact PE32 missing/dead target mana refunds (ManaCost << 8 via AddMana):
    // Levitate (80), Lure (50), Lucifer's Farewell (79), and Wizard Equipment (83/78/84).
    if (spell == 80u) {
      const auto res = game::pe32EvaluateLevitateCast({}, manaCost, wizCaster);
      if (res.manaRefundFp8 > 0)
        addWizardMana(s, ex.source, res.manaRefundFp8);
    } else if (spell == 50u) {
      const auto res = game::pe32EvaluateLureCast(false, 200, manaCost, wizCaster);
      if (res.manaRefundFp8 > 0)
        addWizardMana(s, ex.source, res.manaRefundFp8);
    } else if (spell == 79u) {
      const auto res = game::pe32EvaluateLucifersFarewellArm(
          false, false, 0, c.native.tick, 1, manaCost, wizCaster);
      if (res.manaRefundFp8 > 0)
        addWizardMana(s, ex.source, res.manaRefundFp8);
    } else if (const auto eqMode = game::pe32WizardEquipModeForSpell(spell);
               eqMode != game::Pe32WizardEquipMode::none) {
      const auto res = game::pe32EvaluateWizardEquip(
          eqMode, false, false, game::Pe32WizardEquipMode::none, manaCost, wizCaster);
      if (res.manaRefundFp8 > 0)
        addWizardMana(s, ex.source, res.manaRefundFp8);
    }
    ex.resolved = true;
    return;
  }
  auto &target = c.world.creatures.at(ex.target);
  const auto &sp = s.spells.at(spell);
  const auto &meta = spellMetaFor(s, spell);
  const unsigned dur = unsigned(std::max(1, sp.duration > 0 ? sp.duration : 200));
  auto &maint = c.maintenance.at(ex.target);
  auto &exec = c.execution.at(ex.target);
  const auto passesPe32Resist = [&]() -> bool {
    if (!s.economy.originalRules || (!meta.checkMR && !meta.checkIT && !meta.checkBR))
      return true;
    const unsigned str = unsigned(std::max(1, meta.strength > 0 ? meta.strength : 10));
    const unsigned targetMr = targetMagicResistFor(c, profile, ex.target);
    return game::pe32SpellLandsFromPrng(m::nextRandom(s.random), str, targetMr,
                                        meta.checkMR, meta.checkIT, meta.checkBR);
  };

  const auto cat = cs::classifyWizardSpell(spell);
  if ((cat == cs::NativeSpellCategory::enemyDebuff || spell == 68u) &&
      isTargetMagicImmune(c, ex.target)) {
    ex.resolved = true;
    return;
  }

  switch (spell) {
  case 74: // Iron Skin (0x0048d808, default Duration = 800)
    exec.mitigation90 = sp.duration > 0 ? unsigned(sp.duration) : game::kPe32DefaultIronSkinDuration;
    exec.dirtyValue = 1;
    break;
  case 82: // Haste (0x0048c640, default Duration = 700)
    maint.status77c = sp.duration > 0 ? unsigned(sp.duration) : game::kPe32DefaultHasteDuration;
    maint.status778 = 0;
    exec.dirtyValue = 1;
    break;
  case 68: // Sloth (single target fallback)
    if (!passesPe32Resist())
      break;
    maint.status778 = dur;
    maint.status77c = 0;
    exec.dirtyValue = 1;
    break;
  case 83: // Excalibur (Creature::EquipWizardMode mode=1, 0x0051ff00)
  case 78: // Scythian Bow (Creature::EquipWizardMode mode=2, 0x0051ff00)
  case 84: // Ornithopter (Creature::EquipWizardMode mode=3, 0x0051ff00)
  {
    const auto reqMode = game::pe32WizardEquipModeForSpell(spell);
    const auto curMode = activeEquipModeFor(c, profile, target, exec, maint, reqMode);
    const auto eq = game::pe32EvaluateWizardEquip(
        reqMode, living(target), targetCanFly(profile, target), curMode, manaCost, wizCaster);
    if (!eq.equipped) {
      if (eq.manaRefundFp8 > 0)
        addWizardMana(s, ex.source, eq.manaRefundFp8);
      ex.resolved = true;
      return;
    }
    if (spell == 83u) {
      const unsigned baseCombat =
          m::isWizardKind(target.ai.kind) ? profile.wizardBaseCombatRating(target.ai.slot) : 0u;
      exec.valueScale8ed = baseCombat + unsigned(std::max(1, meta.damage > 0 ? meta.damage : 15));
      maint.status821 = dur;
    } else if (spell == 78u) {
      target.rangedDistance = unsigned(std::max(4, sp.range > 0 ? sp.range : 12));
      maint.status8c5 = std::max(200u, dur);
    } else {
      if (profile.native.types.at(target.ai.type).scalar.type_d8[24] != 0)
        target.flag104 = 1;
      target.protection8c9 = dur;
      maint.flight110 = 0;
      maint.flight809 = dur;
    }
    exec.dirtyValue = 1;
    break;
  }
  case 85: // Invisibility (0x0048b6d6: refused on illusions, default Duration = 600)
    if (!game::pe32CanApplyInvisibility(maint.lifespan > 0))
      break;
    target.specialVision =
        sp.duration > 0 ? unsigned(sp.duration) : game::kPe32DefaultInvisibilityDuration;
    exec.dirtyValue = 1;
    break;
  case 44: // Earthbind (0x0048b722: hyperbolic MR check + duration_frames = SPELL[44].Duration / target->MR)
    if (!passesPe32Resist())
      break;
    if (target.flag104 || target.ai.flying || maint.flight809 > 0 ||
        maint.status819 > 0) {
      fx.damage(target, std::max(1, meta.damage > 0 ? meta.damage : 50),
                int(ex.owner), ex.source);
      increment(s.impacts);
    }
    if (living(target)) {
      const int mr = targetMagicResist(c, profile, target);
      const unsigned ebFrames = game::pe32EarthbindDurationFrames(
          sp.duration > 0 ? sp.duration : 12000, mr);
      target.flag104 = 0;
      target.ai.flying = 0;
      maint.flight809 = 0;
      maint.status819 = 0;
      maint.flight110 = std::max(1u, ebFrames);
      target.block71c = 1;
      exec.dirtyValue = 1;
    }
    break;
  case 46: // Gorgon Stare (PE32 +0x8cd petrification -> permanent -1 stone, state 0x43, DoMRCheck=TRUE)
    if (!m::isWizardKind(target.ai.kind) && passesPe32Resist()) {
      commands.reset(target);
      if (maint.status8cd == 0)
        maint.status8cd = 30; // Data1=30 ticks -> maintainCreature transitions 1 -> -1 permanent stone
      target.block723 = 1;
      target.block71c = 1;
      exec.dirtyValue = 1;
    }
    break;
  case 80: // Levitate (0x0048bcd6: airborne/immobile/dead guards + ManaCost << 8 refund)
  {
    const game::Pe32LevitateTargetState levState{
        living(target) && !m::isWizardKind(target.ai.kind),
        maint.status819 > 0 || target.ai.flying != 0 || target.flag104 != 0,
        target.block723 != 0 || maint.status114 != 0 || maint.status8cd != 0,
        maint.status819 > 0,
    };
    const auto lev = game::pe32EvaluateLevitateCast(levState, manaCost, wizCaster);
    if (!lev.applied) {
      if (lev.manaRefundFp8 > 0)
        addWizardMana(s, ex.source, lev.manaRefundFp8);
      ex.resolved = true;
      return;
    }
    commands.reset(target);
    maint.status819 = std::min(dur, 700u);
    target.block723 = 1;
    exec.dirtyValue = 1;
    break;
  }
  case 50: // Lure (0x0048d033: Duration=200 + missing/dead target ManaCost << 8 refund)
  {
    const bool validLureTarget = living(target) && !m::isWizardKind(target.ai.kind);
    const auto lure = game::pe32EvaluateLureCast(
        validLureTarget, sp.duration > 0 ? sp.duration : 200, manaCost, wizCaster);
    if (!lure.applied) {
      if (lure.manaRefundFp8 > 0)
        addWizardMana(s, ex.source, lure.manaRefundFp8);
      ex.resolved = true;
      return;
    }
    maint.status780 = std::max(1u, lure.lureTimerFrames);
    const m::Cell casterPos = c.world.creatures.at(ex.source).ai.position;
    cs::NativeCreatureGeometry geometry(c, profile.native);
    if (auto stand = findLegalStandNear(geometry, target, casterPos,
                                        c.world.dimensions, 4))
      commands.move(target, *stand);
    break;
  }
  case 97: // Hypnotic Gaze (0x0048e5ca: valid target & caster)
    if (!m::isWizardKind(target.ai.kind) && passesPe32Resist()) {
      maint.status780 = std::min(dur, 200u);
      const m::Cell casterPos = c.world.creatures.at(ex.source).ai.position;
      cs::NativeCreatureGeometry geometry(c, profile.native);
      if (auto stand = findLegalStandNear(geometry, target, casterPos,
                                          c.world.dimensions, 4))
        commands.move(target, *stand);
    }
    break;
  case 54: // Subversion (0x0048be83: wizard species guard + hyperbolic MR check S=8)
    if (!m::isWizardKind(target.ai.kind) && target.ai.owner != int(ex.owner)) {
      const int mr = targetMagicResist(c, profile, target);
      const auto sub = game::pe32EvaluateSubversionCast(
          m::nextRandom(s.random), meta.strength > 0 ? meta.strength : 8,
          int(target.ai.type), mr, meta.checkMR);
      if (sub.succeeded) {
        target.ai.owner = int(ex.owner);
        commands.reset(target);
        // Clear hostile targeting on peers whose allegiance just changed.
        for (auto &peer : c.world.creatures) {
          if (peer.ai.active && peer.ai.target == int(ex.target) &&
              isAllied(c, peer.ai.owner, target.ai.owner))
            commands.reset(peer);
        }
        if (c.native.ownerVisibility) {
          const auto &sharing = c.native.ownerVisibility->sharing;
          for (unsigned obs = 0; obs < 8; ++obs)
            target.ai.visible[obs] =
                (obs == ex.owner ||
                 (c.world.relation[ex.owner][obs] && sharing[ex.owner][obs]))
                    ? 30
                    : 0;
        }
        cs::updateNativeWorldPlannerSources(c);
        increment(s.subversions);
      }
    }
    break;
  case 60: // Unsummon (0x0048c589..0x0048c5de: proportional HP & Illusion mana refund)
    if (!m::isWizardKind(target.ai.kind) && target.ai.owner == int(ex.owner)) {
      const unsigned baseCost =
          target.ai.type < s.admission.spells.size()
              ? s.admission.spells[target.ai.type].cost
              : 10u;
      const unsigned illusionCost =
          (game::kPe32IllusionSpellId < s.admission.spells.size() &&
           s.admission.spells[game::kPe32IllusionSpellId].cost > 0u)
              ? s.admission.spells[game::kPe32IllusionSpellId].cost
              : game::kPe32DefaultIllusionManaCost;
      const bool isIllusion = (maint.lifespan > 0);
      const unsigned refundFp8 =
          s.economy.originalRules
              ? game::pe32UnsummonManaRefundFp8(baseCost, target.ai.health,
                                                target.ai.maximumHealth, isIllusion,
                                                illusionCost)
              : (((baseCost * 50u) / 100u) * 256u);
      addWizardMana(s, ex.source, refundFp8);
      fx.maintenance.health(target, -int(target.ai.health), int(ex.owner), true);
    }
    break;
  case 79: // Lucifer's Farewell (0x0048e2f3 + 0x00520690 + 0x0050a468: arm DOT, explode on death)
  {
    const bool eligibleAlly =
        living(target) && !m::isWizardKind(target.ai.kind) && target.ai.owner == int(ex.owner);
    const bool alreadyArmed = maint.status78c != 0u && maint.damageEffect.has_value();
    const auto lf = game::pe32EvaluateLucifersFarewellArm(
        eligibleAlly, alreadyArmed, int(target.ai.health), c.native.tick,
        sp.duration > 0 ? sp.duration : 1, manaCost, wizCaster,
        maint.damageEffect.has_value());
    if (!lf.armed) {
      if (lf.manaRefundFp8 > 0)
        addWizardMana(s, ex.source, lf.manaRefundFp8);
      ex.resolved = true;
      return;
    }
    maint.status78c = unsigned(lf.armedPayloadHp);
    maint.status790 = lf.detonateTick;
    maint.damageEffect = ex.source; // PE32 +0x794 arming handle / caster slot
    break;
  }
  case 90: // Creature Explode (immediate sacrifice AoE blast on living non-wizard friendly creature)
    if (living(target) && !m::isWizardKind(target.ai.kind) &&
        target.ai.owner == int(ex.owner)) {
      performCreatureExplosion(c, profile, fx, ex.source, ex.target,
                               std::max(1, meta.damage > 0 ? meta.damage : 60),
                               std::max(3u, meta.radius));
    }
    break;
  default:
    break;
  }
  ++ex.appliedCount;
  ex.resolved = true;
}

} // namespace

void loadSpellCatalogMetadata(const assets::Config &spellsCfg,
                              const assets::Config &chaosCfg,
                              const assets::Config &mitemsCfg,
                              cs::NativeWizardState &state) {
  // Parse chaos.cfg EffectRadius = count, SMALL, MEDIUM, LARGE
  std::array<unsigned, 3> radii{{3u, 5u, 7u}};
  if (const auto *radStr = chaosCfg.find("GLOBAL_OPTIONS", "EffectRadius")) {
    std::istringstream in(*radStr);
    std::string tok;
    std::vector<int> vals;
    while (std::getline(in, tok, ','))
      vals.push_back(parseInt(tok, 3));
    if (vals.size() >= 4) {
      radii[0] = unsigned(std::clamp(vals[1], 1, 16));
      radii[1] = unsigned(std::clamp(vals[2], 1, 16));
      radii[2] = unsigned(std::clamp(vals[3], 1, 16));
    }
  }

  state.spellMeta.assign(104, {});
  for (unsigned i = 0; i < 104; ++i) {
    const std::string sec = "SPELL_" + std::to_string(i);
    auto &meta = state.spellMeta[i];
    meta.damage = std::max(0, cfgInt(spellsCfg, sec, "Damage", 0));
    meta.strength = std::max(0, cfgInt(spellsCfg, sec, "SpellStrength", 0));
    meta.allowedTargets = unsigned(std::max(0, cfgInt(spellsCfg, sec, "AllowedTargets", 0)));
    meta.balanceAmount = unsigned(std::max(0, cfgInt(spellsCfg, sec, "BalanceAmount", 0)));
    meta.checkMR = cfgBool(spellsCfg, sec, "DoMRCheck", false);
    meta.checkIT = cfgBool(spellsCfg, sec, "DoITCheck", false);
    meta.checkBR = cfgBool(spellsCfg, sec, "DoBRCheck", false);
    if (const auto *rad = spellsCfg.find(sec, "Radius")) {
      if (rad->find("LARGE") != std::string::npos)
        meta.radius = radii[2];
      else if (rad->find("MEDIUM") != std::string::npos)
        meta.radius = radii[1];
      else
        meta.radius = radii[0];
    }
    if (const auto *align = spellsCfg.find(sec, "Alignment")) {
      if (align->find("LAW") != std::string::npos)
        meta.alignment = 0;
      else if (align->find("CHAOS") != std::string::npos)
        meta.alignment = 2;
      else
        meta.alignment = 1;
    }
    if (i < state.admission.spells.size()) {
      state.admission.spells[i].resourceMode = meta.alignment;
      state.admission.spells[i].resourceDelta = meta.balanceAmount;
    }
  }

  // Parse mitems.cfg (Items 0..20)
  state.ingredientRecipes.assign(21, {});
  for (unsigned i = 0; i < 21; ++i) {
    const std::string sec = "Item_" + std::to_string(i);
    auto &r = state.ingredientRecipes[i];
    r.spell[0] = unsigned(std::clamp(cfgInt(mitemsCfg, sec, "LawSpell", 0), 0, 103));
    r.spell[1] = unsigned(std::clamp(cfgInt(mitemsCfg, sec, "NeutralSpell", 0), 0, 103));
    r.spell[2] = unsigned(std::clamp(cfgInt(mitemsCfg, sec, "ChaosSpell", 0), 0, 103));
    r.weight = unsigned(std::max(0, cfgInt(mitemsCfg, sec, "SelectionWeight", 50)));
  }

  // Parse chaos.cfg [MANA_SYSTEM] (0x004e59c0..0x004e5fe5, clamped [1, 100]) & [GLOBAL_OPTIONS] AlignDrift.
  // HealthReduction is write-only in Chaos.exe (zero runtime readers), so keep healthReductionPercent = 0.
  state.economy.originalRules = true;
  state.economy.manaGenerationPercent =
      unsigned(std::clamp(cfgInt(chaosCfg, "MANA_SYSTEM", "ManaGeneration", 20), 1, 100));
  state.economy.manaRecoveryDelay =
      unsigned(std::clamp(cfgInt(chaosCfg, "MANA_SYSTEM", "ManaRecoveryDelay", 30), 1, 100));
  state.economy.manaRecovery =
      unsigned(std::clamp(cfgInt(chaosCfg, "MANA_SYSTEM", "ManaRecovery", 1), 1, 100));
  state.economy.healthReductionPercent = 0u;
  state.economy.alignDrift =
      unsigned(std::clamp(cfgInt(chaosCfg, "GLOBAL_OPTIONS", "AlignDrift", 128), 0, 10000));
}

void initializeWizardSpellbook(
    cs::NativeWizardController &controller,
    const assets::WizardDefinition &wzd,
    const std::vector<cs::NativeIngredientRecipe> &recipes,
    const std::vector<unsigned> &innateSpells,
    const std::vector<unsigned> &grantIngredients,
    const std::optional<std::array<unsigned, 3>> &overrideTalismans,
    bool includeWzdStartSpells) {
  auto &sb = controller.spellbook;
  sb = cs::NativeWizardSpellbook{};
  sb.enabled = true;
  if (overrideTalismans) {
    sb.talismanCounts = *overrideTalismans;
  } else {
    sb.talismanCounts[0] =
        unsigned(std::clamp(wzd.stats.startTalismansLaw.value_or(3), 0, 21));
    sb.talismanCounts[1] =
        unsigned(std::clamp(wzd.stats.startTalismansNeutral.value_or(3), 0, 21));
    sb.talismanCounts[2] =
        unsigned(std::clamp(wzd.stats.startTalismansChaos.value_or(3), 0, 21));
  }
  sb.controlLimit =
      unsigned(std::clamp(wzd.stats.controlLimit.value_or(8), 1, 40));
  sb.magicResistance =
      unsigned(std::clamp(wzd.stats.magicResistance.value_or(25), 0, 1000));
  sb.intelligence =
      unsigned(std::clamp(wzd.stats.intelligence.value_or(25), 0, 1000));
  const auto persDefaults = game::canonicalPe32PersonalityDefaults();
  sb.aggressiveAttack = wzd.stats.aggressiveAttack.value_or(persDefaults.aggressiveAttack);
  sb.cautiousAttack = wzd.stats.cautiousAttack.value_or(persDefaults.cautiousAttack);
  sb.occupyPowerPoint = wzd.stats.occupyPowerPoint.value_or(persDefaults.occupyPowerPoint);
  sb.collectMana = wzd.stats.collectMana.value_or(persDefaults.collectMana);
  sb.evadeDetection = wzd.stats.evadeDetection.value_or(persDefaults.evadeDetection);
  sb.scout = wzd.stats.scout.value_or(persDefaults.scout);
  sb.retreat = wzd.stats.retreat.value_or(persDefaults.retreat);
  sb.collectFood = wzd.stats.collectFood.value_or(persDefaults.collectFood);
  sb.protectWizard = wzd.stats.protectWizard.value_or(persDefaults.protectWizard);

  for (unsigned sp : innateSpells)
    if (sp < 104 && cs::isCatalogSpell(sp))
      sb.innateSpells[sp] = true;
  if (includeWzdStartSpells) {
    for (const auto &[sp, present] : wzd.startSpells)
      if (present && sp < 104 && cs::isCatalogSpell(sp))
        sb.innateSpells[sp] = true;
  }

  // Populate starting ingredients from WZD startMagicItems and explicit grants.
  for (const auto &[id, present] : wzd.startMagicItems)
    if (present && id < 21)
      sb.ingredients[id] = std::min(99u, sb.ingredients[id] + 1u);
  for (unsigned id : grantIngredients)
    if (id < 21)
      sb.ingredients[id] = std::min(99u, sb.ingredients[id] + 1u);

  // Auto-slot owned ingredients across available Law, Neutral, Chaos talismans.
  // First pass: prefer ingredients whose alignment recipe matches WZD [START_SPELLS]
  // (e.g. _start.wzd: Mandrake->Law Brownie, Brimstone->Neutral Fireball, Holly->Chaos Zombie).
  std::array<unsigned, 3> nextSlot{};
  std::array<unsigned, 21> remaining = sb.ingredients;
  if (includeWzdStartSpells && !wzd.startSpells.empty()) {
    for (unsigned align = 0; align < 3; ++align) {
      for (unsigned item = 0; item < 21 && nextSlot[align] < sb.talismanCounts[align];
           ++item) {
        if (remaining[item] == 0)
          continue;
        const unsigned sp = item < recipes.size() ? recipes[item].spell[align] : 0u;
        const auto it = wzd.startSpells.find(sp);
        if (sp == 0 || it == wzd.startSpells.end() || !it->second || !cs::isCatalogSpell(sp))
          continue;
        sb.assignments[align * 21u + nextSlot[align]++] = int(item);
        --remaining[item];
      }
    }
  }
  for (unsigned align = 0; align < 3; ++align) {
    for (unsigned item = 0; item < 21 && nextSlot[align] < sb.talismanCounts[align];
         ++item) {
      while (remaining[item] > 0 && nextSlot[align] < sb.talismanCounts[align]) {
        const unsigned sp = item < recipes.size() ? recipes[item].spell[align] : 0u;
        if (sp == 0 || !cs::isCatalogSpell(sp))
          break;
        sb.assignments[align * 21u + nextSlot[align]++] = int(item);
        --remaining[item];
        break; // Prefer distinct ingredients per alignment first
      }
    }
  }
  cs::recomputeWizardSpellbook(controller, recipes);
}

void applySpellAlignmentBalance(cs::NativeWizardState &state, unsigned actor,
                                unsigned spell) {
  auto it = std::find_if(state.controllers.begin(), state.controllers.end(),
                         [actor](const auto &v) { return v.actor == actor; });
  if (it == state.controllers.end() || !it->spellbook.enabled)
    return;
  const auto &meta = spellMetaFor(state, spell);
  if (meta.alignment == 0)
    it->spellbook.alignmentBalance =
        std::min(1000, it->spellbook.alignmentBalance + int(meta.balanceAmount));
  else if (meta.alignment == 2)
    it->spellbook.alignmentBalance =
        std::max(-1000, it->spellbook.alignmentBalance - int(meta.balanceAmount));
}

bool adjustTeleportDestination(const cs::Continuation &c, const Profile &profile,
                               unsigned actor, m::Cell &destination) {
  auto &mutableC = const_cast<cs::Continuation &>(c);
  cs::NativeCreatureGeometry geometry(mutableC, profile.native);
  const auto &a = c.world.creatures.at(actor);
  if (auto stand = findLegalStandNear(geometry, a, destination,
                                      c.world.dimensions, 6)) {
    destination = *stand;
    return true;
  }
  return false;
}

bool performTeleport(cs::Continuation &c, const Profile &profile,
                     m::OwnedCreatureCommands &commands, unsigned actor,
                     m::Cell destination) {
  auto &a = c.world.creatures.at(actor);
  if (!living(a))
    return false;
  cs::NativeCreatureGeometry geometry(c, profile.native);
  auto stand = findLegalStandNear(geometry, a, destination, c.world.dimensions, 6);
  if (!stand)
    return false;
  geometry.reserve(a, a.ai.position, false);
  if (a.ai.motion) {
    const auto &seg = c.actions.segments.at(actor);
    if (seg.cursor < seg.count)
      geometry.reserve(a, seg.route.at(seg.cursor).position, false);
  }
  a.ai.motion = false;
  a.ai.position = *stand;
  a.destination = *stand;
  a.ai.home = *stand;
  c.execution.at(actor).roamHome = *stand;
  geometry.snap(a, *stand);
  geometry.reserve(a, *stand, true);
  commands.reset(a);
  if (c.native.route.useRegions && !c.native.regions.empty()) {
    const auto query = cs::nativeRegionalQuery(geometry, a, {actor, a.ai.owner, 0, 0});
    a.region = m::lookupNavigationRegion(
        c.native.regions, a.ai.position, query, c.world.dimensions,
        profile.native.boundary, 0, 0,
        cs::nativeRegionalServices(c, profile.native, geometry, a));
  }
  if (c.native.wizards)
    increment(c.native.wizards->teleports);
  return true;
}

void triggerSpellAreaBlast(
    cs::Continuation &c,
    const std::function<void(m::AutonomousCreature &, int, int, unsigned)> &applyDmg,
    unsigned source, unsigned owner, m::Cell center, unsigned radius,
    int damage, bool affectAllies, bool affectWizards, bool applyBurn) {
  if (!c.native.wizards || !applyDmg)
    return;
  applyAreaDamageWithCallback(c, applyDmg, *c.native.wizards, source, owner,
                              center, std::max(2u, radius), std::max(1, damage),
                              affectAllies, affectWizards, applyBurn, false, false);
}

void performCreatureExplosion(cs::Continuation &c, const Profile &profile,
                              const cs::NativeConsequences &fx, unsigned source,
                              unsigned victim, int damage, unsigned radius) {
  (void)profile;
  if (victim >= c.world.creatures.size() || !c.native.wizards)
    return;
  auto &target = c.world.creatures.at(victim);
  if (!living(target) || m::isWizardKind(target.ai.kind))
    return;
  auto &s = *c.native.wizards;
  const unsigned owner = unsigned(c.world.creatures.at(source).ai.owner);
  const m::Cell center = target.ai.position;
  // Clear any Lucifer's Farewell arming before killing so death hook doesn't double-detonate.
  if (victim < c.maintenance.size()) {
    c.maintenance[victim].status78c = 0u;
    c.maintenance[victim].status790 = 0u;
    c.maintenance[victim].damageEffect.reset();
  }
  // Kill sacrificed / exploded creature first, then deal AoE blast around it.
  fx.maintenance.health(target, -int(target.ai.health), int(owner), true);
  applyAreaDamage(c, fx, s, source, owner, center, std::max(2u, radius),
                  std::max(1, damage), false, true, true, false, false);
}

bool performSpecialSummon(cs::Continuation &c, const Profile &profile,
                          m::OwnedCreatureCommands &commands, unsigned actor,
                          unsigned spell, unsigned target, m::Cell aim) {
  if (!c.native.wizards || profile.dynamicSpecies.empty())
    return false;
  auto &s = *c.native.wizards;
  const auto &caster = c.world.creatures.at(actor);
  const int owner = caster.ai.owner;
  // Choose species to spawn per exact PE32 handlers:
  // - Illusion (86, 0x0048cba9): requires living target and clones target->species (isIllusion = 1).
  // - Raise Dead (52, 0x0048c67f): uniform 1-in-3 PRNG roll across Skeleton (11), Zombie (14),
  //   Wraith (13), falling back cleanly if a bounded test profile omits an undead species.
  unsigned speciesType = 0;
  if (spell == 86u) {
    if (target >= c.world.creatures.size() || !living(c.world.creatures.at(target)))
      return false;
    const unsigned targetSpecies = c.world.creatures.at(target).ai.type;
    if (profile.dynamicSpecies.count(targetSpecies) != 0)
      speciesType = targetSpecies;
    else
      speciesType = profile.dynamicSpecies.begin()->first;
  } else if (spell == 52u) {
    const unsigned rolled = game::pe32RollRaiseDeadSpecies(m::nextRandom(s.random));
    if (profile.dynamicSpecies.count(rolled) != 0) {
      speciesType = rolled;
    } else {
      bool foundUndead = false;
      for (unsigned undeadId : {game::kPe32SpeciesSkeleton, game::kPe32SpeciesZombie,
                                game::kPe32SpeciesWraith}) {
        if (profile.dynamicSpecies.count(undeadId) != 0) {
          speciesType = undeadId;
          foundUndead = true;
          break;
        }
      }
      if (!foundUndead)
        speciesType = profile.dynamicSpecies.begin()->first;
    }
  } else {
    speciesType = profile.dynamicSpecies.begin()->first;
  }
  const auto &sp = profile.dynamicSpecies.at(speciesType);
  auto at = std::find_if(c.world.creatures.begin(), c.world.creatures.end(),
                         [&](const auto &a) {
                           return cs::nativeWorldSummonAvailable(c, a.ai.slot);
                         });
  if (at == c.world.creatures.end())
    return false;
  const unsigned slot = at->ai.slot;
  const auto savedDormant = *at;
  at->ai.slot = slot;
  at->ai.type = sp.type;
  at->ai.kind = 1;
  at->ai.owner = owner;
  at->width = unsigned(sp.nativeType.width);
  at->height = unsigned(sp.nativeType.height);
  at->movementKind = unsigned(sp.nativeType.movementKind);
  std::optional<m::Cell> consumedCorpseCell;
  m::Cell spawnAnchor = aim;
  if (spell == 52u) {
    const auto &rdMeta = spellMetaFor(s, 52u);
    const unsigned corpseRadius = std::max(8u, rdMeta.radius * 2u);
    if (auto corpse = findNearestRegisteredCorpse(c, aim, corpseRadius)) {
      consumedCorpseCell = *corpse;
      spawnAnchor = *corpse;
    }
  }
  cs::NativeCreatureGeometry geometry(c, profile.native);
  const auto point = findLegalStandNear(geometry, *at, spawnAnchor, c.world.dimensions, 6);
  *at = savedDormant;
  if (!point)
    return false;
  if (consumedCorpseCell)
    consumeRegisteredCorpse(c, *consumedCorpseCell);
  cs::reuseNativeWorldSummon(c, profile.initial, slot);
  at = c.world.creatures.begin() + std::ptrdiff_t(slot);
  at->ai.slot = slot;
  at->ai.type = sp.type;
  at->ai.kind = 1;
  at->ai.owner = owner;
  at->width = unsigned(sp.nativeType.width);
  at->height = unsigned(sp.nativeType.height);
  at->movementKind = unsigned(sp.nativeType.movementKind);
  at->aimXY = at->width == 1 ? 16 : 32;
  at->aimZ = int(at->height) * 8;
  at->ai.health = at->ai.maximumHealth = sp.maximumHealth;
  at->ai.bravery = sp.bravery;
  at->ai.hth = sp.hth;
  at->ai.enemyRadius = sp.enemyRadius;
  at->ai.allyRadius = sp.allyRadius;
  at->ai.retaliateThreshold = sp.retaliateThreshold;
  c.execution.at(slot).roamRange = sp.roamRange;
  c.execution.at(slot).roamInterval = sp.roamInterval;
  if (c.native.ownerVisibility) {
    c.native.ownerVisibility->definitions.at(slot) = sp.sight;
    const auto &sharing = c.native.ownerVisibility->sharing;
    const unsigned actorOwner = unsigned(owner);
    for (unsigned observer = 0; observer < 8; ++observer) {
      at->ai.visible[observer] =
          (observer == actorOwner ||
           (c.world.relation[actorOwner][observer] && sharing[actorOwner][observer]))
              ? 30
              : 0;
    }
  }
  if (c.native.worldSummonGenerations)
    c.native.worldSummonGenerations->at(slot) = c.generations.at(slot);
  resetCombatSlot(c, slot, sp.maximumHealth);
  // Illusions expire after a finite lifespan and are dispellable by Disenchant.
  if (spell == 86) {
    c.maintenance.at(slot).lifespan = 300;
    c.maintenance.at(slot).marker750 = 0;
  }
  at->ai.active = true;
  s.usedSummonSlots.at(slot) = 1;
  at->ai.position = *point;
  at->ai.home = at->destination = *point;
  c.execution.at(slot).roamHome = *point;
  geometry.snap(*at, *point);
  geometry.reserve(*at, *point, true);
  commands.reset(*at);
  increment(s.summons);
  return true;
}

bool performArtifactSummon(cs::Continuation &c, const Profile &profile,
                           m::OwnedCreatureCommands &commands, unsigned actor,
                           unsigned speciesId, m::Cell aim) {
  if (!c.native.wizards || profile.dynamicSpecies.empty() ||
      actor >= c.world.creatures.size())
    return false;
  auto &s = *c.native.wizards;
  const auto &caster = c.world.creatures.at(actor);
  const int owner = caster.ai.owner;
  unsigned chosenSpecies = speciesId;
  if (profile.dynamicSpecies.count(chosenSpecies) == 0)
    chosenSpecies = profile.dynamicSpecies.begin()->first;
  const auto &sp = profile.dynamicSpecies.at(chosenSpecies);
  auto at = std::find_if(c.world.creatures.begin(), c.world.creatures.end(),
                         [&](const auto &a) {
                           return cs::nativeWorldSummonAvailable(c, a.ai.slot);
                         });
  if (at == c.world.creatures.end())
    return false;
  const unsigned slot = at->ai.slot;
  const auto savedDormant = *at;
  at->ai.slot = slot;
  at->ai.type = sp.type;
  at->ai.kind = 1;
  at->ai.owner = owner;
  at->width = unsigned(sp.nativeType.width);
  at->height = unsigned(sp.nativeType.height);
  at->movementKind = unsigned(sp.nativeType.movementKind);
  cs::NativeCreatureGeometry geometry(c, profile.native);
  const auto point = findLegalStandNear(geometry, *at, aim, c.world.dimensions, 6);
  *at = savedDormant;
  if (!point)
    return false;
  cs::reuseNativeWorldSummon(c, profile.initial, slot);
  at = c.world.creatures.begin() + std::ptrdiff_t(slot);
  at->ai.slot = slot;
  at->ai.type = sp.type;
  at->ai.kind = 1;
  at->ai.owner = owner;
  at->width = unsigned(sp.nativeType.width);
  at->height = unsigned(sp.nativeType.height);
  at->movementKind = unsigned(sp.nativeType.movementKind);
  at->aimXY = at->width == 1 ? 16 : 32;
  at->aimZ = int(at->height) * 8;
  at->ai.health = at->ai.maximumHealth = sp.maximumHealth;
  at->ai.bravery = sp.bravery;
  at->ai.hth = sp.hth;
  at->ai.enemyRadius = sp.enemyRadius;
  at->ai.allyRadius = sp.allyRadius;
  at->ai.retaliateThreshold = sp.retaliateThreshold;
  c.execution.at(slot).roamRange = sp.roamRange;
  c.execution.at(slot).roamInterval = sp.roamInterval;
  if (c.native.ownerVisibility) {
    c.native.ownerVisibility->definitions.at(slot) = sp.sight;
    const auto &sharing = c.native.ownerVisibility->sharing;
    const unsigned actorOwner = unsigned(owner);
    for (unsigned observer = 0; observer < 8; ++observer) {
      at->ai.visible[observer] =
          (observer == actorOwner ||
           (c.world.relation[actorOwner][observer] && sharing[actorOwner][observer]))
              ? 30
              : 0;
    }
  }
  if (c.native.worldSummonGenerations)
    c.native.worldSummonGenerations->at(slot) = c.generations.at(slot);
  resetCombatSlot(c, slot, sp.maximumHealth);
  at->ai.active = true;
  s.usedSummonSlots.at(slot) = 1;
  at->ai.position = *point;
  at->ai.home = at->destination = *point;
  c.execution.at(slot).roamHome = *point;
  geometry.snap(*at, *point);
  geometry.reserve(*at, *point, true);
  commands.reset(*at);
  increment(s.summons);
  return true;
}

bool spawnTangleSeedTrap(cs::Continuation &c, const Profile &profile,
                         unsigned actor, unsigned durationTicks) {
  (void)profile;
  if (!c.native.wizards || actor >= c.world.creatures.size())
    return false;
  auto &s = *c.native.wizards;
  auto freeIt = std::find_if(s.effects.begin(), s.effects.end(),
                             [](const auto &ef) { return !ef.active; });
  if (freeIt == s.effects.end())
    return false;
  const auto &caster = c.world.creatures.at(actor);
  const auto dims = c.world.dimensions;
  // Chaos.exe 0x00467d5f..0x00467da4: 1 tile behind caster facing direction (dir - 4) mod 8.
  constexpr int kDx[8] = {0, 1, 1, 1, 0, -1, -1, -1};
  constexpr int kDy[8] = {-1, -1, 0, 1, 1, 1, 0, -1};
  const unsigned behindDir = (c.actions.motion.at(actor).direction + 4u) & 7u;
  const m::Cell behind{
      std::clamp(caster.ai.position.x + kDx[behindDir], 0, std::max(0, dims.x - 1)),
      std::clamp(caster.ai.position.y + kDy[behindDir], 0, std::max(0, dims.y - 1)),
      caster.ai.position.z};
  const unsigned gen = freeIt->generation;
  *freeIt = {};
  freeIt->generation = gen;
  increment(freeIt->generation);
  freeIt->active = true;
  freeIt->spell = 35u; // Tangle Vine
  cs::NativeExtendedEffect ex;
  ex.kind = cs::NativeExtendedEffectKind::persistentZone;
  ex.source = actor;
  ex.owner = unsigned(caster.ai.owner);
  ex.origin = caster.ai.position;
  ex.aim = behind;
  ex.radius = 2u;
  ex.damage = 1;
  ex.strength = 1;
  ex.remainingTicks = durationTicks > 0u ? durationTicks : 100u;
  ex.pulseInterval = 5u;
  freeIt->extended = std::move(ex);
  return true;
}

bool spellTracksTargetActor(unsigned spell) {
  switch (spell) {
  case 44: // Earthbind
  case 46: // Gorgon Stare
  case 50: // Lure
  case 54: // Subversion
  case 60: // Unsummon
  case 68: // Sloth
  case 78: // Scythian Bow
  case 83: // Excalibur
  case 84: // Ornithopter
  case 85: // Invisibility
  case 86: // Illusion
    return true;
  default:
    return false;
  }
}

void setCastDeliveryPlacement(const cs::Continuation &c,
                              cs::NativeWizardEffect &e, int fx, int fy, int fz,
                              std::array<int, 3> startFine,
                              std::array<int, 3> endFine, int arcPeakZ) {
  const auto dims = c.world.dimensions;
  const int maxFx = std::max(0, dims.x * 32 - 1);
  const int maxFy = std::max(0, dims.y * 32 - 1);
  const int maxFz = std::max(0, dims.z * 16 - 1);
  const unsigned uFx = unsigned(std::clamp(fx, 0, maxFx));
  const unsigned uFy = unsigned(std::clamp(fy, 0, maxFy));
  const unsigned uFz = unsigned(std::clamp(fz, 0, maxFz));
  const unsigned cx = uFx >> 5;
  const unsigned cy = uFy >> 5;
  const unsigned cz = uFz >> 4;
  auto &p = e.placement;
  p.active = true;
  p.initialized = true;
  p.type = e.extended ? e.extended->hopsRemaining : 6u;
  p.units = {uFx, uFy, uFz};
  p.position = {cx, cy, cz};
  p.cell = (cz * unsigned(dims.y) + cy) * unsigned(dims.x) + cx;
  p.parameters[0] = unsigned(std::clamp(startFine[0], 0, maxFx));
  p.parameters[1] = unsigned(std::clamp(startFine[1], 0, maxFy));
  p.parameters[2] = unsigned(std::clamp(startFine[2], 0, maxFz));
  p.parameters[3] = unsigned(std::clamp(endFine[0], 0, maxFx));
  p.parameters[4] = unsigned(std::clamp(endFine[1], 0, maxFy));
  p.parameters[5] = unsigned(std::clamp(endFine[2], 0, maxFz));
  p.parameters[6] = unsigned(std::max(0, arcPeakZ));
}

bool initCastDeliveryFlight(const cs::Continuation &c,
                            const cs::NativeWizardState &s,
                            cs::NativeWizardEffect &e,
                            unsigned deliveryType,
                            bool useOriginCell = false) {
  if (!e.extended || deliveryType == 0u)
    return false;
  auto &ex = *e.extended;
  const auto dims = c.world.dimensions;
  const int maxFx = std::max(0, dims.x * 32 - 1);
  const int maxFy = std::max(0, dims.y * 32 - 1);
  const int maxFz = std::max(0, dims.z * 16 - 1);
  std::array<int, 3> startFine{
      std::clamp(ex.origin.x * 32 + 16, 0, maxFx),
      std::clamp(ex.origin.y * 32 + 16, 0, maxFy),
      std::clamp(ex.origin.z * 16 + 16, 0, maxFz)};
  if (!useOriginCell && ex.source < c.world.creatures.size()) {
    const auto &caster = c.world.creatures.at(ex.source);
    startFine = {std::clamp(caster.finePosition.x + 16, 0, maxFx),
                 std::clamp(caster.finePosition.y + 16, 0, maxFy),
                 std::clamp(caster.finePosition.z + 16, 0, maxFz)};
  }
  std::array<int, 3> endFine{
      std::clamp(ex.aim.x * 32 + 16, 0, maxFx),
      std::clamp(ex.aim.y * 32 + 16, 0, maxFy),
      std::clamp(ex.aim.z * 16 + 16, 0, maxFz)};
  if (spellTracksTargetActor(e.spell) && ex.target < c.world.creatures.size() &&
      living(c.world.creatures.at(ex.target))) {
    const auto &tgt = c.world.creatures.at(ex.target);
    endFine = {std::clamp(tgt.finePosition.x + 16, 0, maxFx),
               std::clamp(tgt.finePosition.y + 16, 0, maxFy),
               std::clamp(tgt.finePosition.z + 16, 0, maxFz)};
  }
  const double distFine = std::hypot(double(endFine[0] - startFine[0]),
                                     double(endFine[1] - startFine[1]));
  if (distFine < 16.0)
    return false;
  const auto &sp = s.spells.at(e.spell);
  const int speed = std::clamp(sp.speed > 0 ? sp.speed : 20, 10, 48);
  const unsigned travelTicks =
      unsigned(std::clamp(int(std::lround(distFine / double(speed))), 2, 20));
  // Match Chaos.exe THROWCAST gentle parabolic rise (~4..10 fine Z units above chord).
  const int arcPeakZ =
      deliveryType == 6u
          ? std::clamp(int(std::lround(distFine * 0.05)), 4, 10)
          : 0;
  ex.kind = cs::NativeExtendedEffectKind::castDelivery;
  ex.hopsRemaining = deliveryType;
  ex.pulseInterval = travelTicks;
  ex.pulseCounter = 0u;
  ex.remainingTicks = travelTicks + 1u;
  ex.trailCells.clear();
  ex.trailCells.push_back(ex.origin);
  setCastDeliveryPlacement(c, e, startFine[0], startFine[1], startFine[2],
                           startFine, endFine, arcPeakZ);
  return true;
}

bool activateExtendedSpellPayload(const cs::NativeWizardState &s,
                                  cs::NativeWizardEffect &e) {
  if (!e.extended)
    return false;
  auto &ex = *e.extended;
  const unsigned spell = e.spell;
  const auto &sp = s.spells.at(spell);
  const auto cat = cs::classifyWizardSpell(spell);
  e.placement = {};
  ex.hopsRemaining = 0u;
  ex.pulseCounter = 0u;
  ex.resolved = false;
  ex.appliedCount = 0u;

  if (cat == cs::NativeSpellCategory::allyBuff ||
      cat == cs::NativeSpellCategory::enemyDebuff ||
      cat == cs::NativeSpellCategory::sacrifice) {
    ex.kind = cat == cs::NativeSpellCategory::allyBuff
                  ? cs::NativeExtendedEffectKind::targetedBuff
                  : cs::NativeExtendedEffectKind::targetedDebuff;
    ex.remainingTicks = 2u;
    ex.pulseInterval = 1u;
    ex.trailCells.clear();
    return true;
  }

  if (cat == cs::NativeSpellCategory::areaHazard) {
    ex.kind = cs::NativeExtendedEffectKind::persistentZone;
    const int rawDur = sp.duration > 0 ? sp.duration : 120;
    ex.remainingTicks = spell == 65 ? unsigned(std::clamp(rawDur * 25, 40, 600))
                        : (spell == 76 || spell == 81)
                            ? unsigned(std::clamp(rawDur, 2, 40))
                            : unsigned(std::clamp(rawDur, 20, 600));
    ex.pulseInterval = (spell == 76 || spell == 81) ? 1u
                       : spell == 75                 ? 6u
                       : spell == 33                 ? 10u
                                                     : 12u;
    // Chaos.exe Gooey Blob (SPELL_33): GOOEY_BLOBSTART warms up for 14 ticks
    // before transitioning to GOOEY_BLOBNORM (effectType 26) and pulsing damage.
    ex.pulseCounter = (spell == 33u) ? 14u : 0u;
    ex.trailCells.clear();
    ex.trailCells.push_back(ex.aim);
    return true;
  }

  if (cat == cs::NativeSpellCategory::totem) {
    ex.kind = cs::NativeExtendedEffectKind::totem;
    ex.remainingTicks = unsigned(std::clamp((sp.duration > 0 ? sp.duration : 7) * 30, 60, 600));
    ex.pulseInterval = 15u;
    ex.trailCells.clear();
    ex.trailCells.push_back(ex.aim);
    return true;
  }

  if (cat == cs::NativeSpellCategory::terrain) {
    ex.kind = cs::NativeExtendedEffectKind::terrainEdit;
    ex.remainingTicks = unsigned(std::clamp(sp.duration > 0 ? sp.duration : 5, 2, 60));
    ex.pulseInterval = 1u;
    ex.trailCells.clear();
    return true;
  }
  return false;
}

void refundSpecialSummonMana(cs::Continuation &c, unsigned actor,
                             unsigned refundFp8) {
  if (!c.native.wizards || refundFp8 == 0u ||
      actor >= c.native.wizards->admission.resource.size())
    return;
  auto &s = *c.native.wizards;
  for (auto &ctrl : s.controllers) {
    if (ctrl.actor != actor)
      continue;
    auto &value = s.admission.resource.at(actor);
    value = game::pe32AddManaFp8(static_cast<std::int32_t>(value),
                                 static_cast<std::int32_t>(refundFp8),
                                 ctrl.maximumMana);
    return;
  }
}

bool launchSpecialSummonDelivery(cs::Continuation &c, const Profile &profile,
                                 m::OwnedCreatureCommands &commands,
                                 unsigned slot, unsigned actor, unsigned spell,
                                 unsigned target, m::Cell aim,
                                 unsigned refundCost) {
  if (!c.native.wizards || profile.dynamicSpecies.empty())
    return false;
  // Pre-validate Illusion target & summon slot availability before launching an orb.
  if (spell == 86u &&
      (target >= c.world.creatures.size() || !living(c.world.creatures.at(target))))
    return false;
  const bool hasFreeSlot = std::any_of(
      c.world.creatures.begin(), c.world.creatures.end(),
      [&](const auto &a) { return cs::nativeWorldSummonAvailable(c, a.ai.slot); });
  if (!hasFreeSlot)
    return false;

  const unsigned castDeliv = cs::pe32SpellCastDeliveryType(spell, actor, target);
  auto &s = *c.native.wizards;
  if (castDeliv != 0u && slot < s.effects.size() && !s.effects[slot].active) {
    auto &e = s.effects[slot];
    const unsigned generation = e.generation;
    e = {};
    e.generation = generation;
    increment(e.generation);
    e.active = true;
    e.spell = spell;
    cs::NativeExtendedEffect ex;
    ex.source = actor;
    ex.target = (spell == 86u) ? target : UINT32_MAX;
    ex.owner = unsigned(c.world.creatures.at(actor).ai.owner);
    ex.origin = c.world.creatures.at(actor).ai.position;
    ex.aim = (spell == 86u && target < c.world.creatures.size())
                 ? c.world.creatures.at(target).ai.position
                 : aim;
    ex.radius = 1u;
    ex.damage = int(std::min<unsigned>(refundCost, 100000u));
    e.extended = std::move(ex);
    if (initCastDeliveryFlight(c, s, e, castDeliv))
      return true;
    // Point-blank / same tile: release slot and perform immediately.
    e.active = false;
    e.extended.reset();
  }
  return performSpecialSummon(c, profile, commands, actor, spell, target, aim);
}

void createExtendedSpellEffect(cs::Continuation &c, const Profile &profile,
                               m::OwnedCreatureCommands &commands,
                               const cs::NativeConsequences &fx, unsigned slot,
                               unsigned deliveryType,
                               const cast::CastEffectDescriptor &d) {
  (void)deliveryType;
  auto &s = *c.native.wizards;
  auto &e = s.effects.at(slot);
  need(!e.active, "extended wizard effect slot busy");
  const unsigned generation = e.generation;
  e = {};
  e.generation = generation;
  increment(e.generation);
  e.active = true;
  e.spell = d[8];

  const unsigned spell = e.spell;
  const unsigned source = d[6];
  const unsigned target = d[7];
  const unsigned owner = unsigned(c.world.creatures.at(source).ai.owner);
  const auto dims = c.world.dimensions;
  const m::Cell aimCell{
      std::clamp(int(d[3]) / 32, 0, std::max(0, dims.x - 1)),
      std::clamp(int(d[4]) / 32, 0, std::max(0, dims.y - 1)),
      std::clamp(int(d[5]) / 16, 0, std::max(0, dims.z - 1))};
  const auto &sp = s.spells.at(spell);
  const auto &meta = spellMetaFor(s, spell);
  const auto cat = cs::classifyWizardSpell(spell);

  cs::NativeExtendedEffect ex;
  ex.source = source;
  ex.target = target;
  ex.owner = owner;
  ex.origin = c.world.creatures.at(source).ai.position;
  ex.aim = (target < c.world.creatures.size())
               ? c.world.creatures.at(target).ai.position
               : aimCell;
  ex.radius = std::max(1u, meta.radius > 0 ? meta.radius : 3u);
  ex.damage = meta.damage > 0 ? meta.damage : sp.magnitude;
  ex.strength = meta.strength > 0 ? meta.strength : sp.magnitude;

  // PE32 cast-orb delivery (THROWCAST 6, STRAIGHTCAST 7, AGENT3 30):
  // launch traveling cast orb from wizard to aim/target before activating payload.
  const unsigned pe32Delivery = cs::pe32SpellCastDeliveryType(spell, source, target);
  if (pe32Delivery != 0u) {
    e.extended = std::move(ex);
    if (initCastDeliveryFlight(c, s, e, pe32Delivery)) {
      applySpellAlignmentBalance(s, source, spell);
      return;
    }
    if (activateExtendedSpellPayload(s, e)) {
      applySpellAlignmentBalance(s, source, spell);
      return;
    }
    e.active = false;
    e.extended.reset();
    return;
  }

  if (cat == cs::NativeSpellCategory::projectile) {
    ex.kind = cs::NativeExtendedEffectKind::areaProjectile;
    ex.remainingTicks = unsigned(std::max(12, sp.duration > 0 ? sp.duration : 60));
    ex.pulseInterval = 1;
    auto input = d;
    input[8] = 73u; // Reuse recovered type3 projectile creature-collision kernel.
    input[9] = unsigned(std::clamp(sp.speed > 0 ? sp.speed : 24, 4, 64));
    initializeType3Projectile(c, input, e.placement, e.movement.movement);
    e.extended = std::move(ex);
    applySpellAlignmentBalance(s, source, spell);
    return;
  }

  if (cat == cs::NativeSpellCategory::lightning) {
    ex.kind = cs::NativeExtendedEffectKind::lightning;
    // Chaos.exe SPELL_72 Lightning descends for 6 ticks before striking on t+6
    // and morphing into SPELL_58 Fire (0x0048dc89..0x0048dd6a).
    ex.remainingTicks =
        spell == 72u ? 7u : unsigned(std::max(3, sp.duration > 0 ? sp.duration : 4));
    ex.pulseInterval = spell == 72u ? 6u : 1u;
    ex.pulseCounter = 0u;
    ex.hopsRemaining =
        spell == 87 ? unsigned(std::clamp(ex.strength > 0 ? ex.strength : 6, 1, 12))
                    : 1u;
    e.extended = std::move(ex);
    applySpellAlignmentBalance(s, source, spell);
    return;
  }

  if (cat == cs::NativeSpellCategory::bombardment) {
    ex.kind = cs::NativeExtendedEffectKind::bombardment;
    const int defaultDur =
        spell == 88 ? int(game::kPe32DefaultStormLightningDuration) : 120;
    ex.remainingTicks = unsigned(std::clamp(sp.duration > 0 ? sp.duration : defaultDur, 10, 600));
    ex.pulseInterval = spell == 34 ? 12u : (spell == 88 ? 1u : 15u);
    ex.pulseCounter = 0;
    e.extended = std::move(ex);
    applySpellAlignmentBalance(s, source, spell);
    return;
  }

  e.extended = std::move(ex);
  if (activateExtendedSpellPayload(s, e)) {
    applySpellAlignmentBalance(s, source, spell);
    return;
  }

  // Fallback cleanup for unused/unhandled delivery.
  (void)profile;
  (void)commands;
  (void)fx;
  e.active = false;
  e.extended.reset();
}

bool launchScriptedTrapSpell(cs::Continuation &c, const Profile &profile,
                             unsigned spell, m::Cell srcCell, m::Cell targetCell,
                             std::optional<unsigned> targetActorSlot,
                             unsigned trapAttacker, int trapOwner) {
  if (!c.native.wizards || spell == 0u || spell >= c.native.wizards->spells.size())
    return false;
  auto &s = *c.native.wizards;
  const auto cat = cs::classifyWizardSpell(spell);
  const bool isSummon = (spell >= 1u && spell <= 27u);
  const bool isCureOrBlood = (spell == 41u || spell == 42u);
  const bool isExtendedTrap =
      (cat == cs::NativeSpellCategory::lightning ||
       cat == cs::NativeSpellCategory::bombardment ||
       cat == cs::NativeSpellCategory::allyBuff ||
       cat == cs::NativeSpellCategory::enemyDebuff ||
       cat == cs::NativeSpellCategory::areaHazard ||
       cat == cs::NativeSpellCategory::totem ||
       cat == cs::NativeSpellCategory::terrain);
  if (!isSummon && !isCureOrBlood && !isExtendedTrap)
    return false;

  const std::size_t maxSlots = std::max<std::size_t>(s.effectCapacity, s.effects.size());
  unsigned slot = UINT32_MAX;
  for (unsigned i = 0; i < s.effects.size(); ++i) {
    if (!s.effects[i].active) {
      slot = i;
      break;
    }
  }
  if (slot == UINT32_MAX) {
    if (s.effects.size() < maxSlots) {
      slot = unsigned(s.effects.size());
      s.effects.emplace_back();
    } else {
      return false;
    }
  }

  auto &e = s.effects.at(slot);
  const unsigned generation = e.generation;
  e = {};
  e.generation = generation;
  increment(e.generation);
  e.active = true;
  e.spell = spell;

  const auto dims = c.world.dimensions;
  const int maxFx = std::max(0, dims.x * 32 - 1);
  const int maxFy = std::max(0, dims.y * 32 - 1);
  const int maxFz = std::max(0, dims.z * 16 - 1);

  if (isSummon) {
    cs::NativeExtendedEffect ex;
    ex.kind = cs::NativeExtendedEffectKind::summonThrow;
    ex.source = 0u;
    ex.target = UINT32_MAX;
    ex.owner = 0u;
    ex.origin = srcCell;
    ex.aim = targetCell;
    ex.radius = 1u;
    ex.damage = 0; // Scripted trap summon: never refund mana on failure.
    const double distTiles =
        std::hypot(double(targetCell.x - srcCell.x), double(targetCell.y - srcCell.y));
    const unsigned travelTicks =
        unsigned(std::clamp(int(std::lround(distTiles * 2.2)) + 4, 5, 16));
    ex.pulseInterval = travelTicks;
    ex.pulseCounter = 0u;
    ex.remainingTicks = travelTicks;
    const int p0x = std::clamp(srcCell.x * 32 + 16, 0, maxFx);
    const int p0y = std::clamp(srcCell.y * 32 + 16, 0, maxFy);
    const int p0z = std::clamp(srcCell.z * 16 + 20, 0, maxFz);
    e.placement.active = true;
    e.placement.initialized = true;
    e.placement.type = 6u; // THROWCAST
    e.placement.units = {std::uint32_t(p0x), std::uint32_t(p0y), std::uint32_t(p0z)};
    e.placement.position = {std::uint32_t(p0x >> 5), std::uint32_t(p0y >> 5),
                            std::uint32_t(p0z >> 4)};
    e.placement.cell =
        (e.placement.position[2] * unsigned(dims.y) + e.placement.position[1]) *
            unsigned(dims.x) +
        e.placement.position[0];
    ex.trailCells.push_back(srcCell);
    e.extended = std::move(ex);
    return true;
  }

  if (isCureOrBlood) {
    const unsigned targetSlot = targetActorSlot.value_or(0u);
    if (targetSlot >= c.world.creatures.size()) {
      e.active = false;
      return false;
    }
    const auto &tgt = c.world.creatures.at(targetSlot);
    e.cure.type = 11u;
    e.cure.spell = spell;
    e.cure.source = 0u;
    e.cure.target = targetSlot;
    e.cure.deliveryMode = 0u;
    e.cure.attribution = 0u;
    e.cure.position = {tgt.finePosition.x + tgt.aimXY, tgt.finePosition.y + tgt.aimXY,
                       tgt.finePosition.z + tgt.aimZ};
    const unsigned asset = (spell == 41u) ? s.cureAsset : s.bloodLustAsset;
    const unsigned seqIdx = (spell == 41u) ? s.cureSequence : s.bloodLustSequence;
    if (asset < profile.native.animation.size()) {
      const auto &a = profile.native.animation[asset];
      if (seqIdx + 1u < a.starts.size()) {
        std::vector<assets::AnimationRecord> recs(
            a.records.begin() + a.starts[seqIdx],
            a.records.begin() + a.starts[seqIdx + 1u]);
        r::NoCdAnimationController player(std::move(recs));
        player.start();
        e.animationAsset = asset;
        e.animationSequence = seqIdx;
        e.animation = player.state();
      }
    }
    return true;
  }

  const auto &sp = s.spells.at(spell);
  const auto &meta = spellMetaFor(s, spell);
  const bool friendlySpell =
      (cat == cs::NativeSpellCategory::allyBuff || cat == cs::NativeSpellCategory::totem);
  const unsigned effSource = friendlySpell ? 0u : trapAttacker;
  const unsigned effOwner =
      friendlySpell ? 0u : static_cast<unsigned>(std::max(0, trapOwner));
  const unsigned effTarget = targetActorSlot.value_or(UINT32_MAX);

  cs::NativeExtendedEffect ex;
  ex.source = effSource;
  ex.target = effTarget;
  ex.owner = effOwner;
  ex.origin = srcCell;
  ex.aim = (effTarget < c.world.creatures.size())
               ? c.world.creatures.at(effTarget).ai.position
               : targetCell;
  ex.radius = std::max(1u, meta.radius > 0 ? meta.radius : 3u);
  ex.damage = meta.damage > 0 ? meta.damage : sp.magnitude;
  ex.strength = meta.strength > 0 ? meta.strength : sp.magnitude;

  const unsigned pe32Delivery = cs::pe32SpellCastDeliveryType(spell, effSource, effTarget);
  if (pe32Delivery != 0u) {
    e.extended = std::move(ex);
    if (initCastDeliveryFlight(c, s, e, pe32Delivery, true))
      return true;
    if (activateExtendedSpellPayload(s, e))
      return true;
    e.active = false;
    e.extended.reset();
    return false;
  }

  if (cat == cs::NativeSpellCategory::lightning) {
    ex.kind = cs::NativeExtendedEffectKind::lightning;
    ex.remainingTicks =
        spell == 72u ? 7u : unsigned(std::max(3, sp.duration > 0 ? sp.duration : 4));
    ex.pulseInterval = spell == 72u ? 6u : 1u;
    ex.pulseCounter = 0u;
    ex.hopsRemaining =
        spell == 87u ? unsigned(std::clamp(ex.strength > 0 ? ex.strength : 6, 1, 12)) : 1u;
    e.extended = std::move(ex);
    return true;
  }

  if (cat == cs::NativeSpellCategory::bombardment) {
    ex.kind = cs::NativeExtendedEffectKind::bombardment;
    const int defaultDur =
        spell == 88u ? int(game::kPe32DefaultStormLightningDuration) : 120;
    ex.remainingTicks = unsigned(std::clamp(sp.duration > 0 ? sp.duration : defaultDur, 10, 600));
    ex.pulseInterval = spell == 34u ? 12u : (spell == 88u ? 1u : 15u);
    ex.pulseCounter = 0u;
    e.extended = std::move(ex);
    return true;
  }

  e.extended = std::move(ex);
  if (activateExtendedSpellPayload(s, e))
    return true;
  e.active = false;
  e.extended.reset();
  return false;
}

void advanceExtendedWizardEffects(cs::Continuation &c, const Profile &profile,
                                  m::OwnedCreatureCommands &commands,
                                  const cs::NativeConsequences &fx) {
  const auto dims = c.world.dimensions;

  // 1. Secondary status timer expirations, Lucifer's Farewell DOT pacing, & alignment drift.
  const unsigned lfDur =
      (c.native.wizards && c.native.wizards->spells.size() > 79u &&
       c.native.wizards->spells[79].duration > 0)
          ? unsigned(c.native.wizards->spells[79].duration)
          : 1u;
  for (auto &a : c.world.creatures) {
    if (!living(a))
      continue;
    const unsigned slot = a.ai.slot;
    auto &maint = c.maintenance.at(slot);
    auto &exec = c.execution.at(slot);
    const unsigned baseCombat =
        m::isWizardKind(a.ai.kind) ? profile.wizardBaseCombatRating(slot) : 0u;
    if (maint.status821 == 0 && exec.valueScale8ed != baseCombat) {
      exec.valueScale8ed = baseCombat;
      exec.dirtyValue = 1;
    }
    if (maint.status8c5 == 0 && !a.ai.ranged && a.rangedDistance != 0) {
      a.rangedDistance = 0;
      exec.dirtyValue = 1;
    }
    // Gorgon Stare (+0x8cd): keep creature frozen while petrifying (> 0) or permanent stone (-1).
    if (maint.status8cd != 0) {
      if (a.block723 == 0 || a.block71c == 0) {
        a.block723 = 1;
        a.block71c = 1;
        exec.dirtyValue = 1;
      }
    }
    const bool inStickyHazardZone = [&]() -> bool {
      if (!c.native.wizards || m::isWizardKind(a.ai.kind))
        return false;
      for (const auto &ef : c.native.wizards->effects) {
        if (!ef.active || !ef.extended)
          continue;
        if (ef.extended->kind != cs::NativeExtendedEffectKind::persistentZone ||
            (ef.spell != 33u && ef.spell != 35u))
          continue;
        if (isAllied(c, int(ef.extended->owner), a.ai.owner) ||
            isTargetMagicImmune(c, slot, &profile))
          continue;
        for (const auto &tc : ef.extended->trailCells) {
          if (tc.x == a.ai.position.x && tc.y == a.ai.position.y &&
              std::abs(tc.z - a.ai.position.z) <= 1)
            return true;
        }
      }
      return false;
    }();
    if (maint.status819 == 0 && a.block723 != 0 && maint.status114 == 0 &&
        maint.status8cd == 0 && maint.lifespan == 0 && !inStickyHazardZone) {
      a.block723 = 0;
      exec.dirtyValue = 1;
      if (a.ai.behavior == 6u) {
        commands.transition(a, 1u);
      } else if (!m::isWizardKind(a.ai.kind)) {
        // Levitate drop fall damage (only when released from Levitate, not sticky/bury traps).
        fx.maintenance.health(a, -15, -1, true);
      }
    }
    if (!living(a))
      continue;
    // Lucifer's Farewell (+0x78c/+0x790/+0x794): -1 HP every (Duration + 1) = 2 ticks;
    // death (from DOT or combat) triggers AoE detonation in Combat::health().
    if (maint.status78c > 0u && maint.damageEffect.has_value()) {
      if (c.native.tick > maint.status790) {
        fx.maintenance.health(a, -1, int(a.ai.owner), true);
        if (!living(a))
          continue;
        maint.status790 = c.native.tick + lfDur;
      } else if (maint.status790 > c.native.tick + lfDur) {
        maint.status790 = c.native.tick + lfDur;
      }
    }
    const bool nativeFlyer =
        a.ai.type < profile.native.types.size() && profile.native.types[a.ai.type].canFly;
    if (!nativeFlyer && maint.flight809 == 0 && a.flag104 != 0) {
      a.flag104 = 0;
      exec.dirtyValue = 1;
    }
  }
  {
    auto &sInit = *c.native.wizards;
    if (sInit.economy.alignDrift > 0 && sInit.tick % sInit.economy.alignDrift == 0) {
      for (auto &ctrl : sInit.controllers) {
        if (!ctrl.spellbook.enabled)
          continue;
        if (ctrl.spellbook.alignmentBalance > 0)
          --ctrl.spellbook.alignmentBalance;
        else if (ctrl.spellbook.alignmentBalance < 0)
          ++ctrl.spellbook.alignmentBalance;
      }
    }
  }

  // 2. Build shared collision pool only if any extended projectile is in flight.
  const bool hasProj = std::any_of(
      c.native.wizards->effects.begin(), c.native.wizards->effects.end(),
      [](const auto &e) {
        return e.active && e.extended &&
               e.extended->kind == cs::NativeExtendedEffectKind::areaProjectile;
      });
  std::optional<SparseType3ProjectilePool> pool;
  if (hasProj) {
    const auto &sInit = *c.native.wizards;
    pool.emplace(c, sInit.effectCapacity);
    for (unsigned i = 0; i < sInit.effects.size(); ++i) {
      if (sInit.effects[i].active && sInit.effects[i].extended &&
          sInit.effects[i].extended->kind ==
              cs::NativeExtendedEffectKind::areaProjectile) {
        pool->addSlot(i, sInit.effects[i].placement, c);
      }
    }
  }

  // 3. Tick every active extended effect.
  // Note: Bury (spell 38) invokes cs::editNativeTerrain which move-assigns c,
  // invalidating any references into c.native.wizards / s.effects. Always
  // re-fetch *c.native.wizards per iteration and after terrain edits.
  for (unsigned i = 0; i < c.native.wizards->effects.size(); ++i) {
    auto &s = *c.native.wizards;
    auto &e = s.effects[i];
    if (!e.active || !e.extended)
      continue;
    auto &ex = *e.extended;
    const unsigned spell = e.spell;

    switch (ex.kind) {
    case cs::NativeExtendedEffectKind::targetedBuff:
    case cs::NativeExtendedEffectKind::targetedDebuff:
      if (!ex.resolved)
        applyTargetedStatus(c, profile, commands, fx, s, spell, ex);
      if (ex.remainingTicks <= 1) {
        e.active = false;
        e.extended.reset();
      } else {
        --ex.remainingTicks;
      }
      break;

    case cs::NativeExtendedEffectKind::lightning: {
      if (spell == 72u && !ex.resolved) {
        ++ex.pulseCounter;
        if (ex.pulseCounter >= std::max(1u, ex.pulseInterval)) {
          const m::Cell strikeCell =
              (ex.target < c.world.creatures.size() &&
               living(c.world.creatures.at(ex.target)))
                  ? c.world.creatures.at(ex.target).ai.position
                  : ex.aim;
          executeDirectLightning(c, profile, fx, s, ex);
          // Chaos.exe 0x0048dd39..0x0048dd6a: morph Lightning into SPELL_58 FIRE (effectType 14)
          // on non-water terrain so the ground flame and visual effect match Chaos.exe.
          bool onWater = false;
          if (strikeCell.x >= 0 && strikeCell.x < dims.x &&
              strikeCell.y >= 0 && strikeCell.y < dims.y &&
              strikeCell.z >= 0 && strikeCell.z < dims.z) {
            const std::size_t idx =
                (std::size_t(strikeCell.z) * unsigned(dims.y) + unsigned(strikeCell.y)) *
                    unsigned(dims.x) +
                unsigned(strikeCell.x);
            if (idx < c.native.cells.size()) {
              const unsigned kind = c.native.cells[idx].kind;
              onWater = (c.native.cells[idx].flags & 0x10u) != 0u ||
                        (kind < profile.native.terrain.size() &&
                         (profile.native.terrain[kind].flags_b0 & 2u) != 0u);
            }
          }
          if (!onWater) {
            e.spell = 58u;
            increment(e.generation);
            ex.kind = cs::NativeExtendedEffectKind::persistentZone;
            ex.aim = strikeCell;
            ex.radius = 1u;
            ex.damage = 10;
            ex.remainingTicks = 24u;
            ex.pulseInterval = 12u;
            ex.pulseCounter = 12u;
            ex.trailCells.clear();
            ex.trailCells.push_back(strikeCell);
            break;
          }
        }
      } else if (!ex.resolved) {
        if (spell == 87)
          executeChainLightning(c, fx, s, ex);
        else
          executeDirectLightning(c, profile, fx, s, ex);
      }
      if (ex.remainingTicks <= 1) {
        e.active = false;
        e.extended.reset();
      } else {
        --ex.remainingTicks;
      }
      break;
    }

    case cs::NativeExtendedEffectKind::areaProjectile: {
      const auto result = pool->step(i, e.movement, c, profile);
      e.placement = pool->records()[i];
      const m::Cell curCell{int(e.placement.position[0]),
                            int(e.placement.position[1]),
                            int(e.placement.position[2])};
      if (ex.trailCells.size() < 64 &&
          (ex.trailCells.empty() || !(ex.trailCells.back() == curCell)))
        ex.trailCells.push_back(curCell);

      const bool hitActor = (result == 0);
      const bool hitTerrain = (result != 0 && result != 3);
      const bool expired = (ex.remainingTicks <= 1);
      if (hitActor || hitTerrain || expired) {
        const bool isSuperFireball = (spell == 62 || spell == 89);
        const bool isFire = (spell == 71 || spell == 99 || isSuperFireball);
        const bool ignitesTarget = (spell == 99 || isSuperFireball);
        if (hitActor) {
          const unsigned hitId = e.placement.parameters[7];
          if (hitId < c.world.creatures.size() &&
              living(c.world.creatures.at(hitId)) &&
              !isTargetMagicImmune(c, hitId, &profile)) {
            auto &hitActorRef = c.world.creatures.at(hitId);
            const bool fireBlocked = (isFire && hitActorRef.protection8c9 > 0);
            if (!fireBlocked && ex.damage > 0) {
              fx.damage(hitActorRef, ex.damage, int(ex.owner), ex.source);
              increment(s.impacts);
            }
            notifySpellAttackRetaliation(c, hitActorRef, ex.source);
            // Chaos.exe 0x0048b191: SPELL_71 Fireball deals direct Damage=20 without
            // setting an infinite Lucifer's Farewell DOT. Actual burning effects
            // (Dragon Fire Attack / Super Fireball) use finite +0x744 burnTicks.
            if (ignitesTarget && !fireBlocked && ex.damage > 0 && living(hitActorRef)) {
              const unsigned burnTime =
                  hitActorRef.ai.type < profile.native.types.size()
                      ? profile.native.types[hitActorRef.ai.type].burnTime
                      : 0u;
              if (burnTime > 0u) {
                auto &hm = c.maintenance.at(hitId);
                hm.status744 = std::max(hm.status744, burnTime);
                hm.status748 = 0u;
                hm.status74c = ex.owner;
              }
            }
          }
        }
        if (isSuperFireball) {
          applyAreaDamage(c, fx, s, ex.source, ex.owner, curCell,
                          std::max(3u, ex.radius), std::max(1, ex.damage / 2),
                          false, true, true, false, false);
        } else if (hitTerrain) {
          increment(s.bounces);
        } else if (expired && !hitActor) {
          increment(s.expirations);
        }
        e.active = false;
        e.extended.reset();
      } else {
        --ex.remainingTicks;
      }
      break;
    }

    case cs::NativeExtendedEffectKind::bombardment: {
      // Meteor Shower (34, 0x0048e014): exact per-tick PRNG roll (< SpellStrength = 15%).
      // Storm Lightning (88, 0x0048dde1): exact per-tick PRNG roll (< SpellStrength = 7%).
      bool triggerStrike = false;
      if (spell == 34u) {
        const auto &mMeta = spellMetaFor(s, 34u);
        triggerStrike = game::pe32ShouldSpawnMeteor(
            m::nextRandom(s.random), mMeta.strength > 0 ? mMeta.strength : 15);
      } else if (spell == 88u && s.economy.originalRules) {
        const unsigned stormStrength =
            ex.strength > 0 ? unsigned(ex.strength) : game::kPe32DefaultStormLightningStrength;
        triggerStrike = game::pe32StormLightningStrikesFromPrng(
            m::nextRandom(s.random), stormStrength);
      } else if (ex.pulseCounter == 0) {
        triggerStrike = true;
        ex.pulseCounter = ex.pulseInterval;
      } else {
        --ex.pulseCounter;
      }
      if (triggerStrike) {
        // Deterministic random strike within radius around ex.aim.
        const int rInt = int(std::max(1u, ex.radius));
        const int dx = int(m::nextRandom(s.random) % unsigned(2 * rInt + 1)) - rInt;
        const int dy = int(m::nextRandom(s.random) % unsigned(2 * rInt + 1)) - rInt;
        const m::Cell strike{
            std::clamp(ex.aim.x + dx, 1, std::max(1, dims.x - 2)),
            std::clamp(ex.aim.y + dy, 1, std::max(1, dims.y - 2)), ex.aim.z};
        if (ex.trailCells.size() < 64)
          ex.trailCells.push_back(strike);
        applyAreaDamage(c, fx, s, ex.source, ex.owner, strike, 2u,
                        std::max(1, ex.damage), false, true, spell == 34, false,
                        false);
        ++ex.appliedCount;
      }
      if (ex.remainingTicks <= 1) {
        increment(s.expirations);
        e.active = false;
        e.extended.reset();
      } else {
        --ex.remainingTicks;
      }
      break;
    }

    case cs::NativeExtendedEffectKind::persistentZone:
      if (ex.pulseCounter == 0) {
        if (spell == 58) { // Fire (0x0048db4c: species-specific CreatureDef.FireDamage quirk)
          const int fallbackDmg = std::max(1, ex.damage > 0 ? ex.damage : 10);
          for (auto &a : c.world.creatures) {
            if (!living(a) || isAllied(c, int(ex.owner), a.ai.owner) ||
                !withinRadius(a.ai.position, ex.aim, ex.radius) ||
                isTargetMagicImmune(c, a.ai.slot))
              continue;
            const int fireDmg = game::pe32ResolveFireTileDamage(
                targetFireDamage(profile, a), a.protection8c9 > 0, fallbackDmg);
            if (fireDmg > 0) {
              fx.damage(a, fireDmg, int(ex.owner), ex.source);
              increment(s.impacts);
            }
            if (living(a) && a.protection8c9 == 0) {
              const unsigned burnTime =
                  a.ai.type < profile.native.types.size()
                      ? profile.native.types[a.ai.type].burnTime
                      : 0u;
              if (burnTime > 0u) {
                auto &maint = c.maintenance.at(a.ai.slot);
                maint.status744 = std::max(maint.status744, burnTime);
                maint.status748 = 0u;
                maint.status74c = ex.owner;
              }
            }
          }
        } else if (spell == 33 || spell == 35) { // Gooey Blob / Tangle Vine
          // Chaos.exe 0x0048d92f: exact cell occupancy entangle (block723=1 + behavior 6)
          // and periodic contact damage (SPELL_33 Damage=4), never sets onFire (status744).
          for (auto &a : c.world.creatures) {
            if (!living(a) || isAllied(c, int(ex.owner), a.ai.owner) ||
                isTargetMagicImmune(c, a.ai.slot, &profile))
              continue;
            const bool inZone =
                std::any_of(ex.trailCells.begin(), ex.trailCells.end(),
                            [&](m::Cell tc) {
                              return tc.x == a.ai.position.x &&
                                     tc.y == a.ai.position.y &&
                                     std::abs(tc.z - a.ai.position.z) <= 1;
                            });
            if (!inZone)
              continue;
            if (!m::isWizardKind(a.ai.kind)) {
              a.block723 = 1;
              if (a.ai.behavior != 6u && a.ai.behavior != 5u) {
                a.ai.target = -1;
                commands.transition(a, 6u);
              }
            }
            if (ex.appliedCount > 0u || spell == 35u) {
              fx.damage(a, std::max(1, ex.damage), int(ex.owner), ex.source);
              increment(s.impacts);
            }
          }
          // Gooey Blob spreads to an adjacent cell deterministically.
          if (spell == 33 && ex.trailCells.size() < 12) {
            const m::Cell base = ex.trailCells.back();
            const int dir = int(m::nextRandom(s.random) % 4u);
            static constexpr int kDx[4] = {1, -1, 0, 0};
            static constexpr int kDy[4] = {0, 0, 1, -1};
            const m::Cell spread{
                std::clamp(base.x + kDx[dir], 1, std::max(1, dims.x - 2)),
                std::clamp(base.y + kDy[dir], 1, std::max(1, dims.y - 2)),
                base.z};
            if (std::find(ex.trailCells.begin(), ex.trailCells.end(), spread) ==
                ex.trailCells.end())
              ex.trailCells.push_back(spread);
          }
        } else if (spell == 65) { // Pestilence (0x00507cd0: 50-tick hyperbolic cure + contagion)
          applyAreaDamage(c, fx, s, ex.source, ex.owner, ex.aim, ex.radius,
                          std::max(1, ex.damage), false, true, false, true, false);
          for (auto &a : c.world.creatures) {
            if (!living(a) || isAllied(c, int(ex.owner), a.ai.owner) ||
                !withinRadius(a.ai.position, ex.aim, ex.radius) ||
                isTargetMagicImmune(c, a.ai.slot))
              continue;
            auto &maint = c.maintenance.at(a.ai.slot);
            if (maint.status114 == 0u) {
              maint.status114 = 2u; // Pestilence infection (separate from Gorgon Stare status8cd)
              maint.status118 = c.native.tick + game::simulation::kPe32PestilenceTickInterval;
              maint.status74c = ex.owner;
            }
          }
        } else if (spell == 68) { // Sloth AoE
          for (auto &a : c.world.creatures) {
            if (!living(a) || isAllied(c, int(ex.owner), a.ai.owner) ||
                !withinRadius(a.ai.position, ex.aim, ex.radius) ||
                isTargetMagicImmune(c, a.ai.slot))
              continue;
            c.maintenance.at(a.ai.slot).status778 =
                std::max(c.maintenance.at(a.ai.slot).status778, 200u);
            c.maintenance.at(a.ai.slot).status77c = 0;
            c.execution.at(a.ai.slot).dirtyValue = 1;
          }
        } else if (spell == 75) { // Tornado (0x0048e8f3: 36-tick phase threshold + direction roll)
          const unsigned elapsedTicks = ex.appliedCount * ex.pulseInterval;
          const auto phase = game::pe32TornadoPhaseForElapsed(elapsedTicks);
          const int driftStep = (phase == game::Pe32TornadoPhase::initialSpinup) ? 1 : 2;
          const int dirSign = game::pe32RollTornadoDirection(m::nextRandom(s.random)) == 0u ? -1 : 1;
          const int dx = (int(m::nextRandom(s.random) % 3u) - 1) * driftStep;
          const int dy = (int(m::nextRandom(s.random) % 3u) - 1) * dirSign;
          ex.aim = {std::clamp(ex.aim.x + dx, 1, std::max(1, dims.x - 2)),
                    std::clamp(ex.aim.y + dy, 1, std::max(1, dims.y - 2)),
                    ex.aim.z};
          if (ex.trailCells.size() < 64)
            ex.trailCells.push_back(ex.aim);
          for (auto &a : c.world.creatures) {
            if (!living(a) || m::isWizardKind(a.ai.kind) ||
                !withinRadius(a.ai.position, ex.aim, 2u) ||
                isTargetMagicImmune(c, a.ai.slot))
              continue;
            fx.damage(a, std::max(5, ex.strength * 2), int(ex.owner), ex.source);
            increment(s.impacts);
            if (living(a))
              pushFleeMove(c, profile, commands, a, ex.aim);
          }
        } else if (spell == 76) { // Terror (0x0048e5ff: Spell::CheckResist(S=25, Bravery))
          if (!ex.resolved) {
            const auto &tMeta = spellMetaFor(s, 76u);
            const int tStr = tMeta.strength > 0 ? tMeta.strength : 25;
            for (auto &a : c.world.creatures) {
              if (!living(a) || m::isWizardKind(a.ai.kind) ||
                  isAllied(c, int(ex.owner), a.ai.owner) ||
                  !withinRadius(a.ai.position, ex.aim, ex.radius) ||
                  isTargetMagicImmune(c, a.ai.slot))
                continue;
              const auto ter = game::pe32EvaluateTerrorResist(
                  m::nextRandom(s.random), tStr, a.ai.bravery, tMeta.checkBR);
              if (ter.feared) {
                c.maintenance.at(a.ai.slot).status780 = 60u;
                pushFleeMove(c, profile, commands, a, ex.aim);
              }
            }
            ex.resolved = true;
          }
        } else if (spell == 77) { // Magic Mist
          for (auto &a : c.world.creatures) {
            if (!living(a) || !withinRadius(a.ai.position, ex.aim, ex.radius))
              continue;
            if (isAllied(c, int(ex.owner), a.ai.owner)) {
              // Conceals allies inside the mist.
              a.specialVision = std::max(a.specialVision, 16u);
            } else if (!isTargetMagicImmune(c, a.ai.slot)) {
              fx.damage(a, std::max(1, ex.damage / 4), int(ex.owner), ex.source);
              increment(s.impacts);
            }
          }
        } else if (spell == 81) { // Judgement (0x0048d49e: Damage=75 hyperbolic MR banish)
          if (!ex.resolved) {
            const auto &jMeta = spellMetaFor(s, 81u);
            const int jStrength = ex.damage > 0 ? ex.damage : 75;
            for (auto &a : c.world.creatures) {
              if (!living(a) || m::isWizardKind(a.ai.kind) ||
                  isAllied(c, int(ex.owner), a.ai.owner) ||
                  !withinRadius(a.ai.position, ex.aim, ex.radius) ||
                  isTargetMagicImmune(c, a.ai.slot))
                continue;
              const auto jRes = game::pe32EvaluateJudgementTarget(
                  m::nextRandom(s.random), jStrength, int(a.ai.type),
                  targetMagicResist(c, profile, a), jMeta.checkMR);
              if (jRes.banished) {
                fx.maintenance.health(a, -int(a.ai.health), int(ex.owner), true);
                increment(s.impacts);
              }
            }
            ex.resolved = true;
          }
        }
        ++ex.appliedCount;
        ex.pulseCounter = ex.pulseInterval;
      } else {
        // During GOOEY_BLOBSTART warmup (spell 33), immobilize non-wizard targets in zone
        // (behavior 6, block723 = 1) without premature damage or fire status.
        if (spell == 33u || spell == 35u) {
          for (auto &a : c.world.creatures) {
            if (!living(a) || m::isWizardKind(a.ai.kind) ||
                isAllied(c, int(ex.owner), a.ai.owner) ||
                isTargetMagicImmune(c, a.ai.slot, &profile))
              continue;
            const bool inZone =
                std::any_of(ex.trailCells.begin(), ex.trailCells.end(),
                            [&](m::Cell tc) {
                              return tc.x == a.ai.position.x &&
                                     tc.y == a.ai.position.y &&
                                     std::abs(tc.z - a.ai.position.z) <= 1;
                            });
            if (!inZone)
              continue;
            a.block723 = 1;
            if (a.ai.behavior != 6u && a.ai.behavior != 5u) {
              a.ai.target = -1;
              commands.transition(a, 6u);
            }
          }
        }
        --ex.pulseCounter;
      }
      if (ex.remainingTicks <= 1) {
        increment(s.expirations);
        e.active = false;
        e.extended.reset();
      } else {
        --ex.remainingTicks;
      }
      break;

    case cs::NativeExtendedEffectKind::totem:
      if (ex.pulseCounter == 0) {
        const auto totemKind = game::pe32ClassifyTotemHandler(spell);
        if (totemKind == game::Pe32TotemHandlerKind::totemOfLife) { // 69: periodic AoE heal + cleanse
          for (auto &a : c.world.creatures) {
            if (!living(a) || !isAllied(c, int(ex.owner), a.ai.owner) ||
                !withinRadius(a.ai.position, ex.aim, ex.radius))
              continue;
            const unsigned before = a.ai.health;
            if (a.ai.health < a.ai.maximumHealth) {
              fx.maintenance.health(a, std::max(1, ex.damage), int(ex.owner), true);
              if (a.ai.health > before)
                increment(s.heals);
            }
            c.maintenance.at(a.ai.slot).status8d5 = 0;
            c.maintenance.at(a.ai.slot).status114 = 0;
          }
        } else if (totemKind == game::Pe32TotemHandlerKind::guardian) { // 70: defensive bolts
          for (auto &a : c.world.creatures) {
            if (!living(a) || isAllied(c, int(ex.owner), a.ai.owner) ||
                !withinRadius(a.ai.position, ex.aim, ex.radius) ||
                isTargetMagicImmune(c, a.ai.slot))
              continue;
            fx.damage(a, std::max(1, ex.damage), int(ex.owner), ex.source);
            increment(s.impacts);
            break; // One bolt per pulse
          }
        } else if (totemKind == game::Pe32TotemHandlerKind::sharedAura && spell == 91u) { // Totem of Fear
          const auto &fMeta = spellMetaFor(s, 91u);
          const int fStr = fMeta.strength > 0 ? fMeta.strength : 25;
          for (auto &a : c.world.creatures) {
            if (!living(a) || m::isWizardKind(a.ai.kind) ||
                isAllied(c, int(ex.owner), a.ai.owner) ||
                !withinRadius(a.ai.position, ex.aim, ex.radius) ||
                isTargetMagicImmune(c, a.ai.slot))
              continue;
            const auto fear = game::pe32EvaluateTerrorResist(
                m::nextRandom(s.random), fStr, a.ai.bravery, fMeta.checkBR);
            if (fear.feared) {
              c.maintenance.at(a.ai.slot).status780 = 40u;
              pushFleeMove(c, profile, commands, a, ex.aim);
            }
          }
        } else if (totemKind == game::Pe32TotemHandlerKind::sharedAura && spell == 92u) { // Lorelei
          cs::NativeCreatureGeometry geometry(c, profile.native);
          for (auto &a : c.world.creatures) {
            if (!living(a) || m::isWizardKind(a.ai.kind) ||
                isAllied(c, int(ex.owner), a.ai.owner) ||
                !withinRadius(a.ai.position, ex.aim, ex.radius + 3u) ||
                isTargetMagicImmune(c, a.ai.slot))
              continue;
            c.maintenance.at(a.ai.slot).status780 = 40u;
            if (!a.ai.motion && !a.block723 && !a.block71c) {
              if (auto stand = findLegalStandNear(geometry, a, ex.aim, dims, 3))
                commands.move(a, *stand);
            }
          }
        }
        ++ex.appliedCount;
        ex.pulseCounter = ex.pulseInterval;
      } else {
        // During GOOEY_BLOBSTART warmup (spell 33), immobilize non-wizard targets in zone
        // (behavior 6, block723 = 1) without premature damage or fire status.
        if (spell == 33u || spell == 35u) {
          for (auto &a : c.world.creatures) {
            if (!living(a) || m::isWizardKind(a.ai.kind) ||
                isAllied(c, int(ex.owner), a.ai.owner) ||
                isTargetMagicImmune(c, a.ai.slot, &profile))
              continue;
            const bool inZone =
                std::any_of(ex.trailCells.begin(), ex.trailCells.end(),
                            [&](m::Cell tc) {
                              return tc.x == a.ai.position.x &&
                                     tc.y == a.ai.position.y &&
                                     std::abs(tc.z - a.ai.position.z) <= 1;
                            });
            if (!inZone)
              continue;
            a.block723 = 1;
            if (a.ai.behavior != 6u && a.ai.behavior != 5u) {
              a.ai.target = -1;
              commands.transition(a, 6u);
            }
          }
        }
        --ex.pulseCounter;
      }
      if (ex.remainingTicks <= 1) {
        increment(s.expirations);
        e.active = false;
        e.extended.reset();
      } else {
        --ex.remainingTicks;
      }
      break;

    case cs::NativeExtendedEffectKind::terrainEdit:
      if (!ex.resolved) {
        if (spell == 38) { // Bury
          const unsigned source = ex.source;
          const unsigned owner = ex.owner;
          const m::Cell aim = ex.aim;
          const unsigned radius = ex.radius;
          const int dmg = std::max(1, ex.damage);
          auto edited = applyBuryTerrainEdit(c, profile, fx, source, owner, aim,
                                             radius, dmg);
          // Re-acquire references after editNativeTerrain move-assigned c.
          auto &eAfter = c.native.wizards->effects[i];
          if (eAfter.extended) {
            eAfter.extended->trailCells.insert(
                eAfter.extended->trailCells.end(), edited.begin(), edited.end());
            ++eAfter.extended->appliedCount;
            eAfter.extended->resolved = true;
            if (eAfter.extended->remainingTicks <= 1) {
              eAfter.active = false;
              eAfter.extended.reset();
            } else {
              --eAfter.extended->remainingTicks;
            }
          }
          break;
        }
        if (spell == 43) { // Disenchant
          applyDisenchant(c, profile, fx, s, ex.owner, ex.aim, ex.radius, i);
        }
        ++ex.appliedCount;
        ex.resolved = true;
      }
      if (ex.remainingTicks <= 1) {
        e.active = false;
        e.extended.reset();
      } else {
        --ex.remainingTicks;
      }
      break;

    case cs::NativeExtendedEffectKind::summonThrow:
      // Stepped by WizardFrame::advanceSummonThrows() in wizards.cpp so arrival
      // materializes the creature directly via WizardFrame::summon().
      break;

    case cs::NativeExtendedEffectKind::castDelivery: {
      const unsigned total = std::max(1u, ex.pulseInterval);
      const std::array<int, 3> startFine{
          int(e.placement.parameters[0]), int(e.placement.parameters[1]),
          int(e.placement.parameters[2])};
      std::array<int, 3> endFine{
          int(e.placement.parameters[3]), int(e.placement.parameters[4]),
          int(e.placement.parameters[5])};
      const int arcPeakZ = int(e.placement.parameters[6]);
      if (spellTracksTargetActor(spell) &&
          ex.target < c.world.creatures.size() &&
          living(c.world.creatures.at(ex.target))) {
        const auto &tgt = c.world.creatures.at(ex.target);
        endFine = {tgt.finePosition.x + 16, tgt.finePosition.y + 16,
                   tgt.finePosition.z + 12};
        ex.aim = tgt.ai.position;
      }
      ++ex.pulseCounter;
      const double t =
          double(std::min(ex.pulseCounter, total)) / double(total);
      const int fxPos = int(std::lround(
          double(startFine[0]) + double(endFine[0] - startFine[0]) * t));
      const int fyPos = int(std::lround(
          double(startFine[1]) + double(endFine[1] - startFine[1]) * t));
      const int baseZ = int(std::lround(
          double(startFine[2]) + double(endFine[2] - startFine[2]) * t));
      const int arcZ =
          arcPeakZ > 0 ? int(std::lround(4.0 * t * (1.0 - t) * double(arcPeakZ)))
                       : 0;
      setCastDeliveryPlacement(c, e, fxPos, fyPos, baseZ + arcZ, startFine,
                               endFine, arcPeakZ);
      const m::Cell curCell{int(e.placement.position[0]),
                            int(e.placement.position[1]),
                            int(e.placement.position[2])};
      if (ex.trailCells.size() < 64 &&
          (ex.trailCells.empty() || !(ex.trailCells.back() == curCell)))
        ex.trailCells.push_back(curCell);
      if (ex.pulseCounter < total) {
        if (ex.remainingTicks > 1u)
          --ex.remainingTicks;
        break;
      }
      // Cast orb arrived at target/destination: activate authentic spell payload!
      if (spell == 52u || spell == 86u) {
        const unsigned source = ex.source;
        const unsigned target = ex.target;
        const m::Cell aim = ex.aim;
        const unsigned refundFp8 =
            unsigned(std::max(0, ex.damage)) * 256u;
        e.active = false;
        e.extended.reset();
        if (source < c.world.creatures.size() &&
            living(c.world.creatures.at(source))) {
          if (performSpecialSummon(c, profile, commands, source, spell, target,
                                   aim))
            cs::updateNativeWorldPlannerSources(c);
          else if (refundFp8 > 0u)
            refundSpecialSummonMana(c, source, refundFp8);
        }
        break;
      }
      if (!activateExtendedSpellPayload(s, e)) {
        e.active = false;
        e.extended.reset();
        break;
      }
      // Execute immediate impact payloads on arrival tick so there is no extra tick lag.
      if (ex.kind == cs::NativeExtendedEffectKind::targetedBuff ||
          ex.kind == cs::NativeExtendedEffectKind::targetedDebuff) {
        applyTargetedStatus(c, profile, commands, fx, s, spell, ex);
      } else if (ex.kind == cs::NativeExtendedEffectKind::terrainEdit) {
        if (spell == 38u) {
          const unsigned source = ex.source;
          const unsigned owner = ex.owner;
          const m::Cell aim = ex.aim;
          const unsigned radius = ex.radius;
          const int dmg = std::max(1, ex.damage);
          auto edited = applyBuryTerrainEdit(c, profile, fx, source, owner, aim,
                                             radius, dmg);
          auto &eAfter = c.native.wizards->effects[i];
          if (eAfter.extended) {
            eAfter.extended->trailCells.insert(
                eAfter.extended->trailCells.end(), edited.begin(), edited.end());
            ++eAfter.extended->appliedCount;
            eAfter.extended->resolved = true;
          }
        } else if (spell == 43u) {
          applyDisenchant(c, profile, fx, s, ex.owner, ex.aim, ex.radius, i);
          ++ex.appliedCount;
          ex.resolved = true;
        }
      }
      break;
    }

    default:
      e.active = false;
      e.extended.reset();
      break;
    }
  }
}

void advancePendingWizardCasts(
    cs::Continuation &c, const Profile &profile,
    const std::function<void(unsigned actor, unsigned spell, unsigned target,
                             m::Cell aim)> &commitCast) {
  (void)profile;
  for (unsigned ci = 0; ci < c.native.wizards->controllers.size(); ++ci) {
    auto &s = *c.native.wizards;
    auto &ctrl = s.controllers[ci];
    if (!ctrl.pendingCast)
      continue;
    auto pc = *ctrl.pendingCast;
    const unsigned actorId = ctrl.actor;
    const auto &caster = c.world.creatures.at(actorId);
    bool interrupted = false;
    if (!living(caster) || caster.ai.behavior == 8 || caster.ai.motion ||
        caster.block7c || caster.blockDE3 || caster.block71c || caster.block723 ||
        caster.ai.health < pc.casterHealthAtStart) {
      interrupted = true;
    }
    if (!interrupted && pc.targetIsActor &&
        (pc.target >= c.world.creatures.size() ||
         !living(c.world.creatures.at(pc.target)))) {
      interrupted = true;
    }
    if (interrupted) {
      ctrl.pendingCast.reset();
      increment(s.interruptions);
      continue;
    }
    if (ctrl.pendingCast->remainingTicks > 1) {
      --ctrl.pendingCast->remainingTicks;
      continue;
    }
    // Windup finished: clear pendingCast and commit the spell!
    ctrl.pendingCast.reset();
    commitCast(actorId, pc.spell, pc.target, pc.aim);
  }
}

bool spellIsHostileActorTarget(unsigned spell) {
  const auto cat = cs::classifyWizardSpell(spell);
  return cat == cs::NativeSpellCategory::enemyDebuff ||
         cat == cs::NativeSpellCategory::projectile ||
         cat == cs::NativeSpellCategory::lightning;
}

bool spellIsFriendlyActorTarget(unsigned spell) {
  const auto cat = cs::classifyWizardSpell(spell);
  return cat == cs::NativeSpellCategory::allyBuff ||
         cat == cs::NativeSpellCategory::sacrifice ||
         spell == 86;
}

bool isActorInsideHostileHazard(const cs::Continuation &c, unsigned actor,
                                m::Cell pos) {
  if (!c.native.wizards)
    return false;
  const int owner = c.world.creatures.at(actor).ai.owner;
  for (const auto &e : c.native.wizards->effects) {
    if (!e.active || !e.extended)
      continue;
    const auto &ex = *e.extended;
    if (isAllied(c, owner, int(ex.owner)))
      continue;
    if (ex.kind == cs::NativeExtendedEffectKind::bombardment ||
        ex.kind == cs::NativeExtendedEffectKind::persistentZone) {
      if (withinRadius(pos, ex.aim, ex.radius))
        return true;
    }
  }
  return false;
}

} // namespace mnm::encounter
