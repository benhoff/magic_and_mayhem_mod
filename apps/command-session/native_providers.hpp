#pragma once
#include "runtime.hpp"
#include "../../reconstruction/pathfinding/route_scalar.hpp"
#include "../../reconstruction/pathfinding/route_cell_validity.hpp"
#include "../../reconstruction/creature-ai/brain_inference.hpp"
#include "../../reconstruction/creature-ai/death_behavior.hpp"
#include "../../reconstruction/motion/creature_profile.hpp"
#include <unordered_map>
namespace mnm::command_session {
struct NativeOwnerTaskExecution;
using NativeOwnerTaskVerifier=std::function<void(const NativeOwnerTaskExecution &)>;
struct NativeCreatureType {
  unsigned bodyAsset=0,regularOverlayAsset=0,meleeOverlayAsset=0;
  unsigned regularOverlayOffset=64,meleeOverlayOffset=32;
  int width=1,height=1,movementKind=0;
  unsigned periodicResistance=0;
  int routeCostFactor=1;
  bool routeFlagPenalty=false;
  std::array<int,28> gestureScores{};
  reconstruction::CreatureScalarState scalar;
  unsigned regionalFlightClearance=0;
  // Extended S5 species attributes (hashed into profileStamp only when non-default).
  unsigned rangedRecovery=0,rangedSpell=0,magicResist=0,intelligence=0,burnTime=0,burnDamage=0,weight=0;
  unsigned artifactUseMask=0; // bit 0=EAT, 1=PICKUP, 2=COLLECT, 3=OPENCHEST
  bool canFly=false,isUndead=false,isPhysical=true;
  std::array<int,28> lrc{};
  std::array<model::Cell,8> muzzleOffsets{};
  // Exact Chaos.exe CreatureType + 0x78..0xd7 (MarkerHoriz[8], MarkerVert[8],
  // MarkerDiag[8]) immediately preceding type_d8 (+0xd8); read when reverse
  // cardinal walk (block722) decrements samplePtr past index 0 before rewind.
  std::array<int,24> markerOffsets{};
  // Exact Chaos.exe CreatureType + 0x00..0x77 (30 int32 words immediately before
  // MarkerHoriz +0x78) for deep reverse cardinal walk underflow parity.
  std::array<int,30> headerWords{};
  bool hasHeaderWords=false;
};
// Immutable decoded inputs. Applications may load actual ANI/CFG/MAP assets;
// profile construction/import and complete campaign construction are separate.
struct NativeCreatureProfile {
  std::vector<assets::Animation> animation;
  std::array<NativeCreatureType,28> types;
  std::vector<reconstruction::TerrainValidityRecord> terrain;
  std::vector<bool> terrainPropertyA0;
  model::MaintenanceEnvironment maintenance;
  model::EnvironmentPassConfiguration environment;
  model::ValuationEnvironment valuation;
  model::PeriodicEnvironment periodic;
  unsigned cameraTurn=0,defaultScalar=720,recovery=9;
  int boundary=0;
  // Chaos.exe 0x005e4e6c ([GLOBAL_OPTIONS] CreatureDieTime): ticks per corpse
  // decay stage (4 stages: corpseB 0..3 -> removed at 4). 0 preserves legacy
  // fixtures that omit corpse persistence.
  unsigned corpseLifetime=0;
  // Decoded Brain.dat models keyed by Chaos.exe brain0 task kind
  // (6=HostileAttack, 8=OccupyPoP, 9=CollectItem, 11=Scout, 12=Retreat,
  //  13=Effect/Food, 14=GuardWizard). Immutable per battle; not hashed in stamp().
  std::unordered_map<unsigned, model::BrainInferenceModel> brainModels;
  // Exact Chaos.exe SpellDef::Load (0x57b09c..0x57b5d9, +0x289..+0x2cd) 18 AI_*
  // spell weight columns from spells.cfg for Brain.dat features id=37..54 / 95..112.
  bool hasSpellAiWeights = false;
  std::array<std::array<int, 18>, 104> spellAiWeights{};
  // Optional prefix count of `animation` hashed into stamp(); trailing rival-wizard
  // ANI banks appended after decodeInputs() are excluded so cold checkpoint resume
  // against decodeInputs(campaign) keeps an identical profileStamp.
  std::size_t stampedAnimationCount = 0;
};
// These own staged health/effect/World/profile-specific consequences. ANI,
// geometry, route motion, action dispatch and creature pass ordering are
// supplied by nativeProviders, never by a synthetic frame callback.
struct NativeConsequences {
  // A verifier may inspect/validate staged task calls; it must not publish game effects.
  NativeOwnerTaskVerifier verifyOwnerTask;
  // Operation-local context. No address enters the continuation.
  std::function<void(model::OwnedCreatureCommands &)> bindCommands;
  model::ActionCallbackServices callbacks;
  model::ExecutionServices execution;
  model::SegmentInitializationServices segment;
  model::SegmentCompletionServices completion;
  model::MotionActionServices motion;
  model::RangedExecutionServices ranged;
  model::SpecialFlightServices flight;
  model::MaintenanceServices maintenance;
  model::BehaviorExecutionServices behavior;
  model::MovementBehaviorServices movement;
  model::DeathServices death;
  model::AutonomousServices autonomy;
  std::function<void(model::AutonomousCreature &)> preDecision,ownerWork;
  // Exact Chaos.exe 0x0050a000 -> ColorEffect 9 -> 0x0051e890(9): per-actor
  // delayed fade-teleport ticked during Creature::Maintain in pool-slot order.
  std::function<void(model::AutonomousCreature &)> tickPendingTeleport;
  // Optional Phase 6 periodic 512-tick hook (0x0046b5e8: (tick & 0x1ff) == 0).
  std::function<void(std::uint32_t)> periodic512Work;
  // Operation-local native World work after owner planning and before actors (Phases 7..10).
  std::function<void(model::OwnedCreatureCommands &)> worldWork;
  // Optional Phase 14..19 post-creature World work (spells/missiles/world objects),
  // running AFTER creature maintenance, pathfinding, AI/combat, and regional graph.
  std::function<void(model::OwnedCreatureCommands &)> postCreatureWorldWork;
  // When true, runs the 12-phase owner visibility scan (Chaos.exe 0x0046bb89 ->
  // 0x0052b540) after postCreatureWorldWork instead of before creatures.
  bool refreshVisibilityAfterPostWork = false;
  // When true, the caller (CampaignMissionSession::step) owns calling
  // updateNativeOwnerVisibility() once per tick after Phase 24 EVT Script VM,
  // matching Chaos.exe World::Update 0x0046bb89.
  bool deferOwnerVisibility = false;
  std::function<void(model::AutonomousCreature &,int,int,unsigned)> damage;
  std::function<int(model::AutonomousCreature &)> region;
};
using NativeConsequenceFactory=std::function<NativeConsequences(Continuation &)>;
// Copies immutable inputs and binds their exact deterministic profile stamp.
// All provider objects borrow only an operation's staged continuation.
HookFactory nativeProviders(NativeCreatureProfile,NativeConsequenceFactory);
void prepareNativeContinuation(Continuation &,const NativeCreatureProfile &);
std::array<std::uint32_t,2> nativeProfileStamp(const NativeCreatureProfile &);
} // namespace mnm::command_session
