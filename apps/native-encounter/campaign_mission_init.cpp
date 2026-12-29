#include "campaign_mission_internal.hpp"
#include "pe32_dual_owner_brain.hpp"
#include "spell_catalog.hpp"
#include "../../game/simulation/pe32_terrain_placement_intel.hpp"
#include "../command-session/native_geometry.hpp"
#include "../command-session/native_regional.hpp"
#include "../../reconstruction/animation/controller.hpp"
#include "../../reconstruction/creature-ai/regional_navigation.hpp"
#include "species.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <unordered_map>

namespace mnm::encounter {
using namespace mission_detail;
namespace {

int lookupDeployOffset(const std::vector<std::pair<std::int32_t, std::int32_t>> &tbl,
                       std::int32_t id) {
  for (const auto &[k, v] : tbl) {
    if (k == id)
      return std::clamp(int(v), -100, 100);
  }
  return 0;
}

} // namespace

CampaignMissionSession::CampaignMissionSession(Profile profile,
                                               std::shared_ptr<const cs::Runtime> runtime,
                                               cs::LiveSession session,
                                               game::ScenarioRunner runner,
                                               CampaignMissionConfig config)
    : profile_(std::move(profile)),
      runtime_(std::move(runtime)),
      session_(std::move(session)),
      runner_(std::move(runner)),
      config_(std::move(config)),
      doors_(config_.doorCatalog) {
  for (std::int32_t flagId : config_.initialCampaignFlags) {
    if (flagId >= 0 &&
        flagId < static_cast<std::int32_t>(game::simulation::kPe32EvtFlagArraySize)) {
      runner_.setFlag(flagId, true);
    }
  }
  initializeBindings();
  syncDiplomacyToSession();
  // Exact Chaos.exe 0x004879b0..0x004879e5 (Doors::LoadConfig G07/G08):
  // Post-load full-map scan over all cells marking unlocked door tiles
  // (TerrainDef[+0xac] != 0xff && DoorDef.ObjectNum == -1) with flags |= 0x0080.
  if (!profile_.native.terrain.empty() && !config_.doorCatalog.specs.empty()) {
    session_.mutate([&](cs::Continuation &c) {
      bool anyChanged = false;
      for (auto &cell : c.native.cells) {
        if (cell.kind == 0u || cell.kind >= profile_.native.terrain.size())
          continue;
        const std::uint8_t doorIdx = std::to_integer<std::uint8_t>(
            profile_.native.terrain[cell.kind].unknown_98[0x14]);
        if (doorIdx == 0xffu)
          continue;
        if (const auto *spec = config_.doorCatalog.find(doorIdx)) {
          const std::int32_t objNum = spec->requiredObjectNum.value_or(-1);
          const std::uint16_t nextFlags =
              game::pe32DoorPostLoadTileFlags(cell.flags, true, objNum);
          if (nextFlags != cell.flags) {
            cell.flags = nextFlags;
            anyChanged = true;
          }
        }
      }
      if (anyChanged) {
        ++c.native.cellEpoch;
        c.native.geometryCache.reset();
      }
    });
  }
  initializeChangedLocationSnapshots(session_.continuation());
  stampTriggerLocationCells();
  for (const auto &obj : session_.continuation().native.worldObjects) {
    if (obj.active)
      knownActiveWorldObjects_.insert(obj.id);
  }
}

CampaignMissionSession::CampaignMissionSession(CheckpointRestoreTag,
                                               Profile profile,
                                               std::shared_ptr<const cs::Runtime> runtime,
                                               cs::LiveSession session,
                                               game::ScenarioRunner runner,
                                               CampaignMissionConfig config)
    : profile_(std::move(profile)),
      runtime_(std::move(runtime)),
      session_(std::move(session)),
      runner_(std::move(runner)),
      config_(std::move(config)),
      doors_(config_.doorCatalog) {}

CampaignMissionSession CampaignMissionSession::create(const Profile &profile,
                                                      unsigned seed,
                                                      game::ScenarioRunner runner,
                                                      CampaignMissionConfig config) {
  Profile effectiveProfile = profile;
  effectiveProfile.multiplayer = config.multiplayer;
  if (profile.pe32DualOwnerBrain) {
    auto freshBrain = std::make_shared<Pe32DualOwnerBrain>();
    freshBrain->traceEnabled = profile.pe32DualOwnerBrain->traceEnabled;
    freshBrain->continuousSavSegment = profile.pe32DualOwnerBrain->continuousSavSegment;
    effectiveProfile.pe32DualOwnerBrain = std::move(freshBrain);
  }
  auto rt = runtime(effectiveProfile, {}, {}, /*deferOwnerVisibility=*/true);
  cs::LiveSession live(rt, seed);
  return CampaignMissionSession(std::move(effectiveProfile), std::move(rt),
                                std::move(live), std::move(runner),
                                std::move(config));
}

CampaignMissionSession CampaignMissionSession::fromCheckpoint(
    const Profile &profile,
    game::ScenarioRunner runner,
    const CampaignMissionCheckpoint &cp) {
  Profile effectiveProfile = profile;
  effectiveProfile.multiplayer = cp.config.multiplayer;
  if (!cp.dualOwnerBrainSnapshot.empty()) {
    auto restoredBrain = std::make_shared<Pe32DualOwnerBrain>();
    if (profile.pe32DualOwnerBrain)
      restoredBrain->traceEnabled = profile.pe32DualOwnerBrain->traceEnabled;
    decodePe32DualOwnerBrain(cp.dualOwnerBrainSnapshot, *restoredBrain);
    effectiveProfile.pe32DualOwnerBrain = std::move(restoredBrain);
  } else if (profile.pe32DualOwnerBrain) {
    auto freshBrain = std::make_shared<Pe32DualOwnerBrain>();
    freshBrain->traceEnabled = profile.pe32DualOwnerBrain->traceEnabled;
    freshBrain->continuousSavSegment = profile.pe32DualOwnerBrain->continuousSavSegment;
    effectiveProfile.pe32DualOwnerBrain = std::move(freshBrain);
  }
  auto rt = runtime(effectiveProfile, {}, {}, /*deferOwnerVisibility=*/true);
  auto live = cs::LiveSession::fromState(cp.simulationState, rt);
  runner.importSnapshot(cp.runnerSnapshot);

  CampaignMissionSession session(CheckpointRestoreTag{},
                                 std::move(effectiveProfile), std::move(rt),
                                 std::move(live), std::move(runner), cp.config);
  session.actors_ = cp.actors;
  session.armyOwners_ = cp.armyOwners;
  session.portals_ = cp.portals;
  session.dialogues_ = cp.dialogues;
  session.pendingInteractions_ = cp.pendingInteractions;
  session.gainedItems_ = cp.gainedItems;
  session.keyUsesRemaining_ = cp.keyUsesRemaining;
  session.usedArtefacts_ = cp.usedArtefacts;
  session.pickedUpArtefacts_ = cp.pickedUpArtefacts;
  session.awardedIngredients_ = cp.awardedIngredients;
  session.totalExperience_ = cp.totalExperience;
  session.outcome_ = cp.outcome;
  session.defeatReason_ = cp.defeatReason;
  session.stats_ = cp.stats;
  session.selectedActorLower_ = cp.selectedActorLower;
  session.observedInterfaceCommands_ = cp.observedInterfaceCommands;
  session.observedTutorialCommands_ = cp.observedTutorialCommands;
  session.selectedTutorialSpell_ = cp.selectedTutorialSpell;
  session.highlightedTutorialSpell_ = cp.highlightedTutorialSpell;
  session.selectedCreatureType_ = cp.selectedCreatureType;
  session.savedFowShroudGrid_ = cp.mapShroudGrid;
  session.savedWorldCounter_ = cp.savedWorldCounter;
  session.ownerMarkerColors_ = cp.ownerMarkerColors;
  session.hasOwnerMarkerColors_ = cp.hasOwnerMarkerColors;
  session.savedLightningSegments_ = cp.savedLightningSegments;
  session.savedCreaturePrintFx_ = cp.savedCreaturePrintFx;
  session.savedBlastSparkles_ = cp.savedBlastSparkles;
  if (!session.hasOwnerMarkerColors_ && !session.config_.pe32ArmyMarkerColors.empty()) {
    for (const auto &[armyKey, natOwner] : session.armyOwners_) {
      if (natOwner < 0 || natOwner >= 8)
        continue;
      if (const auto it = session.config_.pe32ArmyMarkerColors.find(armyKey);
          it != session.config_.pe32ArmyMarkerColors.end()) {
        session.ownerMarkerColors_[static_cast<std::size_t>(natOwner)] = it->second;
        session.hasOwnerMarkerColors_ = true;
      }
    }
  }
  if (!cp.eventAreas.empty()) {
    const auto &curDimsForAreas = session.session_.continuation().world.dimensions;
    game::ScenarioAreaIndex restoredAreas;
    const int mapW = session.runner_.areas().mapWidth() > 0 ? session.runner_.areas().mapWidth()
                                                            : curDimsForAreas.x;
    const int mapH = session.runner_.areas().mapHeight() > 0 ? session.runner_.areas().mapHeight()
                                                             : curDimsForAreas.y;
    restoredAreas.setMapDimensions(mapW, mapH);
    for (const auto &box : cp.eventAreas)
      restoredAreas.addWrappedArea(box.name, box.minPoint, box.maxPoint, box.sectionRotation);
    session.runner_.replaceAreas(std::move(restoredAreas));
    session.hasCustomEventAreas_ = true;
  }
  if (!cp.doorsSnapshot.empty())
    session.doors_ = game::decodeDoorSystemState(cp.doorsSnapshot, session.config_.doorCatalog);
  for (const auto &obj : session.session_.continuation().native.worldObjects) {
    if (obj.active)
      session.knownActiveWorldObjects_.insert(obj.id);
  }
  if (session.session_.continuation().native.actorMotionOverrides.empty() &&
      !session.profile_.wizardAnimMotionSamples.empty() &&
      !session.profile_.native.types.empty()) {
    session.session_.mutate([&](cs::Continuation &cont) {
      std::unordered_map<unsigned, const Profile::WizardAnimMotionEntry *> assetToEntry;
      for (const auto &[k, entry] : session.profile_.wizardAnimMotionSamples)
        assetToEntry[entry.animationAsset] = &entry;
      const auto &baseD8 = session.profile_.native.types[0].scalar.type_d8;
      for (std::size_t s = 0u; s < cont.world.creatures.size(); ++s) {
        const auto &a = cont.world.creatures[s];
        if (!a.ai.active || a.ai.type != 0u)
          continue;
        const Profile::WizardAnimMotionEntry *matched = nullptr;
        bool explicitBaseBody = false;
        if (s < cont.native.animation.size() &&
            (cont.native.animation[s].body.bound || cont.native.animation[s].body.asset != 0u)) {
          if (const auto it = assetToEntry.find(cont.native.animation[s].body.asset);
              it != assetToEntry.end()) {
            matched = it->second;
          } else if (cont.native.animation[s].body.bound &&
                     cont.native.animation[s].body.asset ==
                         session.profile_.native.types[0].bodyAsset) {
            explicitBaseBody = true;
          }
        }
        if (!matched && !explicitBaseBody && s != 0u && a.block7c == 0u && a.ai.owner >= 0 &&
            a.ai.owner != cont.world.localOwner &&
            static_cast<std::size_t>(a.ai.owner) < session.profile_.allWizardAnimFiles.size()) {
          std::string animKey =
              trim(session.profile_.allWizardAnimFiles[static_cast<std::size_t>(a.ai.owner)]);
          const auto slash = animKey.find_last_of("/\\");
          if (slash != std::string::npos)
            animKey = animKey.substr(slash + 1u);
          for (char &ch : animKey)
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
          if (animKey.size() > 4u && animKey.substr(animKey.size() - 4u) == ".ani")
            animKey.resize(animKey.size() - 4u);
          if (const auto it = session.profile_.wizardAnimMotionSamples.find(animKey);
              it != session.profile_.wizardAnimMotionSamples.end()) {
            matched = &it->second;
          }
        }
        if (!matched)
          continue;
        const bool diffSamples = matched->type_d8 != baseD8;
        const bool diffRivalBody =
            (s != 0u && matched->animationAsset < session.profile_.native.animation.size());
        if (diffSamples || diffRivalBody) {
          cs::NativeProviderState::ActorMotionOverride ov;
          ov.type_d8 = matched->type_d8;
          ov.type_3c = reconstruction::groundMovementMaximum(ov.type_d8);
          ov.routeCostFactor = std::max(1, int(ov.type_3c));
          ov.bodyAsset = matched->animationAsset;
          cont.native.actorMotionOverrides[static_cast<unsigned>(s)] = ov;
        }
      }
    });
  }
  // Preserve exact persisted relation, vision sharing, and actor visibility timers
  // already stored inside cp.simulationState (including live friendly-fire betrayals
  // from Army::RecordDamage that mutate c.world.relation without touching runner_).
  const auto &curCont = session.session_.continuation();
  const auto &initDims = session.profile_.initial.world.dimensions;
  const auto &curDims = curCont.world.dimensions;
  if (initDims.x == curDims.x && initDims.y == curDims.y && initDims.z == curDims.z &&
      session.profile_.initial.native.cells.size() == curCont.native.cells.size()) {
    session.initializeChangedLocationSnapshots(session.profile_.initial);
  } else {
    session.initializeChangedLocationSnapshots(curCont);
  }
  return session;
}

CampaignMissionSession CampaignMissionSession::fromCheckpointBytes(
    const Profile &profile,
    game::ScenarioRunner runner,
    const game::Bytes &bytes) {
  return fromCheckpoint(profile, std::move(runner), decodeMissionCheckpoint(bytes));
}

void CampaignMissionSession::stampTriggerLocationCells() {
  // Exact Chaos.exe 0x00560b70..0x00560cf5 (ScriptManager::PostLoadInit G06):
  // For every valid scenario event with a non-empty TriggerLocation, iterate
  // matching area boxes and stamp cell.flags8 (native cell.links) |= 0x4000.
  const auto &events = runner_.script().events;
  if (events.empty())
    return;
  session_.mutate([&](cs::Continuation &c) {
    const auto dims = c.world.dimensions;
    if (dims.x <= 0 || dims.y <= 0 || dims.z <= 0 || c.native.cells.empty())
      return;
    bool stampedAny = false;
    for (const auto &ev : events) {
      if (!ev.valid || !ev.conditions.triggerLocation ||
          ev.conditions.triggerLocation->empty()) {
        continue;
      }
      const auto boxes = runner_.areas().findAreas(*ev.conditions.triggerLocation);
      for (const auto &box : boxes) {
        const auto lo = config_.coordTransform.toArena(box.minPoint, dims.z);
        const auto hi = config_.coordTransform.toArena(box.maxPoint, dims.z);
        const int x0 = std::max(0, std::min(lo.x, hi.x));
        const int x1 = std::min(dims.x - 1, std::max(lo.x, hi.x));
        const int y0 = std::max(0, std::min(lo.y, hi.y));
        const int y1 = std::min(dims.y - 1, std::max(lo.y, hi.y));
        const int z0 = std::max(0, std::min(lo.z, hi.z));
        const int z1 = std::min(dims.z - 1, std::max(lo.z, hi.z));
        for (int z = z0; z <= z1; ++z) {
          for (int y = y0; y <= y1; ++y) {
            for (int x = x0; x <= x1; ++x) {
              const std::size_t idx =
                  (static_cast<std::size_t>(z) * static_cast<std::size_t>(dims.y) +
                   static_cast<std::size_t>(y)) *
                      static_cast<std::size_t>(dims.x) +
                  static_cast<std::size_t>(x);
              if (idx < c.native.cells.size() &&
                  (c.native.cells[idx].links & 0x4000u) == 0u) {
                c.native.cells[idx].links |= 0x4000u;
                stampedAny = true;
              }
            }
          }
        }
      }
    }
    if (stampedAny)
      ++c.native.cellEpoch;
  });
}

void CampaignMissionSession::bindInitialArmiesAndPlayer() {
  // Bind armies from ScenarioDiplomacyState in deterministic order:
  // playerArmy -> 0; for multi-wizard profiles (>2 controllers), bind each
  // controller's .wzd name directly to its owner slot 1..wizardCount-1 so
  // scripted deployments activate the matching controller; otherwise rivalArmy -> 1;
  // remaining armies -> next unused slots up to 7.
  armyOwners_.clear();
  const std::string playerKey = asciiLower(trim(config_.playerArmy));
  if (!playerKey.empty())
    armyOwners_[playerKey] = 0;
  if (profile_.allWizardNames.size() > 2u) {
    for (std::size_t w = 1; w < profile_.allWizardNames.size() && w < 8u; ++w) {
      const std::string key = asciiLower(trim(profile_.allWizardNames[w]));
      if (!key.empty() && key != playerKey && !armyOwners_.count(key))
        armyOwners_[key] = static_cast<int>(w);
    }
  }
  const std::string rivalKey = asciiLower(trim(config_.rivalArmy));
  if (!rivalKey.empty() && !armyOwners_.count(rivalKey)) {
    bool slot1Taken = false;
    for (const auto &[k, v] : armyOwners_) {
      (void)k;
      if (v == 1)
        slot1Taken = true;
    }
    if (!slot1Taken)
      armyOwners_[rivalKey] = 1;
  }
  for (const auto &army : runner_.diplomacy().armyNames())
    (void)ensureArmyOwner(army);
  if (!config_.pe32ArmyMarkerColors.empty()) {
    for (const auto &[armyKey, natOwner] : armyOwners_) {
      if (natOwner < 0 || natOwner >= 8)
        continue;
      if (const auto it = config_.pe32ArmyMarkerColors.find(armyKey);
          it != config_.pe32ArmyMarkerColors.end()) {
        ownerMarkerColors_[static_cast<std::size_t>(natOwner)] = it->second;
        hasOwnerMarkerColors_ = true;
      }
    }
  }

  const auto &c = session_.continuation();
  if (c.world.creatures.empty())
    return;

  // Bind slot 0 to the player wizard.
  const auto &a0 = c.world.creatures[0];
  MissionActorBinding b;
  b.name = config_.playerName.empty() ? "Player" : config_.playerName;
  b.army = config_.playerArmy.empty() ? b.name : config_.playerArmy;
  b.slot = 0;
  b.generation = c.generations.empty() ? 1u : c.generations[0];
  b.owner = a0.ai.owner;
  b.speciesId = static_cast<std::int32_t>(a0.ai.type);
  b.isWizard = (a0.ai.type == 0);
  // Exact Chaos.exe 0x0056c290 / 0x0046b133: the player wizard is only an
  // immediate-defeat DependentCharacter (0x006dbc27=1) when explicitly marked
  // KeyCharacter=True in the EVT script; otherwise player death runs the
  // 120-tick World::Update countdown (0x100a8=0x78 -> 0x006deed0=1).
  b.keyCharacter = false;
  b.discovered = true;
  b.lastArenaPosition = a0.ai.position;
  b.lastScriptPosition = config_.coordTransform.toScript(a0.ai.position);
  actors_.push_back(std::move(b));
  session_.mutate([](cs::Continuation &cont) {
    cont.native.pe32PhaseSlots.assign(cont.world.creatures.size(), UINT32_MAX);
    if (!cont.native.pe32PhaseSlots.empty())
      cont.native.pe32PhaseSlots[0] = 0u;
    cont.native.nextPe32PhaseSlot = 1u;
  });
}

namespace {

void initializeActorPreTickIdleAnimation(cs::Continuation &cont, const Profile &profile,
                                         unsigned slot, unsigned preferredVariant) {
  if (slot >= cont.world.creatures.size() || !cont.world.creatures[slot].ai.active ||
      profile.native.animation.empty() || slot >= cont.native.animation.size()) {
    return;
  }
  auto &a = cont.world.creatures[slot];
  if (a.ai.type >= profile.native.types.size())
    return;
  unsigned asset = profile.native.types.at(a.ai.type).bodyAsset;
  if (const auto ovIt = cont.native.actorMotionOverrides.find(slot);
      ovIt != cont.native.actorMotionOverrides.end() &&
      ovIt->second.bodyAsset < profile.native.animation.size()) {
    asset = ovIt->second.bodyAsset;
  }
  if (asset >= profile.native.animation.size())
    return;
  const auto &ani = profile.native.animation[asset];
  const unsigned facing =
      (slot < cont.execution.size() ? (cont.execution[slot].animationFacing & 7u) : 0u);
  const unsigned startVar = preferredVariant % 6u;
  for (unsigned step = 0u; step < 6u; ++step) {
    const unsigned variant = (startVar + step) % 6u;
    const unsigned baseOff = 64u + variant * 8u;
    const unsigned seq = baseOff + facing;
    if (seq + 1u >= ani.starts.size())
      continue;
    const unsigned first = ani.starts[seq];
    const unsigned last = ani.starts[seq + 1u];
    if (first >= last || last > ani.records.size())
      continue;
    std::vector<assets::AnimationRecord> recs(ani.records.begin() + first,
                                              ani.records.begin() + last);
    reconstruction::NoCdAnimationController probe(recs);
    probe.start(false);
    const auto firstTickEvent = probe.tick();
    if (firstTickEvent != 0 && step + 1u < 6u)
      continue;
    reconstruction::NoCdAnimationController player(recs);
    player.start(false);
    cont.native.animation[slot].body = {asset, seq, true, player.state()};
    a.ai.action = 1u;
    if (slot < cont.execution.size()) {
      cont.execution[slot].actionCallback = 1u;
      cont.execution[slot].animationOffset = baseOff;
    }
    if (slot < cont.actions.callbacks.size()) {
      cont.actions.callbacks[slot].sequence = seq;
      cont.actions.callbacks[slot].animationBreak = false;
    }
    break;
  }
}

} // namespace

void CampaignMissionSession::initializePlayerPreTickIdleAnimation(
    unsigned preferredVariant) {
  const auto &c = session_.continuation();
  // Exact Chaos.exe pre-tick-1 wizard idle state: the player wizard is spawned during
  // battle initialization (before World::Update tick 1) and enters idle (action 1)
  // before tick 1 begins via 0x0050dbe4 ((R250::Next() & 0x7fffffff) % 6), so tick 1
  // does not trigger idleBehavior/idleGesture PRNG draws on slot 0 and its initial idle
  // animation finishes on the exact PE32 tick.
  if (c.world.creatures.empty() || !c.world.creatures[0].ai.active ||
      c.world.creatures[0].ai.action != 15u || profile_.native.animation.empty())
    return;

  session_.mutate([&](cs::Continuation &cont) {
    initializeActorPreTickIdleAnimation(cont, profile_, 0u, preferredVariant);
  });
}

void CampaignMissionSession::initializeNpcWizardBindings() {
  const auto &c = session_.continuation();
  const std::size_t wizardCount =
      (c.native.wizards && !c.native.wizards->controllers.empty())
          ? std::min(c.native.wizards->controllers.size(), c.world.creatures.size())
          : std::min<std::size_t>(2u, c.world.creatures.size());
  if (wizardCount <= 1u)
    return;

  // Optionally put all NPC wizard slots (1..wizardCount-1) dormant until script
  // DEPLOYMENT fires, or bind them immediately.
  if (config_.startEnemyWizardDormant) {
    session_.mutate([&](cs::Continuation &cont) {
      cs::NativeCreatureGeometry geom(cont, profile_.native);
      for (std::size_t w = 1; w < wizardCount; ++w) {
        auto &wiz = cont.world.creatures[w];
        if (wiz.ai.active) {
          geom.reserve(wiz, wiz.ai.position, false);
          wiz.ai.active = false;
          wiz.ai.health = 0;
        }
        if (w < cont.environment.ownerController.size())
          cont.environment.ownerController[w] = -1;
      }
      // Deactivate default skirmish starter guards (e.g. Brownie / Champion of Chaos
      // injected by realm_battle.cpp when initialGuards is empty) so scripted campaign
      // missions only populate creatures deployed by the region script or summoned in play.
      for (std::size_t s = wizardCount; s < cont.world.creatures.size(); ++s) {
        auto &guard = cont.world.creatures[s];
        if (guard.ai.active) {
          geom.reserve(guard, guard.ai.position, false);
          guard.ai.active = false;
          guard.ai.health = 0;
        }
        if (cont.native.wizards && s < cont.native.wizards->usedSummonSlots.size())
          cont.native.wizards->usedSummonSlots[s] = 0u;
        syncMixedSummonSource(cont, static_cast<unsigned>(s));
      }
      if (cont.native.ownerSources)
        cs::updateNativeWorldPlannerSources(cont);
    });
    return;
  }

  for (std::size_t w = 1; w < wizardCount; ++w) {
    std::string wName;
    std::string wArmy;
    if (w == 1u && profile_.allWizardNames.size() <= 2u) {
      if (config_.rivalName.empty())
        continue;
      wName = config_.rivalName;
      wArmy = config_.rivalArmy.empty() ? config_.rivalName : config_.rivalArmy;
    } else {
      wName = w < profile_.allWizardNames.size() ? profile_.allWizardNames[w] : "";
      if (wName.empty())
        wName = (w == 1u && !config_.rivalName.empty()) ? config_.rivalName
                                                        : ("Wizard_" + std::to_string(w));
      wArmy = wName;
    }
    const auto &aw = c.world.creatures[w];
    MissionActorBinding b;
    b.name = std::move(wName);
    b.army = std::move(wArmy);
    b.slot = static_cast<unsigned>(w);
    b.generation = c.generations.size() > w ? c.generations[w] : 1u;
    b.owner = aw.ai.owner;
    b.speciesId = static_cast<std::int32_t>(aw.ai.type);
    b.isWizard = (aw.ai.type == 0);
    b.keyCharacter = true;
    b.temporary = runner_.isTemporaryCharacter(b.name);
    b.lastArenaPosition = aw.ai.position;
    b.lastScriptPosition = config_.coordTransform.toScript(aw.ai.position);
    actors_.push_back(std::move(b));
  }
  if (!profile_.wizardAnimMotionSamples.empty() && !profile_.native.types.empty()) {
    session_.mutate([&](cs::Continuation &cont) {
      for (std::size_t w = 1u; w < wizardCount && w < cont.world.creatures.size(); ++w) {
        const auto &aw = cont.world.creatures[w];
        if (aw.ai.owner < 0 ||
            static_cast<std::size_t>(aw.ai.owner) >= profile_.allWizardAnimFiles.size())
          continue;
        std::string animKey = trim(profile_.allWizardAnimFiles[static_cast<std::size_t>(aw.ai.owner)]);
        const auto slash = animKey.find_last_of("/\\");
        if (slash != std::string::npos)
          animKey = animKey.substr(slash + 1u);
        for (char &ch : animKey)
          ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        if (animKey.size() > 4u && animKey.substr(animKey.size() - 4u) == ".ani")
          animKey.resize(animKey.size() - 4u);
        if (const auto it = profile_.wizardAnimMotionSamples.find(animKey);
            it != profile_.wizardAnimMotionSamples.end()) {
          const bool diffSamples = it->second.type_d8 != profile_.native.types[0].scalar.type_d8;
          const bool diffRivalBody = it->second.animationAsset < profile_.native.animation.size();
          if (diffSamples || diffRivalBody) {
            cs::NativeProviderState::ActorMotionOverride ov;
            ov.type_d8 = it->second.type_d8;
            ov.type_3c = reconstruction::groundMovementMaximum(ov.type_d8);
            ov.routeCostFactor = std::max(1, int(ov.type_3c));
            ov.bodyAsset = it->second.animationAsset;
            cont.native.actorMotionOverrides[static_cast<unsigned>(w)] = ov;
          }
        }
      }
    });
  }
}

void CampaignMissionSession::populateMpsWorldObjects(cs::model::RandomState &mapRng) {
  if (!profile_.mps || !config_.populateMpsWorldObjects)
    return;

  session_.mutate([&](cs::Continuation &cont) {
    // Campaign missions populate authentic MPS WorldObjects directly, so
    // clear any synthetic skirmish strategic.items seeded by arena setup.
    if (cont.native.wizards)
      cont.native.wizards->strategic.items.clear();
    const auto dims = cont.world.dimensions;
    auto inBounds = [&](const cs::model::Cell &p) {
      return p.x >= 0 && p.x < dims.x && p.y >= 0 && p.y < dims.y && p.z >= 0 && p.z < dims.z;
    };
    // 1. Spawn Place of Power WorldObjects (objectId == 61) matching selected powerPoints.
    for (const auto &pt : profile_.mps->powerPoints) {
      if (cont.native.worldObjects.size() >= 128u)
        break;
      if (!inBounds(pt))
        continue;
      cs::NativeWorldObject obj;
      obj.active = true;
      obj.objectType = 61u;
      obj.category = cs::NativeWorldObjectKind::manaArtifact;
      obj.position = pt;
      obj.magnitude = 0u;
      encounter::addWorldObject(cont, obj);
    }
    // 2. Spawn MPS artifact placements using exact Chaos.exe 0x004efc80..0x004efee5 roll:
    //    register Mana Sprite (19) respawn marker before PRNG, skip Scrolls 53..56 in MP,
    //    skip if cell already occupied, break if terrain class == 0x10, then:
    //    roll = ((mapRng.Next() & 0x7fffffff) % 99) + 1;
    //    spawn iff roll - clamp(ArtefactDeployOffset[oid], -100, 100) <= spawnChance.
    cont.native.manaSpriteRespawnCells.clear();
    cont.native.activeManaSpriteCount = 0u;
    auto cellHasWorldObject = [&](const cs::model::Cell &pos) -> bool {
      for (const auto &existing : cont.native.worldObjects) {
        if (existing.active && existing.position == pos)
          return true;
      }
      return false;
    };
    for (const auto &art : profile_.mps->artifactSpawns) {
      if (cont.native.worldObjects.size() >= 128u)
        break;
      if (!inBounds(art.position))
        continue;
      // G02 (0x004efd22): register Mana Sprite (19) respawn marker BEFORE PRNG draw.
      if (art.objectId == 19u)
        cont.native.manaSpriteRespawnCells.push_back(art.position);
      // G03 (0x004efd34): skip Scrolls 53..56 in multiplayer without consuming PRNG.
      if (config_.multiplayer && art.objectId >= 53u && art.objectId <= 56u)
        continue;
      const std::size_t cellIdx =
          (std::size_t(art.position.z) * std::size_t(dims.y) + std::size_t(art.position.y)) *
              std::size_t(dims.x) +
          std::size_t(art.position.x);
      // G04 (0x004efd73): skip occupied cells (existing item or creature) before PRNG draw.
      if (cellHasWorldObject(art.position))
        continue;
      if (cellIdx < cont.native.cells.size()) {
        const auto def = cont.native.cells[cellIdx].kind;
        if (def != 0u && def < profile_.native.terrain.size() &&
            profile_.native.terrain[def].classification_94 == 0x10) {
          break;
        }
      }
      const int roll =
          int((cs::model::nextRandom(mapRng) & 0x7fffffffu) % 99u) + 1;
      const int offset = lookupDeployOffset(config_.artefactDeployOffsets,
                                            static_cast<std::int32_t>(art.objectId));
      if (roll - offset > art.chance)
        continue;
      const auto *spec = profile_.artifactCatalog.find(art.objectId);
      cs::NativeWorldObject obj;
      obj.active = true;
      obj.objectType = art.objectId;
      if (art.objectId <= 6u && art.objectId != 5u) {
        obj.category = cs::NativeWorldObjectKind::food;
        obj.magnitude = spec && spec->healthRestore > 0 ? unsigned(spec->healthRestore) : 40u;
      } else if (art.objectId == 50u) {
        // G07 (0x004efe4d): copy MPS chest contents (+0x18 -> +0x6a) and
        // lock state (+0x1c -> +0x6e; -1 = unlocked, != -1 = locked).
        obj.category = cs::NativeWorldObjectKind::chest;
        if (art.dataA >= 0 && art.dataA <= 122)
          obj.magnitude = 1000u + unsigned(art.dataA);
        else
          obj.magnitude = 0u;
        if (art.dataB != -1) {
          obj.health = unsigned(std::max(1, art.dataB));
          obj.maximumHealth = 1u;
          obj.owner = -1;
        } else {
          obj.health = 0u;
          obj.maximumHealth = 1u;
          obj.owner = 1; // Explicit unlocked sentinel for OpenChest (0x00468219)
        }
      } else if (art.objectId >= 53u && art.objectId <= 56u) {
        // G08 (0x004efe6f): preserve MPS scroll text index (+0x18 -> +0x6a).
        obj.category = cs::NativeWorldObjectKind::manaArtifact;
        obj.magnitude = art.dataA >= 0 ? unsigned(art.dataA) : (art.objectId - 52u);
      } else {
        obj.category = cs::NativeWorldObjectKind::manaArtifact;
        if (spec && spec->manaRestore > 0)
          obj.magnitude = unsigned(spec->manaRestore);
        else if (spec && spec->initialCharges > 0u)
          obj.magnitude = spec->initialCharges;
        else
          obj.magnitude = 1u;
        if (art.objectId == 19u)
          ++cont.native.activeManaSpriteCount;
      }
      obj.position = art.position;
      encounter::addWorldObject(cont, obj);
    }
  });
}

void CampaignMissionSession::populateMpsWanderingCreatures(cs::model::RandomState &mapRng) {
  if (!profile_.mps || !config_.populateMpsWanderingCreatures ||
      profile_.mps->creatures.empty() || config_.maxWanderingCreatures <= 0)
    return;

  int wanderingOwner = ownerForArmy("Wandering");
  if (wanderingOwner < 0)
    wanderingOwner = ensureArmyOwner("Wandering");

  session_.mutateWithCommands([&](cs::Continuation &cont,
                                  cs::model::OwnedCreatureCommands &commands) {
    const unsigned firstCreatureSlot =
        (cont.native.wizards && !cont.native.wizards->controllers.empty())
            ? unsigned(cont.native.wizards->controllers.size())
            : 2u;
    // Reserve 6 upper slots for scripted deployments / player summons.
    const std::size_t maxWanderingPoolSlot =
        cont.world.creatures.size() > firstCreatureSlot + 6u
            ? cont.world.creatures.size() - 6u
            : firstCreatureSlot;
    auto canUseSlot = [&](unsigned s) {
      if (cont.native.ownerPlanner) {
        const auto &primary = *cont.native.ownerPlanner;
        if (primary.actor == s ||
            std::find(primary.members.begin(), primary.members.end(), s) !=
                primary.members.end()) {
          return false;
        }
      }
      if (cont.native.worldSummonGenerations &&
          s < cont.native.worldSummonGenerations->size() &&
          (*cont.native.worldSummonGenerations)[s] == 0u) {
        return false;
      }
      return !cont.world.creatures[s].ai.active;
    };
    cs::NativeCreatureGeometry geom(cont, profile_.native);
    int spawned = 0;
    for (const auto &mc : profile_.mps->creatures) {
      if (spawned >= config_.maxWanderingCreatures)
        break;
      const int roll =
          int((cs::model::nextRandom(mapRng) & 0x7fffffffu) % 99u) + 1;
      const int offset = lookupDeployOffset(config_.creatureDeployOffsets,
                                            static_cast<std::int32_t>(mc.type));
      if (roll - offset > int(mc.chance))
        continue;
      const auto spIt = profile_.dynamicSpecies.find(mc.type);
      if (spIt == profile_.dynamicSpecies.end())
        continue;
      unsigned chosenSlot = UINT32_MAX;
      for (unsigned s = firstCreatureSlot; s < maxWanderingPoolSlot; ++s) {
        if (canUseSlot(s)) {
          chosenSlot = s;
          break;
        }
      }
      if (chosenSlot == UINT32_MAX)
        break;
      const auto &sp = spIt->second;
      // Exact Chaos.exe 0x004f055c..0x004f058a: MPS creature record +0x18 (mc.owner)
      // specifies the PE32 Army_N owner index (0..7), not hardcoded "Wandering".
      int spawnOwner = wanderingOwner;
      if (!config_.pe32ArmyIndices.empty() && mc.owner < 8u) {
        for (const auto &[armyKey, idx] : config_.pe32ArmyIndices) {
          if (idx == int(mc.owner)) {
            if (const auto ait = armyOwners_.find(armyKey); ait != armyOwners_.end())
              spawnOwner = ait->second;
            else
              spawnOwner = ensureArmyOwner(armyKey);
            break;
          }
        }
      }
      applyLoadedSpeciesToActor(cont, chosenSlot, spawnOwner, sp);
      auto &actor = cont.world.creatures[chosenSlot];
      // Exact Chaos.exe 0x004f0452..0x004f0485 (G04): toroidally wrap MPS marker XY into [0, mapW/mapH).
      auto wrapAxis = [](int v, int span) -> int {
        if (span <= 0)
          return 0;
        int r = v % span;
        return r < 0 ? r + span : r;
      };
      const cs::model::Cell wrappedPos{
          wrapAxis(mc.position.x, cont.world.dimensions.x),
          wrapAxis(mc.position.y, cont.world.dimensions.y),
          mc.position.z};
      std::optional<cs::model::Cell> stand;
      if (wrappedPos.z >= 0 && wrappedPos.z < cont.world.dimensions.z &&
          geom.legal(actor, wrappedPos)) {
        // Exact Chaos.exe 0x004f561c..0x004f5665: when the authored MPS cell is
        // legal, apply downward gravity drop for unsupported non-flying,
        // non-submerged-aquatic creatures (e.g. Greek R4 GVsec09 Goblins authored
        // at z=9 above half-height z=8) without shifting laterally off valid cells.
        cs::model::Cell dropped = wrappedPos;
        const bool bypassGravity =
            sp.canFly || (actor.movementKind == 2u && dropped.z < int(profile_.waterLevel));
        if (!bypassGravity) {
          while (dropped.z > 0 && !geom.ground(actor, dropped)) {
            const cs::model::Cell below{dropped.x, dropped.y, dropped.z - 1};
            if (!geom.legal(actor, below))
              break;
            dropped = below;
          }
        }
        stand = dropped;
      } else {
        if (cont.native.wizards && cont.native.wizards->economy.originalRules) {
          // Exact Chaos.exe 0x004f0320 -> 0x004f5230 (512B-1K #21 G05):
          // probe PE32 8-octant concentric placement (r = 0..5) with local R250.
          const auto d = cont.world.dimensions;
          const std::uint32_t seedCell = std::uint32_t(
              (std::clamp(wrappedPos.z, 0, std::max(0, d.z - 1)) * d.y +
               std::clamp(wrappedPos.y, 0, std::max(0, d.y - 1))) *
                  d.x +
              std::clamp(wrappedPos.x, 0, std::max(0, d.x - 1)));
          auto localRng = cs::model::seedRandom(seedCell);
          game::Pe32NearestPlacementInput pin{};
          pin.anchor = {wrappedPos.x, wrappedPos.y, wrappedPos.z};
          pin.speciesId = int(actor.ai.type);
          pin.canFly = sp.canFly;
          pin.movementKind = int(actor.movementKind);
          pin.waterLevel = int(profile_.waterLevel);
          pin.mapWidthTiles = d.x;
          pin.mapHeightTiles = d.y;
          pin.mapDepthTiles = d.z;
          pin.wrapToroidal = profile_.navigationSeal.empty();
          auto mh = geom.movement();
          const auto params = reconstruction::creature_movement_parameters(geom.actor(actor.ai.slot));
          const auto placed = game::pe32FindNearestValidPlacement(
              pin,
              [&]() { return cs::model::nextRandom(localRng); },
              [&](game::Pe32IntVec3 q) {
                return mh.check(reconstruction::MovementCheck::check_46b0, {q.x, q.y, q.z}, params);
              },
              [&](game::Pe32IntVec3 q) {
                return mh.check(reconstruction::MovementCheck::check_41a0, {q.x, q.y, q.z}, params);
              },
              [&](game::Pe32IntVec3 q) { return geom.ground(actor, {q.x, q.y, q.z}); },
              [&](game::Pe32IntVec3 q) { return geom.cell(actor, {q.x, q.y, q.z}); },
              [&](game::Pe32IntVec3 from, game::Pe32IntVec3 to) {
                return geom.line(actor, {from.x, from.y, from.z}, {to.x, to.y, to.z});
              });
          if (placed.found)
            stand = cs::model::Cell{placed.cell.x, placed.cell.y, placed.cell.z};
        } else {
          stand = findLegalStandNear(cont, actor, wrappedPos, sp.canFly);
        }
      }
      if (!stand) {
        actor.ai.active = false;
        actor.ai.health = 0;
        continue;
      }
      if (cs::isOrdinaryCombatType(mc.type) && chosenSlot < cont.generations.size() &&
          chosenSlot >= firstCreatureSlot) {
        ++cont.generations[chosenSlot];
      }
      const std::uint32_t chosenGen =
          chosenSlot < cont.generations.size() ? cont.generations[chosenSlot] : 1u;
      actor.ai.active = true;
      actor.ai.position = *stand;
      actor.destination = *stand;
      // Exact Chaos.exe 0x0050b177: +0x650/+0x654/+0x658 (chosenDestination) is zero-initialized on spawn.
      actor.chosenDestination = {0, 0, 0};
      actor.ai.home = *stand;
      if (!cont.native.regions.empty()) {
        // Exact Chaos.exe 0x0053d7d0 (lookupNavigationRegion): prefer a
        // line-of-sight or bounded-route connected region before min-distance fallback.
        const auto regQuery = cs::nativeRegionalQuery(geom, actor, {actor.ai.slot, actor.ai.owner, 0, 0});
        const auto regServices = cs::nativeRegionalServices(cont, profile_.native, geom, actor);
        int bestReg = cs::model::lookupNavigationRegion(
            cont.native.regions, *stand, regQuery, cont.world.dimensions,
            profile_.native.boundary, 0, 0, regServices);
        if (bestReg < 0) {
          int bestDist = INT32_MAX;
          for (std::size_t ri = 0; ri < cont.native.regions.size(); ++ri) {
            const int d = cs::model::creatureDistance(*stand, cont.native.regions[ri].position,
                                                      cont.world.dimensions);
            if (d < bestDist) {
              bestDist = d;
              bestReg = int(ri);
            }
          }
        }
        actor.region = bestReg;
      }
      cont.execution[chosenSlot].roamHome = *stand;
      // Exact Chaos.exe 0x004f05da..0x004f063f (G07): MPS parameters[3..5] populate
      // roamRange (+0xbdb), roamKind (+0xbdf), and flag704 (+0x704);
      // CreatureDef.WanderDist (+0x6a6501) -> roamAnnulus (+0xbe3),
      // CreatureDef.WanderDelay (+0x6a6505) -> roamInterval (+0xbe7), and
      // flag704 != 0 latches fearBias (+0xbef) = 5.
      cont.execution[chosenSlot].roamRange = mc.roamRange;
      cont.execution[chosenSlot].roamKind = mc.roamKind;
      cont.execution[chosenSlot].roamAnnulus = sp.roamRange;
      cont.execution[chosenSlot].roamInterval = sp.roamInterval;
      actor.ai.flag704 = mc.flag704 != 0;
      if (mc.flag704 != 0)
        cont.execution[chosenSlot].fearBias = 5;
      geom.snap(actor, *stand);
      geom.reserve(actor, *stand, true);
      // Exact Chaos.exe 0x005065c9 -> 0x0051aa30: Creature::Init morphs trampled
      // terrain (+0xc8 morphKind) under the placed creature's footprint.
      morphTerrainUnderCreatureFootprint(cont, profile_, actor);
      // Exact Chaos.exe 0x004f058a -> 0x00506290 -> 0x00520790: MPS wandering
      // creatures initialize facing direction 3 and run their pre-tick idle
      // reset (0x00516870 gesture roll + 0x0050dbe4 idle animation variant when
      // !flying) against mapRng (mainRng) rather than the tick-1 combat PRNG.
      if (chosenSlot < cont.actions.motion.size())
        cont.actions.motion[chosenSlot].direction = 3u;
      cont.execution[chosenSlot].animationFacing =
          (3u - 2u * profile_.native.cameraTurn) & 7u;
      const auto savedCombatRng = cont.native.random;
      cont.native.random = mapRng;
      commands.reset(actor);
      mapRng = cont.native.random;
      cont.native.random = savedCombatRng;
      if (cont.native.ownerVisibility &&
          chosenSlot < cont.native.ownerVisibility->definitions.size()) {
        cont.native.ownerVisibility->definitions[chosenSlot] = sp.sight;
        const auto &sharing = cont.native.ownerVisibility->sharing;
        const unsigned ao = static_cast<unsigned>(spawnOwner);
        for (unsigned observer = 0; observer < 8u; ++observer) {
          actor.ai.visible[observer] =
              (observer == ao || (cont.world.relation[ao][observer] && sharing[ao][observer]))
                  ? 30
                  : 0;
        }
      }
      resetCombatSlot(cont, chosenSlot, sp.maximumHealth);
      if (cs::isOrdinaryCombatType(mc.type) && chosenSlot >= firstCreatureSlot) {
        if (cont.native.worldSummonGenerations &&
            chosenSlot < cont.native.worldSummonGenerations->size()) {
          (*cont.native.worldSummonGenerations)[chosenSlot] = chosenGen;
        }
        if (cont.native.wizards && chosenSlot < cont.native.wizards->usedSummonSlots.size())
          cont.native.wizards->usedSummonSlots[chosenSlot] = 1u;
      } else if (chosenSlot >= firstCreatureSlot) {
        if (cont.native.worldSummonGenerations &&
            chosenSlot < cont.native.worldSummonGenerations->size()) {
          (*cont.native.worldSummonGenerations)[chosenSlot] = 0u;
        }
        if (cont.native.wizards && chosenSlot < cont.native.wizards->usedSummonSlots.size())
          cont.native.wizards->usedSummonSlots[chosenSlot] = 0u;
      }
      syncMixedSummonSource(cont, chosenSlot);
      if (chosenSlot < cont.native.pe32PhaseSlots.size()) {
        cont.native.pe32PhaseSlots[chosenSlot] = cont.native.nextPe32PhaseSlot++;
      }
      ++spawned;
    }
  });
}

void CampaignMissionSession::lockInitialKeyCharacterAlliances() {
  // Exact Chaos.exe 0x00560d20..0x00560db0 -> 0x00465650(playerArmy, 1):
  // If a DEPLOYMENT event marks KeyCharacter = True for an actor that already exists
  // on mission load, lock its army's alliance against friendly-fire betrayal.
  for (const auto &keyChar : runner_.keyDeploymentCharacters()) {
    if (const auto *existing = findActor(keyChar)) {
      if (!existing->army.empty() && !config_.playerArmy.empty() &&
          !eqIgnoreCase(existing->army, config_.playerArmy)) {
        runner_.lockArmyAlliance(existing->army, config_.playerArmy, true);
      }
    }
  }
}

void CampaignMissionSession::initializeBindings() {
  bindInitialArmiesAndPlayer();
  if (session_.continuation().world.creatures.empty())
    return;

  initializeNpcWizardBindings();

  // Populate authentic MPS WorldObjects (Chaos.exe 0x004efc80..0x004efee5 + PoP object 61)
  // and MPS wandering creatures (Chaos.exe 0x004f0320..0x004f06a0) for stitched regions.
  unsigned playerInitIdleVariant = 0u;
  if (profile_.mps && (config_.populateMpsWorldObjects || config_.populateMpsWanderingCreatures)) {
    auto mapRng = cs::model::seedRandom(config_.mpsDeploySeed);
    populateMpsWorldObjects(mapRng);

    // Advance mainRng across draws consumed between DeployArtefacts (0x004efc80)
    // and DeployCreatures (0x004f0320):
    //   1. DeployPoP optional weighted picks (0x004f06b0..0x004f09a0)
    //   2. GetWizardStartPos optional friendly start pick (0x004f09e0..0x004f0d5a)
    //   3. Player wizard Creature::SetSpeciesAndOwner initial idle draws
    //      (0x00470681 -> 0x00506290 -> 0x00520790: 0x00516870 + 0x0050dbe4 = 2 draws)
    const unsigned preWizardDraws =
        profile_.mps->popRngDraws + profile_.mps->wizardStartRngDraws;
    for (unsigned d = 0u; d < preWizardDraws; ++d)
      (void)cs::model::nextRandom(mapRng);
    (void)cs::model::nextRandom(mapRng); // 0x00516870 idle gesture roll
    const std::uint32_t idleAnimWord = cs::model::nextRandom(mapRng); // 0x0050dbe4
    playerInitIdleVariant = (idleAnimWord & 0x7fffffffu) % 6u;

    populateMpsWanderingCreatures(mapRng);
  }
  initializePlayerPreTickIdleAnimation(playerInitIdleVariant);

  lockInitialKeyCharacterAlliances();
}

void CampaignMissionSession::initializeChangedLocationSnapshots(
    const cs::Continuation &baseline) {
  const auto &baselineCells = baseline.native.cells;
  const auto baselineDims = baseline.world.dimensions;
  changedLocationSnapshots_.clear();
  if (baselineCells.empty() || baselineDims.x <= 0 || baselineDims.y <= 0 || baselineDims.z <= 0)
    return;
  const std::size_t expectedSize =
      std::size_t(baselineDims.x) * std::size_t(baselineDims.y) * std::size_t(baselineDims.z);
  if (baselineCells.size() < expectedSize)
    return;

  auto wrapCoord = [](int v, int dim) {
    while (v < 0)
      v += dim;
    while (v >= dim)
      v -= dim;
    return v;
  };
  const bool identityTransform =
      config_.coordTransform.scriptWidth <= 0 || config_.coordTransform.scriptHeight <= 0 ||
      config_.coordTransform.arenaWidth <= 4 || config_.coordTransform.arenaHeight <= 4;

  // Exact Chaos.exe 0x0056094c..0x00560b30: snapshot up to 100 initial map tile IDs
  // across all ChangedLocation boxes so buildWorldView() detects live terrain edits.
  std::size_t totalCached = 0u;
  for (const auto &locName : runner_.changedLocationNames()) {
    if (totalCached >= game::kPe32MaxChangedLocationTiles)
      break;
    const auto boxes = runner_.areas().findAreas(locName);
    if (boxes.empty())
      continue;
    ChangedLocationSnapshot snap;
    snap.locationName = locName;
    for (const auto &box : boxes) {
      if (totalCached >= game::kPe32MaxChangedLocationTiles)
        break;
      const int zMin = std::clamp(box.minPoint.z, 0, baselineDims.z - 1);
      const int zMax = std::clamp(box.maxPoint.z, 0, baselineDims.z - 1);
      std::vector<int> xs;
      if (box.minPoint.x <= box.maxPoint.x) {
        for (int x = box.minPoint.x; x <= box.maxPoint.x; ++x)
          xs.push_back(x);
      } else {
        for (int x = box.minPoint.x; x < baselineDims.x; ++x)
          xs.push_back(x);
        for (int x = 0; x <= box.maxPoint.x; ++x)
          xs.push_back(x);
      }
      std::vector<int> ys;
      if (box.minPoint.y <= box.maxPoint.y) {
        for (int y = box.minPoint.y; y <= box.maxPoint.y; ++y)
          ys.push_back(y);
      } else {
        for (int y = box.minPoint.y; y < baselineDims.y; ++y)
          ys.push_back(y);
        for (int y = 0; y <= box.maxPoint.y; ++y)
          ys.push_back(y);
      }
      for (int z = zMin; z <= zMax && totalCached < game::kPe32MaxChangedLocationTiles; ++z) {
        for (std::size_t yi = 0;
             yi < ys.size() && totalCached < game::kPe32MaxChangedLocationTiles; ++yi) {
          const int y = ys[yi];
          for (std::size_t xi = 0;
               xi < xs.size() && totalCached < game::kPe32MaxChangedLocationTiles; ++xi) {
            const int x = xs[xi];
            int ax = 0;
            int ay = 0;
            int az = z;
            if (identityTransform) {
              ax = wrapCoord(x, baselineDims.x);
              ay = wrapCoord(y, baselineDims.y);
            } else {
              const auto mapped = config_.coordTransform.toArena({x, y, z}, baselineDims.z);
              ax = std::clamp(mapped.x, 0, baselineDims.x - 1);
              ay = std::clamp(mapped.y, 0, baselineDims.y - 1);
              az = std::clamp(mapped.z, 0, baselineDims.z - 1);
            }
            const std::size_t idx =
                (std::size_t(az) * std::size_t(baselineDims.y) + std::size_t(ay)) *
                    std::size_t(baselineDims.x) +
                std::size_t(ax);
            if (idx < baselineCells.size()) {
              snap.baselineTiles.emplace_back(idx, baselineCells[idx].kind);
              ++totalCached;
            }
          }
        }
      }
    }
    if (!snap.baselineTiles.empty())
      changedLocationSnapshots_.push_back(std::move(snap));
  }
}

void CampaignMissionSession::syncDiplomacyToSession(bool refreshActorVisibility) {
  const auto &dip = runner_.diplomacy();
  const auto &names = dip.armyNames();
  if (names.empty())
    return;
  for (const auto &n : names)
    (void)ensureArmyOwner(n);

  session_.mutate([&](cs::Continuation &c) {
    for (unsigned i = 0; i < 8; ++i)
      c.world.relation[i][i] = 1;
    if (c.native.ownerVisibility) {
      for (auto &row : c.native.ownerVisibility->sharing)
        row.fill(0u);
    }
    if (c.native.regionalDanger) {
      for (unsigned i = 0; i < 8; ++i) {
        c.native.regionalDanger->inputs.shared[i].fill(0u);
        c.native.regionalDanger->inputs.shared[i][i] = 1u;
      }
      std::array<int, 8> ownerOrder{};
      ownerOrder.fill(-1);
      std::array<bool, 8> usedNat{};
      for (int natO = 0; natO < 8; ++natO) {
        const int peO = pe32OwnerForNativeOwner(natO);
        if (peO >= 0 && peO < 8 && ownerOrder[static_cast<std::size_t>(peO)] < 0) {
          ownerOrder[static_cast<std::size_t>(peO)] = natO;
          usedNat[static_cast<std::size_t>(natO)] = true;
        }
      }
      for (int natO = 0; natO < 8; ++natO) {
        if (usedNat[static_cast<std::size_t>(natO)])
          continue;
        for (int slot = 0; slot < 8; ++slot) {
          if (ownerOrder[static_cast<std::size_t>(slot)] < 0) {
            ownerOrder[static_cast<std::size_t>(slot)] = natO;
            break;
          }
        }
      }
      c.native.regionalDanger->inputs.ownerOrder = ownerOrder;
    }
    for (std::size_t i = 0; i < names.size(); ++i) {
      const int ownerA = ownerForArmy(names[i]);
      if (ownerA < 0 || ownerA >= 8)
        continue;
      for (std::size_t j = 0; j < names.size(); ++j) {
        const int ownerB = ownerForArmy(names[j]);
        if (ownerB < 0 || ownerB >= 8 || ownerA == ownerB)
          continue;
        const bool friendly = dip.areFriendly(names[i], names[j]);
        // Exact Chaos.exe (0x460b30 / 0x4616f4 / 0x460c90 / 0x55378f / 0x4655e0):
        // Army_N F/E relations set +0x18 only; vision sharing (+0x20) defaults
        // to 0 and is enabled only by explicit DIPLOMACY ViewArmy/CanView events.
        // Army::SetCanView (0x004655e0) writes +0x20 symmetrically on both armies.
        const bool shareVision =
            dip.canView(names[j], names[i]) || dip.canView(names[i], names[j]);
        c.world.relation[static_cast<std::size_t>(ownerA)][static_cast<std::size_t>(ownerB)] =
            friendly ? 1u : 0u;
        if (c.native.ownerVisibility) {
          c.native.ownerVisibility->sharing[static_cast<std::size_t>(ownerA)]
                                           [static_cast<std::size_t>(ownerB)] =
              shareVision ? 1u : 0u;
        }
        if (c.native.regionalDanger) {
          // Exact Chaos.exe 0x0041d33d (UpdateRegionalDeduction): tests
          // Army[actorOwner]+0x28 (allianceLocked[deductionOwner]), not +0x20 (canView).
          const auto &lockMat = dip.allianceLockMatrix();
          const bool allianceLocked =
              (i < lockMat.size() && j < lockMat[i].size() && lockMat[i][j] != 0u);
          c.native.regionalDanger->inputs.shared[static_cast<std::size_t>(ownerA)]
                                                [static_cast<std::size_t>(ownerB)] =
              allianceLocked ? 1u : 0u;
        }
      }
    }
    if (refreshActorVisibility && c.native.ownerVisibility) {
      const auto &sharing = c.native.ownerVisibility->sharing;
      for (auto &actor : c.world.creatures) {
        if (!actor.ai.active || actor.ai.owner < 0 || actor.ai.owner >= 8)
          continue;
        const auto ao = static_cast<std::size_t>(actor.ai.owner);
        for (std::size_t obs = 0; obs < 8u; ++obs) {
          if (obs == ao || (c.world.relation[ao][obs] && sharing[ao][obs]))
            actor.ai.visible[obs] = 30;
          else if (c.native.tick == 0u)
            actor.ai.visible[obs] = 0;
        }
      }
    }
  });
}

} // namespace mnm::encounter
