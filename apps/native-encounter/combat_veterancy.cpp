#include "combat_internal.hpp"
#include "../../game/simulation/pe32_doors_traps.hpp"
#include "../../game/simulation/pe32_spell_parity.hpp"
#include <algorithm>

namespace mnm::encounter::combat_detail {

void applyPe32CreatureRankPromotion(cs::Continuation &c, const Profile &p,
                                    unsigned slot, unsigned oldRank, unsigned newRank) {
  if (newRank <= oldRank || slot >= c.world.creatures.size())
    return;
  auto &a = c.world.creatures[slot];
  if (!a.ai.active || !a.ai.health || !isCombatCreature(a.ai.type))
    return;
  unsigned baseMaxHp = a.ai.maximumHealth;
  if (const auto spIt = p.dynamicSpecies.find(a.ai.type); spIt != p.dynamicSpecies.end())
    baseMaxHp = spIt->second.maximumHealth;
  const unsigned baseMr =
      a.ai.type < p.native.types.size() ? p.native.types[a.ai.type].magicResist : 0u;
  const unsigned baseIntel =
      a.ai.type < p.native.types.size()
          ? p.native.types[a.ai.type].intelligence
          : unsigned(std::max(0, a.intelligence));
  // Exact Chaos.exe 0x00514e9a..0x00515087: promote stage by stage (0->1 Lord +50%, 1->2 King +100%).
  for (unsigned r = oldRank + 1u; r <= std::min(newRank, 2u); ++r) {
    const unsigned newMaxHp = unsigned(std::max<std::int32_t>(
        1, game::pe32ApplyCreatureRankBooster(int(baseMaxHp), r, p.pe32ManaSystemRules)));
    const unsigned boostedHp = unsigned(std::max<std::int32_t>(
        1, game::pe32ApplyCreatureRankBooster(int(a.ai.health), r, p.pe32ManaSystemRules)));
    a.ai.maximumHealth = newMaxHp;
    a.ai.health = std::min(newMaxHp, boostedHp);
    if (baseIntel > 0u || a.intelligence > 0) {
      const unsigned newMaxIntel = unsigned(std::max<std::int32_t>(
          0, game::pe32ApplyCreatureRankBooster(int(baseIntel), r, p.pe32ManaSystemRules)));
      const unsigned curIntel =
          a.intelligence > 0 ? unsigned(a.intelligence) : baseIntel;
      const unsigned boostedIntel = unsigned(std::max<std::int32_t>(
          0, game::pe32ApplyCreatureRankBooster(int(curIntel), r, p.pe32ManaSystemRules)));
      a.intelligence = std::int32_t(std::min(newMaxIntel, boostedIntel));
    }
    if (8u + (slot + 1u) * healthWords * 4u <= c.backend.size())
      put(c.backend, 8u + slot * healthWords * 4u, a.ai.health);
    if (slot < c.execution.size()) {
      const unsigned newMaxMr = unsigned(std::max<std::int32_t>(
          0, game::pe32ApplyCreatureRankBooster(int(baseMr), r, p.pe32ManaSystemRules)));
      const unsigned curMr =
          c.execution[slot].power84 > 0u ? c.execution[slot].power84 : baseMr;
      const unsigned boostedMr = unsigned(std::max<std::int32_t>(
          0, game::pe32ApplyCreatureRankBooster(int(curMr), r, p.pe32ManaSystemRules)));
      c.execution[slot].power84 = std::min(newMaxMr, boostedMr);
      c.execution[slot].dirtyValue = 1u;
    }
  }
  if (slot < c.execution.size())
    c.execution[slot].bonusMode124 = std::min(newRank, 2u);
}

} // namespace mnm::encounter::combat_detail

namespace mnm::encounter {
using namespace combat_detail;

void resetVeterancy(cs::Continuation &c, unsigned slot) {
  const auto at = xpOffset(c, slot);
  put(c.backend, at, c.generations.at(slot));
  put(c.backend, at + 4, 0);
}
void resetCombatSlot(cs::Continuation &c, unsigned slot, unsigned maxHealth) {
  const auto base = 8 + slot * healthWords * 4;
  for (unsigned w = 0; w < healthWords; ++w)
    put(c.backend, base + w * 4, 0u);
  put(c.backend, base, maxHealth);
  put(c.backend, base + 4, 14u);
  put(c.backend, base + 16, 255u);
  if (c.native.wizards) {
    c.native.wizards->subvertedOwners.erase(slot);
    c.native.wizards->activeArtifacts.erase(slot);
    c.native.wizards->glassesSavedRange.erase(slot);
  }
  if (c.backend.size() >= 8 && std::equal(c.backend.begin(), c.backend.begin() + 8, "MNMECB02"))
    resetVeterancy(c, slot);
}
void refreshPe32CreatureValuation(cs::Continuation &c, const Profile &profile,
                                  unsigned slot) {
  if (slot >= c.world.creatures.size() || slot >= c.execution.size())
    return;
  auto &a = c.world.creatures[slot];
  if (a.ai.type >= profile.native.types.size())
    return;
  auto &e = c.execution[slot];
  e.dirtyValue = 1u;
  auto valuation = profile.native.valuation;
  const bool defaultValuation =
      std::none_of(valuation.configured.begin(), valuation.configured.end(),
                   [](bool v) { return v; }) &&
      valuation.statusBonus[0] == 0 && valuation.statusBonus[1] == 0 &&
      valuation.factor5c5 == 0 && valuation.factor5a9 == 0;
  if (defaultValuation && c.native.wizards) {
    const auto &type = profile.native.types.at(a.ai.type);
    for (unsigned i = 0u; i < 28u && i < profile.native.types.size(); ++i)
      valuation.configured[i] = profile.native.types[i].isUndead;
    valuation.response = type.lrc;
    valuation.statusBonus = {50, 100};
    // Exact Chaos.exe 0x005245da & 0x00524700:
    //   animationKind == 1 adds SPELL[83].Damage (0x6bfd88) to HTH values;
    //   animationKind == 2 adds SPELL[98].Damage (0x6c27c7) to LRC values.
    if (c.native.wizards->spellMeta.size() > 83u)
      valuation.hthBonus = std::max(0, c.native.wizards->spellMeta[83].damage);
    if (c.native.wizards->spellMeta.size() > 98u)
      valuation.responseBonus = std::max(0, c.native.wizards->spellMeta[98].damage);
    // Exact Chaos.exe 0x00504bf5 / 0x00524862: CreatureDef+0x5c5 is Bravery (not MagicResist).
    valuation.factor5c5 = int(a.ai.bravery);
    valuation.factor5a9 = int(type.burnTime);
    valuation.factor5ad =
        type.burnDamage > 0u ? int(type.burnDamage) : int(type.routeFlagPenalty);
    valuation.factor589 = type.routeCostFactor;
    if (const auto ovIt = c.native.actorMotionOverrides.find(slot);
        ovIt != c.native.actorMotionOverrides.end() && ovIt->second.routeCostFactor > 0) {
      valuation.factor589 = ovIt->second.routeCostFactor;
    }
  } else if (c.native.regionalDanger) {
    const auto &type = profile.native.types.at(a.ai.type);
    valuation.factor589 = type.routeCostFactor;
    if (const auto ovIt = c.native.actorMotionOverrides.find(slot);
        ovIt != c.native.actorMotionOverrides.end() && ovIt->second.routeCostFactor > 0) {
      valuation.factor589 = ovIt->second.routeCostFactor;
    }
    valuation.factor5ad = type.routeFlagPenalty;
  }
  cs::model::updateCreatureValue(a, e, valuation);
}
void initializeVeterancy(cs::Continuation &c) {
  checkBackend(c, false);
  std::vector<ActiveArtifactPickup> preserved;
  std::uint64_t nextId = 1u;
  const bool hadPickups = loadPickupsFromBackend(c, preserved, nextId);
  std::copy_n("MNMECB02", 8, c.backend.begin());
  c.backend.resize(xpOffset(c, unsigned(c.world.creatures.size())));
  for (unsigned i = 0; i < c.world.creatures.size(); ++i)
    resetVeterancy(c, i);
  if (hadPickups && (!preserved.empty() || nextId > 1u))
    savePickupsToBackend(c, preserved, nextId);
}
std::optional<Veterancy> veterancy(const cs::Continuation &c, game::Handle id) {
  if (id.slot >= c.generations.size() || c.generations[id.slot] != id.generation ||
      !isCombatCreature(c.world.creatures.at(id.slot).ai.type) || !isVeterancyBackend(c))
    return {};
  checkBackend(c, true);
  const auto xp = get(c.backend, xpOffset(c, id.slot) + 4);
  // Short-battle distinctions only. Never set the original Lord/King bonus mode.
  constexpr unsigned thresholds[] = {20, 50, 100};
  unsigned rank = 0;
  while (rank < std::size(thresholds) && xp >= thresholds[rank])
    ++rank;
  return Veterancy{xp, rank, rank == std::size(thresholds) ? 0u : thresholds[rank]};
}
unsigned pe32CreatureRank(const cs::Continuation &c, const Profile &p, game::Handle id) {
  if (id.slot >= c.generations.size() || c.generations[id.slot] != id.generation ||
      !isVeterancyBackend(c))
    return 0u;
  const auto &actor = c.world.creatures.at(id.slot);
  if (!actor.ai.active || !actor.ai.health || !game::pe32IsRankEligibleSpecies(actor.ai.type) ||
      actor.ai.type >= p.pe32SpeciesRankThresholds.size())
    return 0u;
  const auto &th = p.pe32SpeciesRankThresholds[actor.ai.type];
  if (th.lordXp <= 0)
    return 0u;
  checkBackend(c, true);
  const auto xp = static_cast<std::int32_t>(
      std::min<unsigned>(get(c.backend, xpOffset(c, id.slot) + 4), 0x7fffffffu));
  unsigned rank = game::pe32PromoteCreatureRank(
      0u, xp, th.lordXp, th.kingXp, /*speciesKingAlreadyExists=*/false, actor.ai.type, true);
  if (rank == 1u && th.kingXp > 0 && xp > th.kingXp) {
    // Unique King per species guard (0x006def78): if a living creature of this species
    // already holds promoted King rank (bonusMode124 == 2), honor that King exclusively;
    // otherwise fall back to the earliest living creature exceeding kingXp.
    std::optional<unsigned> explicitKingSlot;
    for (unsigned i = 0; i < c.world.creatures.size(); ++i) {
      const auto &other = c.world.creatures[i];
      if (!other.ai.active || !other.ai.health || other.ai.type != actor.ai.type)
        continue;
      if (i < c.execution.size() && c.execution[i].bonusMode124 == 2u) {
        explicitKingSlot = i;
        break;
      }
    }
    bool earlierKing = false;
    if (explicitKingSlot.has_value()) {
      earlierKing = (*explicitKingSlot != id.slot);
    } else {
      for (unsigned i = 0; i < id.slot; ++i) {
        const auto &other = c.world.creatures[i];
        if (!other.ai.active || !other.ai.health || other.ai.type != actor.ai.type)
          continue;
        const auto otherXp = static_cast<std::int32_t>(
            std::min<unsigned>(get(c.backend, xpOffset(c, i) + 4), 0x7fffffffu));
        if (otherXp > th.kingXp) {
          earlierKing = true;
          break;
        }
      }
    }
    rank = game::pe32PromoteCreatureRank(1u, xp, th.lordXp, th.kingXp, earlierKing,
                                         actor.ai.type, true);
  }
  return rank;
}
std::optional<unsigned> promoteNextKingForSpecies(cs::Continuation &c, const Profile &p,
                                                  unsigned species,
                                                  unsigned excludedSlot) {
  // Exact Chaos.exe 0x0052ae60 (CreatureManager::PromoteNextKingOnKingDeath):
  // Find the living creature of `species` with the strictly highest XP and, if it
  // exceeds kingXp, promote it to King (applying the HP/MR boost & bonusMode124 = 2).
  if (!isVeterancyBackend(c) || !game::pe32IsRankEligibleSpecies(species) ||
      species >= p.pe32SpeciesRankThresholds.size()) {
    return std::nullopt;
  }
  const auto &th = p.pe32SpeciesRankThresholds[species];
  if (th.lordXp <= 0 || th.kingXp <= 0)
    return std::nullopt;
  checkBackend(c, true);
  for (unsigned i = 0; i < c.world.creatures.size(); ++i) {
    if (i == excludedSlot)
      continue;
    const auto &other = c.world.creatures[i];
    if (other.ai.active && other.ai.health && other.ai.type == species &&
        i < c.execution.size() && c.execution[i].bonusMode124 == 2u) {
      return std::nullopt;
    }
  }
  std::int32_t bestXp = 0;
  std::optional<unsigned> chosenSlot;
  for (unsigned i = 0; i < c.world.creatures.size(); ++i) {
    const bool isDyingKing = (i == excludedSlot);
    if (isDyingKing && !p.strictPe32KingDeathSuccession)
      continue;
    const auto &other = c.world.creatures[i];
    if (!isDyingKing && (!other.ai.active || !other.ai.health))
      continue;
    if (other.ai.type != species)
      continue;
    const auto otherXp = static_cast<std::int32_t>(
        std::min<unsigned>(get(c.backend, xpOffset(c, i) + 4), 0x7fffffffu));
    if (bestXp < otherXp) {
      bestXp = otherXp;
      chosenSlot = i;
    }
  }
  if (!chosenSlot || *chosenSlot == excludedSlot || bestXp <= th.kingXp)
    return std::nullopt;
  const unsigned oldRank =
      (*chosenSlot < c.execution.size() && c.execution[*chosenSlot].bonusMode124 < 2u)
          ? c.execution[*chosenSlot].bonusMode124
          : 0u;
  applyPe32CreatureRankPromotion(c, p, *chosenSlot, oldRank, 2u);
  return chosenSlot;
}
bool grantPe32TrapPromotion(cs::Continuation &c, const Profile &p, game::Handle id,
                            game::Pe32TrapPromotion mode) {
  if (mode == game::Pe32TrapPromotion::Common || id.slot >= c.generations.size() ||
      c.generations[id.slot] != id.generation) {
    return false;
  }
  const auto &actor = c.world.creatures.at(id.slot);
  if (!actor.ai.active || !actor.ai.health || !isCombatCreature(actor.ai.type) ||
      !game::pe32IsRankEligibleSpecies(actor.ai.type) ||
      actor.ai.type >= p.pe32SpeciesRankThresholds.size()) {
    return false;
  }
  const auto &th = p.pe32SpeciesRankThresholds[actor.ai.type];
  if (th.lordXp <= 0)
    return false;
  if (!isVeterancyBackend(c))
    initializeVeterancy(c);
  checkBackend(c, true);
  const std::int32_t currentRank = static_cast<std::int32_t>(pe32CreatureRank(c, p, id));
  const auto grants = game::pe32TrapPromotionXpGrants(
      static_cast<std::int32_t>(actor.ai.type), currentRank, mode, th.lordXp, th.kingXp);
  if (grants.empty())
    return false;
  const auto at = xpOffset(c, id.slot) + 4;
  unsigned xp = get(c.backend, at);
  for (std::int32_t delta : grants) {
    if (delta <= 0)
      continue;
    const unsigned add = static_cast<unsigned>(delta);
    xp = (add > 0xffffffffu - xp) ? 0xffffffffu : (xp + add);
  }
  put(c.backend, at, xp);
  const unsigned newRank = pe32CreatureRank(c, p, id);
  if (newRank > static_cast<unsigned>(currentRank))
    applyPe32CreatureRankPromotion(c, p, id.slot, static_cast<unsigned>(currentRank), newRank);
  return true;
}
Statistics statistics(const cs::Continuation &c) {
  Statistics s;
  unsigned *out[] = {&s.hits,       &s.damage, &s.stuns,
                     &s.knockbacks, &s.deaths, &s.cues};
  for (unsigned i = 0; i < 6; ++i)
    *out[i] = get(c.backend, statsOffset(c) + 4 * i);
  return s;
}
} // namespace mnm::encounter
