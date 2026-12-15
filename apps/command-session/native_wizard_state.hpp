#pragma once
#include "../../reconstruction/animation/controller.hpp"
#include "../../reconstruction/casting/admission.hpp"
#include "../../reconstruction/casting/cure_effect.hpp"
#include "../../reconstruction/casting/projectile.hpp"
#include "../../reconstruction/creature-ai/owner_planner.hpp"
#include "../../reconstruction/creature-ai/owner_brain_driver.hpp"
#include "../../reconstruction/creature-ai/wizard_projectile_task.hpp"
#include "../../reconstruction/rendering/effect_creature_collision.hpp"
namespace mnm::command_session {
enum NativeMixedEvaluator : unsigned {
  MixedFallback, MixedHostile, MixedCure, MixedSphere, MixedSummon,
  MixedEvaluatorCount
};
inline bool isOrdinaryCombatType(unsigned type) {
  switch (type) {
  case 1:  // Brownie
  case 2:  // Centaur
  case 3:  // Elf
  case 5:  // Hero
  case 7:  // Unicorn
  case 16: // Basilisk
  case 17: // Crocodile
  case 19: // Faun
  case 21: // Troll
    return true;
  default:
    return false;
  }
}
inline bool isSummonSpell(unsigned spell) {
  return isOrdinaryCombatType(spell);
}
inline bool isWizardSpell(unsigned spell) {
  return isSummonSpell(spell) || spell == 41 || spell == 42 || spell == 73;
}
struct NativeMixedTaskDriver {
  reconstruction::combat::OwnerBrainDriver driver;
  std::vector<unsigned> pendingRoots;
};
struct NativeWizardSpell {
  int magnitude = 0, duration = 0, range = 0, speed = 0;
};
struct NativeWizardPlan {
  unsigned spell = 0, target = 0, serial = 0, started = 0, expires = 0;
  reconstruction::combat::Cell stand, aim;
  float score = -1;
  bool issued = false;
  int summonWait = 0;
};
struct NativeWizardController {
  unsigned actor = 0, maximumMana = 0, cursor = 0, nextThink = 0;
  bool producing = false;
  std::array<bool, 104> learned{};
  reconstruction::combat::OwnerTaskSelection selection;
  std::optional<NativeWizardPlan> candidate, best, active;
  bool executionComplete = false;
};
struct NativeWizardEffect {
  bool active = false;
  unsigned generation = 0, spell = 0, animationAsset = 0, animationSequence = 0;
  reconstruction::casting::CureEffect cure;
  reconstruction::casting::ProjectileEffect projectile;
  reconstruction::EffectPlacementRecord placement;
  reconstruction::EffectCreatureTransitionState movement;
  reconstruction::AnimationControllerState animation;
};
struct NativeWizardState {
  // In the mixed bank this still counts wizard installations. The ordinary
  // planner's nextSerial provides the shared task identity sequence.
  unsigned tick = 0, nextSerial = 1, casts = 0, heals = 0, impacts = 0,
           summons = 0, retirements = 0, decisions = 0, manaUses = 0,
           regeneration = 0, refusedCasts = 0, bounces = 0, expirations = 0;
  unsigned planningAllocation = 4, regenerationRate = 1,
           regenerationPeriod = 20, effectCapacity = 16;
  std::vector<NativeWizardController> controllers;
  std::vector<NativeWizardSpell> spells;
  reconstruction::casting::CastAdmissionState admission;
  reconstruction::combat::RandomState random;
  std::vector<NativeWizardEffect> effects;
  std::vector<std::uint8_t> usedSummonSlots = std::vector<std::uint8_t>(8, 0);
  unsigned cureAsset = 0, cureSequence = 0, projectileAsset = 0,
           projectileSequence = 0, bloodLustAsset = 0, bloodLustSequence = 0;
  std::optional<NativeMixedTaskDriver> mixed;
  // Transient profile-only flag (not persisted in CMD1): when true on the
  // runtime's immutable initial continuation, worldSummonGenerations slots act
  // as a shared multi-species dynamic summon pool rather than fixed per-species
  // pre-allocated slots.
  bool dynamicSummonPool = false;
};
} // namespace mnm::command_session
