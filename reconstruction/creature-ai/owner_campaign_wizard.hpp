#pragma once

#include "owner_campaign_tasks.hpp"
#include "wizard_projectile_task.hpp"

#include <initializer_list>
#include <memory>

namespace mnm::reconstruction::combat {

struct CampaignWizardActor {
  Cell position{}, finePosition{}, launchOffset{};
  int centerOffset = 0, height = 0;
  int health = 0, recentDamage = 0, action = 0, motionSpeed = 0;
  unsigned kind = 0, owner = 0;
  bool treatmentBlocked = false, treatmentExcluded = false;
  bool curePriority = false, curePrioritySuppressed = false;
  bool alternateAllyList = false, defended = false, specialDefense = false;
};

struct CampaignWizardScan {
  bool eligible = false;
  CampaignTaskId caster = 0;
  int wait = 0, deadline = 0;
  CampaignTaskId list = 0, cursor = 0;
};

struct CampaignCureEvaluator {
  static constexpr unsigned kind = 21;
  CampaignWizardScan scan;
  std::optional<CampaignTaskId> candidate, winner;
  WizardTargetTask execution;
};

struct CampaignSphereCandidate {
  CampaignTaskId target = 0;
  Cell stand{};
  int travel = 0;
};

struct CampaignSphereEvaluator {
  static constexpr unsigned kind = 38;
  CampaignWizardScan scan;
  CampaignTaskId opponentContext = 0, opponentList = 0;
  std::optional<CampaignSphereCandidate> candidate, winner;
  bool advance = false, resetStandSearch = false;
  int standGrant = 0;
  WizardProjectileTask execution{{73, 0, 0, false}, {}, {}};
};

struct CampaignWizardPreparationServices {
  Extent dimensions;
  // Observed knowledge and stock wait are distinct. INT_MAX is an observed refusal.
  std::function<std::optional<int>(CampaignTaskId source, unsigned spell)> availability;
  std::function<CampaignWizardActor(CampaignTaskId)> actor;
  std::function<CampaignTaskId(unsigned owner, bool alternate)> allies;
  unsigned observerOwner = 0;
  std::function<CampaignTaskId(unsigned casterOwner, Cell, unsigned observerOwner)> opponentsNear;
  std::function<int(CampaignTaskId list)> count;
  std::function<CampaignTaskId(CampaignTaskId list)> begin;
  std::function<CampaignTaskId(unsigned owner)> opponentContext;
  std::function<CampaignTaskId(CampaignTaskId context)> opponentList;
  std::function<int(int tick, unsigned kind, CampaignTaskId source)> deadline;
};

enum class CampaignWizardFeatureSource { caster, target, opponentContext, opponentList, alliedList };
struct CampaignWizardFeatureSubject {
  CampaignWizardFeatureSource source;
  CampaignTaskId id;
  bool flag = false;
};

struct CampaignWizardScore {
  float value = 0, input = 0;
};

struct CampaignWizardCandidateServices {
  Extent dimensions;
  std::function<CampaignWizardActor(CampaignTaskId)> actor;
  std::function<std::optional<CampaignTaskId>(CampaignTaskId list, CampaignTaskId &cursor)> next;
  std::function<int(CampaignTaskId)> maximumHealth;
  std::function<CampaignTaskId(CampaignWizardFeatureSubject)> featureList;
  std::function<int(CampaignTaskId)> count;
  // Ordered feature IDs have weight 1 in these two evaluators.
  std::function<void(CampaignWizardFeatureSubject, CampaignWizardFeatureSubject,
                     std::initializer_list<int>, CampaignWizardScore &)> features;
  std::function<void(int input, float weight, CampaignWizardScore &)> addScore;
  std::function<float(CampaignTaskId caster, unsigned spell, unsigned count,
                      CampaignWizardScore)> finalScore;
};

struct CampaignCureCandidateServices {
  CampaignWizardCandidateServices common;
  std::uint32_t healing = 0;
  std::function<bool(CampaignTaskId caster, Cell from, CampaignTaskId target)> canCast;
};

struct CampaignWizardBudget {
  int limit = 0, started = 0, count = 0;
};

struct CampaignSphereStand {
  Cell position{};
  int travel = 0;
  // The original consumes a temporary descriptor flag whose producer is unresolved.
  bool targetFeatureFlag = false;
};

enum class CampaignSphereMotionResult { progress = 0, bounce = 1, stop = 2, other };
struct CampaignSphereMotionStep {
  CampaignSphereMotionResult result = CampaignSphereMotionResult::progress;
  std::optional<CampaignTaskId> hit;
};

struct CampaignSphereCandidateServices {
  CampaignWizardCandidateServices common;
  int motionSteps = 0;
  std::uint32_t speed = 0, damage = 0, defensePercent = 0;
  int specialDefenseThreshold = 0;
  // Stand path search retains its lower frontier per evaluator. A false reset
  // resumes it with the surviving grant and clock state.
  std::function<std::optional<CampaignSphereStand>(CampaignTaskId caster, Cell from,
      CampaignTaskId target, CampaignWizardBudget &, int &grant, bool &reset)> findStand;
  std::function<int(const CampaignWizardBudget &)> remaining;
  // These operations share one temporary trajectory for this candidate visit.
  std::function<void(CampaignTaskId caster, CampaignTaskId target, Cell launch,
                     Cell aim, std::uint32_t speed)> beginTrajectory;
  std::function<CampaignSphereMotionStep()> step;
  std::function<void(std::optional<CampaignTaskId>)> ignoreActor;
  std::function<void()> bounce;
};

struct CampaignCureLifetimeServices {
  // Stock modes 0 (propagation) and 3 (height estimate) have defined inputs.
  unsigned mode = 0;
  int mapLevels = 0, effectDelay = 0;
  std::function<CampaignWizardActor(CampaignTaskId)> actor;
  // Initialize the selected World propagation entry, if present, then advance it.
  std::function<bool()> beginPropagation, stepPropagation;
};

struct CampaignSphereLifetimeServices {
  Extent dimensions;
  std::uint32_t speed = 0;
  std::function<WizardPostMove(CampaignTaskId)> snapshotOrder;
  std::function<void(CampaignTaskId, Cell)> moveToStand;
  std::function<CampaignWizardActor(CampaignTaskId)> actor;
  std::function<int(Cell, Cell)> fineDistanceSquared;
};

std::unique_ptr<CampaignCureEvaluator> makeCampaignCureEvaluator();
void prepareCampaignCureTask(CampaignCureEvaluator &, const CampaignTaskSource &,
                             int tick, const CampaignWizardPreparationServices &);
std::optional<float> nextCampaignCureCandidate(CampaignCureEvaluator &, int tick,
                                                const CampaignCureCandidateServices &);
void saveCampaignCureWinner(CampaignCureEvaluator &);
int installCampaignCureLifetime(CampaignCureEvaluator &, const CampaignCureLifetimeServices &);

std::unique_ptr<CampaignSphereEvaluator> makeCampaignSphereEvaluator();
void prepareCampaignSphereTask(CampaignSphereEvaluator &, const CampaignTaskSource &,
                               int tick, const CampaignWizardPreparationServices &);
std::optional<float> nextCampaignSphereCandidate(CampaignSphereEvaluator &, int tick,
    CampaignWizardBudget &, const CampaignSphereCandidateServices &);
void saveCampaignSphereWinner(CampaignSphereEvaluator &);
int installCampaignSphereLifetime(CampaignSphereEvaluator &, const CampaignSphereLifetimeServices &);

} // namespace mnm::reconstruction::combat
