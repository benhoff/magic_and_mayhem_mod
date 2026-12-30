#pragma once
#include "native_owner_retreat_state.hpp"
#include "../../reconstruction/pathfinding/route_world.hpp"
#include <memory>
#include "../../reconstruction/animation/controller.hpp"
#include "../../reconstruction/creature-ai/actor_route_request.hpp"
#include "../../reconstruction/combat/melee.hpp"
#include "../../reconstruction/creature-ai/full_segment_setup.hpp"
#include "../../reconstruction/creature-ai/environment_pass.hpp"
#include "../../reconstruction/pathfinding/route_search.hpp"
#include "../../reconstruction/creature-ai/regional_navigation.hpp"
#include "../../reconstruction/creature-ai/regional_maintenance.hpp"
#include "../../reconstruction/creature-ai/regional_danger.hpp"
#include "../../reconstruction/creature-ai/owner_knowledge.hpp"
#include "../../reconstruction/creature-ai/owner_visibility.hpp"
#include "../../reconstruction/creature-ai/owner_planner.hpp"
#include "../../reconstruction/creature-ai/owner_hostile_task.hpp"
#include "../../reconstruction/creature-ai/brain_inference.hpp"
#include "../../reconstruction/creature-ai/owner_group_task.hpp"
#include "../../reconstruction/creature-ai/owner_task_probe.hpp"
#include "../../reconstruction/creature-ai/owner_task_lifecycle.hpp"
#include "../../reconstruction/creature-ai/owner_task_scheduler.hpp"
#include "../../reconstruction/creature-ai/source_lifecycle.hpp"
#include "../../reconstruction/creature-ai/source_decision.hpp"
#include "../../reconstruction/creature-ai/owner_brain_driver.hpp"
#include "../../game/simulation/pe32_observation_intel.hpp"
#include "native_wizard_state.hpp"
namespace mnm::command_session {
struct NativeAnimationChannel {
  unsigned asset=0,sequence=0;
  bool bound=false;
  reconstruction::AnimationControllerState state;
};
struct NativeActorAnimation {
  NativeAnimationChannel body,overlay;
  std::array<NativeAnimationChannel,6> auxiliary;
};
struct NativeGeometryCell {
  std::uint16_t kind=0,occupant=0xffff,flags=0,links=0;
};
struct NativeOpenNode {int priority=0;unsigned node=0;};
struct NativeSearchNode {unsigned node=0;reconstruction::NodeRecord record;};
struct NativeSearchContinuation {
  std::vector<NativeOpenNode> open;
  std::vector<NativeSearchNode> records;
  unsigned bestNode=0;
  int bestHeuristic=0;
  bool initialized=false;
  reconstruction::combat::Cell destination;
  // Known packed search prefix carried as explicit owned bytes. It is a
  // build-specific wire projection, not a host C++ object layout/pointer.
  std::array<std::uint8_t,0x269> context{};
};
struct NativeRegionalMaintenance {
  std::array<reconstruction::combat::RegionalCreatureShape,28> shapes;
  reconstruction::combat::NavigationMaintenance state;
  bool pausedCatchup = false; // Exact 0x006c485b 10-step paused corridor catch-up gate
};
struct NativeRegionalDanger {
  reconstruction::combat::RegionalDangerInputs inputs;
  reconstruction::combat::RegionalDangerState state;
};
struct NativeOwnerVisibility {
  reconstruction::combat::VisibilityState scan;
  reconstruction::combat::VisionRelations sharing{};
  std::vector<reconstruction::combat::SightDefinition> definitions;
  std::vector<std::array<int,8>> observers;
  // Transient per-owner Glasses of Vision (+0x819) global reveal timer
  // (not serialized in CMD1 wire format; 0x0052b79c).
  std::array<unsigned,8> glassesVisionTicks{};
  // Transient local-player prior-visibility latch (+0x44, 0x0052b5e0) and
  // per-tick enemy-sighted/lost notification queues (0x0052b81f -> 0x4d9890/0x4d9ac0).
  std::vector<std::uint8_t> prevLocalVisible;
  std::vector<int> sightedEnemySlots;
  std::vector<int> lostEnemySlots;
  struct SpotterVoiceCue {
    int spotterSlot = -1;
    unsigned soundId = 0u;
  };
  std::vector<SpotterVoiceCue> spotterVoiceCues;
};
struct NativeOwnerReplanning {
  reconstruction::combat::OwnerTask6Admission admission;
  reconstruction::combat::OwnerReplacementPolicy policy;
  std::optional<reconstruction::combat::OwnerPreviousTask> previous;
  int candidateDuration=0,bestDuration=0;
  bool eligible=false,prepared=false;
  // v15: derive admission/owner ratio and task credit from native services.
  // Older continuations retain their explicitly supplied v14 inputs.
  bool eventInputs=false;
};
struct NativeOwnerGroupPlanner {
  reconstruction::combat::OwnerMemoryGroups groups;
  std::vector<reconstruction::combat::OwnerMemory> observations;
  unsigned cursor=0;
  int deadline=0,from=-1,to=-1,excessPercent=0;
  reconstruction::combat::OwnerTaskProbe probe;
  std::optional<reconstruction::combat::OwnerGroupTask> candidate,best,active;
  std::optional<NativeOwnerReplanning> replanning;
  //v16: absent in legacy checkpoints, which retain their native cadence.
  std::optional<reconstruction::combat::OwnerTaskScheduler> scheduler;
  //v18: ordered per-member probes and candidate path aggregates.
  bool perMember=false;
  unsigned memberCursor=0;
  reconstruction::combat::OwnerTaskPathTotals paths;
  //v19 original kind0 is an installed task with its own lifetime.
  bool fallbackActive=false;
};
struct NativeOwnerPlanner {
  unsigned owner=0,actor=0,nextSerial=1,activeSerial=0;
  reconstruction::combat::BrainInferenceModel model;
  std::array<float,3> weights{{1,0,1}};
  int percent=100;
  reconstruction::combat::RandomState random;
  reconstruction::combat::OwnerTaskSelection selection;
  bool fallbackEmitted=false,hostileEmitted=false,candidateReady=false;
  reconstruction::combat::OwnerHostileTask candidate;
  float candidateScore=0;
  std::vector<int> features;
  std::optional<reconstruction::combat::OwnerHostileTask> active;
  std::optional<NativeOwnerGroupPlanner> grouped;
  //v17: ordered friendly source traversal. Empty preserves legacy singleton.
  std::vector<unsigned> members;
};
struct NativeStrategicCandidate {
  unsigned kind = 0;        // 7, 8, 9, 11, 12, 13, 14
  unsigned targetIndex = 0; // PoP/item/region/actor index
  reconstruction::combat::Cell destination{};
  int duration = 1;
  float score = -1.0f;
  bool emergency = false;
};
struct NativeSourcePlanner {
  unsigned source=0;
  std::optional<NativeOwnerPlanner> planner;
};
struct NativeOwnerSourceSearch {
  unsigned source=0,other=0,currentSerial=0,otherSerial=0;
  bool hasOther=false;
  reconstruction::combat::OwnerSourceDecision decision;
  reconstruction::combat::OwnerSourceDecisionInputs inputs;
  NativeOwnerPlanner scratch;
  // Winning strategic candidate (Kinds 7-14) across proposal stages 0/2/4 when
  // unified brain0 strategic evaluation is active (persisted in CMD1 v35+).
  std::optional<NativeStrategicCandidate> bestStrategic;
};
struct NativeOwnerSources {
  reconstruction::combat::OwnerSourceStorage storage;
  std::vector<NativeSourcePlanner> planners;
  unsigned nextSerial=1;
  //v18 opt-in preserves legacy v17 host behavior.
  bool automatic=false;
  unsigned planningAllocation=4;
  std::optional<NativeOwnerSourceSearch> search;
  unsigned decisions=0,splits=0,merges=0;
  //v19: ordinary multi-owner count driver. Allocation is an explicit host input.
  std::optional<reconstruction::combat::OwnerBrainDriver> driver;
  unsigned worldAllocation=64,retirements=0,executions=0,fallbacks=0;
  std::vector<unsigned> lastDecisions,lastExecutions;
  // v26: the detached source is due its first independent task visit.
  std::optional<unsigned> splitReplanRoot;
  std::optional<NativeOwnerDefence> defence;
  // v32: allow full-realm multi-unit armies (>3 per faction, up to 32 total)
  // in automatic split/merge source scheduling.
  bool expandedPool = false;
  // Runtime-only: per-creature 0x004166ec coin-flip result recorded on spawn
  // (1 = attach to nearest same-owner Brain 0 root, 0 = standalone root).
  std::vector<std::uint8_t> actorAttachOnAdmit;
  // Runtime-only: per-creature generation last seen living in refreshMixedSourceStorage,
  // so pre-existing wizardless creatures admitted when a wizard later deploys do not
  // retroactively re-roll Creature::Spawn's 0x004166ec coin flip.
  std::vector<std::uint32_t> actorSeenAliveGen;
};
struct NativeCreatureProjectile {
  bool active = false;
  unsigned generation = 0, spell = 0, attacker = 0, target = UINT32_MAX;
  int owner = 0, damage = 0;
  unsigned damageKind = 0; // 0=physical, 1=magic, 2=fire, 3=gaze
  unsigned remaining = 0;
  reconstruction::EffectPlacementRecord placement;
  reconstruction::EffectCreatureTransitionState movement;
};
enum class NativeWorldObjectKind : unsigned {
  food = 0,
  manaArtifact = 1,
  talisman = 2,
  chest = 3,
  destructible = 4
};
struct NativeWorldObject {
  bool active = false;
  unsigned id = 0, objectType = 0;
  NativeWorldObjectKind category = NativeWorldObjectKind::food;
  reconstruction::combat::Cell position;
  unsigned health = 0, maximumHealth = 0, magnitude = 0, spellGrant = 0;
  int owner = -1;
  // Exact Chaos.exe WorldObject +0x7a (RegionManager::FindRegionForPos result
  // saved in .sav dataE; -1 = unattached/unreachable, -2 = unpopulated).
  int region = -2;
};
struct NativeObservationPoint {
  reconstruction::combat::Cell position;
  int owner = 0;
  int range = 10;
  unsigned remaining = 0;
  bool permanent = true;
  bool trueSight = false;
};
struct NativeProviderState {
  bool present=false,randomSeeded=false,alternate=false;
  std::array<std::uint32_t,2> profileStamp{};
  unsigned tick=0,sequence=0;
  reconstruction::combat::RandomState random;
  std::vector<NativeActorAnimation> animation;
  std::array<NativeAnimationChannel,8> worldAnimation;
  std::vector<NativeGeometryCell> cells;
  std::vector<NativeSearchContinuation> search;
  std::vector<reconstruction::combat::SegmentInitializationState> initialization;
  reconstruction::combat::EnvironmentPassState environment;
  reconstruction::combat::ActorRouteContext route;
  std::vector<reconstruction::combat::ActorRouteMetadata> routeMetadata;
  std::vector<int> displacementOwners;
  std::vector<reconstruction::combat::NavigationRegion> regions;
  reconstruction::combat::RegionalSearchState regionalSearch;
  std::array<unsigned,2> regionalRiskPowers{};
  std::optional<NativeRegionalMaintenance> regionalMaintenance;
  std::optional<NativeRegionalDanger> regionalDanger;
  std::optional<reconstruction::combat::OwnerKnowledge> ownerKnowledge;
  std::optional<NativeOwnerVisibility> ownerVisibility;
  std::optional<NativeOwnerPlanner> ownerPlanner;
  std::optional<NativeOwnerSources> ownerSources;
  // v20: opt-in owned wizard decisions, mana and secondary continuation.
  std::optional<NativeWizardState> wizards;
  // v22: the mixed driver registers ordinary singleton sources at birth.
  std::optional<std::vector<NativeOwnerPlanner>> mixedSummonSources;
  // v23: World-owned reserved slots, keyed by the current actor generation.
  // Zero identifies a slot outside this pool. v31 stores a dynamic slot vector.
  std::optional<std::vector<unsigned>> worldSummonGenerations;
  // v24: the mixed profile's two preplaced group members, in source order.
  std::optional<std::array<unsigned, 2>> mixedGroupBase;
  // v26: admit split-first decisions in the shared mixed source graph.
  bool mixedSourceSplits = false;
  // v32: creature ranged projectile pool, world objects/artifacts, and
  // observation-point fog-of-war sources.
  std::vector<NativeCreatureProjectile> projectiles;
  std::vector<NativeWorldObject> worldObjects;
  std::vector<NativeObservationPoint> observationPoints;
  // v34: PE32 0x0052B8A0 / 0x004F38D0 map observation-point (Place of Power)
  // fog-of-war ownership & age table (persisted in CMD1 v34 for cold-resume determinism).
  game::Pe32MapObservationIntel mapObservationIntel;
  // Transient in-memory cache coherence stamp for NativeCreatureGeometry (not
  // persisted in CMD1). Incremented whenever cells[] is mutated.
  std::uint64_t cellEpoch = 0;
  // Transient runtime parity trackers (not persisted in CMD1):
  // - 0x004efd22 / 0x004efe90: Mana Sprite (19) respawn markers & active count ([map+0x7f8]).
  // - 0x00509966: local-player Grimoire pickup discovery queue (cap 20).
  // - 0x0046f3c0 / 0x0046f800: CollapseManager persistent deduplicated cell deque ([+0xfc26]).
  std::vector<reconstruction::combat::Cell> manaSpriteRespawnCells;
  unsigned activeManaSpriteCount = 0u;
  std::vector<std::pair<std::uint32_t, std::uint32_t>> grimoireDiscoveryQueue;
  std::vector<reconstruction::combat::Cell> collapseDeque;
  // Exact Chaos.exe sequential CreatureManager slot index for phase20/phase90/visibility
  // cadences (0 = player wizard, 1..M = MPS creatures, M+1.. = EVT deployments incl. wizards).
  std::vector<unsigned> pe32PhaseSlots;
  unsigned nextPe32PhaseSlot = 0u;
  // v48: opaque MNMDOB01 snapshot of per-session Pe32DualOwnerBrain state for
  // lossless CMD1 cold-reload, multiplayer reconnect, and MNMREP01 replay parity.
  std::vector<std::uint8_t> dualOwnerBrainSnapshot;
  // Transient per-session Pe32DualOwnerBrain runtime instance (not serialized in
  // CMD1; captured lazily into dualOwnerBrainSnapshot on export and reconstructed
  // on hydrate/fromState so multiple LiveSessions sharing one Runtime never alias).
  std::shared_ptr<void> dualOwnerBrainRuntime;
  // Per-slot movement sample overrides for rival wizards (PE32 species 24/25/26, e.g.
  // Percival.ani / Ariadne.ani / Lucan.ani) whose CreatureType+0xd8 walk sample banks
  // differ from Cornelius's CREATURE_0 wizard1/3/5.ani while retaining ai.type == 0.
  struct ActorMotionOverride {
    std::array<std::uint32_t, 48> type_d8{};
    std::uint32_t type_3c = 0u;
    int routeCostFactor = 1;
    unsigned bodyAsset = UINT32_MAX;
  };
  std::map<unsigned, ActorMotionOverride> actorMotionOverrides;
  struct NativeOccupancyCache {
    std::vector<reconstruction::OccupancyCell> cells;
    std::vector<int> rows;
    std::vector<int> layers;
    int dx = 0;
    int dy = 0;
    int dz = 0;
    std::uint64_t cellEpoch = 0;
    std::uint64_t instanceId = 0;
    bool valid = false;
    bool terrainValid = false;
  };
  mutable std::shared_ptr<NativeOccupancyCache> geometryCache;
};
} // namespace mnm::command_session
