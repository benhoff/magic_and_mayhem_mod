#pragma once

#include "owner_planner_features.hpp"
#include "wizard_spell_control.hpp"

#include <cstddef>

namespace mnm::reconstruction::combat {

inline constexpr std::size_t ownerTask6SpellCount = 104;
inline constexpr std::size_t ownerTask6SpellWeightCount = 18;

struct OwnerTask6Spell {
  unsigned cost = 0;
  std::array<int, ownerTask6SpellWeightCount> weights{};
};

struct OwnerTask6PowerObservation {
  int owner = -1;
  bool seen = false;
};

// Spell observations and point ownership are from the singleton source's
// owner column. Actual mana producers retain their logical owner.
struct OwnerTask6FeatureWorld {
  int manaRate = 0, manaPeriod = 0;
  std::vector<WizardManaProducer> producers;
  std::vector<OwnerTask6PowerObservation> points;
  std::array<OwnerTask6Spell, ownerTask6SpellCount> spells{};
};

struct OwnerTask6ResourceActor {
  WizardMana mana;
  std::uint32_t observedMana = 0;
  int health = 0, maximumHealth = 0;
  bool castingBlocked = false;
  std::array<bool, ownerTask6SpellCount> knownSpells{};
};

struct OwnerTask6FeatureActor {
  const OwnerPlannerActor &stats;
  const OwnerTask6ResourceActor &resources;
};

// One active source actor and an ordered group of active target leaves. All
// observations are frozen for the supplied candidate lifetime.
std::array<int, 67> hostileTask6FeaturePrefix(
    OwnerTask6FeatureActor source, const std::vector<OwnerTask6FeatureActor> &targets,
    Extent dimensions, int lifetime, const OwnerTask6FeatureWorld &world);

// Multi-member friendly source group and optional enemy target group (empty
// targets leave enemy features >= 59 at zero for non-hostile campaign tasks).
std::array<int, 67> hostileTaskGroupFeaturePrefix(
    const std::vector<OwnerTask6FeatureActor> &sources,
    const std::vector<OwnerTask6FeatureActor> &targets,
    Extent dimensions, int lifetime, const OwnerTask6FeatureWorld &world);

} // namespace mnm::reconstruction::combat
