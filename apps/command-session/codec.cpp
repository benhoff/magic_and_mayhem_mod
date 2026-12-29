#include "runtime.hpp"
#include "../../game/simulation/pe32_observation_intel.hpp"
#include "native_owner_planner.hpp"
#include "native_wizards.hpp"
#include <cstring>
#include <algorithm>
#include <limits>
#include <set>
#include <stdexcept>
#include <tuple>
#include <type_traits>
namespace mnm::command_session {
namespace {
void need(bool ok,const char *why){if(!ok)throw std::invalid_argument(why);}
auto fields(model::Cell &v){return std::tie(v.x,v.y,v.z);}
auto fields(model::Extent &v){return std::tie(v.x,v.y,v.z);}
auto fields(model::InventoryEntry &v){return std::tie(v.kind,v.magnitude,v.count,v.available);}
auto fields(model::AiCreature &v){return std::tie(v.slot,v.type,v.kind,v.health,v.maximumHealth,v.behavior,v.pending,v.action,v.history,v.recent,v.engaged,v.incoming,v.flying,v.ranged,v.physical,v.corpseA,v.corpseB,v.corpseClaim,v.gateFC,v.flag704,v.countdown,v.flag815,v.flag80d,v.dirty932,v.readiness,v.marker,v.owner,v.age,v.bravery,v.target,v.active,v.motion,v.bloodLust,v.position,v.home,v.visible,v.hth,v.enemyRadius,v.allyRadius,v.retaliateThreshold);}
auto fields(model::AutonomousCreature &v){return std::tie(v.ai,v.width,v.height,v.animationKind,v.inventoryCount,v.block7c,v.configFlags,v.hazardSensitive,v.protection8c9,v.mode,v.form,v.formCapability,v.block784,v.blockDE3,v.block71c,v.block723,v.specialVision,v.routePhase,v.substate,v.movementKind,v.flag104,v.selectedSpell,v.targetMovingAttacker,v.routeMode,v.castSpell,v.alternateTarget,v.rangedDistance,v.region,v.range,v.castSource,v.castTarget,v.cooldown,v.destination,v.chosenDestination,v.finePosition,v.aimXY,v.aimZ,v.inventory);}
auto fields(model::CreatureOrder &v){return std::tie(v.kind,v.serial,v.destination,v.target,v.effect,v.referenceDestination,v.repeat);}
auto fields(model::CreatureExecution &v){return std::tie(v.orders,v.orderCursor,v.routeEffect,v.follow,v.castAim,v.displacementDestination,v.roamHome,v.roamRange,v.roamKind,v.roamAnnulus,v.roamInterval,v.roamCooldown,v.fearBias,v.combatValue,v.actionRouteCounters,v.actionCallback,v.queuedCount,v.queuedFlag,v.absorptionTimer,v.block962,v.block963,v.block722,v.markerB73,v.marker6a0,v.routeRenewal,v.routeChanged,v.mode10c,v.marker68,v.terrainRelocation,v.dirtyValue,v.commandMode,v.nextOrderSerial,v.targetDistance,v.valueScale8ed,v.bonusMode124,v.power84,v.mitigation90,v.rangedDeadline,v.rangedLatch,v.animationOffset,v.animationFacing,v.previousMove,v.previousMoveVariant,v.moveVariant,v.block855,v.strategyGuard,v.displacementActive);}
auto fields(model::AutonomousWorld &v){return std::tie(v.dimensions,v.creatures,v.relation,v.human,v.ownerEligible,v.localOwner);}
auto fields(model::CreatureScheduler &v){return std::tie(v.budget,v.cursor,v.phase20,v.phase90,v.continuation);}
auto fields(model::SchedulerEnvironment &v){return std::tie(v.suppressRoutes,v.updateRegions,v.network,v.localOwner,v.ownerController);}
auto fields(model::CreatureMaintenance &v){return std::tie(v.random98,v.upkeepDeadline,v.status114,v.status118,v.status744,v.status748,v.status74c,v.flight110,v.status778,v.status77c,v.status780,v.animation7cc,v.status821,v.status8c5,v.status78c,v.status790,v.status819,v.status81d,v.status8d5,v.status8d9,v.status8dd,v.powerDeadline,v.animation889,v.animation8bd,v.flight809,v.timer94,v.marker750,v.block71d,v.timer660,v.recent6b0,v.lifespan,v.suspension,v.status8cd,v.visibilityAge,v.statusEffect,v.damageEffect,v.flightEffect);}
auto fields(model::MovementBehaviorState &v){return std::tie(v.renewedOrder,v.landingKind,v.nextRouteCell);}
auto fields(model::ActionCallbackState &v){return std::tie(v.sequence,v.contributors,v.animationBreak);}
auto fields(model::MotionActionState &v){return std::tie(v.accumulator,v.duration,v.progress,v.travelX,v.travelY,v.heightDelta,v.heightStep,v.heightOrigin,v.step,v.deltaX,v.deltaY,v.direction,v.sampleCursor,v.initialCursor,v.samples,v.initialResidualX,v.initialResidualY,v.vertical,v.displacementPause,v.visualSprite);}
auto fields(model::SegmentRoutePoint &v){return std::tie(v.position,v.remainder);}
auto fields(model::SegmentContributionNode &v){return std::tie(v.parent,v.owner);}
auto fields(model::SegmentCompletionState &v){return std::tie(v.route,v.cursor,v.count,v.landing110,v.overlayFrame809,v.landingOverlay71d,v.scorePendingFc,v.regionPending,v.overlayLink805,v.contributionRoots,v.contributionNodes,v.contributionTotals,v.regionPath,v.regionCursor);}
auto fields(model::ActionObject &v){return std::tie(v.kind,v.next);}
auto fields(model::ObjectActionWorld &v){return std::tie(v.dimensions,v.heads,v.objects);}
auto fields(model::CommandActionBodyState &v){return std::tie(v.callbacks,v.motion,v.segments,v.objects);}
auto fields(reconstruction::AnimationState &v){return std::tie(v.pc,v.displayedRecord,v.active,v.delay,v.elapsed,v.repeats,v.breakFlag);}
auto fields(reconstruction::AnimationControllerState &v){return std::tie(v.forward,v.reverse,v.reverseCursor,v.reverseLength);}
auto fields(model::RandomState &v){return std::tie(v.left,v.right,v.words);}
auto fields(NativeAnimationChannel &v){return std::tie(v.asset,v.sequence,v.bound,v.state);}
auto fields(NativeActorAnimation &v){return std::tie(v.body,v.overlay,v.auxiliary);}
auto fields(NativeGeometryCell &v){return std::tie(v.kind,v.occupant,v.flags,v.links);}
auto fields(NativeOpenNode &v){return std::tie(v.priority,v.node);}
auto fields(reconstruction::MovementPayload &v){return std::tie(v.category,v.unknown_04);}
auto fields(reconstruction::NodeRecord &v){return std::tie(v.priority,v.predecessor,v.movement);}
auto fields(NativeSearchNode &v){return std::tie(v.node,v.record);}
auto fields(NativeSearchContinuation &v){return std::tie(v.open,v.records,v.bestNode,v.bestHeuristic,v.initialized,v.destination,v.context);}
auto fields(model::SegmentInitializationState &v){return std::tie(v.vertical,v.slow778,v.fast77c,v.specialRate73c,v.previousDirection,v.sampleBank,v.initialSampleBank,v.inlineSample);}
auto fields(model::EnvironmentPassState &v){return std::tie(v.cursor,v.filter,v.receiverAdjustment);}
auto fieldsV4(NativeProviderState &v){return std::tie(v.randomSeeded,v.alternate,v.profileStamp,v.tick,v.sequence,v.random,v.animation,v.worldAnimation,v.cells,v.search,v.initialization,v.environment);}
auto fields(model::ActorRouteSnapshot &v){return std::tie(v.destination,v.cursor,v.count,v.points,v.motionWords);}
auto fields(model::ActorRouteMetadata &v){return std::tie(v.regionDestination,v.marker69c);}
auto fields(model::ActorRouteContext &v){return std::tie(v.active,v.displacementContinuation,v.mode,v.budget,v.requestBudget,v.destination,v.origin,v.scratch,v.scratchDirty,v.useRegions,v.diagnostic);}
auto fieldsV5(NativeProviderState &v){return std::tie(v.randomSeeded,v.alternate,v.profileStamp,v.tick,v.sequence,v.random,v.animation,v.worldAnimation,v.cells,v.search,v.initialization,v.environment,v.route,v.routeMetadata);}
auto fieldsV6(NativeProviderState &v){return std::tie(v.randomSeeded,v.alternate,v.profileStamp,v.tick,v.sequence,v.random,v.animation,v.worldAnimation,v.cells,v.search,v.initialization,v.environment,v.route,v.routeMetadata,v.displacementOwners);}
auto fields(model::RegionConnection &v){return std::tie(v.cost,v.destination,v.clearance);}
auto fields(model::NavigationRegion &v){return std::tie(v.position,v.connections,v.parameter,v.traffic,v.danger,v.deductedDanger,v.dangerBase);}
auto fields(model::RegionalOpenNode &v){return std::tie(v.priority,v.node);}
auto fields(model::RegionalSearchRecord &v){return std::tie(v.node,v.priority,v.predecessor,v.movement);}
auto fields(model::RegionalSearchState &v){return std::tie(v.dirty,v.initialized,v.start,v.destination,v.best,v.bestHeuristic,v.open,v.records);}
auto fieldsV7(NativeProviderState &v){return std::tuple_cat(fieldsV6(v),std::tie(v.regions,v.regionalSearch,v.regionalRiskPowers));}
auto fields(model::RegionalCreatureShape &v){return std::tie(v.height,v.width,v.movementKind);}
auto fields(model::NavigationProbeOpen &v){return std::tie(v.priority,v.node);}
auto fields(model::NavigationProbeNode &v){return std::tie(v.node,v.record);}
auto fields(model::NavigationProbeState &v){return std::tie(v.open,v.records,v.best,v.heuristic,v.initialized);}
auto fields(model::NavigationRepairEntry &v){return std::tie(v.node,v.mode,v.priority);}
auto fields(model::NavigationMaintenance &v){return std::tie(v.queue,v.read,v.write,v.active,v.other,v.stage,v.height,v.remaining,v.opening,v.closing,v.working,v.previous,v.probe);}
auto fields(NativeRegionalMaintenance &v){return std::tie(v.shapes,v.state);}
auto fieldsV8(NativeProviderState &v){return std::tuple_cat(fieldsV7(v),std::tie(v.regionalMaintenance));}
auto fields(model::RegionalDangerActor &v){return std::tie(v.slot,v.owner,v.region,v.position,v.type,v.typeClass,v.height,v.width,v.movementKind,v.health,v.resource,v.maximumResource,v.inventoryResource,v.threat,v.aging,v.attackRange,v.animationKind,v.active,v.ranged,v.flying,v.flag104,v.status114,v.block7c,v.block723,v.behavior14,v.estimatedResource);}
auto fields(model::RegionalDangerMemory &v){return std::tie(v.key,v.observedTick,v.actor);}
auto fields(model::RegionalDangerEffect &v){return std::tie(v.kind,v.owner,v.radius,v.position);}
auto fields(model::RegionalDangerInputs::Hazard &v){return std::tie(v.position,v.radius,v.amount);}
auto fields(model::RegionalDangerInputs &v){return std::tie(v.dimensions,v.tick,v.enabled,v.commander,v.allied,v.shared,v.memories,v.actors,v.effects,v.observationPoints,v.hazards,v.firePower,v.fireRange,v.animationRange);}
auto fields(model::RegionalDangerState &v){return std::tie(v.resetDanger,v.resetDeduction,v.dangerOwner,v.memoryKey,v.dangerRegion,v.commander,v.dangerTotal,v.deductionOwner,v.actorCursor,v.deductionRegion,v.deductionTotal,v.pendingDanger,v.pendingDeduction,v.pendingBase,v.dangerTotals,v.deductionTotals,v.actorSupport);}
auto fields(NativeRegionalDanger &v){return std::tie(v.inputs,v.state);}
auto fieldsV9(NativeProviderState &v){return std::tuple_cat(fieldsV8(v),std::tie(v.regionalDanger));}
auto fieldsV11(model::OwnerMemory &v){return std::tie(v.memory,v.markedTick,v.finePosition);}
auto fields(model::OwnerPlannerActor &v){return std::tie(v.combatValue,v.position,v.speed,v.power,v.bravery,v.defense5c5,v.factor5a9,v.factor5ad,v.danger,v.motionB63,v.physical,v.flag104);}
auto fields(model::OwnerMemory &v){return std::tuple_cat(fieldsV11(v),std::tie(v.planning));}
auto fields(model::OwnerKnowledge &v){return std::tie(v.records,v.nextKey,v.previousSweep,v.currentSweep,v.owner,v.cursor,v.reset,v.matched);}
auto fieldsV10(NativeProviderState &v){return std::tuple_cat(fieldsV9(v),std::tie(v.ownerKnowledge));}
auto fields(model::SightDefinition &v){return std::tie(v.range,v.aimXY,v.aimZ,v.offsets);}
auto fields(model::VisibilityState &v){return std::tie(v.capacity,v.phase);}
auto fields(NativeOwnerVisibility &v){return std::tie(v.scan,v.sharing,v.definitions,v.observers);}
auto fieldsV11(NativeProviderState &v){return std::tuple_cat(fieldsV10(v),std::tie(v.ownerVisibility));}
auto fields(model::BrainInferenceLayer &v){return std::tie(v.observations,v.outside,v.nodes,v.matrix);}
auto fields(model::BrainInferenceModel &v){return std::tie(v.key,v.dimension,v.layers);}
auto fields(model::CampaignTaskPreparation &v){return std::tie(v.eligible,v.fresh,v.hasWizard,v.deadline,v.cursor,v.context);}
auto fields(model::CampaignRetreatTask &v){return std::tie(v.owner,v.source,v.prepared);}
auto fields(model::CampaignCandidateProbe &v){return std::tie(v.search,v.remaining,v.started);}
auto fields(model::CampaignDefenceScan &v){return std::tie(v.members,v.member,v.probe,v.travel,v.danger,v.startRisk,v.maxRisk,v.influence,v.emitted);}
auto fields(model::CampaignRetreatScan &v){return std::tie(v.group,v.slots,v.regions,v.destination,v.point);}
auto fields(NativeRetreatSearch &v){return std::tie(v.task,v.scan,v.origins);}
auto fields(model::CampaignGuardTask &v){return std::tie(v.owner,v.source,v.prepared,v.commander,v.observations);}
auto fields(NativeGuardSearch &v){return std::tie(v.task,v.scan,v.origins);}
auto fields(model::CampaignInteractionCandidate &v){return std::tie(v.destination,v.duration,v.actor,v.interaction,v.actorSource);}
auto fields(model::CampaignInteractionScan &v){return std::tie(v.members,v.member,v.interaction,v.cap,v.probe);}
auto fields(model::CampaignInteractionTask &v){return std::tie(v.source,v.cursor,v.eligible,v.fresh,v.candidate,v.winner,v.delay,v.lastTick);}
auto fields(NativeInteraction &v){return std::tie(v.actor,v.target,v.state,v.search,v.task);}
auto fields(NativeGeneralBank &v){return std::tie(v.guardModel,v.activeKind);}
auto fields(NativeDefenceOrder &v){return std::tie(v.serial,v.started,v.expires,v.risk,v.destination,v.members,v.complete);}
auto fields(NativeOwnerDefence &v){return std::tie(v.root,v.wizard,v.recipient,v.model,v.search,v.active,v.installations,v.orders);}
auto fields(model::OwnerTaskSelection &v){return std::tie(v.reset,v.weighted,v.evaluator,v.ties,v.selected,v.value,v.weight);}
auto fields(model::OwnerHostileTask &v){return std::tie(v.memoryKey,v.position);}
auto fieldsV12(NativeOwnerPlanner &v){return std::tie(v.owner,v.actor,v.nextSerial,v.activeSerial,v.model,v.weights,v.percent,v.random,v.selection,v.fallbackEmitted,v.hostileEmitted,v.candidateReady,v.candidate,v.candidateScore,v.features,v.active);}
auto fields(model::OwnerMemoryGroupNode &v){return std::tie(v.memoryKey,v.parent,v.position,v.region,v.uncertaintySquared,v.flag104,v.activity,v.children);}
auto fields(model::OwnerMemoryGroups &v){return std::tie(v.nodes);}
auto fields(model::OwnerGroupTask &v){return std::tie(v.groups,v.root,v.risk);}
auto fields(model::OwnerTaskProbe &v){return std::tie(v.remaining,v.result,v.search,v.path);}
auto fieldsV13(NativeOwnerGroupPlanner &v){return std::tie(v.groups,v.observations,v.cursor,v.deadline,v.from,v.to,v.excessPercent,v.probe,v.candidate,v.best,v.active);}
auto fields(model::OwnerTask6Admission &v){return std::tie(v.enabled,v.brain,v.parent,v.allAssigned,v.allOffSpecialCells,v.singletonWizardReady,v.ownerAvailable,v.ownerDistressed);}
auto fields(model::OwnerPreviousTask &v){return std::tie(v.started,v.expires,v.completed,v.weighted,v.value,v.baseline,v.successes,v.attempts);}
auto fields(model::OwnerReplacementPolicy &v){return std::tie(v.improvement,v.expiry,v.ownerAvailable,v.ownerNumerator,v.ownerDenominator);}
auto fieldsV14(NativeOwnerReplanning &v){return std::tie(v.admission,v.policy,v.previous,v.candidateDuration,v.bestDuration,v.eligible,v.prepared);}
auto fields(NativeOwnerReplanning &v){return std::tuple_cat(fieldsV14(v),std::tie(v.eventInputs));}
auto fieldsV15(NativeOwnerGroupPlanner &v){return std::tuple_cat(fieldsV13(v),std::tie(v.replanning));}
auto fields(model::OwnerTaskScheduler &v){return std::tie(v.planningPending,v.pendingExecution,v.executionComplete);}
auto fieldsV17(NativeOwnerGroupPlanner &v){return std::tuple_cat(fieldsV15(v),std::tie(v.scheduler));}
auto fields(model::OwnerTaskPathTotals &v){return std::tie(v.travel,v.auxiliary,v.danger,v.risk);}
auto fieldsV18(NativeOwnerGroupPlanner &v){return std::tuple_cat(fieldsV17(v),std::tie(v.perMember,v.memberCursor,v.paths));}
auto fields(NativeOwnerGroupPlanner &v){return std::tuple_cat(fieldsV18(v),std::tie(v.fallbackActive));}
auto fieldsV16(NativeOwnerPlanner &v){return std::tuple_cat(fieldsV12(v),std::tie(v.grouped));}
auto fields(NativeOwnerPlanner &v){return std::tuple_cat(fieldsV16(v),std::tie(v.members));}
auto fieldsPlannerNoModel(NativeOwnerPlanner &v){return std::tie(v.owner,v.actor,v.nextSerial,v.activeSerial,v.weights,v.percent,v.random,v.selection,v.fallbackEmitted,v.hostileEmitted,v.candidateReady,v.candidate,v.candidateScore,v.features,v.active,v.grouped,v.members);}
bool sameBrainModel(const model::BrainInferenceModel &a,const model::BrainInferenceModel &b){
  if(a.key!=b.key || a.dimension!=b.dimension || a.layers.size()!=b.layers.size())return false;
  for(unsigned i=0;i<a.layers.size();++i){const auto &x=a.layers[i],&y=b.layers[i];if(std::memcmp(&x.observations,&y.observations,4) || std::memcmp(&x.outside,&y.outside,4) || x.nodes.size()!=y.nodes.size() || x.matrix.size()!=y.matrix.size())return false;if(std::memcmp(x.nodes.data(),y.nodes.data(),x.nodes.size()*sizeof(x.nodes[0])) || std::memcmp(x.matrix.data(),y.matrix.data(),x.matrix.size()*sizeof(float)))return false;}
  return true;
}

auto fields(model::SourceGraphNode &v){return std::tie(v.actor,v.parent,v.children,v.activity,v.roundRobin,v.free,v.position,v.nested);}
auto fields(model::SourceNodeInformation &v){return std::tie(v.kind,v.tag9,v.hint25,v.recipient);}
auto fields(model::SourceControllerState &v){return std::tie(v.graph,v.information,v.roots,v.actorFlag8e5,v.recipientRoot,v.ownerFlag4,v.controllers,v.mode,v.random);}
auto fields(model::SourceManager &v){return std::tie(v.kind,v.nodes,v.excluded);}
auto fields(model::SourcePendingQueues &v){return std::tie(v.general,v.wizard,v.other);}
auto fields(model::OwnerSourceStorage &v){return std::tie(v.sources,v.manager,v.pending,v.pendingRoots);}
auto fields(NativeSourcePlanner &v){return std::tie(v.source,v.planner);}
auto fields(model::OwnerSourceDecision &v){return std::tie(v.reset,v.stage,v.winner,v.bias,v.winningBias);}
auto fields(model::OwnerSourceDecisionInputs &v){return std::tie(v.members,v.speeds,v.otherMembers,v.otherTask,v.splitFirst,v.weighted);}
auto fields(NativeStrategicCandidate &v){return std::tie(v.kind,v.targetIndex,v.destination,v.duration,v.score,v.emergency);}
auto fields(NativeOwnerSourceSearch &v){return std::tie(v.source,v.other,v.currentSerial,v.otherSerial,v.hasOther,v.decision,v.inputs,v.scratch);}
auto fieldsV17(NativeOwnerSources &v){return std::tie(v.storage,v.planners,v.nextSerial);}
auto fields(model::OwnerBrainDriver &v){return std::tie(v.clock,v.phase,v.current,v.execution);}
auto fieldsV18(NativeOwnerSources &v){return std::tuple_cat(fieldsV17(v),std::tie(v.automatic,v.planningAllocation,v.search,v.decisions,v.splits,v.merges));}
auto fields(NativeOwnerSources &v){return std::tuple_cat(fieldsV18(v),std::tie(v.driver,v.worldAllocation,v.retirements,v.executions,v.fallbacks,v.lastDecisions,v.lastExecutions));}
auto fieldsV16(NativeProviderState &v){return std::tuple_cat(fieldsV11(v),std::tie(v.ownerPlanner));}
auto fields(reconstruction::casting::CastSpellConfiguration &v){return std::tie(v.cost,v.pathMode,v.resourceMode,v.resourceDelta,v.travelKind,v.observed);}
auto fields(reconstruction::casting::CastLearningState &v){return std::tie(v.known,v.notices);}
auto fields(reconstruction::casting::CastAdmissionState &v){return std::tie(v.spells,v.profiles,v.resource,v.direction,v.muzzle,v.resourceCounter,v.specialValue,v.iteratorCursor);}
auto fields(reconstruction::casting::CurePosition &v){return std::tie(v.x,v.y,v.z);}
auto fields(reconstruction::casting::CureEffect &v){return std::tie(v.spell,v.type,v.source,v.target,v.deliveryMode,v.attribution,v.position,v.contributions,v.cachedActor);}
auto fields(reconstruction::casting::ProjectileEffect &v){return std::tie(v.type,v.spell,v.source,v.target,v.attacker,v.attribution,v.remaining,v.audio,v.contributions,v.cachedActor);}
auto fields(reconstruction::EffectTrajectory &v){return std::tie(v.words);}
auto fields(reconstruction::EffectProjectionState &v){return std::tie(v.trajectory,v.previousUnits,v.changes);}
auto fields(reconstruction::EffectTransitionState &v){return std::tie(v.motion,v.previousPosition,v.terrain);}
auto fields(reconstruction::EffectCreatureTransitionState &v){return std::tie(v.movement,v.candidate);}
auto fields(reconstruction::EffectPlacementRecord &v){return std::tie(v.active,v.type,v.parameters,v.position,v.units,v.initialPosition,v.sentinels,v.next,v.cell,v.initialized);}
auto fields(NativeWizardSpell &v){return std::tie(v.magnitude,v.duration,v.range,v.speed);}
auto fields(NativeSpellMetadata &v){return std::tie(v.damage,v.strength,v.radius,v.allowedTargets,v.alignment,v.balanceAmount,v.checkMR,v.checkIT,v.checkBR,v.castWindup);}
auto fields(NativeIngredientRecipe &v){return std::tie(v.spell,v.weight);}
auto fields(NativeWizardSpellbook &v){return std::tie(v.enabled,v.talismanCounts,v.ingredients,v.assignments,v.innateSpells,v.alignmentBalance,v.controlLimit,v.magicResistance,v.intelligence,v.aggressiveAttack,v.cautiousAttack,v.occupyPowerPoint,v.collectMana,v.evadeDetection,v.scout,v.retreat,v.collectFood,v.protectWizard);}
auto fields(NativePendingCast &v){return std::tie(v.spell,v.target,v.aim,v.startedTick,v.remainingTicks,v.totalTicks,v.casterHealthAtStart,v.reservedManaFixed,v.targetIsActor);}
auto fields(NativeManaEconomy &v){return std::tie(v.originalRules,v.manaGenerationPercent,v.manaRecoveryDelay,v.manaRecovery,v.healthReductionPercent,v.alignDrift,v.creatureDeathsRefunded,v.manaRefundedFixed,v.powerPointTicks);}
auto fields(NativeMapItem &v){return std::tie(v.position,v.active,v.kind,v.itemId,v.magnitude);}
auto fields(NativeStrategicOrder &v){return std::tie(v.source,v.owner,v.kind,v.serial,v.started,v.expires,v.targetIndex,v.destination,v.members,v.complete);}
auto fields(NativeStrategicState &v){return std::tie(v.enabled,v.powerPoints,v.items,v.orders,v.kind8Installs,v.kind9Installs,v.kind11Installs,v.kind12Installs,v.kind13Installs,v.kind14Installs,v.itemsCollected,v.powerPointsCaptured);}
auto fields(NativeExtendedEffect &v){return std::tie(v.kind,v.source,v.target,v.owner,v.origin,v.aim,v.radius,v.damage,v.strength,v.remainingTicks,v.pulseInterval,v.pulseCounter,v.hopsRemaining,v.appliedCount,v.resolved,v.visitedActors,v.trailCells);}
auto fieldsV20(NativeWizardPlan &v){return std::tie(v.spell,v.target,v.serial,v.started,v.expires,v.stand,v.aim,v.score,v.issued);}
auto fieldsV20(NativeWizardController &v){return std::tie(v.actor,v.maximumMana,v.cursor,v.nextThink,v.producing,v.learned,v.selection,v.candidate,v.best,v.active);}
auto fieldsV20(NativeWizardEffect &v){return std::tie(v.active,v.generation,v.spell,v.animationAsset,v.animationSequence,v.cure,v.projectile,v.placement,v.movement,v.animation);}
auto fields(NativeWizardEffect &v){return std::tuple_cat(fieldsV20(v),std::tie(v.extended));}
auto fieldsV20(NativeWizardState &v){return std::tie(v.tick,v.nextSerial,v.casts,v.heals,v.impacts,v.summons,v.retirements,v.decisions,v.manaUses,v.regeneration,v.refusedCasts,v.bounces,v.expirations,v.planningAllocation,v.regenerationRate,v.regenerationPeriod,v.effectCapacity,v.controllers,v.spells,v.admission,v.random,v.effects);}
auto fieldsV20Tail(NativeWizardState &v){return std::tie(v.cureAsset,v.cureSequence,v.projectileAsset,v.projectileSequence);}
auto fieldsV32Tail(NativeWizardState &v){return std::tie(v.spellMeta,v.ingredientRecipes,v.economy,v.strategic,v.interruptions,v.subversions,v.teleports,v.terrainEdits,v.dispels);}
auto fields(NativeWizardPlan &v){return std::tuple_cat(fieldsV20(v),std::tie(v.summonWait));}
auto fieldsV21(NativeWizardController &v){return std::tuple_cat(fieldsV20(v),std::tie(v.executionComplete));}
auto fields(NativeWizardController::ScriptedActionRuntime &v){return std::tie(v.valid,v.completed,v.remainingActions,v.countdownTicks);}
auto fields(NativeWizardController &v){return std::tuple_cat(fieldsV21(v),std::tie(v.spellbook,v.pendingCast));}
auto fields(NativeMixedTaskDriver &v){return std::tie(v.driver,v.pendingRoots);}
auto fieldsV19(NativeProviderState &v){return std::tuple_cat(fieldsV16(v),std::tie(v.ownerSources));}
auto fields(NativeCreatureProjectile &v){return std::tie(v.active,v.generation,v.spell,v.attacker,v.target,v.owner,v.damage,v.damageKind,v.remaining,v.placement,v.movement);}
auto fields(NativeWorldObject &v){return std::tie(v.active,v.id,v.objectType,v.category,v.position,v.health,v.maximumHealth,v.magnitude,v.spellGrant,v.owner);}
auto fields(NativeObservationPoint &v){return std::tie(v.position,v.owner,v.range,v.remaining,v.permanent,v.trueSight);}
auto fields(game::Pe32MapObservationIntel &v){return std::tie(v.lastSeenHolderOwner,v.ticksSinceSeen,v.scanCursor);}
bool hasNonDefaultMapObservationIntel(const game::Pe32MapObservationIntel &m){
  if(m.scanCursor!=0)return true;
  for(const auto &row:m.lastSeenHolderOwner)
    for(const auto owner:row)
      if(owner!=-1)return true;
  for(const auto &row:m.ticksSinceSeen)
    for(const auto age:row)
      if(age!=game::kPe32ObservationPointUnseenAge)return true;
  return false;
}
auto fields(NativeProviderState &v){return std::tuple_cat(fieldsV19(v),std::tie(v.wizards));}
auto fieldsV1(Continuation &v){return std::tie(v.world,v.execution,v.bindings,v.generations,v.scheduler,v.environment,v.seed,v.backend);}
auto fieldsV2(Continuation &v){return std::tie(v.world,v.execution,v.bindings,v.generations,v.scheduler,v.environment,v.seed,v.backend,v.maintenance,v.movement);}
auto fieldsV3(Continuation &v){return std::tie(v.world,v.execution,v.bindings,v.generations,v.scheduler,v.environment,v.seed,v.backend,v.maintenance,v.movement,v.originalBehaviorBindings,v.actions);}
auto fields(Continuation &v){return std::tie(v.world,v.execution,v.bindings,v.generations,v.scheduler,v.environment,v.seed,v.backend,v.maintenance,v.movement,v.originalBehaviorBindings,v.actions,v.native);}
template<class T>struct optional_type:std::false_type{};
template<class T>struct optional_type<std::optional<T>>:std::true_type{};
template<class T>struct vector_type:std::false_type{};
template<class T,class A>struct vector_type<std::vector<T,A>>:std::true_type{};
template<class T>struct array_type:std::false_type{};
template<class T,class A>struct vector_type<std::deque<T,A>>:std::true_type{};
template<class T,std::size_t N>struct array_type<std::array<T,N>>:std::true_type{};
struct Writer {
  unsigned version=16;bool compactModels=false;
  game::Bytes bytes;
  void word(std::uint32_t v){for(unsigned i=0;i<4;++i)bytes.push_back(std::uint8_t(v>>(8*i)));}
  template<class T>void value(T &v){
    if constexpr(std::is_same_v<T,model::AutonomousCreature>){
      std::apply([&](auto &...x){(value(x),...);},fields(v));
      if(version>=35)value(v.intelligence);
    }
    else if constexpr(std::is_same_v<T,NativeOwnerSourceSearch>){
      std::apply([&](auto &...x){(value(x),...);},fields(v));
      if(version>=35)value(v.bestStrategic);
    }
    else if constexpr(std::is_same_v<T,NativeProviderState>){word(v.present);if(v.present){if(version<5)std::apply([&](auto &...x){(value(x),...);},fieldsV4(v));else if(version==5)std::apply([&](auto &...x){(value(x),...);},fieldsV5(v));else if(version==6)std::apply([&](auto &...x){(value(x),...);},fieldsV6(v));else if(version==7)std::apply([&](auto &...x){(value(x),...);},fieldsV7(v));else if(version==8)std::apply([&](auto &...x){(value(x),...);},fieldsV8(v));else if(version==9)std::apply([&](auto &...x){(value(x),...);},fieldsV9(v));else if(version==10)std::apply([&](auto &...x){(value(x),...);},fieldsV10(v));else if(version==11)std::apply([&](auto &...x){(value(x),...);},fieldsV11(v));else if(version<17)std::apply([&](auto &...x){(value(x),...);},fieldsV16(v));else if(version<20)std::apply([&](auto &...x){(value(x),...);},fieldsV19(v));else {
      std::apply([&](auto &...x){(value(x),...);},fields(v));
      if(version>=22){
        compactModels=true;
        value(v.mixedSummonSources);
        compactModels=false;
      }
      if(version>=23){
        if(version<31){
          word(v.worldSummonGenerations.has_value());
          if(v.worldSummonGenerations){
            need(v.worldSummonGenerations->size()==8,"legacy World summon generation size");
            for(auto &x:*v.worldSummonGenerations)value(x);
          }
        }else value(v.worldSummonGenerations);
      }
      if(version>=24)value(v.mixedGroupBase);
      if(version>=26)value(v.mixedSourceSplits);
      if(version>=33){value(v.projectiles);value(v.worldObjects);value(v.observationPoints);}
      if(version>=34){value(v.mapObservationIntel);}
      if(version>=36){value(v.pe32PhaseSlots);value(v.nextPe32PhaseSlot);}
      if(version>=41){
        need(v.manaSpriteRespawnCells.size()<=512,"native mana sprite respawn cells limit");
        word(std::uint32_t(v.manaSpriteRespawnCells.size()));
        for(auto &cell:v.manaSpriteRespawnCells)value(cell);
        value(v.activeManaSpriteCount);
        need(v.collapseDeque.size()<=8192,"native collapse deque limit");
        word(std::uint32_t(v.collapseDeque.size()));
        for(auto &cell:v.collapseDeque)value(cell);
        if(v.ownerVisibility)value(v.ownerVisibility->glassesVisionTicks);
        if(v.regionalMaintenance)value(v.regionalMaintenance->pausedCatchup);
      }
      if(version>=48){
        need(v.dualOwnerBrainSnapshot.size()<=4u*1024u*1024u,"native dual owner brain snapshot limit");
        value(v.dualOwnerBrainSnapshot);
        need(v.actorMotionOverrides.size()<=256u,"native actor motion overrides limit");
        word(std::uint32_t(v.actorMotionOverrides.size()));
        for(auto &[slot,ov]:v.actorMotionOverrides){
          word(slot);
          value(ov.type_d8);
          word(ov.type_3c);
          value(ov.routeCostFactor);
          word(ov.bodyAsset);
        }
        if(v.regionalDanger)value(v.regionalDanger->inputs.ownerOrder);
        for(auto &o:v.worldObjects)value(o.region);
        if(v.wizards){
          for(auto &lease:v.wizards->blastPoolLeases)word(lease.occupiedMaskLow32);
          for(auto &ctrl:v.wizards->controllers)value(ctrl.canCastOnAllies);
        }
        if(v.ownerSources){
          need(v.ownerSources->actorAttachOnAdmit.size()<=256u,"native ownerSources actorAttachOnAdmit limit");
          value(v.ownerSources->actorAttachOnAdmit);
          need(v.ownerSources->actorSeenAliveGen.size()<=256u,"native ownerSources actorSeenAliveGen limit");
          value(v.ownerSources->actorSeenAliveGen);
        }
      }
    }}}
    else if constexpr(std::is_same_v<T,NativeWizardState>){
      std::apply([&](auto &...x){(value(x),...);},fieldsV20(v));
      if(version<31){
        need(v.usedSummonSlots.size()==8,"legacy wizard summon slot size");
        for(auto &x:v.usedSummonSlots)word(x!=0);
      }else value(v.usedSummonSlots);
      std::apply([&](auto &...x){(value(x),...);},fieldsV20Tail(v));
      if(version>=21)value(v.mixed);
      if(version>=31){value(v.bloodLustAsset);value(v.bloodLustSequence);}
      if(version>=32)std::apply([&](auto &...x){(value(x),...);},fieldsV32Tail(v));
      if(version>=37){
        std::vector<std::uint64_t> sfKeys;
        sfKeys.reserve(v.cachedSuperFireballWaves.size());
        for(const auto &kv:v.cachedSuperFireballWaves)sfKeys.push_back(kv.first);
        std::sort(sfKeys.begin(),sfKeys.end());
        need(sfKeys.size()<=32,"native super fireball cache limit");
        word(std::uint32_t(sfKeys.size()));
        for(std::uint64_t k:sfKeys){
          word(std::uint32_t(k>>32u));
          word(std::uint32_t(k&0xffffffffu));
          const auto &grid=v.cachedSuperFireballWaves.at(k);
          need(grid.size()<=8192,"native super fireball grid limit");
          word(std::uint32_t(grid.size()));
          for(int val:grid){int tmp=val;value(tmp);}
        }
        std::vector<std::uint64_t> ffKeys;
        ffKeys.reserve(v.fallingFireTiles.size());
        for(const auto &kv:v.fallingFireTiles)ffKeys.push_back(kv.first);
        std::sort(ffKeys.begin(),ffKeys.end());
        need(ffKeys.size()<=512,"native falling fire cache limit");
        word(std::uint32_t(ffKeys.size()));
        for(std::uint64_t k:ffKeys){
          word(std::uint32_t(k>>32u));
          word(std::uint32_t(k&0xffffffffu));
          int fineZ=v.fallingFireTiles.at(k).first;
          unsigned fallSpeed=v.fallingFireTiles.at(k).second;
          value(fineZ);value(fallSpeed);
        }
        std::vector<std::uint64_t> mmKeys;
        mmKeys.reserve(v.magicMistColumns.size());
        for(const auto &kv:v.magicMistColumns)mmKeys.push_back(kv.first);
        std::sort(mmKeys.begin(),mmKeys.end());
        need(mmKeys.size()<=64,"native magic mist cache limit");
        word(std::uint32_t(mmKeys.size()));
        for(std::uint64_t k:mmKeys){
          word(std::uint32_t(k>>32u));
          word(std::uint32_t(k&0xffffffffu));
          const auto &cols=v.magicMistColumns.at(k);
          std::vector<std::uint32_t> cKeys;
          cKeys.reserve(cols.size());
          for(const auto &ckv:cols)cKeys.push_back(ckv.first);
          std::sort(cKeys.begin(),cKeys.end());
          need(cKeys.size()<=1024,"native magic mist column limit");
          word(std::uint32_t(cKeys.size()));
          for(std::uint32_t ck:cKeys){
            word(ck);
            int minZ=cols.at(ck).first;
            int maxZ=cols.at(ck).second;
            value(minZ);value(maxZ);
          }
        }
        value(v.friendlyDamage);
      }
      if(version>=39){
        need(v.subvertedOwners.size()<=256,"native subverted owners limit");
        word(std::uint32_t(v.subvertedOwners.size()));
        for(const auto &kv:v.subvertedOwners){
          word(kv.first);
          int own=kv.second;
          value(own);
        }
      }
      if(version>=40){
        need(v.activeArtifacts.size()<=256,"native active artifacts slot limit");
        word(std::uint32_t(v.activeArtifacts.size()));
        for(const auto &kv:v.activeArtifacts){
          word(kv.first);
          need(kv.second.size()<=32,"native active artifacts per-slot limit");
          word(std::uint32_t(kv.second.size()));
          for(const auto &eff:kv.second){
            word(eff.first);
            word(eff.second);
          }
        }
        need(v.glassesSavedRange.size()<=256,"native glasses saved range limit");
        word(std::uint32_t(v.glassesSavedRange.size()));
        for(const auto &kv:v.glassesSavedRange){
          word(kv.first);
          int baseRange=kv.second;
          value(baseRange);
        }
      }
      if(version>=42){
        need(v.blastPoolLeases.size()<=256,"native blast pool lease limit");
        word(std::uint32_t(v.blastPoolLeases.size()));
        for(auto &lease:v.blastPoolLeases){
          word(lease.startTick);
          word(lease.admitted);
          word(lease.lowSlotCredits);
          value(lease.expireHistogram);
          need(lease.freedFireOrds.size()<=1024,"native blast pool freed ords limit");
          word(std::uint32_t(lease.freedFireOrds.size()));
          for(unsigned ord:lease.freedFireOrds)word(ord);
        }
        need(v.vineEntangleHeadCells.size()<=4096,"native vine head cells limit");
        word(std::uint32_t(v.vineEntangleHeadCells.size()));
        for(auto &cell:v.vineEntangleHeadCells)value(cell);
        std::vector<std::uint64_t> fskKeys;
        fskKeys.reserve(v.fireTileSpawnKinds.size());
        for(const auto &kv:v.fireTileSpawnKinds)fskKeys.push_back(kv.first);
        std::sort(fskKeys.begin(),fskKeys.end());
        need(fskKeys.size()<=4096,"native fire tile spawn kind limit");
        word(std::uint32_t(fskKeys.size()));
        for(std::uint64_t k:fskKeys){
          word(std::uint32_t(k>>32u));
          word(std::uint32_t(k&0xffffffffu));
          word(std::uint32_t(v.fireTileSpawnKinds.at(k)));
        }
        need(v.popEffectAllocTick.size()<=256,"native PoP alloc tick limit");
        word(std::uint32_t(v.popEffectAllocTick.size()));
        for(unsigned tk:v.popEffectAllocTick)word(tk);
        word(v.preClusterLowSlotCredits);
        need(v.pendingTeleports.size()<=256,"native pending teleports limit");
        word(std::uint32_t(v.pendingTeleports.size()));
        for(auto &pt:v.pendingTeleports){
          word(pt.actor);
          word(pt.remainingTicks);
          value(pt.destination);
          word(pt.airborneDrop?1u:0u);
        }
        need(v.holyWaterNodes.size()<=16384,"native holy water nodes limit");
        word(std::uint32_t(v.holyWaterNodes.size()));
        for(auto &hn:v.holyWaterNodes){
          word(hn.fireTick);
          value(hn.cell);
          value(hn.power);
          word(hn.source);
        }
      }
      if(version>=43){
        need(v.quickBattleRuntimes.size()<=16,"native quick battle runtimes limit");
        word(std::uint32_t(v.quickBattleRuntimes.size()));
        for(auto &qb:v.quickBattleRuntimes){
          word(qb.remainingLives);
          word(qb.respawnTimerTicks);
          word(qb.kills);
          word(qb.deaths);
          value(qb.score);
          word(qb.handicapPct);
        }
        word(v.manaSpriteRegenTicks);
      }
      if(version>=44){
        word(v.quickBattleRemainingTicks);
        word(v.quickBattleTimeExpired?1u:0u);
      }
      if(version>=45){
        need(v.disenchantNodes.size()<=16384,"native disenchant nodes limit");
        word(std::uint32_t(v.disenchantNodes.size()));
        for(auto &dn:v.disenchantNodes){
          word(dn.fireTick);
          value(dn.cell);
          value(dn.power);
          word(dn.owner);
        }
      }
      if(version>=46){
        for(int paid:v.brain1UnitsPaid){
          need(paid>=0&&paid<=100000,"native brain1 units paid bound");
          value(paid);
        }
      }
    }
    else if constexpr(std::is_same_v<T,NativeWizardEffect>){if(version<32)std::apply([&](auto &...x){(value(x),...);},fieldsV20(v));else std::apply([&](auto &...x){(value(x),...);},fields(v));}
    else if constexpr(std::is_same_v<T,NativeExtendedEffect>){
      std::apply([&](auto &...x){(value(x),...);},fields(v));
      if(version>=47){
        need(v.fireTileMeta.size()<=1024u,"native fire tile meta limit");
        value(v.fireTileMeta);
        need(v.fireTileBirthTicks.size()<=1024u,"native fire tile birth ticks limit");
        value(v.fireTileBirthTicks);
      }
    }
    else if constexpr(std::is_same_v<T,NativeWizardPlan>){if(version<21)std::apply([&](auto &...x){(value(x),...);},fieldsV20(v));else std::apply([&](auto &...x){(value(x),...);},fields(v));}
    else if constexpr(std::is_same_v<T,NativeWizardController>){if(version<21)std::apply([&](auto &...x){(value(x),...);},fieldsV20(v));else if(version<32)std::apply([&](auto &...x){(value(x),...);},fieldsV21(v));else{std::apply([&](auto &...x){(value(x),...);},fields(v));if(version>=37)value(v.scriptedActionTimers);if(version>=38){value(v.lastCastTick);value(v.castSpellsThisTick);}}}
    else if constexpr(std::is_same_v<T,NativeOwnerReplanning>){if(version<15)std::apply([&](auto &...x){(value(x),...);},fieldsV14(v));else std::apply([&](auto &...x){(value(x),...);},fields(v));}
    else if constexpr (std::is_same_v<T, NativeOwnerSources>) {
      if (version < 18)
        std::apply([&](auto &...x) { (value(x), ...); }, fieldsV17(v));
      else if (version < 19)
        std::apply([&](auto &...x) { (value(x), ...); }, fieldsV18(v));
      else {
        const bool prior = compactModels;
        compactModels = true;
        std::apply([&](auto &...x) { (value(x), ...); }, fields(v));
        compactModels = prior;
        if (version >= 26)
          value(v.splitReplanRoot);
        if (version >= 27)
          value(v.defence);
        if (version >= 28 && v.defence) {
          value(v.defence->guardSearch);
          value(v.defence->completedInteractionVisits);
        }
        if (version >= 29 && v.defence)
          value(v.defence->interaction);
        if (version >= 30 && v.defence)
          value(v.defence->bank);
        if (version >= 32)
          value(v.expandedPool);
      }
    }
    else if constexpr(std::is_same_v<T,NativeOwnerGroupPlanner>){if(version<14)std::apply([&](auto &...x){(value(x),...);},fieldsV13(v));else if(version<16)std::apply([&](auto &...x){(value(x),...);},fieldsV15(v));else if(version<18)std::apply([&](auto &...x){(value(x),...);},fieldsV17(v));else if(version<19)std::apply([&](auto &...x){(value(x),...);},fieldsV18(v));else std::apply([&](auto &...x){(value(x),...);},fields(v));}
    else if constexpr(std::is_same_v<T,NativeOwnerPlanner>){if(version>=19 && compactModels)std::apply([&](auto &...x){(value(x),...);},fieldsPlannerNoModel(v));else if(version<13)std::apply([&](auto &...x){(value(x),...);},fieldsV12(v));else if(version<17)std::apply([&](auto &...x){(value(x),...);},fieldsV16(v));else std::apply([&](auto &...x){(value(x),...);},fields(v));}
    else if constexpr(std::is_same_v<T,model::OwnerMemory>){if(version<12)std::apply([&](auto &...x){(value(x),...);},fieldsV11(v));else std::apply([&](auto &...x){(value(x),...);},fields(v));}
    else if constexpr(std::is_same_v<T,float>){std::uint32_t bits;static_assert(sizeof(v)==4);std::memcpy(&bits,&v,4);word(bits);}
    else if constexpr(std::is_integral_v<T> || std::is_enum_v<T>){
      if constexpr(std::is_integral_v<T> && std::is_unsigned_v<T> && sizeof(T)>4)need(v<=UINT32_MAX,"native command word overflow");
      word(std::uint32_t(v));
    }
    else if constexpr(std::is_same_v<T,std::set<int>>){
      need(v.size()<=4096,"native retreat region set limit");
      word(unsigned(v.size()));
      for(int id:v)value(id);
    }
    else if constexpr(optional_type<T>::value){word(v.has_value());if(v)value(*v);}
    else if constexpr(vector_type<T>::value){word(std::uint32_t(v.size()));for(auto &x:v)value(x);}
    else if constexpr(array_type<T>::value){for(auto &x:v)value(x);}
    else std::apply([&](auto &...x){(value(x),...);},fields(v));
  }
};
struct Reader {
  const game::Bytes &bytes;std::size_t pos=0;unsigned version=16;bool compactModels=false;
  std::uint32_t word(){need(bytes.size()-pos>=4,"truncated native command continuation");std::uint32_t v=0;for(unsigned i=0;i<4;++i)v|=std::uint32_t(bytes[pos++])<<(8*i);return v;}
  template<class T>void value(T &v){
    if constexpr(std::is_same_v<T,model::AutonomousCreature>){
      std::apply([&](auto &...x){(value(x),...);},fields(v));
      if(version>=35){
        value(v.intelligence);
        need(v.intelligence>=-1 && v.intelligence<=10000,"native creature intelligence bound");
      }
    }
    else if constexpr(std::is_same_v<T,NativeOwnerSourceSearch>){
      std::apply([&](auto &...x){(value(x),...);},fields(v));
      if(version>=35){
        value(v.bestStrategic);
        if(v.bestStrategic){
          need(v.bestStrategic->kind<=16u,"native strategic candidate kind");
          need(v.bestStrategic->duration>=0 && v.bestStrategic->duration<=1000000,
               "native strategic candidate duration");
          need(v.bestStrategic->score==v.bestStrategic->score &&
                   v.bestStrategic->score>=-1e6f && v.bestStrategic->score<=1e6f,
               "native strategic candidate score");
        }
      }
    }
    else if constexpr(std::is_same_v<T,NativeProviderState>){auto tag=word();need(tag<=1,"invalid native provider tag");v.present=tag!=0;if(v.present){if(version<5)std::apply([&](auto &...x){(value(x),...);},fieldsV4(v));else if(version==5)std::apply([&](auto &...x){(value(x),...);},fieldsV5(v));else if(version==6)std::apply([&](auto &...x){(value(x),...);},fieldsV6(v));else if(version==7)std::apply([&](auto &...x){(value(x),...);},fieldsV7(v));else if(version==8)std::apply([&](auto &...x){(value(x),...);},fieldsV8(v));else if(version==9)std::apply([&](auto &...x){(value(x),...);},fieldsV9(v));else if(version==10)std::apply([&](auto &...x){(value(x),...);},fieldsV10(v));else if(version==11)std::apply([&](auto &...x){(value(x),...);},fieldsV11(v));else if(version<17)std::apply([&](auto &...x){(value(x),...);},fieldsV16(v));else if(version<20)std::apply([&](auto &...x){(value(x),...);},fieldsV19(v));else {
      std::apply([&](auto &...x){(value(x),...);},fields(v));
      if(version>=22){
        compactModels=true;
        value(v.mixedSummonSources);
        compactModels=false;
      }
      if(version>=23){
        if(version<31){
          auto present=word();need(present<=1,"invalid World summon generation tag");
          if(present){v.worldSummonGenerations.emplace(8,0);for(auto &x:*v.worldSummonGenerations)value(x);}
          else v.worldSummonGenerations.reset();
        }else value(v.worldSummonGenerations);
      }
      if(version>=24)value(v.mixedGroupBase);
      if(version>=26)value(v.mixedSourceSplits);
      if(version>=33){value(v.projectiles);value(v.worldObjects);value(v.observationPoints);}
      if(version>=34){value(v.mapObservationIntel);}
      if(version>=36){value(v.pe32PhaseSlots);value(v.nextPe32PhaseSlot);}
      v.manaSpriteRespawnCells.clear();
      v.activeManaSpriteCount=0u;
      v.collapseDeque.clear();
      if(v.ownerVisibility)v.ownerVisibility->glassesVisionTicks.fill(0u);
      if(v.regionalMaintenance)v.regionalMaintenance->pausedCatchup=false;
      if(version>=41){
        const auto msCount=word();
        need(msCount<=512,"native mana sprite respawn cells limit");
        v.manaSpriteRespawnCells.resize(msCount);
        for(auto &cell:v.manaSpriteRespawnCells)value(cell);
        value(v.activeManaSpriteCount);
        need(v.activeManaSpriteCount<=512,"native active mana sprite count limit");
        const auto cdCount=word();
        need(cdCount<=8192,"native collapse deque limit");
        v.collapseDeque.resize(cdCount);
        for(auto &cell:v.collapseDeque)value(cell);
        if(v.ownerVisibility){
          value(v.ownerVisibility->glassesVisionTicks);
          for(auto ticks:v.ownerVisibility->glassesVisionTicks)
            need(ticks<=1000000u,"native glasses vision ticks bound");
        }
        if(v.regionalMaintenance)value(v.regionalMaintenance->pausedCatchup);
      }
      v.dualOwnerBrainSnapshot.clear();
      v.actorMotionOverrides.clear();
      if(v.regionalDanger)v.regionalDanger->inputs.ownerOrder={0,1,2,3,4,5,6,7};
      if(version>=48){
        value(v.dualOwnerBrainSnapshot);
        need(v.dualOwnerBrainSnapshot.size()<=4u*1024u*1024u,"native dual owner brain snapshot limit");
        const auto ovCount=word();
        need(ovCount<=256u,"native actor motion overrides count limit");
        for(std::uint32_t i=0u;i<ovCount;++i){
          const unsigned slot=word();
          NativeProviderState::ActorMotionOverride ov{};
          value(ov.type_d8);
          ov.type_3c=word();
          value(ov.routeCostFactor);
          ov.bodyAsset=word();
          v.actorMotionOverrides.emplace(slot,ov);
        }
        if(v.regionalDanger){
          value(v.regionalDanger->inputs.ownerOrder);
          for(int o:v.regionalDanger->inputs.ownerOrder)
            need(o>=0&&o<8,"native regional danger ownerOrder bound");
        }
        for(auto &o:v.worldObjects){
          value(o.region);
          need(o.region>=-2&&o.region<65536,"native world object region bound");
        }
        if(v.wizards){
          for(auto &lease:v.wizards->blastPoolLeases)lease.occupiedMaskLow32=word();
          for(auto &ctrl:v.wizards->controllers)value(ctrl.canCastOnAllies);
        }
        if(v.ownerSources){
          value(v.ownerSources->actorAttachOnAdmit);
          need(v.ownerSources->actorAttachOnAdmit.size()<=256u,"native ownerSources actorAttachOnAdmit limit");
          for(auto f:v.ownerSources->actorAttachOnAdmit)
            need(f<=1u,"native ownerSources actorAttachOnAdmit flag");
          value(v.ownerSources->actorSeenAliveGen);
          need(v.ownerSources->actorSeenAliveGen.size()<=256u,"native ownerSources actorSeenAliveGen limit");
        }
      }
    }}}
    else if constexpr(std::is_same_v<T,NativeWizardState>){
      std::apply([&](auto &...x){(value(x),...);},fieldsV20(v));
      if(version<31){
        v.usedSummonSlots.assign(8,0);
        for(auto &x:v.usedSummonSlots){auto b=word();need(b<=1,"invalid legacy summon slot flag");x=std::uint8_t(b);}
      }else{
        value(v.usedSummonSlots);
        for(auto x:v.usedSummonSlots)need(x<=1,"invalid wizard summon slot flag");
      }
      std::apply([&](auto &...x){(value(x),...);},fieldsV20Tail(v));
      if(version>=21)value(v.mixed);
      if(version>=31){value(v.bloodLustAsset);value(v.bloodLustSequence);}
      else{v.bloodLustAsset=0;v.bloodLustSequence=0;}
      if(version>=32)std::apply([&](auto &...x){(value(x),...);},fieldsV32Tail(v));
      v.cachedSuperFireballWaves.clear();
      v.fallingFireTiles.clear();
      v.magicMistColumns.clear();
      if(version>=37){
        const auto sfCount=word();
        need(sfCount<=32,"native super fireball cache limit");
        for(unsigned i=0;i<sfCount;++i){
          const std::uint64_t hi=word();
          const std::uint64_t lo=word();
          const std::uint64_t key=(hi<<32u)|lo;
          const auto gCount=word();
          need(gCount<=8192,"native super fireball grid limit");
          std::vector<int> grid(gCount);
          for(auto &val:grid)value(val);
          v.cachedSuperFireballWaves.emplace(key,std::move(grid));
        }
        const auto ffCount=word();
        need(ffCount<=512,"native falling fire cache limit");
        for(unsigned i=0;i<ffCount;++i){
          const std::uint64_t hi=word();
          const std::uint64_t lo=word();
          const std::uint64_t key=(hi<<32u)|lo;
          int fineZ=0;unsigned fallSpeed=0;
          value(fineZ);value(fallSpeed);
          v.fallingFireTiles.emplace(key,std::make_pair(fineZ,fallSpeed));
        }
        const auto mmCount=word();
        need(mmCount<=64,"native magic mist cache limit");
        for(unsigned i=0;i<mmCount;++i){
          const std::uint64_t hi=word();
          const std::uint64_t lo=word();
          const std::uint64_t key=(hi<<32u)|lo;
          const auto cCount=word();
          need(cCount<=1024,"native magic mist column limit");
          std::unordered_map<std::uint32_t,std::pair<int,int>> cols;
          cols.reserve(cCount);
          for(unsigned ci=0;ci<cCount;++ci){
            const std::uint32_t ck=word();
            int minZ=0,maxZ=0;
            value(minZ);value(maxZ);
            cols.emplace(ck,std::make_pair(minZ,maxZ));
          }
          v.magicMistColumns.emplace(key,std::move(cols));
        }
        value(v.friendlyDamage);
      }else{
        v.friendlyDamage={};
      }
      v.subvertedOwners.clear();
      if(version>=39){
        const auto soCount=word();
        need(soCount<=256,"native subverted owners limit");
        for(unsigned i=0;i<soCount;++i){
          const unsigned slot=word();
          int own=-1;
          value(own);
          v.subvertedOwners.emplace(slot,own);
        }
      }
      v.activeArtifacts.clear();
      v.glassesSavedRange.clear();
      if(version>=40){
        const auto aaCount=word();
        need(aaCount<=256,"native active artifacts slot limit");
        for(unsigned i=0;i<aaCount;++i){
          const unsigned slot=word();
          const auto eCount=word();
          need(eCount<=32,"native active artifacts per-slot limit");
          std::vector<std::pair<unsigned,unsigned>> list;
          list.reserve(eCount);
          for(unsigned j=0;j<eCount;++j){
            const unsigned objId=word();
            const unsigned rem=word();
            list.emplace_back(objId,rem);
          }
          v.activeArtifacts.emplace(slot,std::move(list));
        }
        const auto gsCount=word();
        need(gsCount<=256,"native glasses saved range limit");
        for(unsigned i=0;i<gsCount;++i){
          const unsigned slot=word();
          int baseRange=0;
          value(baseRange);
          v.glassesSavedRange.emplace(slot,baseRange);
        }
      }
      v.blastPoolLeases.clear();
      v.vineEntangleHeadCells.clear();
      v.fireTileSpawnKinds.clear();
      v.popEffectAllocTick.clear();
      v.preClusterLowSlotCredits=0u;
      v.pendingTeleports.clear();
      v.holyWaterNodes.clear();
      if(version>=42){
        const auto bpCount=word();
        need(bpCount<=256,"native blast pool lease limit");
        v.blastPoolLeases.resize(bpCount);
        for(auto &lease:v.blastPoolLeases){
          lease.startTick=word();
          lease.admitted=word();
          lease.lowSlotCredits=word();
          value(lease.expireHistogram);
          const auto foCount=word();
          need(foCount<=1024,"native blast pool freed ords limit");
          lease.freedFireOrds.resize(foCount);
          for(unsigned &ord:lease.freedFireOrds)ord=word();
        }
        const auto vhCount=word();
        need(vhCount<=4096,"native vine head cells limit");
        v.vineEntangleHeadCells.resize(vhCount);
        for(auto &cell:v.vineEntangleHeadCells)value(cell);
        const auto fskCount=word();
        need(fskCount<=4096,"native fire tile spawn kind limit");
        for(unsigned i=0;i<fskCount;++i){
          const std::uint64_t hi=word();
          const std::uint64_t lo=word();
          const std::uint64_t key=(hi<<32u)|lo;
          const unsigned kind=word();
          need(kind<=0xffffu,"native fire tile spawn kind bound");
          v.fireTileSpawnKinds.emplace(key,std::uint16_t(kind));
        }
        const auto popCount=word();
        need(popCount<=256,"native PoP alloc tick limit");
        v.popEffectAllocTick.resize(popCount);
        for(unsigned &tk:v.popEffectAllocTick)tk=word();
        v.preClusterLowSlotCredits=word();
        const auto ptCount=word();
        need(ptCount<=256,"native pending teleports limit");
        v.pendingTeleports.resize(ptCount);
        for(auto &pt:v.pendingTeleports){
          pt.actor=word();
          pt.remainingTicks=word();
          need(pt.remainingTicks<=10000u,"native pending teleport ticks bound");
          value(pt.destination);
          const unsigned dropFlag=word();
          need(dropFlag<=1u,"native pending teleport airborne flag");
          pt.airborneDrop=(dropFlag!=0u);
        }
        const auto hwCount=word();
        need(hwCount<=16384,"native holy water nodes limit");
        v.holyWaterNodes.resize(hwCount);
        for(auto &hn:v.holyWaterNodes){
          hn.fireTick=word();
          value(hn.cell);
          value(hn.power);
          hn.source=word();
        }
      }
      v.quickBattleRuntimes.clear();
      v.manaSpriteRegenTicks=0u;
      if(version>=43){
        const auto qbCount=word();
        need(qbCount<=16,"native quick battle runtimes limit");
        v.quickBattleRuntimes.resize(qbCount);
        for(auto &qb:v.quickBattleRuntimes){
          qb.remainingLives=word();
          need(qb.remainingLives<=20u,"native quick battle remaining lives bound");
          qb.respawnTimerTicks=word();
          need(qb.respawnTimerTicks<=1000u,"native quick battle respawn timer bound");
          qb.kills=word();
          qb.deaths=word();
          value(qb.score);
          qb.handicapPct=word();
          need(qb.handicapPct<=50u,"native quick battle handicap bound");
        }
        v.manaSpriteRegenTicks=word();
        need(v.manaSpriteRegenTicks<=1000000u,"native mana sprite regen ticks bound");
      }
      v.quickBattleRemainingTicks=0u;
      v.quickBattleTimeExpired=false;
      if(version>=44){
        v.quickBattleRemainingTicks=word();
        need(v.quickBattleRemainingTicks<=10000000u,"native quick battle remaining ticks bound");
        v.quickBattleTimeExpired=(word()!=0u);
      }
      v.disenchantNodes.clear();
      if(version>=45){
        const auto dnCount=word();
        need(dnCount<=16384,"native disenchant nodes limit");
        v.disenchantNodes.resize(dnCount);
        for(auto &dn:v.disenchantNodes){
          dn.fireTick=word();
          value(dn.cell);
          value(dn.power);
          dn.owner=word();
        }
      }
      v.brain1UnitsPaid={};
      if(version>=46){
        for(int &paid:v.brain1UnitsPaid){
          value(paid);
          need(paid>=0&&paid<=100000,"native brain1 units paid bound");
        }
      }
    }
    else if constexpr(std::is_same_v<T,NativeWizardEffect>){if(version<32)std::apply([&](auto &...x){(value(x),...);},fieldsV20(v));else std::apply([&](auto &...x){(value(x),...);},fields(v));}
    else if constexpr(std::is_same_v<T,NativeExtendedEffect>){
      std::apply([&](auto &...x){(value(x),...);},fields(v));
      v.fireTileMeta.clear();
      v.fireTileBirthTicks.clear();
      if(version>=47){
        value(v.fireTileMeta);
        need(v.fireTileMeta.size()<=1024u,"native fire tile meta limit");
        value(v.fireTileBirthTicks);
        need(v.fireTileBirthTicks.size()<=1024u,"native fire tile birth ticks limit");
      }
    }
    else if constexpr(std::is_same_v<T,NativeWizardPlan>){if(version<21)std::apply([&](auto &...x){(value(x),...);},fieldsV20(v));else std::apply([&](auto &...x){(value(x),...);},fields(v));}
    else if constexpr(std::is_same_v<T,NativeWizardController>){if(version<21)std::apply([&](auto &...x){(value(x),...);},fieldsV20(v));else if(version<32)std::apply([&](auto &...x){(value(x),...);},fieldsV21(v));else{std::apply([&](auto &...x){(value(x),...);},fields(v));if(version>=37)value(v.scriptedActionTimers);else v.scriptedActionTimers={};if(version>=38){value(v.lastCastTick);value(v.castSpellsThisTick);}else{v.lastCastTick.reset();v.castSpellsThisTick.fill(0u);}}}
    else if constexpr(std::is_same_v<T,NativeOwnerReplanning>){if(version<15)std::apply([&](auto &...x){(value(x),...);},fieldsV14(v));else std::apply([&](auto &...x){(value(x),...);},fields(v));}
    else if constexpr (std::is_same_v<T, NativeOwnerSources>) {
      if (version < 18)
        std::apply([&](auto &...x) { (value(x), ...); }, fieldsV17(v));
      else if (version < 19)
        std::apply([&](auto &...x) { (value(x), ...); }, fieldsV18(v));
      else {
        const bool prior = compactModels;
        compactModels = true;
        std::apply([&](auto &...x) { (value(x), ...); }, fields(v));
        compactModels = prior;
        if (version >= 26)
          value(v.splitReplanRoot);
        if (version >= 27)
          value(v.defence);
        if (version >= 28 && v.defence) {
          value(v.defence->guardSearch);
          value(v.defence->completedInteractionVisits);
        }
        if (version >= 29 && v.defence)
          value(v.defence->interaction);
        if (version >= 30 && v.defence)
          value(v.defence->bank);
        if (version >= 32)
          value(v.expandedPool);
      }
    }
    else if constexpr(std::is_same_v<T,NativeOwnerGroupPlanner>){if(version<14)std::apply([&](auto &...x){(value(x),...);},fieldsV13(v));else if(version<16)std::apply([&](auto &...x){(value(x),...);},fieldsV15(v));else if(version<18)std::apply([&](auto &...x){(value(x),...);},fieldsV17(v));else if(version<19)std::apply([&](auto &...x){(value(x),...);},fieldsV18(v));else std::apply([&](auto &...x){(value(x),...);},fields(v));}
    else if constexpr(std::is_same_v<T,NativeOwnerPlanner>){if(version>=19 && compactModels)std::apply([&](auto &...x){(value(x),...);},fieldsPlannerNoModel(v));else if(version<13)std::apply([&](auto &...x){(value(x),...);},fieldsV12(v));else if(version<17)std::apply([&](auto &...x){(value(x),...);},fieldsV16(v));else std::apply([&](auto &...x){(value(x),...);},fields(v));}
    else if constexpr(std::is_same_v<T,model::OwnerTaskProbe>){
      value(v.remaining);value(v.result);value(v.search);
      auto count=word();need(count<=4096,"native owner probe path limit");v.path.resize(count);for(auto &x:v.path)value(x);
    }
    else if constexpr(std::is_same_v<T,model::OwnerMemory>){if(version<12)std::apply([&](auto &...x){(value(x),...);},fieldsV11(v));else std::apply([&](auto &...x){(value(x),...);},fields(v));}
    else if constexpr(std::is_same_v<T,float>){auto bits=word();static_assert(sizeof(v)==4&&std::numeric_limits<float>::is_iec559);std::memcpy(&v,&bits,4);}
    else if constexpr(std::is_same_v<T,bool>){auto w=word();need(w<=1,"invalid native command boolean");v=w!=0;}
    else if constexpr(std::is_same_v<T,std::byte>){auto w=word();need(w<=255,"native command opaque byte overflow");v=std::byte(w);}
    else if constexpr(std::is_enum_v<T>) v=static_cast<T>(word());
    else if constexpr(std::is_integral_v<T>){
      auto w=word();
      if constexpr(std::is_signed_v<T>){
        const std::int64_t n=w<=0x7fffffff?std::int64_t(w):-1-std::int64_t(~w);
        need(n>=std::numeric_limits<T>::min()&&n<=std::numeric_limits<T>::max(),"native command signed field overflow");v=T(n);
      }else{need(w<=std::numeric_limits<T>::max(),"native command unsigned field overflow");v=T(w);}
    }else if constexpr(std::is_same_v<T,std::set<int>>){
      auto count=word();need(count<=4096,"native retreat region set limit");
      for(unsigned i=0;i<count;++i){int id=0;value(id);need(v.empty()||id>*v.rbegin(),"native retreat region set order");v.insert(id);}
    }else if constexpr(optional_type<T>::value){auto tag=word();need(tag<=1,"invalid native command optional");if(tag){v.emplace();value(*v);}else v.reset();}
    else if constexpr(vector_type<T>::value){
      auto count=word();
      constexpr unsigned limit=std::is_same_v<typename T::value_type,model::OwnerMemoryGroupNode>?251:
          std::is_same_v<typename T::value_type,float>?16384:
          std::is_same_v<typename T::value_type,std::uint8_t>?65536:
          (std::is_same_v<typename T::value_type,std::uint16_t> || std::is_same_v<typename T::value_type,NativeGeometryCell>)?524288:
          (std::is_same_v<typename T::value_type,NativeOpenNode> || std::is_same_v<typename T::value_type,NativeSearchNode> || std::is_same_v<typename T::value_type,model::NavigationProbeOpen> || std::is_same_v<typename T::value_type,model::NavigationProbeNode>)?65536:
          (std::is_same_v<typename T::value_type,model::DangerRow> || std::is_same_v<typename T::value_type,model::NavigationRegion> || std::is_same_v<typename T::value_type,model::RegionalOpenNode> || std::is_same_v<typename T::value_type,model::RegionalSearchRecord> || std::is_same_v<typename T::value_type,NativeSourcePlanner> || std::is_same_v<typename T::value_type,model::SourceGraphNode> || std::is_same_v<typename T::value_type,model::SourceNodeInformation> || std::is_same_v<typename T::value_type,unsigned>)?4096:
          std::is_same_v<typename T::value_type,model::Cell>?1024:
          std::is_same_v<typename T::value_type,model::CreatureOrder>?15:128;
      need(count<=limit,"native command continuation vector limit");v.resize(count);for(auto &x:v)value(x);
    }else if constexpr(array_type<T>::value){for(auto &x:v)value(x);}
    else std::apply([&](auto &...x){(value(x),...);},fields(v));
  }
};
} // namespace
void validate(const Continuation &c){
  const auto n=c.world.creatures.size();
  need(n>0&&n<=128&&c.execution.size()==n&&c.bindings.size()==n&&c.generations.size()==n,"native command continuation pool differs");
  need((c.maintenance.empty()&&c.movement.empty()) ||
       (c.maintenance.size()==n&&c.movement.size()==n),
       "native command behavior continuation pool differs");
  const auto d=c.world.dimensions;
  need(d.x>0&&d.x<=4096&&d.y>0&&d.y<=4096&&d.z>0&&d.z<=256,"native command dimensions out of bounds");
  const auto &a=c.actions;
  need((a.callbacks.empty()&&a.motion.empty()&&a.segments.empty()&&a.objects.heads.empty()&&a.objects.objects.empty()) ||
       (a.callbacks.size()==n&&a.motion.size()==n&&a.segments.size()==n&&c.maintenance.size()==n),
       "native command action continuation pool differs");
  if(!a.callbacks.empty()) {
    need(a.objects.dimensions.x==d.x&&a.objects.dimensions.y==d.y&&a.objects.dimensions.z==d.z&&
         a.objects.heads.size()==std::uint64_t(d.x)*d.y*d.z&&a.objects.heads.size()<=524288&&a.objects.objects.size()<=1024,
         "native command object action world differs");
    const std::uint16_t objCount16=static_cast<std::uint16_t>(a.objects.objects.size());
    if(objCount16==0u){
      const std::size_t hCount=a.objects.heads.size();
      const auto *hp=a.objects.heads.data();
      std::uint64_t acc=~std::uint64_t(0u);
      std::size_t i=0;
      for(;i+4u<=hCount;i+=4u){
        std::uint64_t w;
        std::memcpy(&w,hp+i,sizeof(w));
        acc&=w;
      }
      std::uint16_t tail=0xffffu;
      for(;i<hCount;++i)tail&=hp[i];
      need(acc==~std::uint64_t(0u)&&tail==0xffffu,"native command object head differs");
    }else{
      std::uint16_t badHead=0u;
      for(const std::uint16_t h:a.objects.heads)
        badHead|=static_cast<std::uint16_t>((h!=0xffffu)&(h>=objCount16));
      need(badHead==0u,"native command object head differs");
    }
    for(const auto &o:a.objects.objects)need(o.next==0xffff||o.next<a.objects.objects.size(),"native command object link differs");
    for(const auto &s:a.segments)need(s.count<=s.route.size()&&s.cursor<=s.count&&s.regionCursor<s.regionPath.size(),"native command segment cursor differs");
  }
  validateNativeWizards(c);
  const auto &native=c.native;
  if(native.present){
    need(c.originalBehaviorBindings&&a.callbacks.size()==n&&native.animation.size()==n&&native.search.size()==n&&native.initialization.size()==n,
         "native provider actor roots differ");
    need(native.cells.size()==std::uint64_t(d.x)*d.y*d.z&&native.cells.size()<=524288&&native.random.left<250&&native.random.right<250,
         "native provider geometry/random roots differ");
    need(native.displacementOwners.size()==n,"native displacement owner storage differs");for(auto owner:native.displacementOwners)need(owner>=0&&unsigned(owner)<n,"native displacement owner reference differs");
    need(native.routeMetadata.empty()||native.routeMetadata.size()==n,"native actor route metadata differs");
    need(native.route.scratch.count<=16&&native.route.scratch.cursor<=native.route.scratch.count&&native.route.active<=1&&native.route.mode<=1&&native.route.displacementContinuation<=1,"native actor route context differs");
    need(native.regions.size()<=4096&&native.regionalSearch.open.size()<=4096&&native.regionalSearch.records.size()<=4096,"native regional storage bound");
    const auto validRegion=[&](int id){return id>=0&&unsigned(id)<native.regions.size();};
    for(const auto &region:native.regions){const auto p=region.position;need(p.x>=0&&p.x<d.x&&p.y>=0&&p.y<d.y&&p.z>=0&&p.z<d.z,"native regional position/index differs");for(const auto &edge:region.connections)need(!edge.cost||(edge.cost>0&&validRegion(edge.destination)),"native regional edge differs");}
    for(const auto &route:a.segments)if(route.regionPending){need(native.route.useRegions&&route.regionCursor<50,"native regional continuation disabled");for(int id:route.regionPath)need(id==-1||validRegion(id),"native regional path reference differs");}
    const auto &search=native.regionalSearch;
    if(search.initialized){
      need(validRegion(search.start)&&validRegion(search.destination)&&validRegion(search.best),"native regional search roots differ");
      std::vector<std::uint8_t> seen(native.regions.size(),0u);
      for(const auto &node:search.records){
        need(validRegion(node.node)&&!seen[unsigned(node.node)]&&(node.predecessor==-1||validRegion(node.predecessor)),"native regional search record differs");
        seen[unsigned(node.node)]=1u;
      }
      need(seen[unsigned(search.start)]&&seen[unsigned(search.best)],"native regional search records absent");
      for(const auto &node:search.open)need(validRegion(node.node)&&seen[unsigned(node.node)],"native regional open reference differs");
    }
    else need(search.open.empty()&&search.records.empty(),"native absent regional search differs");
    if(native.regionalMaintenance){
      const auto &m=native.regionalMaintenance->state;
      need(native.route.useRegions&&!native.regions.empty(),"native graph maintenance requires regions");
      for(const auto &shape:native.regionalMaintenance->shapes)need(shape.height>=1&&shape.height<=5&&shape.width>=1&&shape.width<=2&&shape.movementKind>=0&&shape.movementKind<=3,"native graph maintenance shape");
      need(m.read<m.queue.size()&&m.write<m.queue.size()&&(m.active==-1||validRegion(m.active))&&m.other>=0&&unsigned(m.other)<=native.regions.size()&&m.stage>=0&&m.stage<=8&&m.height>=0&&m.height<=6&&m.remaining>=-1024&&m.remaining<=125&&!(m.opening&&m.closing),"native graph maintenance cursor");
      for(const auto &entry:m.queue)need((entry.node==-1||validRegion(entry.node))&&entry.mode>=-1&&entry.mode<=2&&entry.priority>=-1&&(entry.node==-1||(entry.mode>=0&&entry.priority>=0)),"native graph maintenance queue");
      for(const auto &edge:{m.working,m.previous})need(edge.cost>=0&&(!edge.cost||validRegion(edge.destination)),"native graph maintenance descriptor");
      const auto &probe=m.probe;need(probe.open.size()<=65536&&probe.records.size()<=65536,"native graph maintenance search bound");
      const auto validNode=[&](unsigned node){return node>=1&&node<=native.cells.size();};
      if(probe.initialized){
        std::vector<std::uint64_t> bits((native.cells.size()+63u)/64u,0u);
        auto hasBit=[&](unsigned node){const unsigned idx=node-1u;return (bits[idx>>6]&(std::uint64_t(1u)<<(idx&63u)))!=0u;};
        auto setBit=[&](unsigned node){const unsigned idx=node-1u;const std::uint64_t mask=std::uint64_t(1u)<<(idx&63u);const bool fresh=(bits[idx>>6]&mask)==0u;bits[idx>>6]|=mask;return fresh;};
        for(const auto &v:probe.records)need(validNode(v.node)&&setBit(v.node)&&(!v.record.predecessor||validNode(v.record.predecessor)),"native graph maintenance search record");
        need(validNode(probe.best)&&hasBit(probe.best),"native graph maintenance search best");
        for(const auto &v:probe.open)need(validNode(v.node)&&hasBit(v.node),"native graph maintenance open reference");
        for(const auto &v:probe.records)need(!v.record.predecessor||hasBit(v.record.predecessor),"native graph maintenance predecessor");
      }
      else need(probe.open.empty()&&probe.records.empty(),"native graph maintenance absent search");
    }
    if(native.regionalDanger){
      need(native.route.useRegions&&!native.regions.empty(),"native danger requires regions");
      const auto &in=native.regionalDanger->inputs;
      need(in.dimensions.x==d.x&&in.dimensions.y==d.y&&in.dimensions.z==d.z,"native danger dimensions");
      need(in.actors.size()==n,"native danger actor roots");
      for(unsigned i=0;i<n;++i)need(in.actors[i].slot==int(i),"native danger canonical actor slot");
      for(const auto &memories:in.memories)for(const auto &memory:memories)need(memory.actor.slot>=0&&unsigned(memory.actor.slot)<n&&(native.ownerKnowledge || memory.key==memory.actor.slot),"native danger remembered actor reference");
      model::validateRegionalDanger(native.regions,native.regionalDanger->state,in);
    }
    if(native.ownerVisibility){
      const auto &v=*native.ownerVisibility;
      need(native.ownerKnowledge.has_value()&&n<=125&&v.scan.capacity==125&&v.scan.phase<12&&v.definitions.size()==n&&v.observers.size()==n,"native visibility roots/cadence");
      for(unsigned i=0;i<n;++i){const auto &d=v.definitions[i];
        need(d.range>=0&&d.range<=128&&d.aimXY>=0&&d.aimXY<=64&&d.aimZ>=0&&d.aimZ<=128,"native visibility definition");
        for(const auto &offset:d.offsets)need(offset.x>=-128&&offset.x<=128&&offset.y>=-128&&offset.y<=128&&offset.z>=-128&&offset.z<=128,"native visibility eye offset");
        need(c.world.creatures[i].ai.owner>=0&&c.world.creatures[i].ai.owner<8&&c.actions.motion.at(i).direction<8,"native visibility actor");
        for(int observer:v.observers[i])need(observer>=-1&&(observer<0||unsigned(observer)<n),"native visibility observer reference");
      }
    }
    if(native.ownerKnowledge){
      need(native.regionalDanger.has_value(),"owner knowledge requires danger producer");
      model::validateOwnerKnowledge(*native.ownerKnowledge,n);
      const auto &knowledge=*native.ownerKnowledge;
      for(unsigned owner=0;owner<8;++owner){
        if(!native.ownerPlanner)for(const auto &r:knowledge.records[owner])need(!r.planning,"orphan planning observation");
        const auto &rows=native.regionalDanger->inputs.memories[owner];
        const auto &records=knowledge.records[owner];
        need(rows.size()==records.size(),"owner knowledge danger memory count");
        for(unsigned i=0;i<rows.size();++i){
          const auto &a=rows[i], &b=records[i].memory;
          const auto &aa=a.actor, &ba=b.actor;
          const bool same =
              a.key==b.key && a.observedTick==b.observedTick &&
              aa.slot==ba.slot && aa.owner==ba.owner && aa.region==ba.region &&
              aa.position==ba.position && aa.type==ba.type && aa.typeClass==ba.typeClass &&
              aa.height==ba.height && aa.width==ba.width && aa.movementKind==ba.movementKind &&
              aa.health==ba.health && aa.resource==ba.resource &&
              aa.maximumResource==ba.maximumResource &&
              aa.inventoryResource==ba.inventoryResource &&
              aa.threat==ba.threat && aa.aging==ba.aging && aa.attackRange==ba.attackRange &&
              aa.animationKind==ba.animationKind && aa.active==ba.active &&
              aa.ranged==ba.ranged && aa.flying==ba.flying && aa.flag104==ba.flag104 &&
              aa.status114==ba.status114 && aa.block7c==ba.block7c &&
              aa.block723==ba.block723 && aa.behavior14==ba.behavior14 &&
              aa.estimatedResource==ba.estimatedResource;
          need(same,"owner knowledge danger memory alias");
        }
      }
    }
    need((native.route.active!=0)==c.scheduler.continuation,"native shared request continuation alias differs");
    {
      const std::uint16_t n16=static_cast<std::uint16_t>(n);
      const auto *cp=native.cells.data();
      const std::size_t cCount=native.cells.size();
      std::uint16_t badOcc=0u;
      std::size_t i=0;
      for(;i+4u<=cCount;i+=4u){
        const std::uint16_t o0=cp[i].occupant;
        const std::uint16_t o1=cp[i+1].occupant;
        const std::uint16_t o2=cp[i+2].occupant;
        const std::uint16_t o3=cp[i+3].occupant;
        if((o0&o1&o2&o3)!=0xffffu){
          badOcc|=static_cast<std::uint16_t>((o0!=0xffffu)&(static_cast<std::uint16_t>(o0-1u)>=n16));
          badOcc|=static_cast<std::uint16_t>((o1!=0xffffu)&(static_cast<std::uint16_t>(o1-1u)>=n16));
          badOcc|=static_cast<std::uint16_t>((o2!=0xffffu)&(static_cast<std::uint16_t>(o2-1u)>=n16));
          badOcc|=static_cast<std::uint16_t>((o3!=0xffffu)&(static_cast<std::uint16_t>(o3-1u)>=n16));
        }
      }
      for(;i<cCount;++i){
        const std::uint16_t o=cp[i].occupant;
        badOcc|=static_cast<std::uint16_t>((o!=0xffffu)&(static_cast<std::uint16_t>(o-1u)>=n16));
      }
      need(badOcc==0u,"native provider occupant differs");
    }
    auto channel=[](const NativeAnimationChannel &ch){const auto &s=ch.state;need(s.forward.pc<=65536&&s.forward.elapsed<=s.forward.delay&&s.forward.breakFlag<=1&&s.reverseCursor<=s.reverseLength&&s.reverseLength<=65536,"native ANI continuation differs");};
    for(const auto &ani:native.animation){channel(ani.body);channel(ani.overlay);for(const auto &aux:ani.auxiliary)channel(aux);}
    for(const auto &ch:native.worldAnimation)channel(ch);
    need(native.projectiles.size()<=64,"native creature projectile pool limit");
    for(const auto &pr:native.projectiles)if(pr.active){
      need(pr.generation&&pr.spell>=93&&pr.spell<=102&&
           (pr.attacker==UINT32_MAX||pr.attacker<n)&&
           (pr.target==UINT32_MAX||pr.target<n)&&pr.owner>=0&&pr.owner<8&&
           pr.damage>=0&&pr.damage<=100000&&pr.damageKind<=3&&pr.remaining<=1024&&
           pr.placement.active&&pr.placement.initialized&&
           (pr.placement.type==2||pr.placement.type==3||pr.placement.type==4||
            pr.placement.type==5||pr.placement.type==34||pr.placement.type==46)&&
           pr.placement.units[0]<unsigned(d.x)*32u&&pr.placement.units[1]<unsigned(d.y)*32u&&
           pr.placement.units[2]<unsigned(d.z)*16u&&
           pr.movement.movement.motion.changes<=8192&&
           (pr.movement.candidate==reconstruction::NoCreature||pr.movement.candidate<n),
           "native creature projectile state");
    }
    need(native.worldObjects.size()<=128,"native world objects limit");
    for(const auto &o:native.worldObjects)if(o.active){
      need(unsigned(o.category)<=4&&o.position.x>=0&&o.position.x<d.x&&
           o.position.y>=0&&o.position.y<d.y&&o.position.z>=0&&o.position.z<d.z&&
           o.health<=o.maximumHealth&&o.maximumHealth<=100000&&o.magnitude<=100000&&
           o.spellGrant<104&&o.owner>=-1&&o.owner<8,
           "native world object state");
    }
    need(native.observationPoints.size()<=64,"native observation points limit");
    for(const auto &op:native.observationPoints){
      need(op.position.x>=0&&op.position.x<d.x&&op.position.y>=0&&op.position.y<d.y&&
           op.position.z>=0&&op.position.z<d.z&&op.owner>=0&&op.owner<8&&
           op.range>=0&&op.range<=128&&op.remaining<=1000000,
           "native observation point state");
    }
    need(native.pe32PhaseSlots.empty()||native.pe32PhaseSlots.size()==n,"native pe32PhaseSlots size differs");
    for(unsigned ps:native.pe32PhaseSlots)need(ps==UINT32_MAX||ps<=4096u,"native pe32PhaseSlot bound");
    need(native.nextPe32PhaseSlot<=4096u,"native nextPe32PhaseSlot bound");
    need(native.mapObservationIntel.scanCursor>=0&&
         native.mapObservationIntel.scanCursor<int(game::kPe32MaxMapObservationPoints),
         "native map observation intel cursor");
    for(const auto &row:native.mapObservationIntel.lastSeenHolderOwner)
      for(const auto owner:row)
        need(owner>=-1&&owner<8,"native map observation intel owner");
  }else need(native.animation.empty()&&native.cells.empty()&&native.search.empty()&&native.initialization.empty()&&native.regions.empty()&&!native.regionalSearch.initialized&&native.regionalSearch.open.empty()&&native.regionalSearch.records.empty()&&native.regionalRiskPowers==std::array<unsigned,2>{}&&!native.regionalMaintenance&&!native.regionalDanger&&!native.ownerKnowledge&&!native.ownerVisibility&&!native.ownerPlanner&&!native.ownerSources&&native.projectiles.empty()&&native.worldObjects.empty()&&native.observationPoints.empty()&&!hasNonDefaultMapObservationIntel(native.mapObservationIntel)&&native.dualOwnerBrainSnapshot.empty(),"absent native provider roots differ");
  validateNativeOwnerPlanner(c);
  need(c.scheduler.cursor>=0&&unsigned(c.scheduler.cursor)<n&&c.scheduler.phase20>=0&&c.scheduler.phase20<20&&c.scheduler.phase90>=0&&c.scheduler.phase90<90,"native command scheduler out of bounds");
  need(c.backend.size()<=65536,"native command backend continuation limit");
  auto reference=[&](int v){need(v==-1||(v>=0&&unsigned(v)<n),"native command actor reference out of bounds");};
  for(unsigned i=0;i<n;++i){
    const auto &a=c.world.creatures[i];const auto &e=c.execution[i];
    need(a.ai.slot==i&&c.generations[i]!=0&&a.ai.owner>=0&&a.ai.owner<8&&unsigned(c.bindings[i])<=(c.originalBehaviorBindings?16u:4u),"native command actor identity out of bounds");
    need(a.ai.position.x>=0&&a.ai.position.x<d.x&&a.ai.position.y>=0&&a.ai.position.y<d.y&&a.ai.position.z>=0&&a.ai.position.z<d.z,"native command actor position out of bounds");
    reference(a.ai.target);reference(a.alternateTarget);reference(a.castSource);reference(a.castTarget);reference(e.follow);
    need(e.orders.size()<=15&&e.queuedCount==e.orders.size(),"native command queue count differs");
    std::array<unsigned,15> serials{};
    std::size_t serialCount=0;
    unsigned maxSerial=0;
    bool cursorFound=false;
    for(const auto &o:e.orders){
      need(o.serial!=0,"native command queue serial differs");
      for(std::size_t k=0;k<serialCount;++k)
        need(serials[k]!=o.serial,"native command queue serial differs");
      serials[serialCount++]=o.serial;
      if(o.serial>maxSerial)maxSerial=o.serial;
      if(e.orderCursor && *e.orderCursor==o.serial)cursorFound=true;
      reference(o.target);
      if(o.kind==3)need(o.target>=0,"native command target order is missing its actor");
    }
    need(e.nextOrderSerial!=0&&(serialCount==0||e.nextOrderSerial>maxSerial),"native command next serial is exhausted");
    if(!e.orders.empty())need((e.orderCursor&&cursorFound)||(!e.orderCursor&&e.queuedFlag),"unsafe native command queue continuation");
  }
}
game::Bytes encode(const Continuation &input, unsigned version){
  const bool extended=(input.native.ownerSources &&
      (input.native.ownerSources->automatic || std::any_of(input.native.ownerSources->planners.begin(),input.native.ownerSources->planners.end(),[](const auto &row){return row.planner&&row.planner->grouped&&row.planner->grouped->perMember;}))) ||
      (input.native.ownerPlanner && input.native.ownerPlanner->grouped && input.native.ownerPlanner->grouped->perMember);
  const bool driver=input.native.ownerSources && input.native.ownerSources->driver.has_value();
  const bool mixedGraph=input.native.ownerSources && input.native.wizards;
  const bool defence=input.native.ownerSources && input.native.ownerSources->defence;
  const bool guard=defence && input.native.ownerSources->defence->guarding();
  const bool interaction=defence && input.native.ownerSources->defence->interaction;
  const bool bank=defence && input.native.ownerSources->defence->bank;
  const bool extendedRoster=input.world.creatures.size()>8 ||
      (input.native.wizards && (input.native.wizards->usedSummonSlots.size()!=8 ||
                                input.native.wizards->bloodLustAsset ||
                                input.native.wizards->bloodLustSequence)) ||
      (input.native.worldSummonGenerations && input.native.worldSummonGenerations->size()!=8);
  const bool stageS6=
      (input.native.wizards &&
       (!input.native.wizards->spellMeta.empty() ||
        !input.native.wizards->ingredientRecipes.empty() ||
        input.native.wizards->economy.originalRules ||
        input.native.wizards->interruptions != 0 ||
        input.native.wizards->subversions != 0 ||
        input.native.wizards->teleports != 0 ||
        input.native.wizards->terrainEdits != 0 ||
        input.native.wizards->dispels != 0 ||
        input.native.wizards->strategic.enabled ||
        std::any_of(input.native.wizards->controllers.begin(),
                    input.native.wizards->controllers.end(),
                    [](const auto &v){return v.spellbook.enabled || v.pendingCast.has_value();}) ||
        std::any_of(input.native.wizards->effects.begin(),
                    input.native.wizards->effects.end(),
                    [](const auto &e){return e.extended.has_value();}))) ||
      (input.native.ownerSources && input.native.ownerSources->expandedPool);
  const bool stageS5=!input.native.projectiles.empty() ||
      !input.native.worldObjects.empty() || !input.native.observationPoints.empty();
  const bool hasObsIntel=hasNonDefaultMapObservationIntel(input.native.mapObservationIntel);
  const bool hasV35State=
      std::any_of(input.world.creatures.begin(),input.world.creatures.end(),
                  [](const auto &a){return a.intelligence>=0;}) ||
      (input.native.ownerSources && input.native.ownerSources->search &&
       input.native.ownerSources->search->bestStrategic.has_value());
  const bool hasV36State=
      !input.native.pe32PhaseSlots.empty() || input.native.nextPe32PhaseSlot!=0u;
  const bool hasV37State=
      input.native.wizards &&
      (!input.native.wizards->cachedSuperFireballWaves.empty() ||
       !input.native.wizards->fallingFireTiles.empty() ||
       !input.native.wizards->magicMistColumns.empty() ||
       std::any_of(input.native.wizards->friendlyDamage.begin(),
                   input.native.wizards->friendlyDamage.end(),
                   [](const auto &row){
                     return std::any_of(row.begin(),row.end(),[](unsigned d){return d!=0u;});
                   }) ||
       std::any_of(input.native.wizards->controllers.begin(),
                   input.native.wizards->controllers.end(),
                   [](const auto &ctrl){
                     return std::any_of(ctrl.scriptedActionTimers.begin(),
                                        ctrl.scriptedActionTimers.end(),
                                        [](const auto &rt){return rt.valid;});
                   }));
  const bool hasV38State=
      input.native.wizards &&
      std::any_of(input.native.wizards->controllers.begin(),
                  input.native.wizards->controllers.end(),
                  [](const auto &ctrl){return ctrl.lastCastTick.has_value();});
  const bool hasV39State=
      input.native.wizards && !input.native.wizards->subvertedOwners.empty();
  const bool hasV40State=
      input.native.wizards && (!input.native.wizards->activeArtifacts.empty() ||
                               !input.native.wizards->glassesSavedRange.empty());
  const bool hasV41State=
      input.native.present &&
      (!input.native.manaSpriteRespawnCells.empty() ||
       input.native.activeManaSpriteCount!=0u ||
       !input.native.collapseDeque.empty() ||
       (input.native.ownerVisibility &&
        std::any_of(input.native.ownerVisibility->glassesVisionTicks.begin(),
                    input.native.ownerVisibility->glassesVisionTicks.end(),
                    [](unsigned t){return t!=0u;})) ||
       (input.native.regionalMaintenance && input.native.regionalMaintenance->pausedCatchup));
  const bool hasV42State=
      input.native.wizards &&
      (!input.native.wizards->blastPoolLeases.empty() ||
       !input.native.wizards->vineEntangleHeadCells.empty() ||
       !input.native.wizards->fireTileSpawnKinds.empty() ||
       !input.native.wizards->popEffectAllocTick.empty() ||
       input.native.wizards->preClusterLowSlotCredits!=0u ||
       !input.native.wizards->pendingTeleports.empty() ||
       !input.native.wizards->holyWaterNodes.empty());
  const bool hasV43State=
      input.native.wizards &&
      (!input.native.wizards->quickBattleRuntimes.empty() ||
       input.native.wizards->manaSpriteRegenTicks!=0u);
  const bool hasV44State=
      input.native.wizards &&
      (input.native.wizards->quickBattleRemainingTicks!=0u ||
       input.native.wizards->quickBattleTimeExpired);
  const bool hasV45State=
      input.native.wizards && !input.native.wizards->disenchantNodes.empty();
  const bool hasV46State=
      input.native.wizards &&
      std::any_of(input.native.wizards->brain1UnitsPaid.begin(),
                  input.native.wizards->brain1UnitsPaid.end(),
                  [](int paid){return paid!=0;});
  const bool hasV47State=
      input.native.wizards &&
      std::any_of(input.native.wizards->effects.begin(),
                  input.native.wizards->effects.end(),
                  [](const auto &e){
                    return e.extended &&
                           (!e.extended->fireTileMeta.empty() ||
                            !e.extended->fireTileBirthTicks.empty());
                  });
  const bool hasNonIdentityOwnerOrder =
      input.native.regionalDanger &&
      input.native.regionalDanger->inputs.ownerOrder != std::array<int,8>{0,1,2,3,4,5,6,7};
  const bool hasNonDefaultWorldObjectRegion =
      std::any_of(input.native.worldObjects.begin(),input.native.worldObjects.end(),
                  [](const auto &o){return o.region!=-2;});
  const bool hasNonZeroBlastOccupiedMask =
      input.native.wizards &&
      std::any_of(input.native.wizards->blastPoolLeases.begin(),
                  input.native.wizards->blastPoolLeases.end(),
                  [](const auto &l){return l.occupiedMaskLow32!=0u;});
  const bool hasOwnerSourceAdmitTracking =
      input.native.ownerSources &&
      (!input.native.ownerSources->actorAttachOnAdmit.empty() ||
       !input.native.ownerSources->actorSeenAliveGen.empty());
  const bool hasCanCastOnAllies =
      input.native.wizards &&
      std::any_of(input.native.wizards->controllers.begin(),
                  input.native.wizards->controllers.end(),
                  [](const auto &ctrl){return ctrl.canCastOnAllies;});
  const bool hasV48State=!input.native.dualOwnerBrainSnapshot.empty()||!input.native.actorMotionOverrides.empty()||hasNonIdentityOwnerOrder||hasNonDefaultWorldObjectRegion||hasNonZeroBlastOccupiedMask||hasOwnerSourceAdmitTracking||hasCanCastOnAllies;
  if(!version && hasV48State)version=48;
  if(!version && hasV47State)version=47;
  if(!version && hasV46State)version=46;
  if(!version && hasV45State)version=45;
  if(!version && hasV44State)version=44;
  if(!version && hasV43State)version=43;
  if(!version && hasV42State)version=42;
  if(!version && hasV41State)version=41;
  if(!version && hasV40State)version=40;
  if(!version && hasV39State)version=39;
  if(!version && hasV38State)version=38;
  if(!version && hasV37State)version=37;
  if(!version && hasV36State)version=36;
  if(!version && hasV35State)version=35;
  if(!version && hasObsIntel)version=34;
  if(!version && stageS5)version=33;
  if(!version && stageS6)version=32;
  if(!version && extendedRoster)version=31;
  if(!version && bank)version=30;
  if(!version && interaction)version=29;
  if(!version && guard)version=28;
  if(!version && defence)version=27;
  if(!version && input.native.mixedSourceSplits)version=26;
  if(!version && mixedGraph)version=25;
  if(!version && input.native.mixedGroupBase)version=24;
  if(!version && input.native.worldSummonGenerations)version=23;
  if(!version && input.native.mixedSummonSources)version=22;
  if(!version && input.native.wizards)version=input.native.wizards->mixed?21:20;
  if(!version && driver)version=19;
  if(!version && extended)version=18;
  if(!version)version=input.native.ownerSources || (input.native.ownerPlanner && !input.native.ownerPlanner->members.empty())?17:16;
  validate(input);need(version>=1&&version<=48,"unsupported native command write version");
  if(version<48)need(!hasV48State,"legacy command write loses v48 dual owner brain snapshot");
  if(version<47)need(!hasV47State,"legacy command write loses v47 fire tile overflow meta/birth ticks");
  if(version<46)need(!hasV46State,"legacy command write loses v46 brain1 planning units paid");
  if(version<45)need(!hasV45State,"legacy command write loses v45 disenchant wave nodes");
  if(version<44)need(!hasV44State,"legacy command write loses v44 quick battle game timer state");
  if(version<43)need(!hasV43State,"legacy command write loses v43 quick battle lives/score/mana sprite regen state");
  if(version<42)need(!hasV42State,"legacy command write loses v42 blast lease/fire/teleport/holy water state");
  if(version<41)need(!hasV41State,"legacy command write loses v41 mana sprite/collapse/glasses/catchup state");
  if(version<40)need(!hasV40State,"legacy command write loses v40 glasses vision state");
  if(version<39)need(!hasV39State,"legacy command write loses v39 subverted owner attribution");
  if(version<38)need(!hasV38State,"legacy command write loses v38 per-tick spell burst guard state");
  if(version<37)need(!hasV37State,"legacy command write loses v37 spell blast/mist/fire caches");
  if(version<36)need(!hasV36State,"legacy command write loses v36 PE32 phase slots");
  if(version<35)need(!hasV35State,"legacy command write loses v35 creature intelligence/strategic search candidate");
  if(version<34)need(!hasObsIntel,"legacy command write loses map observation point intel");
  if(version<33)need(!stageS5,"legacy command write loses S5 projectiles/objects/observation points");
  if(version<32)need(!stageS6,"legacy command write loses Stage S6 wizard/strategic state");
  if(version<4)need(!input.native.present,"legacy command write loses native providers");
  if(version<3)need(!input.originalBehaviorBindings&&input.actions.callbacks.empty(),"legacy command write loses action state");
  if(version==1)need(input.maintenance.empty()&&input.movement.empty(),"legacy command write loses behavior state");
  if(version>=19 && input.native.ownerSources){
    need(input.native.ownerPlanner.has_value(),"shared source model missing");const auto &shared=input.native.ownerPlanner->model;
    for(const auto &row:input.native.ownerSources->planners)if(row.planner)need(sameBrainModel(row.planner->model,shared),"source model differs from shared v19 model");
    if(input.native.ownerSources->search)need(sameBrainModel(input.native.ownerSources->search->scratch.model,shared),"search model differs from shared v19 model");
  }
  if(version<20)need(!input.native.wizards,"legacy command write loses wizard state");
  if(version<31)need(!extendedRoster,"legacy command write loses extended roster state");
  if(version<30)need(!bank,"legacy command write loses mixed general bank state");
  if(version<29)need(!interaction,"legacy command write loses interaction queue state");
  if(version<28)need(!guard,"legacy command write loses guard queue state");
  if(version<27)need(!defence,"legacy command write loses retreat queue state");
  if(version<26)need(!input.native.mixedSourceSplits,"legacy command write loses mixed source split decisions");
  if(version<25)need(!mixedGraph,"legacy command write loses the mixed source graph");
  if(version<24)need(!input.native.mixedGroupBase,"legacy command write loses mixed group source ownership");
  if(version<23)need(!input.native.worldSummonGenerations,"legacy command write loses World summon generations");
  if(version<22)need(!input.native.mixedSummonSources,"legacy command write loses summon planner sources");
  if(version<21&&input.native.wizards)need(!input.native.wizards->mixed,"legacy command write loses mixed task driver");
  if(version<19)need(!driver,"legacy command write loses ordinary brain driver");
  if(version<18)need(!extended,"legacy command write loses automatic sources");
  if(version<17)need(!input.native.ownerSources && (!input.native.ownerPlanner || input.native.ownerPlanner->members.empty()),"legacy command write loses friendly sources");
  if(version<16 && input.native.ownerPlanner && input.native.ownerPlanner->grouped)need(!input.native.ownerPlanner->grouped->scheduler,"legacy command write loses owner scheduler");
  if(version<15 && input.native.ownerPlanner && input.native.ownerPlanner->grouped && input.native.ownerPlanner->grouped->replanning)need(!input.native.ownerPlanner->grouped->replanning->eventInputs,"legacy command write loses task event inputs");
  if(version<14 && input.native.ownerPlanner && input.native.ownerPlanner->grouped)need(!input.native.ownerPlanner->grouped->replanning,"legacy command write loses replanning");
  if(version<13 && input.native.ownerPlanner)need(!input.native.ownerPlanner->grouped,"legacy command write loses grouped planner");
  if(version<12){need(!input.native.ownerPlanner,"legacy command write loses owner planner");if(input.native.ownerKnowledge)for(const auto &rows:input.native.ownerKnowledge->records)for(const auto &r:rows)need(!r.planning,"legacy command write loses planning observation");}
  if(version<11)need(!input.native.ownerVisibility,"legacy command write loses owner visibility");
  if(version<10)need(!input.native.ownerKnowledge,"legacy command write loses owner knowledge");
  if(version<9)need(!input.native.regionalDanger,"legacy command write loses danger production");
  if(version<8)need(!input.native.regionalMaintenance,"legacy command write loses graph maintenance");
  if(version<7&&input.native.present){need(!input.native.route.useRegions&&input.native.regions.empty()&&!input.native.regionalSearch.initialized&&input.native.regionalSearch.open.empty()&&input.native.regionalSearch.records.empty()&&input.native.regionalRiskPowers==std::array<unsigned,2>{},"legacy command write loses regional navigation");}
  if(version<6&&input.native.present){need(!input.native.route.displacementContinuation,"legacy command write loses displacement continuation");for(auto owner:input.native.displacementOwners)need(!owner,"legacy command write loses displacement owners");}
  if(version<5&&input.native.present){auto q=input.native.route;model::ActorRouteContext empty;Writer actual,zero;actual.value(q);zero.value(empty);need(actual.bytes==zero.bytes&&input.native.routeMetadata.empty(),"legacy command write loses actor request");for(const auto &s:input.native.search)need(!s.initialized&&s.open.empty()&&s.records.empty(),"legacy actor search cannot migrate to shared request");for(const auto &a:input.world.creatures)need(!a.ai.motion,"legacy relative sample cursor cannot migrate during motion");}
  auto c=input;Writer w;w.version=version;w.bytes={'C','M','D','1'};w.word(version);
  if(version==1)std::apply([&](auto &...x){(w.value(x),...);},fieldsV1(c));
  else if(version==2)std::apply([&](auto &...x){(w.value(x),...);},fieldsV2(c));
  else if(version==3)std::apply([&](auto &...x){(w.value(x),...);},fieldsV3(c));
  else w.value(c);
  need(w.bytes.size()<=16*1024*1024,"native command encoded continuation limit");return w.bytes;
}
Continuation decode(const game::Bytes &bytes){
  need(bytes.size()>=8&&bytes.size()<=16*1024*1024&&game::Bytes(bytes.begin(),bytes.begin()+4)==game::Bytes{'C','M','D','1'},"unknown native command continuation");
  Reader r{bytes,4};const auto version=r.word();need(version>=1&&version<=48,"unsupported native command continuation version");Continuation c;r.version=version;
  if(version==1)std::apply([&](auto &...x){(r.value(x),...);},fieldsV1(c));
  else if(version==2)std::apply([&](auto &...x){(r.value(x),...);},fieldsV2(c));
  else if(version==3)std::apply([&](auto &...x){(r.value(x),...);},fieldsV3(c));
  else r.value(c);
  need(r.pos==bytes.size(),"trailing native command continuation");
  if(version<6&&c.native.present)c.native.displacementOwners.resize(c.world.creatures.size());
  if(version==4&&c.native.present){for(const auto &s:c.native.search)need(!s.initialized&&s.open.empty()&&s.records.empty(),"legacy actor search cannot migrate to shared request");for(const auto &a:c.world.creatures)need(!a.ai.motion,"legacy relative sample cursor cannot migrate during motion");}
  if(version<25)need(!c.native.ownerSources || !c.native.wizards,"mixed source graph requires version 25");
  if(version>=19 && c.native.ownerSources){need(c.native.ownerPlanner.has_value(),"shared source model missing");
    const auto &shared=c.native.ownerPlanner->model;for(auto &row:c.native.ownerSources->planners)if(row.planner)row.planner->model=shared;
    if(c.native.ownerSources->search)c.native.ownerSources->search->scratch.model=shared;
  }
  if (c.native.ownerVisibility && c.world.localOwner >= 0 && c.world.localOwner < 8)
    c.native.ownerVisibility->scan.localPlayer = c.world.localOwner;
  validate(c);return c;
}
} // namespace mnm::command_session
