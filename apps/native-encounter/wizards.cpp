#include "wizards_internal.hpp"
#include "spell_catalog.hpp"
#include "strategic_ai.hpp"
#include "../../game/simulation/pe32_spatial_types.hpp"
#include "../../reconstruction/creature-ai/wizard_spell_control.hpp"
#include "../command-session/native_owner_sources.hpp"
#include "../command-session/native_wizards.hpp"
#include <algorithm>
#include <climits>
#include <cmath>
#include <stdexcept>

namespace mnm::encounter {

using detail::increment;
using detail::living;
using detail::need;
namespace m = cs::model;
namespace r = reconstruction;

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
  const std::vector<cs::model::Cell> *powerPoints = nullptr;
  if (c.native.wizards && !c.native.wizards->strategic.powerPoints.empty())
    powerPoints = &c.native.wizards->strategic.powerPoints;
  else if (profile.mps && !profile.mps->powerPoints.empty())
    powerPoints = &profile.mps->powerPoints;
  if (!powerPoints)
    return out;
  out.reserve(powerPoints->size());
  const unsigned local =
      (c.world.localOwner >= 0 && c.world.localOwner < 8) ? unsigned(c.world.localOwner) : 0u;
  for (const auto &pt : *powerPoints) {
    RealmPowerSite site;
    site.position = pt;
    int firstOwner = -1;
    int firstActor = -1;
    for (const auto &a : c.world.creatures) {
      if (!living(a) || a.ai.owner < 0 || a.ai.owner >= 8)
        continue;
      if (c.native.wizards &&
          static_cast<std::size_t>(a.ai.owner) < c.native.wizards->controllers.size()) {
        const unsigned wizSlot =
            c.native.wizards->controllers[static_cast<std::size_t>(a.ai.owner)].actor;
        if (wizSlot < c.world.creatures.size() && !living(c.world.creatures[wizSlot]))
          continue;
      }
      const auto p = a.ai.position;
      if (std::max(std::abs(p.x - pt.x), std::abs(p.y - pt.y)) <= 1 &&
          std::abs(p.z - pt.z) <= 1) {
        const unsigned o = unsigned(a.ai.owner);
        site.ownerMask |= std::uint8_t(1u << o);
        if (firstOwner < 0) {
          firstOwner = int(o);
          firstActor = int(a.ai.slot);
        }
        if (o == local && site.player < 0)
          site.player = int(a.ai.slot);
        else if (o != local && c.world.relation[local][o] == 0 && site.enemy < 0)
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
            (firstOwner >= 0 && c.world.relation[local][unsigned(firstOwner)] != 0)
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
  const auto &qbRuntimes = c.native.wizards->quickBattleRuntimes;
  for (std::size_t idx = 0u; idx < c.native.wizards->controllers.size(); ++idx) {
    const auto &ctrl = c.native.wizards->controllers[idx];
    if (ctrl.actor >= c.world.creatures.size())
      continue;
    const auto &a = c.world.creatures[ctrl.actor];
    const bool pendingRespawn =
        idx < qbRuntimes.size() && qbRuntimes[idx].remainingLives > 0u &&
        qbRuntimes[idx].respawnTimerTicks > 0u;
    if ((living(a) || pendingRespawn) && a.ai.owner >= 0 && a.ai.owner < 8)
      livingOwners.push_back(a.ai.owner);
  }
  out.livingWizards = unsigned(livingOwners.size());
  // Exact Chaos.exe 0x0046ba24..0x0046bb79: Quick Battle GameTime expiry ends the
  // match immediately and resolves winner by highest score (draw on top-score tie).
  if (c.native.wizards->quickBattleTimeExpired && !qbRuntimes.empty()) {
    std::int32_t bestScore = std::numeric_limits<std::int32_t>::min();
    int bestOwner = -1;
    bool tied = false;
    for (std::size_t idx = 0u;
         idx < qbRuntimes.size() && idx < c.native.wizards->controllers.size(); ++idx) {
      const std::int32_t sc = qbRuntimes[idx].score;
      const int own = int(idx);
      if (sc > bestScore) {
        bestScore = sc;
        bestOwner = own;
        tied = false;
      } else if (sc == bestScore) {
        tied = true;
      }
    }
    const bool checkLocal = (localOwner >= 0 && localOwner < 8);
    if (tied || bestOwner < 0) {
      out.result = BattleResult::draw;
      out.winningOwner = -1;
    } else {
      out.winningOwner = bestOwner;
      const bool localWon =
          !checkLocal ||
          (c.world.relation[unsigned(localOwner)][unsigned(bestOwner)] != 0);
      out.result = localWon ? BattleResult::victory : BattleResult::defeat;
    }
    return out;
  }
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

namespace detail {

std::vector<assets::AnimationRecord> WizardFrame::sequence(unsigned asset,
                                                           unsigned index) const {
  const auto &a = profile.native.animation.at(asset);
  const auto first = a.starts.at(index), end = a.starts.at(index + 1);
  return {a.records.begin() + first, a.records.begin() + end};
}

void WizardFrame::startAnimation(cs::NativeWizardEffect &e, unsigned asset,
                                 unsigned index) {
  r::NoCdAnimationController player(sequence(asset, index));
  player.start();
  e.animationAsset = asset;
  e.animationSequence = index;
  e.animation = player.state();
}

int WizardFrame::animate(cs::NativeWizardEffect &e) {
  r::NoCdAnimationController player(
      sequence(e.animationAsset, e.animationSequence));
  player.restore(e.animation);
  const int result = player.tick();
  e.animation = player.state();
  return result;
}

cs::NativeWizardController &WizardFrame::controller(unsigned actor) {
  const auto p =
      std::find_if(s.controllers.begin(), s.controllers.end(),
                   [&](const auto &v) { return v.actor == actor; });
  need(p != s.controllers.end(), "wizard controller missing");
  return *p;
}

bool WizardFrame::isEnemyAiOwner(int owner) const {
  if (owner < 0 || owner >= 8 || c.world.human[unsigned(owner)])
    return false;
  const unsigned local =
      (c.world.localOwner >= 0 && c.world.localOwner < 8) ? unsigned(c.world.localOwner) : 0u;
  return c.world.relation[local][unsigned(owner)] == 0;
}

unsigned WizardFrame::aiThinkDelay(int owner) const {
  if (s.economy.originalRules || !isEnemyAiOwner(owner))
    return 1u;
  const int cadence = profile.aiDecisionProfile.difficulty.enemyAiCadencePct;
  return cadence > 0 && cadence < 90 ? 2u : 1u;
}

void WizardFrame::mana(unsigned actor, unsigned delta) {
  auto &value = s.admission.resource.at(actor);
  const auto maximum = controller(actor).maximumMana;
  const auto signedDelta = static_cast<std::int32_t>(delta);
  // Exact 0x00507f00..0x00507f3a 24.8 fixed-point AddMana clamp to [0, maxMana << 8].
  value = game::pe32AddManaFp8(static_cast<std::int32_t>(value), signedDelta, maximum);
}

// Only the power variant has a dynamic producer. Derive it at World
// entry so checkpoints need no second owner or independently ticking clock.
bool WizardFrame::produces(const cs::NativeWizardController &v) const {
  if (!isManaBattle(profile.bytes))
    return v.producing;
  const auto owner = c.world.creatures.at(v.actor).ai.owner;
  const auto site = manaSite(c);
  return (owner == 0 && site.control == ManaControl::player) ||
         (owner == 1 && site.control == ManaControl::enemy);
}

// The existing follow reference persists across combat and is repaired
// by death cleanup. An escort can intercept a nearby attacker of its ward.
void WizardFrame::guardAllies() {
  for (auto &guard : c.world.creatures) {
    const auto slot = c.execution.at(guard.ai.slot).follow;
    if (slot < 0 || guard.ai.owner < 0 || guard.ai.owner >= 8 ||
        !c.world.human[unsigned(guard.ai.owner)] || !isCombatCreature(guard.ai.type) ||
        !living(guard) || guard.ai.motion || guard.ai.engaged || guard.ai.pending || guard.mode ||
        guard.ai.behavior == 8 || guard.blockDE3 || guard.block71c || guard.block723)
      continue;
    const unsigned guardOwner = unsigned(guard.ai.owner);
    const auto &ward = c.world.creatures.at(unsigned(slot));
    if (!living(ward) || ward.ai.owner != guard.ai.owner)
      continue;
    const auto center = ward.ai.position;
    const auto distanceToCenter = [&](m::Cell p) {
      return std::max(std::abs(p.x - center.x), std::abs(p.y - center.y));
    };
    if (distanceToCenter(guard.ai.position) <= 4) {
      const auto enemy = std::find_if(c.world.creatures.begin(), c.world.creatures.end(),
          [&](const auto &other) {
            return living(other) && other.ai.owner >= 0 && other.ai.owner < 8 &&
                   c.world.relation[guardOwner][unsigned(other.ai.owner)] == 0 &&
                   other.ai.target == slot &&
                   other.ai.visible[guardOwner] && distanceToCenter(other.ai.position) <= 4;
          });
      if (enemy != c.world.creatures.end()) {
        if (guard.ai.target != int(enemy->ai.slot) || guard.ai.behavior != 3)
          commands.target(guard, int(enemy->ai.slot));
        continue;
      }
    }
    // The occupied ward cell cannot be the destination of a width-two
    // escort. Choose a legal neighboring stand when the ward moves away.
    if (distanceToCenter(guard.ai.position) < 3 ||
        (guard.ai.behavior == 2 && distanceToCenter(guard.destination) <= 2))
      continue;
    std::optional<m::Cell> best;
    int cost = INT_MAX;
    for (int x = center.x - 2; x <= center.x + 2; ++x)
      for (int y = center.y - 2; y <= center.y + 2; ++y) {
        const m::Cell p{x, y, center.z};
        if (x < 1 || x >= c.world.dimensions.x - 2 || y < 1 || y >= c.world.dimensions.y - 2 ||
            distanceToCenter(p) != 2 || !geometry.legal(guard, p) || !geometry.ground(guard, p))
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

void WizardFrame::contest(const ManaSite &site) {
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

unsigned WizardFrame::ownerManaProducers(int owner) const {
  if (isRealmBattle(profile.bytes)) {
    unsigned count = 0;
    if (owner >= 0 && owner < 8) {
      const std::vector<cs::model::Cell> *livePowerPoints = nullptr;
      if (!s.strategic.powerPoints.empty())
        livePowerPoints = &s.strategic.powerPoints;
      else if (profile.mps && !profile.mps->powerPoints.empty())
        livePowerPoints = &profile.mps->powerPoints;
      if (s.economy.originalRules && livePowerPoints) {
        // Exact Chaos.exe Creature::Update PoP pulse (0x00509f90..0x0050a035) and
        // SetOnPoP (0x004684cb -> 0x0051e7d0): every living non-illusion creature
        // whose footprint directly overlaps a Place of Power tile (+0xfc onPoP)
        // pulses ManaRecovery << 8 for its owner — adjacent hostile creatures at
        // d == 1 do NOT contest or suppress PoP mana generation.
        for (const auto &pt : *livePowerPoints) {
          for (const auto &a : c.world.creatures) {
            if (!living(a) || a.block7c != 0u || a.ai.type == 27u || a.ai.owner != owner)
              continue;
            const int span = std::max(1, int(a.width));
            if (pt.x >= a.ai.position.x && pt.x < a.ai.position.x + span &&
                pt.y >= a.ai.position.y && pt.y < a.ai.position.y + span &&
                pt.z == a.ai.position.z) {
              ++count;
              break;
            }
          }
        }
      } else {
        const std::uint8_t bit = std::uint8_t(1u << unsigned(owner));
        for (const auto &site : realmPowerSites(c, profile)) {
          if (site.contested || (site.ownerMask & bit) == 0u)
            continue;
          ++count;
        }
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

int WizardFrame::wait(unsigned actor, unsigned spell, unsigned count) {
  const auto &a = c.world.creatures.at(actor);
  if (s.economy.originalRules && isRealmBattle(profile.bytes)) {
    // Exact Chaos.exe 0x0051e542..0x0051e551: spell cost > maximumMana -> INT_MAX.
    if (costs.at(spell) > controller(actor).maximumMana)
      return std::numeric_limits<int>::max();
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

void WizardFrame::useMana(unsigned actor) {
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

unsigned WizardFrame::distance(unsigned a, unsigned b) const {
  return unsigned(m::creatureDistance(c.world.creatures.at(a).ai.position,
                                      c.world.creatures.at(b).ai.position,
                                      c.world.dimensions));
}

bool WizardFrame::inRange(unsigned actor, unsigned spell, unsigned target) const {
  if (s.economy.originalRules &&
      (spell == 41u || spell == 42u || spell == 60u || spell == 74u ||
       spell == 79u || spell == 82u || spell == 90u))
    return true;
  const int r = s.spells.at(spell).range;
  if (r <= 0)
    return true;
  if (s.economy.originalRules) {
    // Exact Chaos.exe 0x0057c99a / 0x0057cb19 (CheckCastAdmissible):
    // calls 0x004e1400 (3D sub-tile Euclidean distance < Range * 32) between
    // caster's fine aim point and target's fine aim point.
    const auto &fromA = c.world.creatures.at(actor);
    const auto &toA = c.world.creatures.at(target);
    const game::Pe32IntVec3 src{fromA.finePosition.x + fromA.aimXY,
                                fromA.finePosition.y + fromA.aimXY,
                                fromA.finePosition.z + fromA.aimZ};
    const game::Pe32IntVec3 dst{toA.finePosition.x + toA.aimXY,
                                toA.finePosition.y + toA.aimXY,
                                toA.finePosition.z + toA.aimZ};
    return game::pe32IsWithinSubTileRange3D(
        src, dst, r * 32, c.world.dimensions.x, c.world.dimensions.y);
  }
  // m::creatureDistance returns 2x octagonal distance (1 tile = 2 units).
  return distance(actor, target) <= unsigned(r) * 2u;
}

int WizardFrame::prepare(unsigned actor, unsigned spell, unsigned target) {
  if (!living(c.world.creatures.at(target)))
    return 1;
  auto &a = c.world.creatures.at(actor);
  // Exact Chaos.exe 0x0057b710 / 0x0057c730: wizards (both player and AI) can cast
  // while walking (a.ai.motion != 0), during brief melee knockback/reel
  // (behavior == 8 && mode == 0), and while wearing self-forms (a.form != 0);
  // petrification (mode != 0) and hard locks block cast.
  if ((!s.economy.originalRules && (a.ai.motion || a.ai.behavior == 8 || a.form)) ||
      (s.economy.originalRules && a.ai.action == 14u) ||
      a.mode || a.blockDE3 || a.block71c || a.block723)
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

WizardFrame::WizardFrame(cs::Continuation &state, const Profile &p,
                         m::OwnedCreatureCommands &cmd,
                         const cs::NativeConsequences &effects)
    : c(state), profile(p), commands(cmd), fx(effects), s(*c.native.wizards),
      geometry(c, p.native) {
  for (const auto &v : s.admission.spells)
    costs.push_back(v.cost);
  for (const auto &e : s.effects)
    if (e.active && !e.extended) {
      r::NoCdAnimationController player(sequence(e.animationAsset, e.animationSequence));
      player.restore(e.animation);
    }
}

void WizardFrame::playerCast(const game::CreatureIntent &intent) {
  const auto actor = intent.actor.slot;
  const auto &caster = c.world.creatures.at(actor);
  const auto spell = intent.spell;
  const int casterOwner = caster.ai.owner;
  const bool casterIsHuman =
      casterOwner >= 0 && casterOwner < 8 && c.world.human[unsigned(casterOwner)];
  need(casterIsHuman && caster.ai.type == 0 &&
           living(caster) && cs::isWizardSpell(spell) &&
           controller(actor).learned[spell],
       "Select your living wizard first");
  const bool summoning = cs::isSummonSpell(spell);
  const bool groundTargeted = cs::spellTargetsGround(spell);
  const bool groundFallbackProjectile =
      !summoning && !groundTargeted && !intent.target.has_value() &&
      (spell == 71u || spell == 62u || spell == 89u ||
       (s.economy.originalRules &&
        (spell == 41u || spell == 44u || spell == 46u || spell == 50u ||
         spell == 54u || spell == 60u || spell == 72u || spell == 73u ||
         spell == 79u || spell == 80u || spell == 82u || spell == 85u ||
         spell == 86u || spell == 87u || spell == 90u)));
  const bool effectiveGround = groundTargeted || groundFallbackProjectile;
  const bool hasExplicitSummonAim =
      summoning && (intent.position.x != 0 || intent.position.y != 0 || intent.position.z != 0);
  if (summoning) {
    need(!intent.target.has_value(), "Choose a spell target");
  } else if (!effectiveGround) {
    need(intent.target.has_value(), "Choose a spell target");
  }
  const unsigned target =
      intent.target ? intent.target->slot
                    : ((groundFallbackProjectile || effectiveGround) ? UINT32_MAX : actor);
  const m::Cell aim =
      intent.target ? c.world.creatures.at(target).ai.position
      : (effectiveGround || hasExplicitSummonAim)
          ? m::Cell{intent.position.x, intent.position.y, intent.position.z}
          : caster.ai.position;
  if (!summoning && !effectiveGround) {
    const auto &recipient = c.world.creatures.at(target).ai;
    const bool hostile = spellIsHostileActorTarget(spell);
    const bool anyLivingCreature =
        (spell == 86u || spell == 80u) && !m::isWizardKind(recipient.kind);
    const bool isAllied =
        (recipient.owner == casterOwner) ||
        (recipient.owner >= 0 && recipient.owner < 8 &&
         c.world.relation[unsigned(casterOwner)][unsigned(recipient.owner)] != 0);
    // Exact Chaos.exe 0x0057b710 (CastSpell): friendly targeted spells (e.g.
    // Cure 41) target allied NPC armies (relation[casterOwner][owner] != 0), while under
    // originalRules hostile spells and Unsummon (60) accept any active target
    // actor at cast admission (0x0048c51f validates owner at ET 30 completion).
    const bool validTarget =
        anyLivingCreature ||
        (s.economy.originalRules && spell == 60u) ||
        (hostile ? (s.economy.originalRules || recipient.owner != casterOwner) : isAllied);
    const bool allowDeadOrDestroyedTarget =
        s.economy.originalRules &&
        (spell == 41u || spell == 60u || spell == 71u || spell == 74u ||
         spell == 80u || spell == 82u || spell == 85u || spell == 87u ||
         (spell == 89u && recipient.active) || spell == 90u);
    need((recipient.active || allowDeadOrDestroyedTarget) &&
             (recipient.health || allowDeadOrDestroyedTarget) &&
             (validTarget || (!recipient.active && allowDeadOrDestroyedTarget)),
         spell == 42 ? "Blood Lust needs a living ally"
                     : hostile ? "Hostile spell needs a living enemy"
                               : "Friendly spell needs a living ally");
    need(spell != 41 || (s.economy.originalRules ||
                         (!profile.native.types.at(recipient.type).isUndead &&
                          (recipient.health < recipient.maximumHealth ||
                           c.maintenance.at(target).status8d5 > 0 ||
                           c.maintenance.at(target).status114 > 0))),
         "Ally cannot be cured");
    need(spell != 42 || isCombatCreature(recipient.type), "Blood Lust targets a friendly creature");
    need(spell != 42 || s.economy.originalRules ||
             (!c.maintenance.at(target).timer94 && !hasPendingBloodLust(target)),
         "Ally already has Blood Lust");
  }
  if (s.economy.originalRules &&
      pe32DynamicEffectPoolUsed(s, c.native.tick, &c) >= 1875u) {
    // Exact Chaos.exe 0x0057b788..0x0057b7cc: CastSpell allocates from
    // EffectManager (0x49cdb0) BEFORE the mana check (0x57bc7b); when all
    // 1875 dynamic slots [125..1999] are full, Alloc runs pool-full eviction
    // and returns NULL, aborting CastSpell silently (no 0x3f3 sound). Return
    // without throwing so Runtime::command commits the pool-full eviction state.
    evictPe32EffectsOnPoolFull(c, profile, s);
    return;
  }
  if (s.economy.originalRules &&
      (s.admission.resource.at(actor) >> 8) < costs.at(spell)) {
    // Exact Chaos.exe 0x0057bc7b..0x0057bcf0: opcode-4 insufficient-mana rejection
    // runs BEFORE ground-coordinate validation and emits 3D sound 0x3f3 (1011) at
    // aim cell before aborting the cast.
    m::Cell failCell = aim;
    if (intent.target && target < c.world.creatures.size()) {
      const auto &tcr = c.world.creatures.at(target);
      if (tcr.ai.health) {
        failCell = {(tcr.finePosition.x + tcr.aimXY) / 32,
                    (tcr.finePosition.y + tcr.aimXY) / 32,
                    (tcr.finePosition.z + tcr.aimZ) / 16};
      }
    }
    recordSimulationCue(
        c, {0u, c.native.tick, SimulationCueKind::effectCue, 0x3f3u, actor,
            spell, failCell});
  }
  need(s.admission.resource.at(actor) >= costs.at(spell) * 256u, "Insufficient mana");
  if (effectiveGround || hasExplicitSummonAim) {
    const auto d = c.world.dimensions;
    need(aim.x >= 0 && aim.x < d.x && aim.y >= 0 && aim.y < d.y &&
             aim.z >= 0 && aim.z < d.z,
         "Ground spell aim out of bounds");
  }
  // Exact Chaos.exe 0x0053919a -> 0x0057b710 (CastSpell): human opcode-4 casts
  // never disengage an active melee fight or reset wizard behavior from 9 to 1.
  if (!s.economy.originalRules && caster.ai.engaged && !caster.ai.motion) {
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
  // Exact Chaos.exe 0x0057b710 / 0x0057c730: a human player wizard can cast
  // while walking (a.ai.motion != 0), while wearing self-forms (Scythian Bow,
  // Excalibur, Ornithopter; a.form != 0), while held/pushed by Gooey Blob /
  // Tornado (+0x71c/+0x723/+0xde3), or during melee knockback/reel/stun
  // (0x0057b710 never checks [caster+0xa0] mode or behavior == 8).
  const bool playerCastBlocked =
      !s.economy.originalRules &&
      (caster.mode != 0 || caster.ai.behavior == 8 || caster.blockDE3 != 0 ||
       caster.block71c != 0 || caster.block723 != 0);
  if (hasExplicitSummonAim && !s.economy.originalRules) {
    const unsigned spellRange =
        spell < s.spells.size() && s.spells[spell].range > 0
            ? unsigned(s.spells[spell].range)
            : 7u;
    need(summonCellInRange(caster.ai.position, aim, c.world.dimensions, spellRange),
         "Target out of range");
  } else if (effectiveGround) {
    const int r = s.spells.at(spell).range;
    if (r > 0 && !s.economy.originalRules) {
      const bool inGroundRange =
          unsigned(m::creatureDistance(caster.ai.position, aim,
                                       c.world.dimensions)) <=
          unsigned(r) * 2u;
      need(inGroundRange, "Target out of range");
    }
  } else if (!s.economy.originalRules) {
    need(inRange(actor, spell, target), "Target out of range");
  }
  need(!playerCastBlocked, "Wizard busy");
  need(!controller(actor).pendingCast.has_value(), "Already casting");
  // INTENTIONAL NATIVE FIX (RBF-08, see docs/retail-bug-fixes.md):
  // Pause-stacking spell burst guard — refuse duplicate casts of the same spell on
  // the exact same simulation tick (prevents stacking 10-15 Lightning casts while paused).
  if (controller(actor).lastCastTick.has_value() &&
      *controller(actor).lastCastTick == s.tick) {
    need(controller(actor).castSpellsThisTick.at(spell) == 0u,
         "Already cast this spell this tick");
  }
  // When interruptible cast windup is enabled, cleanly cancel active move orders
  // so the wizard finishes its current micro-step and commits the cast instead of
  // aborting windup; under authentic 0-windup PE32 rules (0x0057baea), the wizard
  // casts immediately without clobbering an active walk order.
  const bool hasWindup = spell < s.spellMeta.size() && s.spellMeta[spell].castWindup > 0;
  if (hasWindup) {
    auto &w = c.world.creatures.at(actor);
    if (w.ai.motion || w.ai.behavior == 2u || w.ai.engaged) {
      commands.clear(w);
      commands.reset(w);
    }
  }
  const auto before = s.casts;
  const unsigned manaBefore = s.admission.resource.at(actor);
  castSpell(actor, spell, target, aim);
  auto recordCastTick = [&]() {
    auto &ctrl = controller(actor);
    if (!ctrl.lastCastTick.has_value() || *ctrl.lastCastTick != s.tick) {
      ctrl.castSpellsThisTick.fill(0u);
      ctrl.lastCastTick = s.tick;
    }
    ctrl.castSpellsThisTick.at(spell) = 1u;
  };
  if (hasWindup) {
    need(controller(actor).pendingCast.has_value(), "Cast windup blocked");
    recordCastTick();
    return;
  }
  const bool spell62UnrefundedArcFail =
      s.economy.originalRules && spell == 62u && s.casts == before &&
      s.admission.resource.at(actor) < manaBefore;
  need(s.casts != before || spell62UnrefundedArcFail,
       summoning ? "Summon unavailable" : "Cast blocked");
  recordCastTick();
  // Always synchronize mixed World planner sources after any successful cast so
  // immediate kills (e.g. Lightning/Chain Lightning/Unsummon/Creature Explode
  // killing an enemy wizard or creature) never leave stale admitted leaves when
  // LiveSession::command validates the continuation.
  cs::updateNativeWorldPlannerSources(c);
}

void WizardFrame::runPreCreature() {
  need(s.tick != UINT32_MAX && s.tick + 1 == c.native.tick,
       "native wizard frame clock");
  s.tick = c.native.tick;
  const bool anyHuman =
      std::any_of(c.world.human.begin(), c.world.human.end(), [](bool h) { return h; });
  if (anyHuman && s.tick % 5 == 1)
    guardAllies();
  if (isManaBattle(profile.bytes) && s.tick % 20 == 1)
    contest(manaSite(c));
  advancePendingWizardCasts(
      c, profile,
      [&](unsigned actor, unsigned spell, unsigned target, m::Cell aim) {
        castSpellImmediate(actor, spell, target, aim);
        if (cs::isSummonSpell(spell) || spell == 52 || spell == 86 || spell == 54)
          cs::updateNativeWorldPlannerSources(c);
        // Restore any move/attack order held in [standLeg, resume] during interruptible castWindup.
        if (!s.spellMeta.empty() && actor < c.world.creatures.size() &&
            actor < c.execution.size()) {
          auto &w = c.world.creatures[actor];
          auto &exec = c.execution[actor];
          if (living(w) && !c.world.human.at(unsigned(w.ai.owner)) &&
              exec.queuedFlag == 0u &&
              (exec.orders.size() == 2u || exec.orders.size() == 1u)) {
            const auto saved = exec.orders.back();
            exec.orders.clear();
            exec.orderCursor.reset();
            exec.queuedCount = 0u;
            if (saved.kind == 2u && !(w.ai.position == saved.destination)) {
              commands.move(w, saved.destination);
            } else if (saved.kind == 3u && saved.target >= 0 &&
                       unsigned(saved.target) < c.world.creatures.size() &&
                       living(c.world.creatures[unsigned(saved.target)])) {
              commands.target(w, saved.target);
            }
          }
        }
      });
  for (auto &v : s.controllers) {
    auto &a = c.world.creatures.at(v.actor);
    if (!living(a)) {
      if (!s.mixed) {
        if (v.active)
          retire(v);
        cancelWizardStrategicDefense(c, v.actor);
      }
      v.pendingCast.reset();
      clearSelection(v);
      continue;
    }
    // Original-rules Place of Power mana pulses (Chaos.exe 0x00509fa4..0x0050a0da)
    // run per-creature via Creature::Update / maintainCreature (creature+0xfc gateFC
    // and creature+0x100 upkeepDeadline) in combat.cpp::f.maintenance.upkeep.
    // Non-powerPointsOnly sandbox producing controllers still pulse on ManaRecoveryDelay.
    if (!s.economy.originalRules) {
      const unsigned regenPeriod = s.regenerationPeriod;
      const unsigned regenRate = s.regenerationRate;
      const unsigned producers = ownerManaProducers(a.ai.owner);
      if (regenPeriod > 0u && (s.tick % regenPeriod == 0u) && producers &&
          regenRate > 0u) {
        unsigned regenFixed = regenRate * producers * 256u;
        const int regenPct = profile.aiDecisionProfile.difficulty.enemyManaRegenPct;
        if (isEnemyAiOwner(a.ai.owner) && regenPct != 100) {
          regenFixed = unsigned(std::max(1, game::scaleByPercent(int(regenFixed), regenPct)));
        }
        mana(v.actor, regenFixed);
        increment(s.regeneration);
      }
    } else if (!profile.powerPointsOnly) {
      const unsigned regenPeriod = s.economy.manaRecoveryDelay;
      if (s.tick > 1u && ((s.tick - 1u) % (regenPeriod + 1u) == 0u)) {
        unsigned sandboxProducers = 0u;
        for (const auto &other : s.controllers) {
          if (other.producing && living(c.world.creatures.at(other.actor)) &&
              c.world.creatures.at(other.actor).ai.owner == a.ai.owner)
            ++sandboxProducers;
        }
        if (sandboxProducers > 0u && s.economy.manaRecovery > 0u) {
          mana(v.actor,
               sandboxProducers * game::pe32PowerPointPulseFp8(profile.pe32ManaSystemRules));
          increment(s.regeneration);
          ++s.economy.powerPointTicks;
        }
      }
    }
    if (s.mixed || (a.ai.owner >= 0 && unsigned(a.ai.owner) < c.world.human.size() &&
                    c.world.human[unsigned(a.ai.owner)]))
      continue;
    if (v.active && s.tick >= v.active->expires)
      retire(v);
    maintainWizardStrategicDefense(v);
    if (!v.active && s.tick >= v.nextThink) {
      int budget = int(s.planningAllocation);
      select(v, budget);
    }
    if (v.active && !execute(v)) {
      retire(v);
      v.nextThink = s.tick + aiThinkDelay(c.world.creatures.at(v.actor).ai.owner);
    }
  }
  if (s.strategic.enabled || !s.strategic.items.empty())
    advanceStrategicWorldAndWizards(c, profile, commands, fx);
  advancePreCreatureWizardEffects(c, profile, commands, fx);
  if (s.mixed)
    runMixed();
  s.pe32Brain1Bootstrap = false;
}

void WizardFrame::runPostCreatureSpells(
    const std::function<void(unsigned)> &stepProjectilesAtSlot) {
  // Exact PE32 brain1 arrival cast hook: when a wizard steps onto its 0x0042ED60
  // cast stand on this tick, fire execute(v) before the next tick's route step can
  // carry the wizard away from p.stand.
  if (!s.spellMeta.empty()) {
    for (auto &v : s.controllers) {
      if (v.active && !v.active->issued && !v.executionComplete &&
          !v.pendingCast && s.tick < v.active->expires &&
          v.actor < c.world.creatures.size()) {
        const auto &w = c.world.creatures[v.actor];
        if (living(w) && !c.world.human.at(unsigned(w.ai.owner)) &&
            w.ai.position == v.active->stand && !w.ai.motion &&
            w.ai.action != 2u) {
          v.executionComplete = !execute(v);
        }
      }
    }
  }
  for (std::size_t idx = 0u; idx < s.effects.size(); ++idx) {
    auto &e = s.effects[idx];
    if (e.active && !e.extended && e.spell == 41) {
      // Exact Chaos.exe 0x0048b552 -> 0x0048b689 -> 0x00494ab0(0x4d):
      // Cure ET 11 morphs IN-PLACE into ET 77 without relocating its EffectManager slot.
      cure(e);
    } else if (e.active && !e.extended && e.spell == 42) {
      bloodLust(e);
    }
  }
  const bool hasExtendedLoop =
      !s.spellMeta.empty() ||
      std::any_of(s.effects.begin(), s.effects.end(),
                  [](const auto &e) { return e.active && e.extended.has_value(); });
  if (!hasExtendedLoop &&
      std::any_of(s.effects.begin(), s.effects.end(),
                  [](const auto &e) { return e.active && !e.extended && e.spell == 73; }))
    projectiles();
  if (hasExtendedLoop) {
    // Only advance summonThrows before extended effects when an active castDelivery
    // occupies a higher slot (matching EffectManager slot order, e.g. s319 Pestilence
    // hitting a newly summoned Troll on the same tick) without disturbing arrow timing.
    if (s.economy.originalRules) {
      bool hasEarlierSummonBeforeCastDelivery = false;
      bool seenSummon = false;
      unsigned maxSummonAge = 0u;
      for (const auto &ef : s.effects) {
        if (!ef.active || !ef.extended)
          continue;
        if (ef.extended->kind == cs::NativeExtendedEffectKind::summonThrow) {
          seenSummon = true;
          maxSummonAge = std::max(maxSummonAge, ef.extended->pulseCounter);
        }
      }
      // Exact Chaos.exe EffectManager slot order: a Fire BlastWave cluster's ET 14
      // tiles allocate after any summonThrow (ET 6) that was already in flight when
      // Fire detonated, even if the synthetic single-slot Fire carrier reused a lower
      // slot in Native.
      if (seenSummon) {
        for (const auto &ef : s.effects) {
          if (!ef.active || !ef.extended)
            continue;
          if (ef.spell == 58u &&
              ef.extended->kind == cs::NativeExtendedEffectKind::persistentZone &&
              ef.extended->hopsRemaining == 64u &&
              maxSummonAge > ef.extended->appliedCount) {
            hasEarlierSummonBeforeCastDelivery = true;
            break;
          }
        }
      }
      if (hasEarlierSummonBeforeCastDelivery)
        advanceSummonThrows();
    }
    advanceExtendedWizardEffects(
        c, profile, commands, fx, stepProjectilesAtSlot,
        [this](unsigned slotIdx) {
          if (advanceSummonThrowAtSlot(slotIdx))
            cs::updateNativeWorldPlannerSources(c);
        },
        [this](unsigned slotIdx) { advanceWizardProjectileAtSlot(slotIdx); });
  }
}

void WizardFrame::runPostCreatureSummons() {
  if (!s.spellMeta.empty() ||
      std::any_of(s.effects.begin(), s.effects.end(),
                  [](const auto &e) { return e.active && e.extended.has_value(); })) {
    advanceExtendedTargetedBuffs(c, profile, commands, fx);
    advanceSummonThrows();
  }
}

void WizardFrame::run() {
  runPreCreature();
  runPostCreatureSpells();
  runPostCreatureSummons();
}

} // namespace detail

void castPlayerSpell(cs::Continuation &c, const Profile &p,
                     m::OwnedCreatureCommands &commands, const cs::NativeConsequences &fx,
                     const game::CreatureIntent &intent) {
  detail::WizardFrame(c, p, commands, fx).playerCast(intent);
}

void advanceWizardPreCreature(cs::Continuation &c, const Profile &p,
                              m::OwnedCreatureCommands &commands,
                              const cs::NativeConsequences &fx) {
  detail::WizardFrame(c, p, commands, fx).runPreCreature();
}

void advanceWizardPostCreatureSpells(
    cs::Continuation &c, const Profile &p,
    m::OwnedCreatureCommands &commands,
    const cs::NativeConsequences &fx,
    const std::function<void(unsigned)> &stepProjectilesAtSlot) {
  detail::WizardFrame(c, p, commands, fx).runPostCreatureSpells(stepProjectilesAtSlot);
}

void advanceWizardPostCreatureSummons(cs::Continuation &c, const Profile &p,
                                      m::OwnedCreatureCommands &commands,
                                      const cs::NativeConsequences &fx) {
  detail::WizardFrame(c, p, commands, fx).runPostCreatureSummons();
}

void advanceWizardWorld(cs::Continuation &c, const Profile &p,
                        m::OwnedCreatureCommands &commands,
                        const cs::NativeConsequences &fx) {
  detail::WizardFrame(c, p, commands, fx).run();
}

} // namespace mnm::encounter
