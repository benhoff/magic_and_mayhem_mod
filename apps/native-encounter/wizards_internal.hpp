#pragma once
#include "wizards.hpp"
#include "encounter_projectiles.hpp"
#include "../command-session/native_geometry.hpp"
#include "../../reconstruction/casting/admission.hpp"
#include <array>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <vector>

namespace mnm::encounter::detail {

namespace m = cs::model;
namespace r = reconstruction;
namespace cast = reconstruction::casting;

inline void need(bool b, const char *why) {
  if (!b)
    throw std::invalid_argument(why);
}

inline unsigned increment(unsigned &n) {
  need(n != UINT32_MAX, "wizard counter exhausted");
  return ++n;
}

inline int wrap(int n, int period) {
  n %= period;
  return n < 0 ? n + period : n;
}

inline bool living(const m::AutonomousCreature &a) {
  return a.ai.active && a.ai.health;
}

class WizardFrame {
  cs::Continuation &c;
  const Profile &profile;
  m::OwnedCreatureCommands &commands;
  const cs::NativeConsequences &fx;
  cs::NativeWizardState &s;
  cs::NativeCreatureGeometry geometry;
  std::vector<unsigned> costs;
  int brain1UnitsLeft = 7;

  std::vector<assets::AnimationRecord> sequence(unsigned asset,
                                                unsigned index) const;
  void startAnimation(cs::NativeWizardEffect &e, unsigned asset,
                      unsigned index);
  int animate(cs::NativeWizardEffect &e);
  cs::NativeWizardController &controller(unsigned actor);
  bool isEnemyAiOwner(int owner) const;
  unsigned aiThinkDelay(int owner) const;
  void mana(unsigned actor, unsigned delta);
  bool produces(const cs::NativeWizardController &v) const;
  void guardAllies();
  void contest(const ManaSite &site);
  unsigned ownerManaProducers(int owner) const;
  int wait(unsigned actor, unsigned spell, unsigned count);
  void useMana(unsigned actor);
  unsigned distance(unsigned a, unsigned b) const;
  bool inRange(unsigned actor, unsigned spell, unsigned target) const;
  int prepare(unsigned actor, unsigned spell, unsigned target);

  static bool summonCellInRange(m::Cell a, m::Cell b, m::Extent dims,
                                unsigned rangeTiles);
  std::optional<m::Cell> summonPoint(unsigned actor, const m::AutonomousCreature &probe,
                                     std::optional<m::Cell> preferredAim = std::nullopt,
                                     unsigned maxRange = 7u);
  bool summon(unsigned actor, unsigned spell, m::Cell aim, bool explicitTarget = false);
  static void setSummonThrowPlacement(const cs::Continuation &c,
                                      cs::NativeWizardEffect &e,
                                      int fx, int fy, int fz);
  static std::array<int, 3> evaluateSummonArcFine(const m::Cell &origin,
                                                  const m::Cell &aim,
                                                  m::Extent dims,
                                                  double t);
  std::optional<m::Cell> resolveSummonDestination(unsigned actor, unsigned spell,
                                                  m::Cell aim);
  bool launchSummonThrow(unsigned actor, unsigned spell, m::Cell aim,
                         std::optional<m::Cell> aimFineOverride = std::nullopt);
  bool advanceSummonThrowAtSlot(unsigned slotIdx);
  void advanceSummonThrows();

  void launch(cs::NativeWizardEffect &e, const cast::CastEffectDescriptor &d);
  bool clearShot(unsigned source, unsigned target);
  void createEffect(unsigned slot, unsigned type,
                    const cast::CastEffectDescriptor &d);
  void orientAndAnimateWizardCast(unsigned actor, m::Cell aim);
  bool checkImmediateCastAdmissibility(unsigned actor, unsigned spell,
                                       unsigned target, bool hasActorTarget) const;
  cast::CastDescriptor buildImmediateCastDescriptor(
      unsigned actor, unsigned spell, unsigned target, m::Cell aim,
      bool hasActorTarget,
      std::optional<m::Cell> aimFineOverride = std::nullopt) const;
  bool checkImmediateCastPath(
      unsigned actor, unsigned spell, unsigned target, m::Cell aim,
      bool isGround, bool isSummon, bool isThrowArcSpell,
      std::optional<m::Cell> aimFineOverride = std::nullopt) const;
  void deliverImmediateCastSecondary(unsigned actor, unsigned spell, unsigned target,
                                     m::Cell aim, bool isSummon, bool isSpecialSummon,
                                     unsigned slot, unsigned type,
                                     const cast::CastEffectDescriptor &effect,
                                     std::optional<m::Cell> aimFineOverride = std::nullopt);
  void relocateWizardForTeleport(unsigned actor, unsigned spell,
                                 m::AutonomousCreature &a, m::Cell dest);
  void applyImmediateCastAreaEffect(unsigned actor, unsigned spell,
                                    m::AutonomousCreature &victim);
  void propagateImmediateCastObservation(unsigned actor, unsigned spell,
                                         unsigned target, m::Cell aim);
  void castSpellImmediate(unsigned actor, unsigned spell, unsigned target,
                          m::Cell aim,
                          std::optional<m::Cell> aimFineOverride = std::nullopt);
  void castSpell(unsigned actor, unsigned spell, unsigned target, m::Cell aim,
                 std::optional<m::Cell> aimFineOverride = std::nullopt);

  int measureSpellAnimationFrames(unsigned asset, unsigned seq,
                                  const char *label) const;
  void installSelectedPlan(cs::NativeWizardController &v,
                           cs::NativeWizardPlan p, int life, float score,
                           bool weighted);
  void finishWizardSelection(cs::NativeWizardController &v);
  void competeWithStrategicDefense(cs::NativeWizardController &v,
                                   std::optional<cs::NativeWizardPlan> &chosen);
  int computeFullTacticalPlanLifetime(const cs::NativeWizardController &v,
                                      const cs::NativeWizardPlan &p);
  void queueStandWalkAndResume(cs::NativeWizardController &v,
                               const cs::NativeWizardPlan &p, int &life);
  void selectFullTacticalWizardPlan(cs::NativeWizardController &v, int &budget);
  std::optional<cs::NativeWizardPlan> evaluateLegacyDynamicSummon(
      const cs::NativeWizardController &v, const m::AutonomousCreature &wizard,
      cs::NativeWizardPlan base);
  std::optional<cs::NativeWizardPlan> evaluateLegacyClassicSummon(
      const m::AutonomousCreature &wizard, cs::NativeWizardPlan base,
      bool canFaun, int ready, int faunReady) const;
  std::optional<float> evaluateLegacyWizardCandidate(
      cs::NativeWizardController &v, unsigned family, int &remaining);
  int computeLegacyPlanLifetime(const cs::NativeWizardPlan &p);
  void select(cs::NativeWizardController &v, int &budget);
  bool execute(cs::NativeWizardController &v);
  void retire(cs::NativeWizardController &v);
  void clearSelection(cs::NativeWizardController &v);
  void maintainWizardStrategicDefense(cs::NativeWizardController &v);
  void tickWizardScriptedActions(cs::NativeWizardController &v);
  void cleanupMixedWizards();
  void planMixedWizard(unsigned actor, int &budget);
  std::vector<unsigned> mixedWizardTasks() const;
  void executeMixedWizard(unsigned serial, int &budget);
  void runMixed();

  bool hasPendingBloodLust(unsigned target) const;
  void bloodLust(cs::NativeWizardEffect &e);
  void cure(cs::NativeWizardEffect &e);
  void projectiles();
  void advanceWizardProjectileAtSlot(unsigned slotIdx);

public:
  WizardFrame(cs::Continuation &state, const Profile &p,
              m::OwnedCreatureCommands &cmd,
              const cs::NativeConsequences &effects);
  void playerCast(const game::CreatureIntent &intent);
  void runPreCreature();
  void runPostCreatureSpells(
      const std::function<void(unsigned)> &stepProjectilesAtSlot = {});
  void runPostCreatureSummons();
  void run();
};

} // namespace mnm::encounter::detail

namespace mnm::encounter {
void advanceExtendedTargetedBuffs(cs::Continuation &, const Profile &,
                                  cs::model::OwnedCreatureCommands &,
                                  const cs::NativeConsequences &);
} // namespace mnm::encounter
