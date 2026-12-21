#include "wizards.hpp"
#include "spell_catalog.hpp"
#include "strategic_ai.hpp"
#include "species.hpp"
#include "../../game/simulation/pe32_los_projectile.hpp"
#include "../../reconstruction/creature-ai/ownership_helpers.hpp"
#include "../../reconstruction/creature-ai/owner_campaign_summon.hpp"
#include "../../reconstruction/creature-ai/wizard_spell_control.hpp"
#include "../../reconstruction/rendering/creature_footprint.hpp"
#include "../../reconstruction/rendering/effect_trajectory_initializer.hpp"
#include "../command-session/native_facing.hpp"
#include "../command-session/native_geometry.hpp"
#include "../command-session/native_owner_planner.hpp"
#include "../command-session/native_owner_sources.hpp"
#include "../command-session/native_wizards.hpp"
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstring>
#include <stdexcept>
namespace mnm::encounter {
namespace {
namespace m = cs::model;
namespace r = reconstruction;
namespace cast = reconstruction::casting;
void need(bool b, const char *why) {
  if (!b)
    throw std::invalid_argument(why);
}
unsigned increment(unsigned &n) {
  need(n != UINT32_MAX, "wizard counter exhausted");
  return ++n;
}
int wrap(int n, int period) {
  n %= period;
  return n < 0 ? n + period : n;
}
bool living(const m::AutonomousCreature &a) {
  return a.ai.active && a.ai.health;
}
} // namespace

ManaSite manaSite(const cs::Continuation &c) {
  ManaSite site;
  for (const auto &a : c.world.creatures) {
    const auto p = a.ai.position;
    if (!living(a) || !(p == ManaSite::center))
      continue;
    if (a.ai.owner == 0)
      site.player = int(a.ai.slot);
    if (a.ai.owner == 1)
      site.enemy = int(a.ai.slot);
  }
  if (site.player >= 0)
    site.control = site.enemy >= 0 ? ManaControl::contested : ManaControl::player;
  else if (site.enemy >= 0)
    site.control = ManaControl::enemy;
  return site;
}

std::vector<RealmPowerSite> realmPowerSites(const cs::Continuation &c,
                                            const Profile &profile) {
  std::vector<RealmPowerSite> out;
  if (!profile.mps)
    return out;
  out.reserve(profile.mps->powerPoints.size());
  for (const auto &pt : profile.mps->powerPoints) {
    RealmPowerSite site;
    site.position = pt;
    int firstOwner = -1;
    int firstActor = -1;
    for (const auto &a : c.world.creatures) {
      if (!living(a) || a.ai.owner < 0 || a.ai.owner >= 8)
        continue;
      const auto p = a.ai.position;
      if (std::max(std::abs(p.x - pt.x), std::abs(p.y - pt.y)) <= 1 &&
          std::abs(p.z - pt.z) <= 1) {
        const unsigned o = unsigned(a.ai.owner);
        site.ownerMask |= std::uint8_t(1u << o);
        if (firstOwner < 0) {
          firstOwner = int(o);
          firstActor = int(a.ai.slot);
        }
        if (o == 0u && site.player < 0)
          site.player = int(a.ai.slot);
        else if (o != 0u && c.world.relation[0][o] == 0 && site.enemy < 0)
          site.enemy = int(a.ai.slot);
      }
    }
    if (site.ownerMask != 0u) {
      bool hostile = false;
      for (unsigned a = 0; a < 8u && !hostile; ++a) {
        if ((site.ownerMask & (1u << a)) == 0u)
          continue;
        for (unsigned b = a + 1u; b < 8u; ++b) {
          if ((site.ownerMask & (1u << b)) == 0u)
            continue;
          if (c.world.relation[a][b] == 0 || c.world.relation[b][a] == 0) {
            hostile = true;
            break;
          }
        }
      }
      if (hostile) {
        site.contested = true;
        site.control = ManaControl::contested;
      } else {
        site.controllingOwner = firstOwner;
        site.controllingActor = firstActor;
        site.control =
            (firstOwner >= 0 && c.world.relation[0][unsigned(firstOwner)] != 0)
                ? ManaControl::player
                : ManaControl::enemy;
      }
    }
    out.push_back(site);
  }
  return out;
}

BattleOutcome evaluateBattleOutcome(const cs::Continuation &c, int localOwner) {
  BattleOutcome out;
  if (!c.native.wizards || c.native.wizards->controllers.empty())
    return out;
  std::vector<int> livingOwners;
  for (const auto &ctrl : c.native.wizards->controllers) {
    if (ctrl.actor >= c.world.creatures.size())
      continue;
    const auto &a = c.world.creatures[ctrl.actor];
    if (living(a) && a.ai.owner >= 0 && a.ai.owner < 8)
      livingOwners.push_back(a.ai.owner);
  }
  out.livingWizards = unsigned(livingOwners.size());
  if (livingOwners.empty()) {
    out.result = BattleResult::draw;
    return out;
  }
  std::vector<int> factionReps;
  for (int o : livingOwners) {
    bool merged = false;
    for (int rep : factionReps) {
      if (c.world.relation[unsigned(o)][unsigned(rep)] != 0 &&
          c.world.relation[unsigned(rep)][unsigned(o)] != 0) {
        merged = true;
        break;
      }
    }
    if (!merged)
      factionReps.push_back(o);
  }
  out.survivingFactions = unsigned(factionReps.size());
  const bool checkLocal = (localOwner >= 0 && localOwner < 8);
  bool localFactionAlive = false;
  if (checkLocal) {
    for (int o : livingOwners) {
      if (c.world.relation[unsigned(localOwner)][unsigned(o)] != 0) {
        localFactionAlive = true;
        break;
      }
    }
  }
  if (out.survivingFactions == 1u) {
    out.winningOwner = factionReps.front();
    out.result = (!checkLocal || localFactionAlive) ? BattleResult::victory
                                                    : BattleResult::defeat;
  } else {
    out.result = (!checkLocal || localFactionAlive) ? BattleResult::ongoing
                                                    : BattleResult::defeat;
  }
  return out;
}

namespace {
class WizardFrame {
  cs::Continuation &c;
  const Profile &profile;
  m::OwnedCreatureCommands &commands;
  const cs::NativeConsequences &fx;
  cs::NativeWizardState &s;
  cs::NativeCreatureGeometry geometry;
  std::vector<unsigned> costs;
  std::vector<assets::AnimationRecord> sequence(unsigned asset,
                                                unsigned index) const {
    const auto &a = profile.native.animation.at(asset);
    const auto first = a.starts.at(index), end = a.starts.at(index + 1);
    return {a.records.begin() + first, a.records.begin() + end};
  }
  void startAnimation(cs::NativeWizardEffect &e, unsigned asset,
                      unsigned index) {
    r::NoCdAnimationController player(sequence(asset, index));
    player.start();
    e.animationAsset = asset;
    e.animationSequence = index;
    e.animation = player.state();
  }
  int animate(cs::NativeWizardEffect &e) {
    r::NoCdAnimationController player(
        sequence(e.animationAsset, e.animationSequence));
    player.restore(e.animation);
    const int result = player.tick();
    e.animation = player.state();
    return result;
  }
  cs::NativeWizardController &controller(unsigned actor) {
    const auto p =
        std::find_if(s.controllers.begin(), s.controllers.end(),
                     [&](const auto &v) { return v.actor == actor; });
    need(p != s.controllers.end(), "wizard controller missing");
    return *p;
  }
  bool isEnemyAiOwner(int owner) const {
    return owner >= 0 && owner < 8 && !c.world.human[unsigned(owner)] &&
           c.world.relation[0][unsigned(owner)] == 0;
  }
  unsigned aiThinkDelay(int owner) const {
    if (!isEnemyAiOwner(owner))
      return 1u;
    const int cadence = profile.aiDecisionProfile.difficulty.enemyAiCadencePct;
    return cadence > 0 && cadence < 90 ? 2u : 1u;
  }
  void mana(unsigned actor, unsigned delta) {
    auto &value = s.admission.resource.at(actor);
    const auto maximum = controller(actor).maximumMana;
    const auto signedDelta = static_cast<std::int32_t>(delta);
    // Exact 0x00507f00..0x00507f3a 24.8 fixed-point AddMana clamp to [0, maxMana << 8].
    value = game::pe32AddManaFp8(static_cast<std::int32_t>(value), signedDelta, maximum);
  }
  // Only the power variant has a dynamic producer. Derive it at World
  // entry so checkpoints need no second owner or independently ticking clock.
  bool produces(const cs::NativeWizardController &v) const {
    if (!isManaBattle(profile.bytes))
      return v.producing;
    const auto owner = c.world.creatures.at(v.actor).ai.owner;
    const auto site = manaSite(c);
    return (owner == 0 && site.control == ManaControl::player) ||
           (owner == 1 && site.control == ManaControl::enemy);
  }

  // The existing follow reference persists across combat and is repaired
  // by death cleanup. An escort can intercept a nearby attacker of its ward.
  void guardAllies() {
    for (auto &guard : c.world.creatures) {
      const auto slot = c.execution.at(guard.ai.slot).follow;
      if (slot < 0 || guard.ai.owner != 0 || !isCombatCreature(guard.ai.type) || !living(guard) ||
          guard.ai.motion || guard.ai.engaged || guard.ai.pending || guard.mode ||
          guard.ai.behavior == 8 || guard.blockDE3 || guard.block71c || guard.block723)
        continue;
      const auto &ward = c.world.creatures.at(unsigned(slot));
      if (!living(ward) || ward.ai.owner != guard.ai.owner)
        continue;
      const auto center = ward.ai.position;
      const auto distance = [&](m::Cell p) {
        return std::max(std::abs(p.x - center.x), std::abs(p.y - center.y));
      };
      if (distance(guard.ai.position) <= 4) {
        const auto enemy = std::find_if(c.world.creatures.begin(), c.world.creatures.end(),
            [&](const auto &other) {
              return living(other) && other.ai.owner == 1 && other.ai.target == slot &&
                     other.ai.visible[0] && distance(other.ai.position) <= 4;
            });
        if (enemy != c.world.creatures.end()) {
          if (guard.ai.target != int(enemy->ai.slot) || guard.ai.behavior != 3)
            commands.target(guard, int(enemy->ai.slot));
          continue;
        }
      }
      // The occupied ward cell cannot be the destination of a width-two
      // escort. Choose a legal neighboring stand when the ward moves away.
      if (distance(guard.ai.position) < 3 ||
          (guard.ai.behavior == 2 && distance(guard.destination) <= 2))
        continue;
      std::optional<m::Cell> best;
      int cost = INT_MAX;
      for (int x = center.x - 2; x <= center.x + 2; ++x)
        for (int y = center.y - 2; y <= center.y + 2; ++y) {
          const m::Cell p{x, y, center.z};
          if (x < 1 || x >= c.world.dimensions.x - 2 || y < 1 || y >= c.world.dimensions.y - 2 ||
              distance(p) != 2 || !geometry.legal(guard, p) || !geometry.ground(guard, p))
            continue;
          const int next = std::abs(x - guard.ai.position.x) + std::abs(y - guard.ai.position.y);
          if (next < cost) {
            best = p;
            cost = next;
          }
        }
      if (best)
        commands.move(guard, *best);
    }
  }

  void contest(const ManaSite &site) {
    // The ordinary planner owns #4, the wizard owns #3. Send the second
    // starting Crocodile via the same native Move / Attack commands.
    auto &guard = c.world.creatures.at(5);
    if (!living(guard) || guard.ai.owner != 1 || guard.ai.motion || guard.ai.engaged ||
        guard.mode || guard.ai.behavior == 8 || guard.blockDE3 || guard.block71c || guard.block723)
      return;
    if (site.player >= 0) {
      if (guard.ai.target != site.player)
        commands.target(guard, site.player);
    } else if (site.enemy < 0 && !(guard.ai.behavior == 2 && guard.destination == ManaSite::center) &&
               geometry.legal(guard, ManaSite::center) && geometry.ground(guard, ManaSite::center)) {
      commands.move(guard, ManaSite::center);
    }
  }

  unsigned ownerManaProducers(int owner) const {
    if (isRealmBattle(profile.bytes)) {
      unsigned count = 0;
      if (owner >= 0 && owner < 8) {
        const std::uint8_t bit = std::uint8_t(1u << unsigned(owner));
        for (const auto &site : realmPowerSites(c, profile)) {
          if (!site.contested && (site.ownerMask & bit) != 0u)
            ++count;
        }
      }
      if (!profile.powerPointsOnly) {
        for (const auto &other : s.controllers) {
          if (other.producing && living(c.world.creatures.at(other.actor)) &&
              c.world.creatures.at(other.actor).ai.owner == owner)
            ++count;
        }
      }
      return count;
    }
    unsigned count = 0;
    for (const auto &other : s.controllers) {
      if (produces(other) && living(c.world.creatures.at(other.actor)) &&
          c.world.creatures.at(other.actor).ai.owner == owner)
        ++count;
    }
    return count;
  }
  int wait(unsigned actor, unsigned spell, unsigned count) {
    const auto &a = c.world.creatures.at(actor);
    if (s.economy.originalRules && isRealmBattle(profile.bytes)) {
      std::vector<game::Pe32ManaInventorySlot> invSlots;
      invSlots.reserve(a.inventory.size());
      for (const auto &item : a.inventory) {
        invSlots.push_back({item.kind, item.magnitude * item.count,
                            item.available != 0 && item.count != 0});
      }
      const std::uint32_t effectiveFp8 =
          game::pe32EffectiveManaWithSpritesFp8(s.admission.resource.at(actor), invSlots);
      const std::int64_t requiredFp8 =
          static_cast<std::int64_t>(costs.at(spell)) * static_cast<std::int64_t>(count) * 256;
      const std::int64_t deficit = requiredFp8 - static_cast<std::int64_t>(effectiveFp8);
      if (deficit <= 0)
        return 0;
      const auto clampedDeficit = static_cast<std::int32_t>(
          std::min<std::int64_t>(deficit, INT32_MAX));
      return game::pe32EstimateManaAffordFrames(
          clampedDeficit, ownerManaProducers(a.ai.owner), profile.pe32ManaSystemRules);
    }
    m::WizardMana input{a.ai.kind, unsigned(a.ai.owner),
                        s.admission.resource.at(actor),
                        controller(actor).maximumMana, a.inventory};
    std::vector<m::WizardManaProducer> producers;
    if (isRealmBattle(profile.bytes)) {
      const unsigned total = ownerManaProducers(a.ai.owner);
      for (unsigned i = 0; i < total; ++i)
        producers.push_back({unsigned(a.ai.owner), true, true, true});
    } else {
      for (const auto &v : s.controllers) {
        const auto &p = c.world.creatures.at(v.actor);
        producers.push_back(
            {unsigned(p.ai.owner), p.ai.active, living(p), produces(v)});
      }
    }
    return m::wizardSpellWait(input, costs.at(spell), count, producers,
                              int(s.regenerationRate),
                              int(s.regenerationPeriod));
  }
  void useMana(unsigned actor) {
    for (auto &item : c.world.creatures.at(actor).inventory)
      if (item.kind == 19 && item.available && item.count) {
        mana(actor, item.magnitude * 256u);
        --item.count;
        if (!item.count)
          item.available = 0;
        increment(s.manaUses);
        return;
      }
  }
  unsigned distance(unsigned a, unsigned b) const {
    return unsigned(m::creatureDistance(c.world.creatures.at(a).ai.position,
                                        c.world.creatures.at(b).ai.position,
                                        c.world.dimensions));
  }
  bool inRange(unsigned actor, unsigned spell, unsigned target) const {
    return distance(actor, target) <= unsigned(s.spells.at(spell).range);
  }
  int prepare(unsigned actor, unsigned spell, unsigned target) {
    if (!living(c.world.creatures.at(target)))
      return 1;
    auto &a = c.world.creatures.at(actor);
    if (a.ai.motion || a.ai.behavior == 8 || a.mode || a.form || a.blockDE3 ||
        a.block71c || a.block723)
      return 1;
    if (a.ai.engaged) {
      commands.reset(a);
      return 1;
    }
    if (inRange(actor, spell, target))
      return 0;
    if (!a.ai.motion && a.ai.action == 15)
      commands.move(a, c.world.creatures.at(target).ai.position);
    return 1;
  }
  static bool summonCellInRange(m::Cell a, m::Cell b, m::Extent dims,
                                unsigned rangeTiles) {
    int dx = std::abs(a.x - b.x);
    int dy = std::abs(a.y - b.y);
    const int dz = std::abs(a.z - b.z);
    if (dims.x > 0 && dx > dims.x / 2)
      dx = dims.x - dx;
    if (dims.y > 0 && dy > dims.y / 2)
      dy = dims.y - dy;
    // Matches PE32 0x4e1400: spells.cfg Range is in full tiles (1 XY tile = 32 fine, 1 Z layer = 16 fine).
    const std::int64_t fdx = std::int64_t(dx) * 32;
    const std::int64_t fdy = std::int64_t(dy) * 32;
    const std::int64_t fdz = std::int64_t(dz) * 16;
    const std::int64_t fr = std::int64_t(rangeTiles) * 32;
    return fdx * fdx + fdy * fdy + fdz * fdz <= fr * fr;
  }
  std::optional<m::Cell> summonPoint(unsigned actor, const m::AutonomousCreature &probe,
                                     std::optional<m::Cell> preferredAim = std::nullopt,
                                     unsigned maxRange = 7u) {
    const auto casterPos = c.world.creatures.at(actor).ai.position;
    const auto dims = c.world.dimensions;
    if (preferredAim) {
      const auto target = *preferredAim;
      const auto withinRange = [&](const m::Cell &q) {
        return summonCellInRange(casterPos, q, dims, maxRange);
      };
      const auto tryCell = [&](int nx, int ny, int baseZ) -> std::optional<m::Cell> {
        if (isRealmBattle(profile.bytes)) {
          const int maxX = std::max(1, dims.x - int(probe.width));
          const int maxY = std::max(1, dims.y - int(probe.width));
          if (nx < 1 || nx > maxX || ny < 1 || ny > maxY)
            return std::nullopt;
          for (int dz : {0, 1, -1, 2, -2}) {
            const int nz = baseZ + dz;
            if (nz < 1 || nz >= dims.z - 1)
              continue;
            const m::Cell q{nx, ny, nz};
            if (withinRange(q) && geometry.legal(probe, q) && geometry.ground(probe, q))
              return q;
          }
          return std::nullopt;
        }
        const bool sealed = isRosterBattle(profile.bytes);
        if (sealed && (nx < 0 || nx >= dims.x || ny < 0 || ny >= dims.y))
          return std::nullopt;
        const int wx = sealed ? nx : wrap(nx, dims.x);
        const int wy = sealed ? ny : wrap(ny, dims.y);
        for (int dz : {0, 1, -1}) {
          const int nz = baseZ + dz;
          if (nz < 0 || nz >= dims.z)
            continue;
          const m::Cell q{wx, wy, nz};
          if (withinRange(q) && geometry.legal(probe, q) && geometry.ground(probe, q))
            return q;
        }
        return std::nullopt;
      };
      if (const auto exact = tryCell(target.x, target.y, target.z))
        return exact;
      for (int radius = 1; radius <= 3; ++radius) {
        for (int dy = -radius; dy <= radius; ++dy) {
          for (int dx = -radius; dx <= radius; ++dx) {
            if (std::max(std::abs(dx), std::abs(dy)) != radius)
              continue;
            if (const auto near = tryCell(target.x + dx, target.y + dy, target.z))
              return near;
          }
        }
      }
      return std::nullopt;
    }
    const auto origin = casterPos;
    if (isRealmBattle(profile.bytes)) {
      const int maxX = std::max(1, dims.x - int(probe.width));
      const int maxY = std::max(1, dims.y - int(probe.width));
      for (int radius = 1; radius <= 6; ++radius) {
        for (int dy = -radius; dy <= radius; ++dy) {
          for (int dx = -radius; dx <= radius; ++dx) {
            if (std::max(std::abs(dx), std::abs(dy)) != radius)
              continue;
            const int nx = origin.x + dx;
            const int ny = origin.y + dy;
            if (nx < 1 || nx > maxX || ny < 1 || ny > maxY)
              continue;
            for (int dz : {0, 1, -1}) {
              const int nz = origin.z + dz;
              if (nz < 1 || nz >= dims.z - 1)
                continue;
              const m::Cell q{nx, ny, nz};
              if (geometry.legal(probe, q) && geometry.ground(probe, q))
                return q;
            }
          }
        }
      }
      // Fallback for elevated/sloped wizard positions (e.g. authored MPS hills)
      // where surrounding open ground within spell range lies >1 Z layer away.
      for (int radius = 1; radius <= 6; ++radius) {
        for (int dy = -radius; dy <= radius; ++dy) {
          for (int dx = -radius; dx <= radius; ++dx) {
            if (std::max(std::abs(dx), std::abs(dy)) != radius)
              continue;
            const int nx = origin.x + dx;
            const int ny = origin.y + dy;
            if (nx < 1 || nx > maxX || ny < 1 || ny > maxY)
              continue;
            for (int dz : {2, -2, 3, -3, 4, -4}) {
              const int nz = origin.z + dz;
              if (nz < 1 || nz >= dims.z - 1)
                continue;
              const m::Cell q{nx, ny, nz};
              if (summonCellInRange(origin, q, dims, maxRange) &&
                  geometry.legal(probe, q) && geometry.ground(probe, q))
                return q;
            }
          }
        }
      }
      return std::nullopt;
    }
    const bool sealed = isRosterBattle(profile.bytes);
    for (int radius = 2; radius <= 5; ++radius)
      for (int x = -radius; x <= radius; ++x)
        for (int y = -radius; y <= radius; ++y) {
          if (std::abs(x) != radius && std::abs(y) != radius)
            continue;
          const int nx = origin.x + x, ny = origin.y + y;
          if (sealed && (nx < 0 || nx >= c.world.dimensions.x ||
                         ny < 0 || ny >= c.world.dimensions.y))
            continue;
          m::Cell q{wrap(nx, c.world.dimensions.x),
                    wrap(ny, c.world.dimensions.y), origin.z};
          if (geometry.legal(probe, q) && geometry.ground(probe, q))
            return q;
        }
    return std::nullopt;
  }
  bool summon(unsigned actor, unsigned spell, m::Cell aim) {
    const auto &caster = c.world.creatures.at(actor);
    const auto owner = caster.ai.owner;
    const bool hasExplicitAim = aim.x != caster.ai.position.x ||
                                aim.y != caster.ai.position.y ||
                                aim.z != caster.ai.position.z;
    const std::optional<m::Cell> preferred =
        hasExplicitAim ? std::optional<m::Cell>(aim) : std::nullopt;
    const unsigned spellRange =
        spell < s.spells.size() && s.spells[spell].range > 0
            ? unsigned(s.spells[spell].range)
            : 7u;
    if (!profile.dynamicSpecies.empty()) {
      const auto spIt = profile.dynamicSpecies.find(spell);
      if (spIt == profile.dynamicSpecies.end())
        return false;
      const auto &sp = spIt->second;
      auto at = std::find_if(
          c.world.creatures.begin(), c.world.creatures.end(), [&](const auto &a) {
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
      const auto point = summonPoint(actor, *at, preferred, spellRange);
      *at = savedDormant;
      if (!point)
        return false;
      cs::reuseNativeWorldSummon(c, profile.initial, slot);
      at = c.world.creatures.begin() + std::ptrdiff_t(slot);
      applyLoadedSpeciesToActor(c, slot, owner, sp);
      if (c.native.ownerVisibility) {
        c.native.ownerVisibility->definitions.at(slot) = sp.sight;
        const auto &sharing = c.native.ownerVisibility->sharing;
        const unsigned actorOwner = unsigned(owner);
        for (unsigned observer = 0; observer < 8; ++observer) {
          at->ai.visible[observer] =
              (observer == actorOwner ||
               (c.world.relation[actorOwner][observer] &&
                sharing[actorOwner][observer]))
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
    auto at = std::find_if(
        c.world.creatures.begin(), c.world.creatures.end(), [&](const auto &a) {
          return a.ai.owner == owner && a.ai.type == spell &&
                 cs::nativeWorldSummonAvailable(c, a.ai.slot);
        });
    if (at == c.world.creatures.end())
      return false;
    const auto point = summonPoint(actor, *at, preferred, spellRange);
    if (!point)
      return false;
    cs::reuseNativeWorldSummon(c, profile.initial, at->ai.slot);
    if (isVeterancyBattle(profile.bytes))
      resetVeterancy(c, at->ai.slot);
    at->ai.health = at->ai.maximumHealth;
    at->ai.active = true;
    s.usedSummonSlots.at(at->ai.slot) = 1;
    at->ai.position = *point;
    at->ai.home = at->destination = *point;
    c.execution.at(at->ai.slot).roamHome = *point;
    geometry.snap(*at, *point);
    geometry.reserve(*at, *point, true);
    commands.reset(*at);
    if (!c.native.worldSummonGenerations && c.native.mixedSummonSources &&
        !c.world.human.at(unsigned(owner))) {
      auto &sources = *c.native.mixedSummonSources;
      const auto slot = at->ai.slot;
      const auto atSource = std::lower_bound(
          sources.begin(), sources.end(), slot,
          [](const auto &source, unsigned id) { return source.actor < id; });
      sources.insert(atSource, cs::makeNativeOwnerSingleton(
                                  unsigned(owner), slot, c.seed + slot));
    }
    increment(s.summons);
    return true;
  }
  static void setSummonThrowPlacement(const cs::Continuation &c,
                                      cs::NativeWizardEffect &e,
                                      int fx, int fy, int fz) {
    const auto dims = c.world.dimensions;
    const unsigned w = unsigned(std::max(1, dims.x));
    const unsigned h = unsigned(std::max(1, dims.y));
    const unsigned l = unsigned(std::max(1, dims.z));
    const unsigned ux = unsigned(std::clamp(fx, 0, int(w * 32u - 1u)));
    const unsigned uy = unsigned(std::clamp(fy, 0, int(h * 32u - 1u)));
    const unsigned uz = unsigned(std::clamp(fz, 0, int(l * 16u - 1u)));
    e.placement.active = true;
    e.placement.initialized = true;
    e.placement.type = 6u; // PE32 THROWCAST
    e.placement.units = {ux, uy, uz};
    e.placement.position = {ux >> 5, uy >> 5, uz >> 4};
    e.placement.cell =
        (e.placement.position[2] * h + e.placement.position[1]) * w +
        e.placement.position[0];
    e.placement.parameters[0] = ux;
    e.placement.parameters[1] = uy;
    e.placement.parameters[2] = uz;
    e.placement.next = r::NoEffect;
  }
  static std::array<int, 3> evaluateSummonArcFine(const m::Cell &origin,
                                                  const m::Cell &aim,
                                                  double t) {
    const double u = std::clamp(t, 0.0, 1.0);
    // Authentic Chaos.exe THROWCAST (Effect 6) trajectory observed via MnmOracle.dll v2:
    // launches from wizard staff height (origin.z*16 + 16), arcs gently (~1.0-1.5 tiles
    // above ground so it clears creatures without shooting off-screen), and lands at aim.z*16.
    const double sx = double(origin.x * 32 + 16);
    const double sy = double(origin.y * 32 + 16);
    const double sz = double(origin.z * 16 + 28);
    const double ex = double(aim.x * 32 + 16);
    const double ey = double(aim.y * 32 + 16);
    const double ez = double(aim.z * 16 + 4);
    const double distTiles =
        std::hypot(double(aim.x - origin.x), double(aim.y - origin.y));
    const double arcPeak = 16.0 + std::min(10.0, distTiles * 1.5);
    const double fx = sx + (ex - sx) * u;
    const double fy = sy + (ey - sy) * u;
    const double fz = sz + (ez - sz) * u + 4.0 * arcPeak * u * (1.0 - u);
    return {int(std::lround(fx)), int(std::lround(fy)), int(std::lround(fz))};
  }
  std::optional<m::Cell> resolveSummonDestination(unsigned actor, unsigned spell,
                                                  m::Cell aim) {
    const auto &caster = c.world.creatures.at(actor);
    const auto owner = caster.ai.owner;
    const bool hasExplicitAim = aim.x != caster.ai.position.x ||
                                aim.y != caster.ai.position.y ||
                                aim.z != caster.ai.position.z;
    const std::optional<m::Cell> preferred =
        hasExplicitAim ? std::optional<m::Cell>(aim) : std::nullopt;
    const unsigned spellRange =
        spell < s.spells.size() && s.spells[spell].range > 0
            ? unsigned(s.spells[spell].range)
            : 7u;
    unsigned inFlightForOwner = 0u;
    unsigned inFlightForSpell = 0u;
    for (const auto &ef : s.effects) {
      if (ef.active && ef.extended &&
          ef.extended->kind == cs::NativeExtendedEffectKind::summonThrow &&
          ef.extended->owner == unsigned(owner)) {
        ++inFlightForOwner;
        if (ef.spell == spell)
          ++inFlightForSpell;
      }
    }
    if (!profile.dynamicSpecies.empty()) {
      const auto spIt = profile.dynamicSpecies.find(spell);
      if (spIt == profile.dynamicSpecies.end())
        return std::nullopt;
      const auto &sp = spIt->second;
      unsigned freeSlots = 0u;
      auto firstFree = c.world.creatures.end();
      for (auto it = c.world.creatures.begin(); it != c.world.creatures.end(); ++it) {
        if (cs::nativeWorldSummonAvailable(c, it->ai.slot)) {
          if (firstFree == c.world.creatures.end())
            firstFree = it;
          ++freeSlots;
        }
      }
      if (firstFree == c.world.creatures.end() || freeSlots <= inFlightForOwner)
        return std::nullopt;
      const unsigned slot = firstFree->ai.slot;
      const auto savedDormant = *firstFree;
      firstFree->ai.slot = slot;
      firstFree->ai.type = sp.type;
      firstFree->ai.kind = 1;
      firstFree->ai.owner = owner;
      firstFree->width = unsigned(sp.nativeType.width);
      firstFree->height = unsigned(sp.nativeType.height);
      firstFree->movementKind = unsigned(sp.nativeType.movementKind);
      const auto point = summonPoint(actor, *firstFree, preferred, spellRange);
      *firstFree = savedDormant;
      return point;
    }
    unsigned freeSlots = 0u;
    auto firstFree = c.world.creatures.end();
    for (auto it = c.world.creatures.begin(); it != c.world.creatures.end(); ++it) {
      if (it->ai.owner == owner && it->ai.type == spell &&
          cs::nativeWorldSummonAvailable(c, it->ai.slot)) {
        if (firstFree == c.world.creatures.end())
          firstFree = it;
        ++freeSlots;
      }
    }
    if (firstFree == c.world.creatures.end() || freeSlots <= inFlightForSpell)
      return std::nullopt;
    return summonPoint(actor, *firstFree, preferred, spellRange);
  }
  bool launchSummonThrow(unsigned actor, unsigned spell, m::Cell aim) {
    const auto dest = resolveSummonDestination(actor, spell, aim);
    if (!dest)
      return false;
    unsigned slot = UINT32_MAX;
    for (unsigned i = 0; i < s.effects.size(); ++i) {
      if (!s.effects[i].active) {
        slot = i;
        break;
      }
    }
    if (slot == UINT32_MAX) {
      if (s.effects.size() < s.effectCapacity) {
        slot = unsigned(s.effects.size());
        s.effects.emplace_back();
      } else {
        // Pool full: fall back cleanly to immediate summon so cast is never dropped.
        return summon(actor, spell, *dest);
      }
    }
    const auto &caster = c.world.creatures.at(actor);
    auto &e = s.effects.at(slot);
    const unsigned nextGen = e.generation ? e.generation + 1u : 1u;
    e = {};
    e.active = true;
    e.generation = nextGen;
    e.spell = spell;
    e.movement = {};
    cs::NativeExtendedEffect ex;
    ex.kind = cs::NativeExtendedEffectKind::summonThrow;
    ex.source = actor;
    ex.target = UINT32_MAX;
    ex.owner = unsigned(caster.ai.owner);
    ex.origin = caster.ai.position;
    ex.aim = *dest;
    ex.radius = 1u;
    ex.damage = int(std::min<unsigned>(costs.at(spell), 100000u));
    const double distTiles =
        std::hypot(double(dest->x - ex.origin.x), double(dest->y - ex.origin.y));
    const unsigned travelTicks =
        unsigned(std::clamp(int(std::lround(distTiles * 2.2)) + 4, 5, 16));
    ex.pulseInterval = travelTicks;
    ex.pulseCounter = 0u;
    ex.remainingTicks = travelTicks;
    const auto p0 = evaluateSummonArcFine(ex.origin, ex.aim, 0.0);
    setSummonThrowPlacement(c, e, p0[0], p0[1], p0[2]);
    ex.trailCells.push_back(ex.origin);
    e.extended = std::move(ex);
    return true;
  }
  void advanceSummonThrows() {
    bool summonedAny = false;
    for (unsigned i = 0; i < s.effects.size(); ++i) {
      auto &e = s.effects[i];
      if (!e.active || !e.extended ||
          e.extended->kind != cs::NativeExtendedEffectKind::summonThrow)
        continue;
      auto &ex = *e.extended;
      ++ex.pulseCounter;
      const unsigned total = std::max(1u, ex.pulseInterval);
      const double t = double(std::min(ex.pulseCounter, total)) / double(total);
      const auto pt = evaluateSummonArcFine(ex.origin, ex.aim, t);
      setSummonThrowPlacement(c, e, pt[0], pt[1], pt[2]);
      const m::Cell curCell{int(e.placement.position[0]),
                            int(e.placement.position[1]),
                            int(e.placement.position[2])};
      if (ex.trailCells.size() < 64 &&
          (ex.trailCells.empty() || !(ex.trailCells.back() == curCell)))
        ex.trailCells.push_back(curCell);
      if (ex.remainingTicks > 1u)
        --ex.remainingTicks;
      if (ex.pulseCounter >= total) {
        const unsigned source = ex.source;
        const unsigned spell = e.spell;
        const m::Cell dest = ex.aim;
        const unsigned refundMana = unsigned(std::max(0, ex.damage)) * 256u;
        e.active = false;
        e.extended.reset();
        if (source < c.world.creatures.size() && living(c.world.creatures.at(source))) {
          if (summon(source, spell, dest))
            summonedAny = true;
          else if (refundMana > 0u)
            mana(source, refundMana);
        }
      }
    }
    if (summonedAny)
      cs::updateNativeWorldPlannerSources(c);
  }
  void launch(cs::NativeWizardEffect &e, const cast::CastEffectDescriptor &d) {
    auto input = d;
    input[9] = unsigned(s.spells.at(73).speed);
    initializeType3Projectile(c, input, e.placement, e.movement.movement);
  }
  // Native policy: only spend on a current-position shot whose first physical
  // collision is its intended opponent. Original44a500 scoring/prediction is
  // independent; this uses the same owned terrain/footprints as delivery.
  bool clearShot(unsigned source, unsigned target) {
    return clearSpellShot(c, profile, source, target);
  }
  void createEffect(unsigned slot, unsigned type,
                    const cast::CastEffectDescriptor &d) {
    const unsigned spell = d[8];
    if (spell != 41 && spell != 42 && spell != 73) {
      createExtendedSpellEffect(c, profile, commands, fx, slot, type, d);
      return;
    }
    auto &e = s.effects.at(slot);
    need(!e.active, "wizard effect already active");
    const unsigned generation = e.generation;
    e = {};
    e.generation = generation;
    increment(e.generation);
    e.active = true;
    e.spell = spell;
    if (e.spell == 41 || e.spell == 42) {
      need(type == 11, e.spell == 41 ? "wizard Cure delivery family"
                                     : "wizard Blood Lust delivery family");
      e.cure.type = type;
      e.cure.spell = e.spell;
      e.cure.source = d[6];
      e.cure.target = d[7];
      e.cure.deliveryMode = d[10];
      e.cure.attribution = unsigned(c.world.creatures.at(d[6]).ai.owner);
      e.cure.position = {int(d[3]), int(d[4]), int(d[5])};
      startAnimation(e, e.spell == 41 ? s.cureAsset : s.bloodLustAsset,
                     e.spell == 41 ? s.cureSequence : s.bloodLustSequence);
      return;
    }
    need(e.spell == 73 && type == 3, "wizard projectile delivery family");
    e.projectile.source = e.projectile.attacker = d[6];
    e.projectile.target = d[7];
    e.projectile.attribution = unsigned(c.world.creatures.at(d[6]).ai.owner);
    e.projectile.remaining = unsigned(s.spells.at(73).duration);
    launch(e, d);
    startAnimation(e, s.projectileAsset, s.projectileSequence);
  }
  void orientAndAnimateWizardCast(unsigned actor, m::Cell aim) {
    if (actor >= c.world.creatures.size())
      return;
    auto &caster = c.world.creatures.at(actor);
    if (!living(caster) || !m::isWizardKind(caster.ai.kind))
      return;
    // Only trigger cast animation when the loaded wizard ANI has a populated PE32
    // cast-release block (0x100..0x107), keeping minimal synthetic test ANIs unchanged.
    if (caster.ai.type >= profile.native.types.size())
      return;
    const unsigned bodyAsset = profile.native.types[caster.ai.type].bodyAsset;
    if (bodyAsset >= profile.native.animation.size())
      return;
    const auto &ani = profile.native.animation[bodyAsset];
    if (0x108u >= ani.starts.size())
      return;
    const auto d = c.world.dimensions;
    const int dx = r::wrapped_difference(
        r::normalize_coordinate(aim.x, d.x), caster.ai.position.x, d.x);
    const int dy = r::wrapped_difference(
        r::normalize_coordinate(aim.y, d.y), caster.ai.position.y, d.y);
    auto &exec = c.execution.at(actor);
    if (dx != 0 || dy != 0) {
      if (const auto facing =
              cs::nativeFacingFromDelta(dx, dy, profile.native.cameraTurn, exec.block722 != 0)) {
        c.actions.motion.at(actor).direction = facing->direction;
        exec.animationFacing = facing->animation;
      }
    }
    // Only enter PE32 cast-release action 25 (0x100..0x107) when all 8 directional
    // sequences in 0x100..0x107 are actually populated (e.g. celticwizard.ani, Medwizard01.ani,
    // wizard3/4.ani). Legacy wizard1/2/5/6.ani leave 0x100..0x107 empty (len 1), which would
    // stop the animation player and break camera rotation switchSequence.
    bool castBlockPopulated = true;
    for (unsigned dir = 0u; dir < 8u; ++dir) {
      if (ani.starts[0x100u + dir + 1u] - ani.starts[0x100u + dir] <= 1u) {
        castBlockPopulated = false;
        break;
      }
    }
    if (castBlockPopulated && !caster.ai.motion) {
      commands.action(caster, 25u);
    }
  }
  void castSpellImmediate(unsigned actor, unsigned spell, unsigned target, m::Cell aim) {
    const auto before = s.casts;
    if (spell == 73 && !clearShot(actor,target)) {
      increment(s.refusedCasts);
      return;
    }
    const bool isGround = cs::spellTargetsGround(spell);
    const bool isSummon = cs::isSummonSpell(spell);
    const bool isSpecialSummon = (spell == 52 || spell == 86);
    s.admission.direction.at(actor) = c.actions.motion.at(actor).direction;
    cast::CastDescriptor descriptor{};
    descriptor[0] = spell;
    descriptor[7] = actor;
    descriptor[8] = (isSummon || (isGround && spell != 52)) ? UINT32_MAX : target;
    descriptor[4] = unsigned(aim.x * 32 + 16);
    descriptor[5] = unsigned(aim.y * 32 + 16);
    descriptor[6] = unsigned(aim.z * 16 + 8);
    descriptor[9] = 1;
    descriptor[10] = UINT32_MAX;
    cast::CastAdmissionServices lower;
    lower.pool = [&]() -> std::optional<unsigned> {
      for (unsigned i = 0; i < s.effects.size(); ++i)
        if (!s.effects[i].active)
          return i;
      return std::nullopt;
    };
    lower.initializePath = [] {};
    lower.currentProfile = [&] {
      return std::optional<unsigned>(unsigned(c.world.localOwner));
    };
    lower.visibility = [&](auto &a, unsigned owner, unsigned) {
      if (owner < 8u && a.ai.slot < c.maintenance.size())
        c.maintenance[a.ai.slot].visibilityAge[owner] = 0u;
      recordSimulationCue(
          c, {0u, c.native.tick, SimulationCueKind::visibilityNotice, spell,
              a.ai.slot, owner, a.ai.position});
    };
    lower.containsPoint = [](const auto &a, m::Cell fine) {
      return (fine.x / 32) == a.ai.position.x &&
             (fine.y / 32) == a.ai.position.y &&
             std::abs((fine.z / 16) - a.ai.position.z) <= 1;
    };
    lower.chargeable = [](const auto &a) { return m::isWizardKind(a.ai.kind); };
    lower.ownerMessage = [&](const auto &a) {
      return a.ai.owner == c.world.localOwner;
    };
    lower.resource = [&](auto &a, unsigned delta) { mana(a.ai.slot, delta); };
    lower.insufficientOwnerMessage = [&] {
      recordSimulationCue(
          c, {0u, c.native.tick, SimulationCueKind::effectCue, 0x3f3u, actor,
              spell, aim});
    };
    lower.cue = [&](unsigned cueId, m::Cell pos) {
      recordSimulationCue(
          c, {0u, c.native.tick, SimulationCueKind::effectCue, cueId, actor,
              spell, pos});
    };
    lower.castCue = [&](unsigned spellId, m::Cell pos, unsigned flags) {
      recordSimulationCue(
          c, {0u, c.native.tick, SimulationCueKind::cast, spellId, actor, flags,
              pos});
    };
    lower.path = [&](auto, auto, auto &) {
      if (isSummon) {
        const auto &w = c.world.creatures.at(actor);
        const unsigned spellRange =
            spell < s.spells.size() && s.spells[spell].range > 0
                ? unsigned(s.spells[spell].range)
                : 7u;
        return summonCellInRange(w.ai.position, aim, c.world.dimensions, spellRange);
      }
      if (isGround || target >= c.world.creatures.size()) {
        const auto &w = c.world.creatures.at(actor);
        return unsigned(m::creatureDistance(w.ai.position, aim, c.world.dimensions)) <=
               unsigned(s.spells.at(spell).range);
      }
      return inRange(actor, spell, target);
    };
    lower.secondary = [&](unsigned slot, unsigned type, const auto &effect) {
      if (isSummon) {
        if (!launchSummonThrow(actor, spell, aim)) {
          mana(actor, costs[spell] * 256u);
          return;
        }
        applySpellAlignmentBalance(s, actor, spell);
      } else if (isSpecialSummon) {
        if (!launchSpecialSummonDelivery(c, profile, commands, slot, actor, spell,
                                         target, aim, costs[spell])) {
          mana(actor, costs[spell] * 256u);
          return;
        }
        applySpellAlignmentBalance(s, actor, spell);
      } else {
        createEffect(slot, type, effect);
      }
      increment(s.casts);
    };
    lower.adjust = [&](unsigned slot, const auto &, auto &dest) {
      return adjustTeleportDestination(c, profile, slot, dest);
    };
    lower.relocate = [&](auto &a, auto dest, bool) {
      if (!performTeleport(c, profile, commands, a.ai.slot, dest)) {
        mana(actor, costs[spell] * 256u);
        return;
      }
      applySpellAlignmentBalance(s, actor, spell);
      increment(s.casts);
    };
    lower.areaEffect = [&](auto &victim, unsigned, unsigned) {
      const int dmg = spell < s.spellMeta.size() && s.spellMeta[spell].damage > 0
                          ? s.spellMeta[spell].damage
                          : 50;
      const unsigned rad = spell < s.spellMeta.size() && s.spellMeta[spell].radius > 0
                               ? s.spellMeta[spell].radius
                               : 3u;
      performCreatureExplosion(c, profile, fx, actor, victim.ai.slot, dmg, rad);
      applySpellAlignmentBalance(s, actor, spell);
      increment(s.casts);
    };
    cast::admitCast(descriptor, c.world, s.admission, lower);
    if (s.casts == before) {
      increment(s.refusedCasts);
    } else {
      const m::Cell castLookAim =
          (target < c.world.creatures.size() && target != actor &&
           living(c.world.creatures.at(target)))
              ? c.world.creatures.at(target).ai.position
              : aim;
      orientAndAnimateWizardCast(actor, castLookAim);
    }
  }
  void castSpell(unsigned actor, unsigned spell, unsigned target, m::Cell aim) {
    // Support interruptible cast windup when spellMeta[spell].castWindup > 0.
    if (spell < s.spellMeta.size() && s.spellMeta[spell].castWindup > 0) {
      auto &ctrl = controller(actor);
      if (ctrl.pendingCast) {
        increment(s.refusedCasts);
        return;
      }
      const unsigned costFixed = costs.at(spell) * 256u;
      if (s.admission.resource.at(actor) < costFixed) {
        increment(s.refusedCasts);
        return;
      }
      cs::NativePendingCast pc;
      pc.spell = spell;
      pc.target = (cs::isSummonSpell(spell) || cs::spellTargetsGround(spell))
                      ? UINT32_MAX
                      : target;
      pc.aim = aim;
      pc.startedTick = s.tick;
      pc.remainingTicks = s.spellMeta[spell].castWindup;
      pc.totalTicks = s.spellMeta[spell].castWindup;
      pc.casterHealthAtStart = c.world.creatures.at(actor).ai.health;
      pc.reservedManaFixed = 0;
      pc.targetIsActor = cs::spellTargetsActor(spell);
      ctrl.pendingCast = pc;
      return;
    }
    castSpellImmediate(actor, spell, target, aim);
  }
  void select(cs::NativeWizardController &v, int &budget) {
    if (v.pendingCast)
      return;
    // Stage S6 full spellbook tactical AI when extended spell metadata is present.
    if (!s.spellMeta.empty()) {
      if (budget <= 0)
        return;
      --budget;
      increment(s.decisions);
      auto chosen = selectFullWizardTacticalPlan(
          c, profile, v,
          [&](unsigned a, unsigned sp, unsigned cnt) { return wait(a, sp, cnt); },
          [&](unsigned src, unsigned tgt) { return clearShot(src, tgt); });
      if (chosen) {
        auto p = *chosen;
        int life = 15;
        if (s.mixed && cs::isSummonSpell(p.spell))
          life = m::campaignSummonLifetime({p.spell, p.summonWait}, s.random);
        else if (p.spell == 73)
          life = unsigned(s.spells[73].duration) / 2u + 8u;
        auto &serial = !s.mixed ? s.nextSerial
                                : c.native.ownerSources
                                      ? c.native.ownerSources->nextSerial
                                      : c.native.ownerPlanner->nextSerial;
        p.score = std::clamp(p.score, -1.0f, 1.0f);
        const auto installed = m::installOwnerTask(
            serial, int(s.tick), life, p.score, false, {});
        if (s.mixed)
          increment(s.nextSerial);
        p.serial = installed.serial;
        p.started = unsigned(installed.task.started);
        p.expires = unsigned(installed.task.expires);
        v.active = p;
      }
      v.best.reset();
      v.candidate.reset();
      v.cursor = 0;
      v.selection = {};
      v.nextThink = s.tick + aiThinkDelay(c.world.creatures.at(v.actor).ai.owner);
      return;
    }
    m::OwnerTaskSelectionServices lower;
    lower.root = true;
    lower.count = s.mixed ? unsigned(cs::MixedEvaluatorCount) : 4u;
    lower.prepare = [&](unsigned) {
      v.cursor = 0;
      v.candidate.reset();
    };
    lower.next = [&](unsigned family, int &remaining) -> std::optional<float> {
      if (family == 0) {
        if (v.cursor++)
          return std::nullopt;
        return -1.f;
      }
      if (s.mixed && family == cs::MixedHostile)
        return std::nullopt;
      const unsigned cure = s.mixed ? unsigned(cs::MixedCure) : 1u;
      const unsigned sphere = s.mixed ? unsigned(cs::MixedSphere) : 2u;
      const unsigned spell = family == cure ? 41 : family == sphere ? 73 : 17;
      const bool dynamicSummon =
          family != cure && family != sphere && !profile.dynamicSpecies.empty();
      const bool canBloodLust = family == cure && v.learned[42] && wait(v.actor, 42, 1) == 0;
      const bool canFaun = family != cure && family != sphere && !dynamicSummon && v.learned[19];
      if (!dynamicSummon && !v.learned[spell] && !canBloodLust && !canFaun)
        return std::nullopt;
      const int ready = (!dynamicSummon && v.learned[spell]) ? wait(v.actor, spell, 1) : INT_MAX;
      const int faunReady = canFaun ? wait(v.actor, 19, 1) : INT_MAX;
      if (!dynamicSummon && ready == INT_MAX && !canBloodLust && faunReady == INT_MAX)
        return std::nullopt;
      while (remaining > 0 && v.cursor < c.world.creatures.size()) {
        const unsigned id = v.cursor++;
        --remaining;
        const auto &a = c.world.creatures.at(id);
        const auto &wizard = c.world.creatures.at(v.actor);
        if (!living(a))
          continue;
        const bool allied = c.world.relation.at(unsigned(wizard.ai.owner))
                                .at(unsigned(a.ai.owner)) != 0;
        cs::NativeWizardPlan p;
        p.spell = spell;
        p.target = id;
        p.stand = wizard.ai.position;
        p.aim = a.ai.position;
        if (spell == 41) {
          const bool undeadTarget = profile.native.types.at(a.ai.type).isUndead;
          const bool needsCure = ready != INT_MAX && allied && !undeadTarget && !a.block7c &&
              a.ai.health < a.ai.maximumHealth &&
              (a.ai.health < a.ai.maximumHealth / 2 ||
               a.ai.maximumHealth - a.ai.health >= unsigned(s.spells[41].magnitude));
          if (needsCure) {
            p.score =
                m::isWizardKind(a.ai.kind) && a.ai.health < a.ai.maximumHealth / 2
                    ? 1.f
                    : std::min(.95f, float(a.ai.maximumHealth - a.ai.health) /
                                         float(a.ai.maximumHealth));
          } else if (canBloodLust && allied && isCombatCreature(a.ai.type) &&
                     !a.block7c && !c.maintenance.at(id).timer94 &&
                     !hasPendingBloodLust(id) && inRange(v.actor, 42, id)) {
            p.spell = 42;
            p.score = .72f;
          } else {
            continue;
          }
        } else if (spell == 73) {
          if (allied || !clearShot(v.actor,id))
            continue;
          p.score = .45f + .25f / (1.f + float(distance(v.actor, id)));
        } else if (dynamicSummon) {
          if (id != v.actor)
            continue;
          unsigned population = 0, enemies = 0, freeSlots = 0;
          for (const auto &member : c.world.creatures) {
            if (member.ai.owner == wizard.ai.owner && isCombatCreature(member.ai.type))
              population += living(member);
            else if (member.ai.owner != wizard.ai.owner && living(member))
              ++enemies;
            if (cs::nativeWorldSummonAvailable(c, member.ai.slot))
              ++freeSlots;
          }
          if (!enemies || !freeSlots || population >= 4u)
            continue;
          std::vector<unsigned> learnedSpecies;
          for (unsigned sp : allCreatureSpecies()) {
            if (v.learned[sp] && profile.dynamicSpecies.count(sp) != 0)
              learnedSpecies.push_back(sp);
          }
          if (learnedSpecies.empty())
            continue;
          const unsigned start = (s.summons + v.actor) % unsigned(learnedSpecies.size());
          unsigned chosen = 0;
          int bestWait = INT_MAX;
          for (unsigned k = 0; k < learnedSpecies.size(); ++k) {
            const unsigned candidate = learnedSpecies[(start + k) % learnedSpecies.size()];
            const int w = wait(v.actor, candidate, 1);
            if (w < bestWait) {
              bestWait = w;
              chosen = candidate;
              if (w == 0)
                break;
            }
          }
          if (!chosen || bestWait == INT_MAX)
            continue;
          p.spell = chosen;
          p.score = .8f;
          if (s.mixed)
            p.summonWait = bestWait;
        } else {
          if (id != v.actor)
            continue;
          unsigned population = 0, enemies = 0, freeCroc = 0, freeFaun = 0;
          for (const auto &member : c.world.creatures) {
            if (member.ai.owner == wizard.ai.owner && isCombatCreature(member.ai.type)) {
              population += living(member);
              if (cs::nativeWorldSummonAvailable(c, member.ai.slot)) {
                if (member.ai.type == 17)
                  ++freeCroc;
                else if (member.ai.type == 19)
                  ++freeFaun;
              }
            } else if (living(member))
              ++enemies;
          }
          const unsigned cap = canFaun ? 4u : 3u;
          if (!enemies || population >= cap)
            continue;
          const bool pickCroc = freeCroc && ready != INT_MAX;
          const bool pickFaun = canFaun && freeFaun && faunReady != INT_MAX;
          if (!pickCroc && !pickFaun)
            continue;
          if (pickFaun && (!pickCroc || (faunReady < ready))) {
            p.spell = 19;
            p.score = .78f;
            if (s.mixed)
              p.summonWait = faunReady;
          } else {
            p.spell = 17;
            p.score = .8f;
            if (s.mixed)
              p.summonWait = ready;
          }
        }
        v.candidate = p;
        return p.score;
      }
      return std::nullopt;
    };
    lower.save = [&](unsigned family) {
      if (family)
        v.best = v.candidate;
      else
        v.best.reset();
    };
    lower.finish = [] {};
    m::advanceOwnerTaskSelection(v.selection, budget, s.random, lower);
    if (v.selection.reset) {
      increment(s.decisions);
      if (v.best) {
        auto p = *v.best;
        int life = 10;
        if (s.mixed && cs::isSummonSpell(p.spell))
          life = m::campaignSummonLifetime({p.spell, p.summonWait}, s.random);
        if (p.spell == 73) {
          const auto &target = c.world.creatures.at(p.target);
          life = (unsigned(target.aimZ) - unsigned(target.finePosition.z) +
                  unsigned(c.world.dimensions.z) * 16u) /
                     12u +
                 unsigned(s.spells[73].duration) / 2u + 5u;
        } else if (p.spell == 41 || p.spell == 42) {
          r::NoCdAnimationController player(
              sequence(p.spell == 41 ? s.cureAsset : s.bloodLustAsset,
                       p.spell == 41 ? s.cureSequence : s.bloodLustSequence));
          player.start();
          unsigned frames = 0;
          do {
            need(frames < 65536, p.spell == 41 ? "wizard Cure animation duration"
                                               : "wizard Blood Lust animation duration");
            ++frames;
          } while (player.tick() == 0);
          life = frames + 5;
        }
        auto &serial = !s.mixed ? s.nextSerial :
            c.native.ownerSources ? c.native.ownerSources->nextSerial
                                  : c.native.ownerPlanner->nextSerial;
        const auto installed = m::installOwnerTask(
            serial, int(s.tick), life, v.selection.value, v.selection.weighted, {});
        if (s.mixed)
          increment(s.nextSerial);
        p.serial = installed.serial;
        p.started = unsigned(installed.task.started);
        p.expires = unsigned(installed.task.expires);
        v.active = p;
      }
      v.best.reset();
      v.candidate.reset();
      v.cursor = 0;
      v.selection = {};
      v.nextThink = s.tick + aiThinkDelay(c.world.creatures.at(v.actor).ai.owner);
    }
  }
  bool execute(cs::NativeWizardController &v) {
    auto &p = *v.active;
    m::WizardTargetTaskServices lower;
    lower.wait = [&](unsigned a, unsigned spell, unsigned count) {
      return wait(a, spell, count);
    };
    lower.useMana = [&](unsigned a) { useMana(a); };
    lower.prepare = [&](unsigned a, unsigned spell, unsigned target) {
      return prepare(a, spell, target);
    };
    lower.cast = [&](unsigned a, unsigned spell, unsigned target) {
      castSpell(a, spell, target, c.world.creatures.at(target).ai.position);
    };
    lower.blocked = [](unsigned) { return false; };
    bool continuing = true;
    if (p.spell == 41 || p.spell == 42) {
      m::WizardTargetTask task{p.spell, v.actor, p.target, p.issued};
      continuing = m::executeWizardTargetTask(
          task, c.world, s.admission.resource, costs, lower);
      p.issued = task.issued;
    } else if (p.spell == 73) {
      m::WizardProjectileTask task{
          {73, v.actor, p.target, p.issued}, p.stand, {0, 0, p.stand}};
      continuing = m::executeWizardProjectileTask(
          task, c.world, s.admission.resource, costs, lower,
          [&](unsigned actor, const auto &after) {
            auto &a = c.world.creatures.at(actor);
            if (after.command == 2 && !(a.ai.position == after.destination) &&
                !a.ai.motion)
              commands.move(a, after.destination);
          });
      p.issued = task.cast.issued;
    } else if (s.mixed && cs::isSummonSpell(p.spell) && !p.issued) {
      m::CampaignSummonTask task;
      task.caster = v.actor;
      task.winner = m::CampaignSummonChoice{p.spell, p.summonWait};
      m::CampaignSummonExecutionState execution;
      m::CampaignSummonExecutionServices summonServices;
      summonServices.actor = [&](unsigned slot) {
        const auto &a = c.world.creatures.at(slot);
        m::CampaignSummonActor row;
        row.position = a.ai.position;
        row.finePosition = a.finePosition;
        row.manaFixed = s.admission.resource.at(slot);
        // This encounter's summon provider places the creature near its caster.
        row.castAtCaster = true;
        return row;
      };
      summonServices.wait = [&](unsigned a, unsigned spell, unsigned count) {
        const int ready = wait(a, spell, count);
        return ready ? ready : prepare(a, spell, a);
      };
      summonServices.cost = [&](unsigned spell) { return costs.at(spell); };
      summonServices.useManaItem = [&](unsigned a) { useMana(a); };
      summonServices.submit = [&](const m::CampaignSummonCast &cast) {
        castSpell(cast.caster, cast.spell, v.actor, c.world.creatures[v.actor].ai.position);
      };
      continuing = m::executeCampaignSummonTask(task, execution, int(s.tick),
                                                summonServices);
      p.issued = task.issued;
    } else if (!p.issued) {
      const unsigned ready = unsigned(wait(v.actor, p.spell, 1));
      if (ready == 0) {
        if (s.admission.resource.at(v.actor) < costs.at(p.spell) * 256u)
          useMana(v.actor);
        const bool isGround = cs::spellTargetsGround(p.spell);
        const unsigned prepTarget =
            (cs::isSummonSpell(p.spell) || isGround) ? v.actor : p.target;
        if (prepare(v.actor, p.spell, prepTarget) == 0) {
          const m::Cell aim =
              (!isGround && !cs::isSummonSpell(p.spell) &&
               p.target < c.world.creatures.size())
                  ? c.world.creatures.at(p.target).ai.position
                  : p.aim;
          castSpell(v.actor, p.spell, p.target, aim);
          if (c.native.ownerSources && !s.spellMeta.empty())
            cs::updateNativeWorldPlannerSources(c);
          p.issued = true;
          continuing = false;
        }
      }
    }
    return continuing && (!cs::isSummonSpell(p.spell) || !p.issued) &&
           (!(!s.spellMeta.empty()) || !p.issued);
  }
  void retire(cs::NativeWizardController &v) {
    v.active.reset();
    v.executionComplete = false;
    increment(s.retirements);
  }
  void clearSelection(cs::NativeWizardController &v) {
    v.best.reset();
    v.candidate.reset();
    v.selection = {};
    v.cursor = 0;
  }
  void cleanupMixedWizards() {
    for (auto &v : s.controllers) {
      const bool alive = living(c.world.creatures.at(v.actor));
      if (!alive)
        clearSelection(v);
      if (!v.active)
        continue;
      m::OwnerPreviousTask task;
      task.started = int(v.active->started);
      task.expires = int(v.active->expires);
      task.value = v.active->score;
      if (!alive || m::retireOwnerTask(task, v.executionComplete, int(s.tick), {})) {
        const bool finished = v.executionComplete;
        retire(v);
        if (finished)
          v.nextThink = s.tick + aiThinkDelay(c.world.creatures.at(v.actor).ai.owner);
      }
    }
  }
  void planMixedWizard(unsigned actor, int &budget) {
    auto &v = controller(actor);
    const auto &a = c.world.creatures.at(actor);
    if (!v.active && s.tick >= v.nextThink && living(a) &&
        !c.world.human.at(unsigned(a.ai.owner)))
      select(v, budget);
  }
  std::vector<unsigned> mixedWizardTasks() const {
    std::vector<unsigned> tasks;
    for (const auto &v : s.controllers)
      if (v.active)
        tasks.push_back(v.active->serial);
    return tasks;
  }
  void executeMixedWizard(unsigned serial, int &budget) {
    for (auto &v : s.controllers)
      if (v.active && v.active->serial == serial && !v.executionComplete &&
          s.tick < v.active->expires && living(c.world.creatures.at(v.actor))) {
        --budget;
        v.executionComplete = !execute(v);
        return;
      }
  }
  void runMixed() {
    if (c.native.ownerSources) {
      const cs::NativeWizardSourceServices wizard{
          [&] { cleanupMixedWizards(); },
          [&](unsigned actor, int &budget) { planMixedWizard(actor, budget); },
          [&] { return mixedWizardTasks(); },
          [&](unsigned serial, int &budget) { executeMixedWizard(serial, budget); }};
      cs::updateNativeOwnerBrain(c, profile.native, commands, fx.verifyOwnerTask, &wizard);
      return;
    }
    auto &planner = *c.native.ownerPlanner;
    auto &mixed = *s.mixed;
    auto *summons = c.native.mixedSummonSources
                        ? &*c.native.mixedSummonSources
                        : nullptr;
    auto ordinary = [&](unsigned source) -> cs::NativeOwnerPlanner * {
      if (source == planner.actor)
        return &planner;
      if (summons)
        for (auto &summon : *summons)
          if (summon.actor == source)
            return &summon;
      return nullptr;
    };
    auto visit = [&](cs::NativeOwnerTaskVisit request) {
      cs::updateNativeOwnerGroupPlanner(c, profile.native, commands, nullptr,
                                        !request.plan, &request);
      return request.continuing;
    };
    m::OwnerSourceStorage roots;
    roots.pendingRoots = std::move(mixed.pendingRoots);
    m::OwnerBrainDriverServices lower;
    lower.cleanup = [&] {
      cs::NativeOwnerTaskVisit cleanup;
      cleanup.cleanup = true;
      visit(cleanup);
      if (summons) {
        const auto retired = std::remove_if(summons->begin(), summons->end(), [&](auto &summon) {
          if (!living(c.world.creatures.at(summon.actor)) &&
              !c.native.worldSummonGenerations) {
            auto &pending = roots.pendingRoots;
            pending.erase(std::remove(pending.begin(), pending.end(), summon.actor),
                          pending.end());
            return true;
          }
          cleanup.summon = &summon;
          visit(cleanup);
          return false;
        });
        summons->erase(retired, summons->end());
      }
      cleanupMixedWizards();
    };
    lower.snapshot = [](bool) {};  // Evaluators own their saved sweep inputs.
    lower.sources = [&] {
      std::vector<unsigned> sources;
      if (summons)
        for (auto v = summons->rbegin(); v != summons->rend(); ++v)
          if (living(c.world.creatures.at(v->actor)))
            sources.push_back(v->actor);
      for (auto v = s.controllers.rbegin(); v != s.controllers.rend(); ++v)
        if (const auto &a = c.world.creatures.at(v->actor);
            living(a) && !c.world.human.at(unsigned(a.ai.owner)))
          sources.push_back(v->actor);
      if (living(c.world.creatures.at(planner.actor)))
        sources.push_back(planner.actor);
      return sources;
    };
    lower.hasTask = [&](unsigned source) {
      const auto *p = ordinary(source);
      return p ? p->activeSerial != 0 : controller(source).active.has_value();
    };
    lower.plan = [&](unsigned source, bool, int &budget) {
      if (auto *p = ordinary(source)) {
        cs::NativeOwnerTaskVisit request;
        request.plan = true;
        request.budget = &budget;
        request.summon = p == &planner ? nullptr : p;
        visit(request);
      } else
        planMixedWizard(source, budget);
    };
    lower.tasks = [&] {
      auto tasks = mixedWizardTasks();
      if (planner.activeSerial)
        tasks.push_back(planner.activeSerial);
      if (summons)
        for (const auto &summon : *summons)
          if (summon.activeSerial && living(c.world.creatures.at(summon.actor)))
            tasks.push_back(summon.activeSerial);
      std::sort(tasks.begin(), tasks.end());
      return tasks;
    };
    lower.execute = [&](unsigned serial, int &budget) {
      auto *p = serial == planner.activeSerial ? &planner : nullptr;
      if (!p && summons)
        for (auto &summon : *summons)
          if (serial == summon.activeSerial) {
            p = &summon;
            break;
          }
      if (p) {
        auto &group = *p->grouped;
        if (!group.scheduler->executionComplete &&
            int(s.tick) < group.replanning->previous->expires) {
          cs::NativeOwnerTaskVisit request;
          request.execute = true;
          request.budget = &budget;
          request.verifier = &fx.verifyOwnerTask;
          request.summon = p == &planner ? nullptr : p;
          group.scheduler->executionComplete = !visit(request);
        }
        return;
      }
      executeMixedWizard(serial, budget);
    };
    // The native encounter supplies its former per-source planning allocations
    // to one count-mode driver. Wizard execution visits cost one host unit.
    const int total = 4 + 2 * int(s.planningAllocation * s.controllers.size());
    m::advanceOwnerBrainDriver(mixed.driver, roots, total, lower);
    mixed.pendingRoots = std::move(roots.pendingRoots);
  }
  bool hasPendingBloodLust(unsigned target) const {
    return std::any_of(s.effects.begin(), s.effects.end(), [&](const auto &e) {
      return e.active && e.spell == 42 && e.cure.target == target;
    });
  }
  void bloodLust(cs::NativeWizardEffect &e) {
    if (e.cure.type == 11) {
      auto &target = c.world.creatures.at(e.cure.target);
      if (!living(target) || target.block7c) {
        e.active = false;
        return;
      }
      c.maintenance.at(e.cure.target).timer94 = unsigned(s.spells[42].duration);
      target.ai.bloodLust = true;
      c.execution.at(e.cure.target).dirtyValue = 1;
      e.cure.type = 77;
      e.cure.cachedActor = e.cure.target;
      e.cure.position = {target.finePosition.x + target.aimXY,
                         target.finePosition.y + target.aimXY,
                         target.finePosition.z + target.aimZ};
      startAnimation(e, s.bloodLustAsset, s.bloodLustSequence);
      return;
    }
    if (animate(e) == 1)
      e.active = false;
  }
  void cure(cs::NativeWizardEffect &e) {
    if (e.cure.type == 77 && animate(e) != 1)
      return;
    std::vector<cast::CureActor> actors;
    for (const auto &a : c.world.creatures) {
      cast::CureActor out;
      out.health = a.ai.health;
      out.blocked = a.block7c;
      out.status = c.maintenance.at(a.ai.slot).status114;
      out.ongoingDamage = c.maintenance.at(a.ai.slot).status8d5;
      out.resource = s.admission.resource.at(a.ai.slot);
      out.visible = a.ai.visible;
      actors.push_back(out);
    }
    cast::CureServices lower;
    lower.health = [&](auto &a, int amount, unsigned owner, const auto &,
                       unsigned) {
      const auto id = unsigned(&a - actors.data());
      const unsigned before = a.health;
      fx.maintenance.health(c.world.creatures.at(id), amount, int(owner), true);
      a.health = c.world.creatures.at(id).ai.health;
      if (a.health > before)
        increment(s.heals);
    };
    lower.cleanse = [&](auto &a) {
      auto &state = c.maintenance.at(unsigned(&a - actors.data()));
      state.status114 = 0;
      state.status8d5 = 0;
      state.status78c = 0;
      a.status = 0;
      a.ongoingDamage = 0;
    };
    lower.cue = [&](unsigned cueId, auto pos) {
      const unsigned sourceSlot =
          e.cure.source < c.world.creatures.size() ? e.cure.source : 0u;
      recordSimulationCue(
          c, {0u, c.native.tick, SimulationCueKind::effectCue, cueId,
              sourceSlot, 41u, m::Cell{int(pos.x), int(pos.y), int(pos.z)}});
    };
    lower.feedback = [&](auto &effect, auto &target) {
      const auto targetSlot = unsigned(&target - actors.data());
      if (targetSlot < c.execution.size())
        c.execution[targetSlot].dirtyValue = 1u;
      recordSimulationCue(
          c, {0u, c.native.tick, SimulationCueKind::cureFeedback, 41u,
              targetSlot, 0u,
              m::Cell{int(effect.position.x), int(effect.position.y),
                      int(effect.position.z)}});
    };
    lower.transition = [&](auto &effect, unsigned type) {
      effect.type = type;
      startAnimation(e, s.cureAsset, s.cureSequence);
    };
    lower.chargeable = [&](const auto &a) {
      return m::isWizardKind(
          c.world.creatures.at(unsigned(&a - actors.data())).ai.kind);
    };
    lower.resource = [&](auto &a, unsigned delta) {
      const auto id = unsigned(&a - actors.data());
      mana(id, delta);
      a.resource = s.admission.resource[id];
    };
    lower.release = [&](auto &) { e.active = false; };
    const auto before = e.cure.type;
    cast::applyCureEffect(
        e.cure, actors, {costs[41], s.spells[41].magnitude, c.world.localOwner},
        lower);
    if (before == 77 && !actors.at(e.cure.target).blocked) {
      c.maintenance.at(e.cure.target).status8d5 =
          actors.at(e.cure.target).ongoingDamage;
      e.active = false;
    }
  }
  void projectiles() {
    const bool hasProj = std::any_of(
        s.effects.begin(), s.effects.end(),
        [](const auto &e) { return e.active && e.spell == 73; });
    if (!hasProj)
      return;
    SparseType3ProjectilePool pool(c, s.effectCapacity);
    for (unsigned i = 0; i < s.effects.size(); ++i)
      if (s.effects[i].active && s.effects[i].spell == 73)
        pool.addSlot(i, s.effects[i].placement, c);
    for (unsigned i = 0; i < s.effects.size(); ++i) {
      auto &e = s.effects[i];
      if (!e.active || e.spell != 73)
        continue;
      std::vector<cast::ProjectileActor> targets;
      targets.reserve(c.world.creatures.size());
      for (const auto &a : c.world.creatures)
        targets.push_back(
            {a.ai.health, a.ai.recent, unsigned(a.ai.age), a.ai.visible});
      cast::ProjectileServices lower;
      lower.motion = [&](auto &effect) {
        const auto result = pool.step(i, e.movement, c, profile);
        e.placement = pool.records()[i];
        if (result == 0)
          effect.target = e.placement.parameters[7];
        return result;
      };
      lower.damage = [&](auto &a, int amount, unsigned owner, const auto &) {
        const auto id = unsigned(&a - targets.data());
        auto &targetActor = c.world.creatures.at(id);
        // SPELL_73 (Magic Sphere) has DoMRCheck = FALSE in spells.cfg: deliver full
        // spell Damage under authentic PE32 rules (mitigated only by Hex Pendant / Iron Skin / Giant).
        const unsigned baseCombat = m::isWizardKind(targetActor.ai.kind)
                                        ? profile.wizardBaseCombatRating(id)
                                        : 0u;
        const bool magicImmune =
            id < c.maintenance.size() && id < c.execution.size() &&
            c.maintenance[id].status821 > 0u && c.execution[id].valueScale8ed == baseCombat;
        if (s.economy.originalRules && magicImmune)
          return;
        int delivered = amount;
        if (!s.economy.originalRules) {
          const auto mr = std::min(90u, profile.native.types.at(targetActor.ai.type).magicResist);
          delivered = mr ? std::max(1, (amount * int(100u - mr)) / 100) : amount;
        }
        fx.damage(targetActor, delivered, int(owner), e.projectile.attacker);
        a.health = targetActor.ai.health;
        increment(s.impacts);
      };
      lower.bounce = [&](auto &, bool) { e.active = false; increment(s.bounces); };
      lower.release = [&](auto &) { e.active = false; increment(s.expirations); };
      lower.animationTick = [&] { return animate(e); };
      lower.animationRestart = [&] {
        startAnimation(e, s.projectileAsset, s.projectileSequence);
      };
      lower.visibleDamage = [&](auto &target) {
        const auto targetSlot = unsigned(&target - targets.data());
        if (targetSlot < c.maintenance.size() && c.world.localOwner >= 0 &&
            c.world.localOwner < 8) {
          c.maintenance[targetSlot].visibilityAge[unsigned(c.world.localOwner)] =
              0u;
        }
        const m::Cell pos = targetSlot < c.world.creatures.size()
                                ? c.world.creatures[targetSlot].ai.position
                                : m::Cell{};
        recordSimulationCue(
            c, {0u, c.native.tick, SimulationCueKind::visibleDamage, e.spell,
                targetSlot, e.projectile.attacker, pos});
      };
      lower.startAudio = [](auto &effect) { effect.audio = 1; };
      lower.followAudio = [&](auto &effect) {
        m::Cell pos{};
        if (e.placement.active) {
          pos = {int(e.placement.units[0]) / 32, int(e.placement.units[1]) / 32,
                 int(e.placement.units[2]) / 16};
        } else if (e.projectile.attacker < c.world.creatures.size()) {
          pos = c.world.creatures[e.projectile.attacker].ai.position;
        }
        recordSimulationCue(
            c, {0u, c.native.tick, SimulationCueKind::projectileFollow, e.spell,
                i, effect.audio, pos});
      };
      cast::updateProjectile(e.projectile, targets, s.spells[73].magnitude,
                             c.world.localOwner, lower);
      if (e.projectile.cachedActor) {
        const auto id = *e.projectile.cachedActor;
        c.world.creatures.at(id).ai.recent = targets[id].recentAttacker;
        c.world.creatures.at(id).ai.age = targets[id].recentTime;
        // Native bounded delivery releases a resolved projectile; original
        // impact visual/bounce lifetime remains a separate policy boundary.
        e.active = false;
      }
    }
  }

public:
  WizardFrame(cs::Continuation &state, const Profile &p,
              m::OwnedCreatureCommands &cmd,
              const cs::NativeConsequences &effects)
      : c(state), profile(p), commands(cmd), fx(effects), s(*c.native.wizards),
        geometry(c, p.native) {
    for (const auto &v : s.admission.spells)
      costs.push_back(v.cost);
    for (const auto &e : s.effects) if (e.active && !e.extended) {
      r::NoCdAnimationController player(sequence(e.animationAsset,e.animationSequence));
      player.restore(e.animation);
    }
  }
  void playerCast(const game::CreatureIntent &intent) {
    const auto actor = intent.actor.slot;
    const auto &caster = c.world.creatures.at(actor);
    const auto spell = intent.spell;
    need(c.world.human[0] && caster.ai.owner == 0 && caster.ai.type == 0 &&
             living(caster) && cs::isWizardSpell(spell) &&
             controller(actor).learned[spell],
         "Select your living wizard first");
    const bool summoning = cs::isSummonSpell(spell);
    const bool groundTargeted = cs::spellTargetsGround(spell);
    const bool hasExplicitSummonAim =
        summoning && (intent.position.x != 0 || intent.position.y != 0 || intent.position.z != 0);
    if (summoning) {
      need(!intent.target.has_value(), "Choose a spell target");
    } else if (!groundTargeted) {
      need(intent.target.has_value(), "Choose a spell target");
    }
    const auto target = intent.target ? intent.target->slot : actor;
    const m::Cell aim =
        intent.target ? c.world.creatures.at(target).ai.position
        : (groundTargeted || hasExplicitSummonAim)
            ? m::Cell{intent.position.x, intent.position.y, intent.position.z}
            : caster.ai.position;
    if (!summoning && !groundTargeted) {
      const auto &recipient = c.world.creatures.at(target).ai;
      const bool hostile = spellIsHostileActorTarget(spell);
      need(recipient.active && recipient.health && (hostile != (recipient.owner == 0)),
           spell == 42 ? "Blood Lust needs a living ally"
                       : hostile ? "Hostile spell needs a living enemy"
                                 : "Friendly spell needs a living ally");
      need(spell != 41 || (!profile.native.types.at(recipient.type).isUndead &&
                           (recipient.health < recipient.maximumHealth ||
                            c.maintenance.at(target).status8d5 > 0 ||
                            c.maintenance.at(target).status114 > 0)),
           "Ally cannot be cured");
      need(spell != 42 || isCombatCreature(recipient.type), "Blood Lust targets a friendly creature");
      need(spell != 42 || (!c.maintenance.at(target).timer94 && !hasPendingBloodLust(target)),
           "Ally already has Blood Lust");
    }
    if (groundTargeted || hasExplicitSummonAim) {
      const auto d = c.world.dimensions;
      need(aim.x >= 0 && aim.x < d.x && aim.y >= 0 && aim.y < d.y &&
               aim.z >= 0 && aim.z < d.z,
           "Ground spell aim out of bounds");
    }
    need(s.admission.resource.at(actor) >= costs.at(spell) * 256u, "Insufficient mana");
    if (caster.ai.engaged && !caster.ai.motion) {
      auto &w = c.world.creatures.at(actor);
      if (w.ai.action == 10 && w.ai.target >= 0 &&
          unsigned(w.ai.target) < c.world.creatures.size()) {
        auto &opp = c.world.creatures.at(unsigned(w.ai.target));
        if (opp.ai.incoming > 0u)
          --opp.ai.incoming;
      }
      w.ai.engaged = 0;
      w.ai.behavior = 1;
    }
    if (hasExplicitSummonAim) {
      const unsigned spellRange =
          spell < s.spells.size() && s.spells[spell].range > 0
              ? unsigned(s.spells[spell].range)
              : 7u;
      need(summonCellInRange(caster.ai.position, aim, c.world.dimensions, spellRange),
           "Target out of range");
      need(!prepare(actor, spell, actor), "Wizard busy");
    } else if (groundTargeted) {
      const unsigned dist =
          unsigned(m::creatureDistance(caster.ai.position, aim, c.world.dimensions));
      need(dist <= unsigned(s.spells.at(spell).range), "Target out of range");
      need(!prepare(actor, spell, actor), "Wizard busy");
    } else {
      need(inRange(actor, spell, target), "Target out of range");
      need(!prepare(actor, spell, target), "Wizard busy");
    }
    need(!controller(actor).pendingCast.has_value(), "Already casting");
    const bool hasWindup = spell < s.spellMeta.size() && s.spellMeta[spell].castWindup > 0;
    const auto before = s.casts;
    castSpell(actor, spell, target, aim);
    if (hasWindup) {
      need(controller(actor).pendingCast.has_value(), "Cast windup blocked");
      return;
    }
    need(s.casts != before, summoning ? "Summon unavailable" : "Cast blocked");
    if (summoning || spell == 52 || spell == 86 || spell == 54)
      cs::updateNativeWorldPlannerSources(c);
  }
  void runPreCreature() {
    need(s.tick != UINT32_MAX && s.tick + 1 == c.native.tick,
         "native wizard frame clock");
    s.tick = c.native.tick;
    if (c.world.human[0] && s.tick % 5 == 1)
      guardAllies();
    if (isManaBattle(profile.bytes) && s.tick % 20 == 1)
      contest(manaSite(c));
    advancePendingWizardCasts(
        c, profile,
        [&](unsigned actor, unsigned spell, unsigned target, m::Cell aim) {
          castSpellImmediate(actor, spell, target, aim);
          if (cs::isSummonSpell(spell) || spell == 52 || spell == 86 || spell == 54)
            cs::updateNativeWorldPlannerSources(c);
        });
    for (auto &v : s.controllers) {
      auto &a = c.world.creatures.at(v.actor);
      if (!living(a)) {
        if (!s.mixed && v.active)
          retire(v);
        v.pendingCast.reset();
        clearSelection(v);
        continue;
      }
      const unsigned regenPeriod =
          s.economy.originalRules ? s.economy.manaRecoveryDelay : s.regenerationPeriod;
      const unsigned regenRate =
          s.economy.originalRules ? s.economy.manaRecovery : s.regenerationRate;
      const unsigned producers = ownerManaProducers(a.ai.owner);
      // Note: Chaos.exe has no passive per-frame wizard mana regen on +0xe8
      // (0x005080e9..0x0050812d only advances AI perceived enemy mana at +0xe2b[other]
      // for observed Places of Power). Real mana income over time comes strictly from
      // periodic Place of Power pulses (0x00509fb0..0x0050a035) when producers > 0.
      if (s.tick % regenPeriod == 0) {
        if (producers) {
          unsigned regenFixed = s.economy.originalRules
                                    ? producers * game::pe32PowerPointPulseFp8(profile.pe32ManaSystemRules)
                                    : regenRate * producers * 256u;
          if (!s.economy.originalRules) {
            const int regenPct = profile.aiDecisionProfile.difficulty.enemyManaRegenPct;
            if (isEnemyAiOwner(a.ai.owner) && regenPct != 100) {
              regenFixed = unsigned(std::max(1, game::scaleByPercent(int(regenFixed), regenPct)));
            }
          }
          mana(v.actor, regenFixed);
          increment(s.regeneration);
          if (s.economy.originalRules)
            ++s.economy.powerPointTicks;
        }
      }
      if (s.mixed)
        continue;
      if (v.active && s.tick >= v.active->expires)
        retire(v);
      if (!v.active && s.tick >= v.nextThink) {
        int budget = int(s.planningAllocation);
        select(v, budget);
      }
      if (v.active && !execute(v)) {
        retire(v);
        v.nextThink = s.tick + aiThinkDelay(c.world.creatures.at(v.actor).ai.owner);
      }
    }
    if (s.mixed)
      runMixed();
    if (s.strategic.enabled || !s.strategic.items.empty())
      advanceStrategicTaskFamilies(c, profile, commands, fx);
  }
  void runPostCreatureSpells() {
    for (auto &e : s.effects)
      if (e.active && !e.extended && e.spell == 41)
        cure(e);
      else if (e.active && !e.extended && e.spell == 42)
        bloodLust(e);
    if (std::any_of(s.effects.begin(), s.effects.end(),
                    [](const auto &e) { return e.active && !e.extended && e.spell == 73; }))
      projectiles();
    if (!s.spellMeta.empty() ||
        std::any_of(s.effects.begin(), s.effects.end(),
                    [](const auto &e) { return e.active && e.extended.has_value(); })) {
      advanceSummonThrows();
      advanceExtendedWizardEffects(c, profile, commands, fx);
    }
  }
  void run() {
    runPreCreature();
    runPostCreatureSpells();
  }
};
} // namespace
void castPlayerSpell(cs::Continuation &c, const Profile &p,
                     m::OwnedCreatureCommands &commands, const cs::NativeConsequences &fx,
                     const game::CreatureIntent &intent) {
  WizardFrame(c, p, commands, fx).playerCast(intent);
}
void advanceWizardPreCreature(cs::Continuation &c, const Profile &p,
                              m::OwnedCreatureCommands &commands,
                              const cs::NativeConsequences &fx) {
  WizardFrame(c, p, commands, fx).runPreCreature();
}
void advanceWizardPostCreatureSpells(cs::Continuation &c, const Profile &p,
                                     m::OwnedCreatureCommands &commands,
                                     const cs::NativeConsequences &fx) {
  WizardFrame(c, p, commands, fx).runPostCreatureSpells();
}
void advanceWizardWorld(cs::Continuation &c, const Profile &p,
                        m::OwnedCreatureCommands &commands,
                        const cs::NativeConsequences &fx) {
  WizardFrame(c, p, commands, fx).run();
}
namespace {
constexpr int kCollisionNeighbors[27][3] = {
    {0, 0, 0},   {0, -1, 0},  {1, -1, 0},  {1, 0, 0},   {1, 1, 0},   {0, 1, 0},
    {-1, 1, 0},  {-1, 0, 0},  {-1, -1, 0}, {0, 0, 1},   {0, -1, 1},  {1, -1, 1},
    {1, 0, 1},   {1, 1, 1},   {0, 1, 1},   {-1, 1, 1},  {-1, 0, 1},  {-1, -1, 1},
    {0, 0, -1},  {0, -1, -1}, {1, -1, -1}, {1, 0, -1},  {1, 1, -1},  {0, 1, -1},
    {-1, 1, -1}, {-1, 0, -1}, {-1, -1, -1}};

std::int64_t signedEffectWord(std::uint32_t n) {
  return n <= 0x7fffffffu ? std::int64_t(n) : std::int64_t(n) - 0x100000000ll;
}
std::int32_t signedEffectBits(std::uint32_t n) {
  return n < 0x80000000u ? std::int32_t(n)
                         : std::int32_t(std::int64_t(n) - 0x100000000ll);
}
unsigned wrapEffectCoord(std::uint32_t n, unsigned period, const char *why) {
  auto value = signedEffectWord(n);
  if (value < -std::int64_t(period) || value >= 2 * std::int64_t(period))
    throw std::invalid_argument(why);
  if (value < 0)
    value += period;
  if (value >= period)
    value -= period;
  return unsigned(value);
}
bool nearEffectCell(std::array<unsigned, 3> a, std::array<unsigned, 3> b,
                    unsigned w, unsigned h) {
  auto delta = [](unsigned x, unsigned y) { return x > y ? x - y : y - x; };
  const auto dx = delta(a[0], b[0]), dy = delta(a[1], b[1]);
  return std::min(dx, w - dx) <= 1 && std::min(dy, h - dy) <= 1 &&
         delta(a[2], b[2]) <= 1;
}
bool terrainSubcellOccupied(const Profile &profile, unsigned terrain,
                            std::array<unsigned, 3> local) {
  const auto byte = std::to_integer<std::uint8_t>(
      profile.native.terrain[terrain].unknown_00[local[1] + local[2] * 8]);
  return (byte & (0x80u >> local[0])) != 0;
}
} // namespace

void initializeType3Projectile(
    const cs::Continuation &c, const std::array<std::uint32_t, 63> &input,
    r::EffectPlacementRecord &placement, r::EffectTransitionState &movement) {
  const auto dims = c.world.dimensions;
  const unsigned w = unsigned(dims.x), h = unsigned(dims.y),
                 l = unsigned(dims.z);
  if (!w || !h || !l || w > 128 || h > 128 || l > 32 ||
      c.native.cells.size() != std::size_t(w) * h * l)
    throw std::invalid_argument("Effect placement exceeds owned bounds");
  r::EffectPlacementRecord candidate{};
  candidate.parameters = input;
  for (unsigned at : {0u, 3u}) {
    candidate.parameters[at] = wrapEffectCoord(
        input[at], w * 32u,
        "Effect coordinate exceeds one-period wrapping scope");
    candidate.parameters[at + 1] = wrapEffectCoord(
        input[at + 1], h * 32u,
        "Effect coordinate exceeds one-period wrapping scope");
    if (signedEffectWord(input[at + 2]) < 0)
      throw std::invalid_argument("Negative effect height");
    candidate.parameters[at + 2] = std::min(input[at + 2], l * 16u - 1u);
  }
  const std::array<std::uint32_t, 3> from{
      candidate.parameters[0], candidate.parameters[1], candidate.parameters[2]};
  const std::array<std::uint32_t, 3> to{
      candidate.parameters[3], candidate.parameters[4], candidate.parameters[5]};
  candidate.units = from;
  candidate.position = {from[0] >> 5, from[1] >> 5, from[2] >> 4};
  candidate.initialPosition = candidate.position;
  candidate.sentinels.fill(0xffffffffu);
  candidate.cell =
      (candidate.position[2] * h + candidate.position[1]) * w +
      candidate.position[0];
  candidate.active = true;
  candidate.initialized = true;
  candidate.type = 3;
  candidate.next = r::NoEffect;

  r::EffectTrajectory trajectory{};
  std::uint32_t changes = 0;
  r::initializeEffectTrajectory(trajectory, from, to, {w, h}, 32, changes);
  placement = candidate;
  movement.motion.trajectory = trajectory;
  movement.motion.changes = changes;
  movement.terrain = c.native.cells[candidate.cell].kind;
  movement.previousPosition = candidate.position;
}

namespace {

std::uint32_t floatToBits(float v) noexcept {
  std::uint32_t bits = 0u;
  std::memcpy(&bits, &v, sizeof(bits));
  return bits;
}

float bitsToFloat(std::uint32_t bits) noexcept {
  float v = 0.0f;
  std::memcpy(&v, &bits, sizeof(v));
  return v;
}

game::Pe32VoxelSolidProbe makeProjectileVoxelProbe(const cs::Continuation &c,
                                                   const Profile &profile) {
  const auto dims = c.world.dimensions;
  const unsigned w = unsigned(dims.x), h = unsigned(dims.y), l = unsigned(dims.z);
  const auto terrainCount = profile.native.terrain.size();
  return [&c, &profile, w, h, l, terrainCount](
             std::int32_t tx, std::int32_t ty, std::int32_t tz,
             std::int32_t vx, std::int32_t vy, std::int32_t vz) -> bool {
    if (tz < 0 || tz >= std::int32_t(l) || tx < 0 || tx >= std::int32_t(w) ||
        ty < 0 || ty >= std::int32_t(h)) {
      return false;
    }
    const std::size_t idx =
        (std::size_t(tz) * std::size_t(h) + std::size_t(ty)) * std::size_t(w) +
        std::size_t(tx);
    if (idx >= c.native.cells.size())
      return false;
    const auto &cell = c.native.cells[idx];
    if ((cell.flags & 0x4000u) != 0u)
      return true;
    if (cell.kind >= terrainCount)
      return false;
    return terrainSubcellOccupied(
        profile, cell.kind,
        {unsigned(vx & 7), unsigned(vy & 7), unsigned(vz & 3)});
  };
}

} // namespace

void initializeCreatureProjectile(
    const cs::Continuation &c, const Profile &profile, unsigned spell,
    unsigned rangeTiles, const std::array<std::uint32_t, 63> &input,
    r::EffectPlacementRecord &placement, r::EffectTransitionState &movement) {
  initializeType3Projectile(c, input, placement, movement);
  const std::uint32_t effectType = game::pe32CreatureProjectileEffectType(spell);
  placement.type = effectType;
  const unsigned maxSubRange = std::max(1u, rangeTiles) * 32u;
  placement.parameters[20] = maxSubRange;
  placement.parameters[21] = 0u;
  placement.parameters[11] = 2u; // default level pitch frame

  if (effectType == 4u || effectType == 5u) {
    const auto dims = c.world.dimensions;
    const std::int32_t speed =
        std::clamp<std::int32_t>(std::int32_t(placement.parameters[9]), 4, 64);
    const game::Pe32IntVec3 origin{
        std::int32_t(placement.parameters[0]),
        std::int32_t(placement.parameters[1]),
        std::int32_t(placement.parameters[2])};
    const game::Pe32IntVec3 aim{
        std::int32_t(placement.parameters[3]),
        std::int32_t(placement.parameters[4]),
        std::int32_t(placement.parameters[5])};
    const auto voxelProbe = makeProjectileVoxelProbe(c, profile);
    const auto sol = game::pe32SolveBallisticThrowVelocity(
        origin, aim, speed, dims.x, dims.y, dims.z, voxelProbe, true);
    placement.parameters[13] = placement.parameters[0];
    placement.parameters[14] = placement.parameters[1];
    placement.parameters[15] = placement.parameters[2];
    placement.parameters[16] = floatToBits(sol.vx);
    placement.parameters[17] = floatToBits(sol.vy);
    placement.parameters[18] = floatToBits(sol.vz);
    placement.parameters[19] = 0u; // flightTick (incremented to 1 on first tick)
    const auto initStep = game::pe32EvalBallisticArcStep(
        origin, sol.vx, sol.vy, sol.vz, 0, dims.z);
    placement.parameters[11] = std::uint32_t(initStep.pitchFrame);
  }
}

SparseType3ProjectilePool::SparseType3ProjectilePool(const cs::Continuation &c,
                                                     unsigned capacity)
    : width_(unsigned(c.world.dimensions.x)),
      height_(unsigned(c.world.dimensions.y)),
      layers_(unsigned(c.world.dimensions.z)) {
  if (!width_ || !height_ || !layers_ || width_ > 128 || height_ > 128 ||
      layers_ > 32 || capacity > 65535 ||
      c.native.cells.size() != std::size_t(width_) * height_ * layers_)
    throw std::invalid_argument("Effect placement exceeds owned bounds");
  records_.resize(capacity);
  creatures_.reserve(c.world.creatures.size());
  for (const auto &a : c.world.creatures) {
    r::EffectCollisionCreature out;
    out.id = a.ai.slot;
    out.status = living(a) ? a.ai.type : 27;
    out.units = {unsigned(a.finePosition.x), unsigned(a.finePosition.y),
                 unsigned(a.finePosition.z)};
    out.footprint = r::initializeCreatureFootprint(a.height, a.width == 2);
    creatures_.push_back(out);
  }
}

void SparseType3ProjectilePool::addSlot(
    unsigned slot, const r::EffectPlacementRecord &saved,
    const cs::Continuation &c) {
  if (slot >= records_.size() || records_[slot].active)
    throw std::invalid_argument("Effect slot unavailable");
  const unsigned x = wrapEffectCoord(
      saved.units[0], width_ * 32u,
      "Effect coordinate exceeds one-period wrapping scope");
  const unsigned y = wrapEffectCoord(
      saved.units[1], height_ * 32u,
      "Effect coordinate exceeds one-period wrapping scope");
  if (signedEffectWord(saved.units[2]) < 0)
    throw std::invalid_argument("Negative effect height");
  const unsigned z = std::min(saved.units[2], layers_ * 16u - 1u);
  const unsigned cell =
      ((z >> 4) * height_ + (y >> 5)) * width_ + (x >> 5);
  records_[slot] = saved;
  records_[slot].next = r::NoEffect;
  if (!(c.native.cells[cell].flags & 0x4000u)) {
    auto it = std::find_if(cellHeads_.begin(), cellHeads_.end(),
                           [cell](const CellHead &h) { return h.cell == cell; });
    if (it == cellHeads_.end()) {
      cellHeads_.push_back({cell, std::uint16_t(slot)});
    } else {
      unsigned at = it->head, steps = 0;
      while (true) {
        if (at >= records_.size() || at == slot || ++steps > records_.size())
          throw std::invalid_argument("Invalid effect cell chain");
        if (records_[at].next == r::NoEffect) {
          records_[at].next = std::uint16_t(slot);
          break;
        }
        at = records_[at].next;
      }
    }
  }
}

unsigned SparseType3ProjectilePool::step(
    unsigned slot, r::EffectCreatureTransitionState &state,
    const cs::Continuation &c, const Profile &profile) {
  const auto terrainCount = profile.native.terrain.size();
  if (terrainCount == 0 || terrainCount > 4096)
    throw std::invalid_argument("Effect terrain catalog bound");
  if (c.native.cells.size() != std::size_t(width_) * height_ * layers_ ||
      slot >= records_.size() || creatures_.size() > 65535 ||
      (state.candidate != r::NoCreature && state.candidate >= creatures_.size()))
    throw std::invalid_argument("Creature collision world outside owned bounds");
  const auto &rec = records_[slot];
  const auto creator = rec.parameters[6];
  const auto iterations = rec.parameters[9];
  const auto kind = rec.parameters[8];
  if (kind != 73)
    throw std::invalid_argument("Unsupported creature collision kind");
  const bool isBallistic = (rec.type == 4u || rec.type == 5u);
  const bool validType =
      (rec.type == 2u || rec.type == 3u || rec.type == 4u || rec.type == 5u ||
       rec.type == 34u || rec.type == 46u);
  if (!rec.active || !rec.initialized || !validType || iterations > 64 ||
      state.movement.motion.changes > 8192)
    throw std::invalid_argument("Effect projection outside empty-cell movement scope");
  if (rec.units[0] >= width_ * 32u || rec.units[1] >= height_ * 32u ||
      rec.units[2] >= layers_ * 16u ||
      rec.position != std::array<unsigned, 3>{rec.units[0] >> 5,
                                              rec.units[1] >> 5,
                                              rec.units[2] >> 4} ||
      !std::equal(rec.units.begin(), rec.units.end(), rec.parameters.begin()) ||
      rec.cell != (rec.position[2] * height_ + rec.position[1]) * width_ +
                      rec.position[0])
    throw std::invalid_argument("Inconsistent effect projection positions");
  for (auto pos : {rec.initialPosition, state.movement.previousPosition})
    if (pos[0] >= width_ || pos[1] >= height_ || pos[2] >= layers_)
      throw std::invalid_argument("Effect transition cache outside dimensions");
  if (c.native.cells[rec.cell].kind >= terrainCount)
    throw std::invalid_argument("Effect transition terrain outside owned catalog");
  if (state.movement.terrain != c.native.cells[rec.cell].kind)
    throw std::invalid_argument("Effect transition terrain reference mismatch");

  // Verify sparse membership chains (matches transitionEffectCatalog).
  std::vector<bool> seen(records_.size(), false);
  for (const auto &ch : cellHeads_) {
    for (unsigned at = ch.head; at != r::NoEffect; at = records_[at].next) {
      if (at >= seen.size() || seen[at] || !records_[at].active ||
          records_[at].cell != ch.cell)
        throw std::invalid_argument("Invalid or duplicate effect membership chain");
      seen[at] = true;
    }
  }
  if (!seen[slot])
    throw std::invalid_argument("Moving effect is absent from its cell chain");

  auto candidateRecords = records_;
  auto candidateHeads = cellHeads_;
  auto next = state;
  auto &cur = candidateRecords[slot];

  std::array<unsigned, 27> candidates;
  auto gather = [&]() {
    candidates.fill(r::NoCreature);
    for (unsigned i = 0; i < 27; ++i) {
      int x = int(cur.position[0]) + kCollisionNeighbors[i][0];
      int y = int(cur.position[1]) + kCollisionNeighbors[i][1];
      int z = int(cur.position[2]) + kCollisionNeighbors[i][2];
      if (z < 0 || z >= int(layers_))
        continue;
      x = (x + int(width_)) % int(width_);
      y = (y + int(height_)) % int(height_);
      const auto occ =
          c.native.cells[(unsigned(z) * height_ + unsigned(y)) * width_ +
                         unsigned(x)]
              .occupant;
      const auto ordinal = occ == 0xffff ? r::NoEffect : unsigned(occ - 1);
      if (ordinal != r::NoEffect && ordinal < creatures_.size() &&
          ordinal != creator)
        candidates[i] = ordinal;
    }
  };
  gather();

  auto applySteppedUnits = [&](std::array<std::uint32_t, 3> units) -> unsigned {
    const auto previousCell = cur.position;
    if (units[2] >= layers_ * 16u) {
      return 2u;
    }
    units[0] = wrapEffectCoord(
        units[0], width_ * 32u,
        "Effect transition exceeds one-period wrapping scope");
    units[1] = wrapEffectCoord(
        units[1], height_ * 32u,
        "Effect transition exceeds one-period wrapping scope");
    const std::array<unsigned, 3> position{units[0] >> 5, units[1] >> 5,
                                           units[2] >> 4};
    cur.units = units;
    std::copy(units.begin(), units.end(), cur.parameters.begin());
    for (unsigned k = 0; k < 3; ++k)
      cur.sentinels[6 + k] = position[k];
    if (position != cur.position) {
      const auto destination =
          (position[2] * height_ + position[1]) * width_ + position[0];
      if (c.native.cells[destination].kind >= terrainCount)
        throw std::invalid_argument(
            "Effect transition terrain outside owned catalog");
      // Detach from old cell chain.
      auto oldIt = std::find_if(
          candidateHeads.begin(), candidateHeads.end(),
          [oldCell = cur.cell](const CellHead &h) { return h.cell == oldCell; });
      if (oldIt != candidateHeads.end()) {
        if (oldIt->head == slot) {
          if (cur.next == r::NoEffect)
            candidateHeads.erase(oldIt);
          else
            oldIt->head = cur.next;
        } else {
          unsigned before = oldIt->head;
          while (candidateRecords[before].next != slot)
            before = candidateRecords[before].next;
          candidateRecords[before].next = cur.next;
        }
      }
      cur.next = r::NoEffect;
      next.movement.previousPosition = cur.position;
      cur.position = position;
      cur.cell = destination;
      const bool blocked = (c.native.cells[destination].flags & 0x4000u) != 0;
      if (!blocked) {
        auto newIt = std::find_if(
            candidateHeads.begin(), candidateHeads.end(),
            [destination](const CellHead &h) { return h.cell == destination; });
        if (newIt == candidateHeads.end()) {
          candidateHeads.push_back({destination, std::uint16_t(slot)});
        } else {
          unsigned tail = newIt->head;
          while (candidateRecords[tail].next != r::NoEffect)
            tail = candidateRecords[tail].next;
          candidateRecords[tail].next = std::uint16_t(slot);
        }
      }
      next.movement.terrain = c.native.cells[destination].kind;
      if (!nearEffectCell(cur.position, cur.initialPosition, width_, height_))
        cur.initialPosition = next.movement.previousPosition;
      if (blocked) {
        cur.parameters[7] = 0xffffffffu;
        return 1u;
      }
    }
    const std::array<unsigned, 3> local{(units[0] >> 2) & 7,
                                        (units[1] >> 2) & 7,
                                        (units[2] >> 2) & 3};
    if (!std::equal(local.begin(), local.end(), cur.sentinels.begin())) {
      if (terrainSubcellOccupied(profile, next.movement.terrain, local)) {
        cur.parameters[7] = 0xffffffffu;
        return 1u;
      }
      std::copy(local.begin(), local.end(), cur.sentinels.begin());
    }
    if (previousCell != cur.position)
      gather();
    for (auto ordinal : candidates) {
      next.candidate = ordinal;
      if (ordinal == r::NoCreature)
        continue;
      const auto &actor = creatures_[ordinal];
      if (actor.status == 27)
        continue;
      if (!actor.footprint.occupied(signedEffectBits(cur.units[0] - actor.units[0]),
                                    signedEffectBits(cur.units[1] - actor.units[1]),
                                    signedEffectBits(cur.units[2] - actor.units[2])))
        continue;
      cur.parameters[7] = actor.id;
      return 0u;
    }
    return 3u;
  };

  unsigned result = 3;
  if (isBallistic) {
    // Exact 0x00489080 parabolic ballistic step + 0x004883f0 segment sweep.
    const std::int32_t nextTick = std::int32_t(++cur.parameters[19]);
    const game::Pe32IntVec3 origin{
        std::int32_t(cur.parameters[13]),
        std::int32_t(cur.parameters[14]),
        std::int32_t(cur.parameters[15])};
    const float vx = bitsToFloat(cur.parameters[16]);
    const float vy = bitsToFloat(cur.parameters[17]);
    const float vz = bitsToFloat(cur.parameters[18]);
    const auto arc = game::pe32EvalBallisticArcStep(
        origin, vx, vy, vz, nextTick, std::int32_t(layers_));
    cur.parameters[11] = std::uint32_t(arc.pitchFrame);
    if (arc.outOfZBounds) {
      result = 2u;
    } else {
      const std::int32_t wSub = std::int32_t(width_ * 32u);
      const std::int32_t hSub = std::int32_t(height_ * 32u);
      auto wrapSub = [](std::int32_t v, std::int32_t span) -> std::int32_t {
        std::int32_t m = v % span;
        return m < 0 ? m + span : m;
      };
      std::int32_t x = std::int32_t(cur.units[0]);
      std::int32_t y = std::int32_t(cur.units[1]);
      std::int32_t z = std::int32_t(cur.units[2]);
      const std::int32_t txEnd = wrapSub(arc.nextSubPos.x, wSub);
      const std::int32_t tyEnd = wrapSub(arc.nextSubPos.y, hSub);
      const std::int32_t tzEnd = arc.nextSubPos.z;
      cur.parameters[3] = std::uint32_t(txEnd);
      cur.parameters[4] = std::uint32_t(tyEnd);
      cur.parameters[5] = std::uint32_t(tzEnd);

      std::int32_t dist = std::int32_t(cur.parameters[21]);
      const std::int32_t maxSubRange = std::int32_t(cur.parameters[20]);
      if (x != txEnd || y != tyEnd || z != tzEnd) {
        std::int32_t dummy = 0;
        auto ray = game::Pe32Ray3D::init(
            x, y, z, txEnd, tyEnd, tzEnd,
            std::int32_t(width_), std::int32_t(height_), 32, &dummy);
        constexpr unsigned kMaxSegmentSteps = 256u;
        for (unsigned stepIdx = 0; stepIdx < kMaxSegmentSteps; ++stepIdx) {
          next.movement.motion.previousUnits = cur.units;
          ray.step(x, y, z, dist);
          if (z < 0 || z >= std::int32_t(layers_ * 16u)) {
            result = 2u;
            break;
          }
          x = wrapSub(x, wSub);
          y = wrapSub(y, hSub);
          result = applySteppedUnits({std::uint32_t(x), std::uint32_t(y),
                                      std::uint32_t(z)});
          if (result != 3u)
            break;
          if (x == txEnd && y == tyEnd && z == tzEnd)
            break;
          if (maxSubRange > 0 && (dist / 2) > (maxSubRange + 32)) {
            result = 4u;
            break;
          }
        }
      }
      cur.parameters[21] = std::uint32_t(std::max<std::int32_t>(0, dist));
    }
  } else {
    const std::uint32_t maxSubRange = cur.parameters[20];
    for (unsigned stepIdx = 0; stepIdx < iterations; ++stepIdx) {
      if (next.movement.motion.changes > 8192)
        throw std::invalid_argument("Effect projection outside empty-cell movement scope");
      next.movement.motion.previousUnits = cur.units;
      std::array<std::uint32_t, 3> units{cur.parameters[0], cur.parameters[1],
                                         cur.parameters[2]};
      next.movement.motion.trajectory.step(units, next.movement.motion.changes);
      if (units[2] >= layers_ * 16u) {
        std::copy(units.begin(), units.end(), cur.parameters.begin());
        result = 2;
        break;
      }
      result = applySteppedUnits(units);
      if (result != 3u)
        break;
      if (cur.type != 3u && maxSubRange > 0u &&
          (next.movement.motion.changes / 2u) > (maxSubRange + 32u)) {
        result = 4u;
        break;
      }
    }
  }
  records_ = std::move(candidateRecords);
  cellHeads_ = std::move(candidateHeads);
  state = std::move(next);
  return result;
}

bool hasClearProjectileShot(const cs::Continuation &c, const Profile &profile,
                            unsigned source, unsigned target, unsigned spell) {
  if (source >= c.world.creatures.size() || target >= c.world.creatures.size() ||
      source == target)
    return false;
  const auto &a = c.world.creatures.at(source), &b = c.world.creatures.at(target);
  if (!living(a) || !living(b))
    return false;
  const unsigned dir = c.actions.motion.at(source).direction & 7u;
  m::Cell offset{};
  if (c.native.wizards && spell == 73)
    offset = c.native.wizards->admission.muzzle.at(a.ai.type).at(dir);
  else
    offset = profile.native.types.at(a.ai.type).muzzleOffsets.at(dir);
  const unsigned speed =
      (c.native.wizards && spell < c.native.wizards->spells.size() &&
       c.native.wizards->spells[spell].speed > 0)
          ? unsigned(c.native.wizards->spells[spell].speed)
          : (spell == 94 ? 16u : 28u);
  const unsigned maxFrames =
      (c.native.wizards && spell == 73 && c.native.wizards->spells[73].duration > 0)
          ? unsigned(c.native.wizards->spells[73].duration)
          : 48u;
  cast::CastEffectDescriptor d{};
  d[0] = unsigned(a.finePosition.x + a.aimXY + offset.x);
  d[1] = unsigned(a.finePosition.y + a.aimXY + offset.y);
  d[2] = unsigned(a.finePosition.z + a.aimZ + offset.z);
  d[3] = unsigned(b.finePosition.x + b.aimXY);
  d[4] = unsigned(b.finePosition.y + b.aimXY);
  d[5] = unsigned(b.finePosition.z + b.aimZ);
  d[6] = source;
  d[7] = target;
  d[8] = 73; // Type-3 projectile collision kind in transitionEffectCreatureCatalog.
  d[9] = speed;
  const auto dims = c.world.dimensions;
  const unsigned w = unsigned(dims.x), h = unsigned(dims.y), l = unsigned(dims.z);
  if (d[0] >= w * 32u || d[1] >= h * 32u || d[2] >= l * 16u ||
      d[3] >= w * 32u || d[4] >= h * 32u || d[5] >= l * 16u)
    return false;
  const std::size_t startIdx =
      (std::size_t(d[2] >> 4) * std::size_t(h) + std::size_t(d[1] >> 5)) *
          std::size_t(w) +
      std::size_t(d[0] >> 5);
  if (c.native.cells.at(startIdx).flags & 0x4000u)
    return false;
  const auto terrainCount = profile.native.terrain.size();
  if (terrainCount == 0 || terrainCount > 4096)
    throw std::invalid_argument("Effect terrain catalog bound");

  if (game::pe32IsBallisticCreatureSpell(spell)) {
    unsigned rangeTiles = unsigned(game::pe32DefaultCreatureProjectileRangeTiles(spell));
    if (c.native.wizards && spell < c.native.wizards->spells.size() &&
        c.native.wizards->spells[spell].range > 0) {
      rangeTiles = unsigned(c.native.wizards->spells[spell].range);
    } else if (a.rangedDistance > 0) {
      rangeTiles = unsigned(a.rangedDistance);
    }
    const auto voxelProbe = makeProjectileVoxelProbe(c, profile);
    const game::Pe32IntVec3 origin{
        std::int32_t(d[0]), std::int32_t(d[1]), std::int32_t(d[2])};
    const game::Pe32IntVec3 aim{
        std::int32_t(d[3]), std::int32_t(d[4]), std::int32_t(d[5])};
    const auto sol = game::pe32SolveBallisticThrowVelocity(
        origin, aim, std::int32_t(speed), dims.x, dims.y, dims.z, voxelProbe, true);
    if (!sol.clear)
      return false;

    const std::int32_t wSub = std::int32_t(w * 32u);
    const std::int32_t hSub = std::int32_t(h * 32u);
    const std::int32_t dSub = std::int32_t(l * 16u);
    const std::int32_t maxSubRange = std::int32_t(std::max(1u, rangeTiles) * 32u);
    auto wrapSub = [](std::int32_t v, std::int32_t span) -> std::int32_t {
      std::int32_t m = v % span;
      return m < 0 ? m + span : m;
    };

    std::int32_t x = origin.x, y = origin.y, z = origin.z;
    std::int32_t dist = 0;
    std::array<unsigned, 3> curPos{unsigned(x) >> 5, unsigned(y) >> 5, unsigned(z) >> 4};
    std::array<std::uint32_t, 3> lastLocal{0xffffffffu, 0xffffffffu, 0xffffffffu};
    std::array<unsigned, 27> candidates;
    auto gatherAt = [&](const std::array<unsigned, 3> &pos) {
      candidates.fill(r::NoCreature);
      for (unsigned i = 0; i < 27; ++i) {
        int cx = int(pos[0]) + kCollisionNeighbors[i][0];
        int cy = int(pos[1]) + kCollisionNeighbors[i][1];
        int cz = int(pos[2]) + kCollisionNeighbors[i][2];
        if (cz < 0 || cz >= int(l))
          continue;
        cx = (cx + int(w)) % int(w);
        cy = (cy + int(h)) % int(h);
        const auto occ =
            c.native.cells[(unsigned(cz) * h + unsigned(cy)) * w + unsigned(cx)]
                .occupant;
        const auto ordinal = occ == 0xffff ? r::NoEffect : unsigned(occ - 1);
        if (ordinal != r::NoEffect && ordinal < c.world.creatures.size() &&
            ordinal != source)
          candidates[i] = ordinal;
      }
    };
    gatherAt(curPos);

    for (std::int32_t frame = 1; frame <= std::int32_t(maxFrames); ++frame) {
      const auto arc = game::pe32EvalBallisticArcStep(
          origin, sol.vx, sol.vy, sol.vz, frame, dims.z);
      if (arc.outOfZBounds)
        return false;
      const std::int32_t txEnd = wrapSub(arc.nextSubPos.x, wSub);
      const std::int32_t tyEnd = wrapSub(arc.nextSubPos.y, hSub);
      const std::int32_t tzEnd = arc.nextSubPos.z;
      if (x == txEnd && y == tyEnd && z == tzEnd)
        continue;
      std::int32_t dummy = 0;
      auto ray = game::Pe32Ray3D::init(
          x, y, z, txEnd, tyEnd, tzEnd, dims.x, dims.y, 32, &dummy);
      for (unsigned stepIdx = 0; stepIdx < 256u; ++stepIdx) {
        ray.step(x, y, z, dist);
        if (z < 0 || z >= dSub)
          return false;
        x = wrapSub(x, wSub);
        y = wrapSub(y, hSub);
        const std::array<unsigned, 3> nextPos{
            unsigned(x) >> 5, unsigned(y) >> 5, unsigned(z) >> 4};
        if (nextPos != curPos) {
          const auto dest = (nextPos[2] * h + nextPos[1]) * w + nextPos[0];
          if (c.native.cells[dest].flags & 0x4000u)
            return false;
          curPos = nextPos;
          gatherAt(curPos);
        }
        const std::array<std::uint32_t, 3> local{
            (std::uint32_t(x) >> 2) & 7u,
            (std::uint32_t(y) >> 2) & 7u,
            (std::uint32_t(z) >> 2) & 3u};
        if (local != lastLocal) {
          const auto dest = (curPos[2] * h + curPos[1]) * w + curPos[0];
          if (c.native.cells[dest].kind >= terrainCount)
            return false;
          if (terrainSubcellOccupied(profile, c.native.cells[dest].kind,
                                     {local[0], local[1], local[2]})) {
            return false;
          }
          lastLocal = local;
        }
        for (auto ordinal : candidates) {
          if (ordinal == r::NoCreature)
            continue;
          const auto &actor = c.world.creatures[ordinal];
          if (!living(actor) || actor.ai.type == 27)
            continue;
          const auto dx = signedEffectBits(std::uint32_t(x) - unsigned(actor.finePosition.x));
          const auto dy = signedEffectBits(std::uint32_t(y) - unsigned(actor.finePosition.y));
          const auto dz = signedEffectBits(std::uint32_t(z) - unsigned(actor.finePosition.z));
          if (dx < 0 || dx >= 64 || dy < 0 || dy >= 64 || dz < 0 ||
              std::uint32_t(dz) >= (actor.height << 4))
            continue;
          const auto footprint =
              r::initializeCreatureFootprint(actor.height, actor.width == 2);
          if (!footprint.occupied(dx, dy, dz))
            continue;
          return actor.ai.slot == target;
        }
        if (x == txEnd && y == tyEnd && z == tzEnd)
          break;
        if ((dist / 2) > (maxSubRange + 32))
          return false;
      }
    }
    return false;
  }

  r::EffectPlacementRecord cur{};
  r::EffectTransitionState mov{};
  initializeType3Projectile(c, d, cur, mov);
  if (c.native.cells[cur.cell].kind >= terrainCount)
    throw std::invalid_argument("Effect transition terrain outside owned catalog");

  const unsigned iterations = cur.parameters[9];
  if (iterations > 64)
    throw std::invalid_argument("Creature collision iteration bound exceeded");

  std::array<unsigned, 27> candidates;
  auto gather = [&]() {
    candidates.fill(r::NoCreature);
    for (unsigned i = 0; i < 27; ++i) {
      int x = int(cur.position[0]) + kCollisionNeighbors[i][0];
      int y = int(cur.position[1]) + kCollisionNeighbors[i][1];
      int z = int(cur.position[2]) + kCollisionNeighbors[i][2];
      if (z < 0 || z >= int(l))
        continue;
      x = (x + int(w)) % int(w);
      y = (y + int(h)) % int(h);
      const auto occ =
          c.native.cells[(unsigned(z) * h + unsigned(y)) * w + unsigned(x)]
              .occupant;
      const auto ordinal = occ == 0xffff ? r::NoEffect : unsigned(occ - 1);
      if (ordinal != r::NoEffect && ordinal < c.world.creatures.size() &&
          ordinal != source)
        candidates[i] = ordinal;
    }
  };
  gather();

  for (unsigned frame = 0; frame < maxFrames; ++frame) {
    unsigned result = 3;
    for (unsigned stepIdx = 0; stepIdx < iterations; ++stepIdx) {
      if (mov.motion.changes > 8192)
        throw std::invalid_argument(
            "Effect projection outside empty-cell movement scope");
      const auto previousCell = cur.position;
      mov.motion.previousUnits = cur.units;
      std::array<std::uint32_t, 3> units{cur.parameters[0], cur.parameters[1],
                                         cur.parameters[2]};
      mov.motion.trajectory.step(units, mov.motion.changes);
      if (units[2] >= l * 16u) {
        std::copy(units.begin(), units.end(), cur.parameters.begin());
        result = 2;
        break;
      }
      units[0] = wrapEffectCoord(
          units[0], w * 32u,
          "Effect transition exceeds one-period wrapping scope");
      units[1] = wrapEffectCoord(
          units[1], h * 32u,
          "Effect transition exceeds one-period wrapping scope");
      const std::array<unsigned, 3> position{units[0] >> 5, units[1] >> 5,
                                             units[2] >> 4};
      cur.units = units;
      std::copy(units.begin(), units.end(), cur.parameters.begin());
      for (unsigned k = 0; k < 3; ++k)
        cur.sentinels[6 + k] = position[k];
      if (position != cur.position) {
        const auto destination = (position[2] * h + position[1]) * w + position[0];
        if (c.native.cells[destination].kind >= terrainCount)
          throw std::invalid_argument(
              "Effect transition terrain outside owned catalog");
        mov.previousPosition = cur.position;
        cur.position = position;
        cur.cell = destination;
        mov.terrain = c.native.cells[destination].kind;
        if (!nearEffectCell(cur.position, cur.initialPosition, w, h))
          cur.initialPosition = mov.previousPosition;
        if (c.native.cells[destination].flags & 0x4000u) {
          cur.parameters[7] = 0xffffffffu;
          result = 1;
          break;
        }
      }
      const std::array<unsigned, 3> local{(units[0] >> 2) & 7,
                                          (units[1] >> 2) & 7,
                                          (units[2] >> 2) & 3};
      if (!std::equal(local.begin(), local.end(), cur.sentinels.begin())) {
        if (terrainSubcellOccupied(profile, mov.terrain, local)) {
          cur.parameters[7] = 0xffffffffu;
          result = 1;
          break;
        }
        std::copy(local.begin(), local.end(), cur.sentinels.begin());
      }
      if (previousCell != cur.position)
        gather();
      for (auto ordinal : candidates) {
        if (ordinal == r::NoCreature)
          continue;
        const auto &actor = c.world.creatures[ordinal];
        if (!living(actor) || actor.ai.type == 27)
          continue;
        const auto dx = signedEffectBits(cur.units[0] - unsigned(actor.finePosition.x));
        const auto dy = signedEffectBits(cur.units[1] - unsigned(actor.finePosition.y));
        const auto dz = signedEffectBits(cur.units[2] - unsigned(actor.finePosition.z));
        if (dx < 0 || dx >= 64 || dy < 0 || dy >= 64 || dz < 0 ||
            std::uint32_t(dz) >= (actor.height << 4))
          continue;
        const auto footprint =
            r::initializeCreatureFootprint(actor.height, actor.width == 2);
        if (!footprint.occupied(dx, dy, dz))
          continue;
        cur.parameters[7] = actor.ai.slot;
        result = 0;
        break;
      }
    }
    if (result == 0)
      return cur.parameters[7] == target;
    if (result != 3)
      return false;
  }
  return false;
}
bool clearSpellShot(const cs::Continuation &c, const Profile &profile,
                    unsigned source, unsigned target) {
  if (!c.native.wizards)
    return false;
  return hasClearProjectileShot(c, profile, source, target, 73);
}
} // namespace mnm::encounter
