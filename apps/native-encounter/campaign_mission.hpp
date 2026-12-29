#pragma once
#include "../../assets/save_world.hpp"
#include "../../assets/scenario_script.hpp"
#include "../../game/persistence/snapshot.hpp"
#include "../../game/simulation/doors_gates.hpp"
#include "../../game/simulation/scenario_runner.hpp"
#include "../command-session/runtime.hpp"
#include "commander.hpp"
#include "encounter.hpp"
#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace mnm::encounter {

enum class MissionOutcome : std::uint32_t {
  inProgress = 0,
  victory = 1,
  defeat = 2,
};

// Maps between ScenarioScript/EVT region coordinates and the LiveSession map
// dimensions. Defaults to 1:1 identity when scriptExtent is zero.
struct MissionCoordinateTransform {
  int scriptWidth = 0;
  int scriptHeight = 0;
  int arenaWidth = 0;
  int arenaHeight = 0;

  cs::model::Cell toArena(const game::Point &p, int arenaDepth) const;
  game::Point toScript(const cs::model::Cell &c) const;
};

struct MissionActorBinding {
  std::string name;
  std::string army;
  unsigned slot = 0;
  std::uint32_t generation = 0;
  int owner = 0;
  std::int32_t speciesId = 0;
  bool isWizard = false;
  bool keyCharacter = false;
  bool temporary = false;
  bool guard = false;
  bool exited = false;
  mutable bool subverted = false; // Exact 0x0051ecd3: Creature::ChangeOwner detaches scriptCharacter (+0x68 = 0)
  bool discovered = false;
  unsigned prevHealth = 0u;
  std::int32_t prevTarget = -1;
  std::vector<std::int32_t> artefacts;
  game::Point lastScriptPosition{};
  cs::model::Cell lastArenaPosition{};
};

struct MissionPortal {
  std::uint32_t eventId = 0;
  std::string locationName;
  game::Point scriptPosition{};
  cs::model::Cell arenaPosition{};
  std::optional<std::int32_t> countdown;
  bool open = true;
  // Exact Chaos.exe 0x00493434..0x004934b0: when a PORTAL event opens on a non-player
  // PortalCharacter (e.g. Camulos DEAD_IN_BATTLE in CelticScript1 EVENT_16), or when
  // the player wizard steps onto an open exit portal, the portal captures that actor
  // and runs the authentic 0x004933d0..0x00493529 portal-entry animation:
  //   t=0  : freeze actor (beh=8, mode=3), spawn 4 PORTAL_RING (0x3f), sound 0x410
  //   t=15 : sound 0x411
  //   t=25 : Creature::Unsummon (0x51e820 -> status8cd=-1 / PRINTFX_8);
  //          non-player PortalCharacter fires EXITED_FROM_BATTLE here
  //   t=34 : player actor finishes 9-tick PRINTFX_8 fade and hides
  //   t=50 : player portal exitTimer completes (EXITED_FROM_BATTLE -> victory)
  std::string exitCharacter;
  std::optional<std::int32_t> exitDelayTicks;
  bool entryStarted = false;
  bool deathPortalDeferredAudio = false; // Exact 0x00493433: Death Portal plays 1040/1041 starting on its first tick (t+1 / t+16)
  bool forcedAirbornePortal = false; // Exact 0x00569934 +0x108 airborne ET 0x3e override
  std::uint32_t entryElapsedTicks = 0;
  std::optional<unsigned> exitingSlot;
  std::uint32_t openedTick = 0;
  std::uint32_t effectType = 0x3eu; // Exact PE32 0x00569c0d: 0x41 (65) direct on grounded character, 0x3e (62) otherwise
};

struct MissionDialogueRecord {
  std::uint32_t eventId = 0;
  std::uint64_t tick = 0;
  game::ScenarioDialogueAction action;
  bool acknowledged = false;
};

// Exact PE32 Kind-5 scripted interaction state (owner_campaign_interaction.cpp /
// 0x004408e0..0x00442040): tracks multi-tick travel-then-interact COMMAND tasks
// (GiveArtefact, DropArtefact at destination, DestinationType = ARTEFACT pickup).
enum class MissionInteractionActionKind : std::uint8_t {
  moveOnly = 0,
  giveArtefact = 1,
  dropArtefact = 2,
  pickupArtefact = 3,
};

struct MissionPendingInteraction {
  std::uint32_t eventId = 0;
  std::string actorName;
  std::string targetActorName;
  MissionInteractionActionKind actionKind = MissionInteractionActionKind::moveOnly;
  std::int32_t artefactId = -1;
  std::uint32_t worldObjectId = 0;
  cs::model::Cell destination{};
  bool hasDestination = false;
  std::int32_t arrivalRange = 10; // PE32 movementDistance < 10 for CHARACTER goals
  std::int32_t remainingTicks = 300;
  std::int32_t ticksElapsed = 0;
  std::uint32_t createdOnTick = 0u;
};

struct MissionExecutionStats {
  std::uint32_t deploymentsExecuted = 0;
  std::uint32_t trapsExecuted = 0;
  std::uint32_t terrainEditsExecuted = 0;
  std::uint32_t commandsIssued = 0;
  std::uint32_t diplomacyUpdates = 0;
  std::uint32_t experienceAwards = 0;
  std::uint32_t portalsOpened = 0;
  std::uint32_t dialoguesEmitted = 0;
  std::uint32_t flagsSet = 0;
  std::uint32_t doorsTriggered = 0;
};

enum class MissionRewardKind : std::uint8_t {
  experience = 0,
  ingredient = 1,
  portalOpened = 2,
  portalExited = 3,
};

struct MissionRewardNotice {
  std::uint64_t scenarioTick = 0;
  MissionRewardKind kind = MissionRewardKind::experience;
  std::int64_t amount = 0;
  std::string label;
};

struct MissionStepReport {
  std::uint32_t simulationTick = 0;
  std::uint64_t scenarioTick = 0;
  bool pausedForDialogue = false;
  std::optional<std::uint32_t> pendingDialogueEventId;
  std::vector<game::CreatureRuleEvent> simulationEvents;
  std::vector<game::ScenarioAction> scenarioActions;
  std::int64_t experienceGained = 0;
  std::vector<std::uint32_t> newlyAwardedIngredients;
  std::vector<std::uint32_t> newlyOpenedPortals;
  bool playerExitedPortal = false;
  std::vector<MissionRewardNotice> rewards;
  std::vector<game::DoorEvent> doorEvents;
  MissionOutcome outcome = MissionOutcome::inProgress;
};

struct CampaignMissionConfig {
  std::string playerName = "Cornelius";
  std::string playerArmy = "Cornelius";
  std::string rivalName;
  std::string rivalArmy;
  bool startEnemyWizardDormant = false;
  bool pauseSimulationOnDialogue = true;
  bool suppressDialogues = false; // Exact Chaos.exe 0x00566e9a dialogue-suppression auto-complete gate
  bool multiplayer = false;       // Exact Chaos.exe [0x68991c] multiplayer flag (skips Scrolls 53..56)
  // INTENTIONAL NATIVE FIX (RBF-14, see docs/retail-bug-fixes.md):
  // When false (native default), scattered character portals (RangeFromCharacter > 0)
  // that land on impassable terrain/water snap to a legal reachable ground tile or
  // fall back to the character's death cell. Set true for raw PE32 scatter parity.
  bool strictPe32PortalScatter = false;
  // INTENTIONAL NATIVE FIX (RBF-15, see docs/retail-bug-fixes.md):
  // When false (native default), escaping bosses captured by a Death Portal stay
  // upright and dematerialize cleanly via PRINTFX_8 fade-out instead of dropping dead
  // as a corpse. Set true for raw PE32 health=0 death-portal behavior.
  bool strictPe32BossDeathPortal = false;
  bool populateMpsWorldObjects = false;
  bool populateMpsWanderingCreatures = false;
  std::uint32_t mpsDeploySeed = 18u;
  std::int32_t maxWanderingCreatures = 60;
  std::vector<std::pair<std::int32_t, std::int32_t>> artefactDeployOffsets;
  std::vector<std::pair<std::int32_t, std::int32_t>> creatureDeployOffsets;
  std::map<std::string, int> pe32ArmyIndices;
  // Exact Chaos.exe <Realm>.cfg Army_N markerColor / controlCode (0..11) keyed
  // by lowercase army name, mapped to Sprites/markers.spr frame (26 + color).
  std::map<std::string, std::uint32_t> pe32ArmyMarkerColors;
  MissionCoordinateTransform coordTransform{};
  std::set<std::int32_t> completedRegions;
  // Lowercase character names permanently killed in prior campaign missions
  // (Chaos.exe ScriptState campaignStatus == DEAD_IN_CAMPAIGN / 5).
  std::set<std::string> deadCampaignCharacters;
  // Campaign-persistent EVT script flags (0..59) carried forward across missions.
  std::set<std::int32_t> initialCampaignFlags;
  game::DoorCatalog doorCatalog = game::canonicalInstalledDoorCatalog();
};

struct CampaignMissionCheckpoint {
  game::State simulationState;
  game::Bytes runnerSnapshot;
  game::Bytes doorsSnapshot;
  CampaignMissionConfig config;
  std::vector<MissionActorBinding> actors;
  std::map<std::string, int> armyOwners;
  std::vector<MissionPortal> portals;
  std::vector<MissionDialogueRecord> dialogues;
  std::vector<MissionPendingInteraction> pendingInteractions;
  std::set<std::int32_t> gainedItems;
  std::map<std::int32_t, std::int32_t> keyUsesRemaining;
  std::set<std::int32_t> usedArtefacts;
  std::set<std::int32_t> pickedUpArtefacts;
  std::set<std::uint32_t> awardedIngredients;
  std::int64_t totalExperience = 0;
  MissionOutcome outcome = MissionOutcome::inProgress;
  std::string defeatReason;
  MissionExecutionStats stats;
  std::string selectedActorLower;
  std::set<std::string> observedInterfaceCommands;
  std::set<std::string> observedTutorialCommands;
  std::optional<std::int32_t> selectedTutorialSpell;
  std::optional<std::int32_t> highlightedTutorialSpell;
  std::optional<std::int32_t> selectedCreatureType;
  // Exact PE32 Map+0x7dc persistent 3D explored FOW shroud grid (size ((depth+1)/2)*w*h).
  std::vector<std::int8_t> mapShroudGrid;
  // Saved Chaos.exe 0x6c4830 world tick counter (for PRT_WATER / FOW phase sync).
  std::uint32_t savedWorldCounter = 0u;
  // Saved in-flight PE32 ET 44/45 Bury (38) / Disenchant (43) [ANI_51] blast-wave sparkle cells.
  struct SavedBlastSparkle {
    game::Point cell{};
    game::Point fine{};
    std::uint32_t delayTicks = 0u;
    std::uint32_t startFrame = 0u;
  };
  // Exact PE32 Map+0x66b2 (map-list-72) live world-space EventAreas when restored from .sav.
  std::vector<game::ScenarioAreaBox> eventAreas;
  // Exact Chaos.exe DAT_00643a80[owner]+0x150 faction marker pin colors (markers.spr 26+color).
  std::array<std::uint32_t, 8> ownerMarkerColors{{1u, 2u, 3u, 4u, 5u, 6u, 7u, 0u}};
  bool hasOwnerMarkerColors = false;
  // Exact Chaos.exe 0x004e0fd0 (records-40) 3D fractal lightning pool segments restored from .sav.
  struct SavedLightningSegment {
    std::int32_t x0 = 0, y0 = 0, z0 = 0;
    std::int32_t x1 = 0, y1 = 0, z1 = 0;
    std::int32_t remainingTicks = 0;
    std::int32_t style = 0;
    std::int32_t param20 = 0;
    std::int32_t param24 = 0;
  };
  std::vector<SavedLightningSegment> savedLightningSegments;
  // Exact Chaos.exe CColorEffect::Save (creature-word-lists, +0xbf3..+0xcfb) per-slot
  // active PrintFX / ColorLUT state restored from .sav (persisted in MNMMIS01 v14).
  struct SavedCreaturePrintFx {
    std::uint32_t programId = 0u;
    std::uint32_t stepIndex = 0u;
    std::uint32_t stepTick = 0u;
    std::uint32_t colorLutPalette = 0u;
  };
  std::map<unsigned, SavedCreaturePrintFx> savedCreaturePrintFx;
  std::vector<SavedBlastSparkle> savedBlastSparkles;
  // MNMMIS01 v16: optional MNMDOB01 serialized Pe32DualOwnerBrain state when active.
  game::Bytes dualOwnerBrainSnapshot;
};

game::Bytes encodeMissionCheckpoint(const CampaignMissionCheckpoint &checkpoint);
CampaignMissionCheckpoint decodeMissionCheckpoint(const game::Bytes &bytes);
bool isMissionCheckpointFile(const std::filesystem::path &path);
game::CommitResult writeMissionCheckpointFile(const std::filesystem::path &path,
                                              const game::Bytes &bytes);
game::Bytes readMissionCheckpointFile(const std::filesystem::path &path);

// Headless S7b mission session coupling ScenarioRunner to a resident LiveSession.
// Snapshots live actors, artefacts, and visibility into ScenarioRunner, executes
// emitted ScenarioActions transactionally against LiveSession (CMD1 v33), and
// supports byte-exact cold checkpoint save & resume.
class CampaignMissionSession {
public:
  CampaignMissionSession(Profile profile,
                         std::shared_ptr<const cs::Runtime> runtime,
                         cs::LiveSession session,
                         game::ScenarioRunner runner,
                         CampaignMissionConfig config = {});

  static CampaignMissionSession create(const Profile &profile,
                                       unsigned seed,
                                       game::ScenarioRunner runner,
                                       CampaignMissionConfig config = {});

  static CampaignMissionSession fromCheckpoint(
      const Profile &profile,
      game::ScenarioRunner runner,
      const CampaignMissionCheckpoint &checkpoint);

  static CampaignMissionSession fromCheckpointBytes(
      const Profile &profile,
      game::ScenarioRunner runner,
      const game::Bytes &bytes);

  MissionStepReport step(game::TickInput input = {});
  // Advances pre-World::Update auto-dismiss SpeechBox dialogues (exact Chaos.exe
  // oracle_observer.c / Pre-Update SpeechBox phase, which runs while g_gameTick == t-1)
  // and caches the resulting actions so the subsequent step() merges them without
  // re-advancing. Callers that do not invoke this explicitly still get identical
  // simulation results because step() runs it automatically when not pre-advanced.
  void advancePreStepAutoDismissDialogues();

  // Acknowledges a paused dialogue event and unpauses simulation stepping.
  bool acknowledgeDialogue(std::uint32_t eventId);
  // Exact Chaos.exe 0x005681f0 -> 0x00568100 (ProcessTriggerType10):
  // acknowledges a paused dialogue and immediately chains the next eligible
  // idle DIALOGUE event (or drains zero-PrePause chained dialogues when
  // skipDialogueChain == true, dispatching Hermes departure on each).
  game::ScenarioDialogueChainResult acknowledgeDialogueAndChain(
      std::uint32_t eventId, bool skipDialogueChain = false);
  // Exact Chaos.exe 0x0056c1b0 (IsInterfaceCommandRestricted, jump table 0x0056c268).
  bool isInterfaceCommandRestricted(
      std::string_view commandName,
      std::optional<std::int32_t> spellId = std::nullopt,
      std::optional<std::int32_t> creatureType = std::nullopt) const;

  // Player/test command ingress forwarded cleanly to LiveSession + ScenarioWorldView.
  void command(const game::CreatureIntent &intent);
  bool activateInventoryArtifact(unsigned actorSlot, unsigned invIndex);
  bool giveInventoryItem(unsigned actorSlot, unsigned objectId, bool notifyUi = true);
  bool dropInventoryArtifact(unsigned actorSlot, unsigned invIndex);
  bool movePlayerGroup(std::vector<game::Handle> group, game::Point anchor, Formation formation,
                       bool queued, bool patrol);
  bool targetPlayerGroup(const std::vector<game::Handle> &group, game::Handle target, bool queued,
                         bool guard);
  bool stopPlayerGroup(const std::vector<game::Handle> &group);
  void reseedSimulationRandom(std::uint32_t seed);
  void normalizeAnimationsForPe32Save();
  void setSimulationTick(unsigned tick);
  // Exact Chaos.exe 0x0056c060 ScriptManager::OnInterfaceCommand(cmd, arg1, arg2):
  // auto-dismisses matching active tutorial DIALOGUE and transiently dispatches
  // idle InterfaceCommand events without leaving sticky state across future ticks.
  game::ScenarioInterfaceCommandResult dispatchInterfaceCommand(
      std::string_view commandName,
      std::optional<std::int32_t> spellId = std::nullopt,
      std::optional<std::int32_t> creatureType = std::nullopt);
  void recordInterfaceCommand(std::string commandName);
  void recordTutorialCommand(std::string commandName);
  void setSelectedActor(std::string_view actorName);
  void setSelectedTutorialSpell(std::optional<std::int32_t> spellId);
  void setSelectedCreatureType(std::optional<std::int32_t> creatureType);
  void awardIngredient(std::uint32_t ingredientId);
  void grantItem(std::int32_t objectId);

  // Explicit actor lifecycle & world-object helpers (e.g., scripted relocation, portal exit, destructibles).
  bool relocateActor(std::string_view actorName, const game::Point &scriptPosition);
  bool defeatActor(std::string_view actorName);
  bool exitActorThroughPortal(std::string_view actorName);
  unsigned addWorldObject(cs::NativeWorldObject object);
  bool damageWorldObject(unsigned objectId, unsigned amount);
  void addPortal(MissionPortal portal);
  const MissionPortal *findOpenPortalNear(cs::model::Cell arenaCell, int maxChebyshevXY = 1,
                                          int maxDeltaZ = 2) const;
  std::optional<cs::model::Cell> resolvePortalEntryStand(const MissionPortal &portal) const;

  // Interactive doors & gates (game::DoorGateSystem / MNMDR01).
  std::size_t registerScriptDoors(const assets::ScenarioScript &script,
                                  const game::ScenarioAreaIndex &areas,
                                  std::uint32_t defaultDoorTypeId = 0,
                                  bool doorsAndGatesOnly = true);
  std::uint32_t addDoor(game::DoorInstance spec);
  game::DoorInteractionResult interactDoor(std::uint32_t doorId, unsigned actorSlot);
  bool unlockDoorByScript(std::uint32_t doorId, bool alsoOpen = false);
  bool sealDoorByScript(std::uint32_t doorId,
                        std::optional<std::int32_t> createdTileKind = std::nullopt);
  bool destroyDoor(std::uint32_t doorId);
  const game::DoorInstance *findDoorNear(cs::model::Cell arenaCell, int maxChebyshevXY = 1,
                                         int maxDeltaZ = 2) const;
  std::optional<cs::model::Cell> resolveDoorInteractionStand(const game::DoorInstance &door,
                                                             cs::model::Cell fromCell) const;
  bool actorHasDoorKey(unsigned actorSlot, std::int32_t keyObjectId) const;
  bool isActorScriptControlled(std::string_view actorName) const;
  const game::DoorGateSystem &doors() const { return doors_; }
  const std::vector<game::DoorEvent> &doorEventHistory() const { return doorEventHistory_; }

  const std::vector<std::int8_t> &savedFowShroudGrid() const { return savedFowShroudGrid_; }
  const std::vector<cs::model::Cell> &illuminationStamps() const { return illuminationStamps_; }
  const std::vector<bool> &illuminationStampPreFow() const { return illuminationStampPreFow_; }
  const std::vector<unsigned> &lastStepPostFowDeployedSlots() const {
    return lastStepPostFowDeployedSlots_;
  }
  const std::vector<std::pair<unsigned, cs::model::Cell>> &preFowPositionOverrides() const {
    return preFowPositionOverrides_;
  }
  const std::vector<CampaignMissionCheckpoint::SavedBlastSparkle> &savedBlastSparkles() const {
    return savedBlastSparkles_;
  }
  void setSavedFowShroudGrid(std::vector<std::int8_t> shroud) {
    savedFowShroudGrid_ = std::move(shroud);
  }
  std::uint32_t savedWorldCounter() const { return savedWorldCounter_; }
  void setSavedWorldCounter(std::uint32_t counter) { savedWorldCounter_ = counter; }
  using SavedCreaturePrintFx = CampaignMissionCheckpoint::SavedCreaturePrintFx;
  const std::map<unsigned, SavedCreaturePrintFx> &savedCreaturePrintFx() const {
    return savedCreaturePrintFx_;
  }
  const std::array<std::uint32_t, 8> &ownerMarkerColors() const { return ownerMarkerColors_; }
  bool hasOwnerMarkerColors() const { return hasOwnerMarkerColors_; }
  const std::vector<CampaignMissionCheckpoint::SavedLightningSegment> &
  savedLightningSegments() const {
    return savedLightningSegments_;
  }

  // Cold checkpoint export.
  CampaignMissionCheckpoint exportCheckpoint() const;
  game::Bytes exportCheckpointBytes() const;

  // Hydrates live battle actors, wizard HP/mana, and campaign script flags from
  // a decoded original 1998 PE32 0x17 mid-battle SavedWorld + SavedCampaignProgress.
  struct OriginalBattleImportReport {
    std::string realm;
    std::int32_t regionId = 1;
    std::string mapPath;
    std::uint32_t prngSeed = 17;
    std::uint32_t restoredWizards = 0;
    std::uint32_t restoredCreatures = 0;
    std::uint32_t restoredDeadCorpses = 0;
    std::uint32_t restoredTerrainCells = 0;
    std::uint32_t skippedDeadCreatures = 0;
    std::uint32_t skippedUnplacedCreatures = 0;
    std::uint32_t restoredFlags = 0;
    std::uint32_t restoredCompletedRegions = 0;
    std::uint32_t restoredCommands = 0;
    std::uint32_t restoredWorldObjects = 0;
    std::uint32_t restoredActiveEffects = 0;
    std::uint32_t restoredPortals = 0;
    std::uint32_t restoredOpenDoors = 0;
    std::uint32_t restoredUnlockedDoors = 0;
    std::uint32_t restoredCompletedEvents = 0;
    std::uint32_t restoredActiveEvents = 0;
    std::uint32_t restoredInventoryItems = 0;
    std::uint32_t restoredDiplomacyPairs = 0;
    std::int32_t playerHealth = 0;
    std::int32_t playerMaxHealth = 0;
    std::int32_t playerManaFp8 = 0;
    std::int32_t playerMaxMana = 0;
  };
  OriginalBattleImportReport applyOriginalSavedWorld(
      const assets::SavedWorld &savedWorld,
      const assets::SavedCampaignProgress &savedCampaign);
  // Segmented .sav re-anchor against a continuously-running PE32 process:
  // preserves COMMAND events saved in state == 1 (activeCommand) whose unserialized
  // Brain TaskKind 5 is still live in the continuous process so EventManager::Update
  // (0x00564bbf..0x00564c77) does not reset them to state 0 on tick base+1.
  void preserveRestoredActiveCommands();

  // Inspection accessors.
  const cs::LiveSession &session() const { return session_; }
  const cs::Continuation &continuation() const { return session_.continuation(); }
  // Exact Chaos.exe 0x0057b7e1..0x0057c0fa (NetClient opcode 4 cast):
  // when a dead/inactive caster casts an ET 30 spell (78/79/83/84/85/86),
  // Chaos.exe skips mana checks and still spawns ET 30 on target != -1.
  bool spawnDeadCasterEt30Cast(unsigned spellId, unsigned srcSlot,
                               unsigned tgtSlot, cs::model::Cell srcCell,
                               cs::model::Cell dstCell);
  const game::ScenarioRunner &runner() const { return runner_; }
  const Profile &profile() const { return profile_; }
  const CampaignMissionConfig &config() const { return config_; }
  MissionOutcome outcome() const { return outcome_; }
  const std::string &defeatReason() const { return defeatReason_; }
  bool pausedForDialogue() const;
  std::optional<MissionDialogueRecord> pendingDialogue() const;
  std::optional<std::int32_t> highlightedTutorialSpell() const {
    return highlightedTutorialSpell_;
  }
  const std::vector<MissionDialogueRecord> &dialogueHistory() const { return dialogues_; }
  const std::vector<MissionActorBinding> &actors() const { return actors_; }
  const MissionActorBinding *findActor(std::string_view name) const;
  const std::vector<MissionPortal> &portals() const { return portals_; }
  const std::vector<MissionPendingInteraction> &pendingInteractions() const {
    return pendingInteractions_;
  }
  const std::vector<MissionRewardNotice> &rewardHistory() const { return rewardHistory_; }
  std::optional<MissionRewardNotice> latestReward() const;
  bool playerExitedViaPortal() const;
  const std::set<std::int32_t> &gainedItems() const { return gainedItems_; }
  const std::set<std::uint32_t> &awardedIngredients() const { return awardedIngredients_; }
  // Lowercase names of non-temporary characters dead at mission end (union with
  // config_.deadCampaignCharacters), matching Chaos.exe DEAD_IN_CAMPAIGN carryover.
  std::set<std::string> permanentlyDeadCharacters() const;
  // Currently set EVT script flags (0..59) for campaign-level carryover.
  std::set<std::int32_t> activeScriptFlags() const;
  // Collects unique species, spell IDs, and artifact IDs observed during this battle
  // for monotonic CampaignProgression::recordBattleObservations() Grimoire updates.
  void collectBattleObservations(std::vector<std::uint32_t> &observedSpecies,
                                 std::vector<std::uint32_t> &observedSpells,
                                 std::vector<std::uint32_t> &observedArtifacts) const;
  std::int64_t totalExperience() const { return totalExperience_; }
  std::int64_t scaledTotalExperience() const;
  // Exact PE32 (0x00474571..0x0047459a): spendable XP is unscaled, while
  // maxRegionExperience() (sum of difficulty-allowed type-8 experience events)
  // feeds Pe32CampaignRating (ratingMax += 4 * maxRegionXp, ratingEarned += (d+1) * xp).
  std::int64_t pe32SpendableExperience() const { return totalExperience_; }
  std::int64_t maxRegionExperience() const;
  game::Pe32CampaignRating pe32MissionRating() const;
  const MissionExecutionStats &stats() const { return stats_; }
  int ownerForArmy(std::string_view armyName) const;
  int pe32OwnerForNativeOwner(int nativeOwner) const;
  std::optional<std::int32_t> selectedTutorialSpell() const { return selectedTutorialSpell_; }
  std::optional<std::int32_t> selectedCreatureType() const { return selectedCreatureType_; }

  game::ScenarioWorldView buildWorldView() const;

private:
  struct CheckpointRestoreTag {};
  CampaignMissionSession(CheckpointRestoreTag,
                         Profile profile,
                         std::shared_ptr<const cs::Runtime> runtime,
                         cs::LiveSession session,
                         game::ScenarioRunner runner,
                         CampaignMissionConfig config);
  void initializeBindings();
  void bindInitialArmiesAndPlayer();
  void initializePlayerPreTickIdleAnimation(unsigned preferredVariant = 0u);
  void initializeNpcWizardBindings();
  void populateMpsWorldObjects(cs::model::RandomState &mapRng);
  void populateMpsWanderingCreatures(cs::model::RandomState &mapRng);
  void lockInitialKeyCharacterAlliances();
  void initializeChangedLocationSnapshots(const cs::Continuation &baseline);
  void syncDiplomacyToSession(bool refreshActorVisibility = true);
  void stampTriggerLocationCells();
  int ensureArmyOwner(std::string_view armyName);
  MissionActorBinding *findActorMutable(std::string_view name);
  std::optional<cs::model::Cell> findLegalStandNear(const cs::Continuation &c,
                                                    const cs::model::AutonomousCreature &probe,
                                                    cs::model::Cell target,
                                                    bool allowAir) const;
  void applyAction(const game::ScenarioAction &action);
  void applyDeployment(const game::ScenarioDeploymentAction &dep);
  unsigned chooseDeploymentSlot(const cs::Continuation &c,
                                const game::ScenarioDeploymentAction &dep,
                                int owner, bool isWiz,
                                unsigned firstCreatureSlot) const;
  bool initializeDeployedActor(cs::Continuation &c,
                               const game::ScenarioDeploymentAction &dep,
                               unsigned chosenSlot, int owner, bool isWiz,
                               unsigned requestedSpecies,
                               unsigned firstCreatureSlot,
                               std::uint32_t &chosenGen);
  void applyTrap(const game::ScenarioTrapAction &trap);
  void applyTerrainTrap(cs::Continuation &c,
                        cs::model::OwnedCreatureCommands &commands,
                        const game::ScenarioTrapAction &trap,
                        cs::model::Cell targetCell,
                        game::Pe32TrapTerrainEvent terrainEventKind,
                        unsigned trapScriptSoundId,
                        bool &terrainEdited);
  void applyGenericSpellTrap(cs::Continuation &c,
                             const game::ScenarioTrapAction &trap,
                             std::optional<unsigned> targetActorSlot,
                             cs::model::Cell targetCell);
  void applyCommand(std::uint32_t eventId, const game::ScenarioCommandAction &cmd);
  const MissionActorBinding *resolveScriptedCastTarget(
      const game::ScenarioCommandAction &cmd,
      const MissionActorBinding *actor) const;
  void applyScriptedWizardCast(const game::ScenarioCommandAction &cmd,
                               const MissionActorBinding *actor);
  bool applyArtefactInteractionCommand(std::uint32_t eventId,
                                       const game::ScenarioCommandAction &cmd,
                                       const MissionActorBinding *actor,
                                       const std::string &destTypeUpper);
  bool applyAttackCommand(const game::ScenarioCommandAction &cmd,
                          const MissionActorBinding *actor);
  bool applyMoveCommand(std::uint32_t eventId,
                        const game::ScenarioCommandAction &cmd,
                        const MissionActorBinding *actor,
                        const std::string &destTypeUpper);
  void applyDiplomacy(const game::ScenarioDiplomacyAction &dip);
  void applyExperience(const game::ScenarioExperienceAction &xp);
  bool resolvePortalInitialPosition(const game::ScenarioPortalAction &portal,
                                    MissionPortal &mp,
                                    cs::model::Cell &preScatterPos,
                                    bool &scatteredPortal);
  void snapPortalToLegalStand(const game::ScenarioPortalAction &portal,
                              MissionPortal &mp,
                              cs::model::Cell preScatterPos,
                              bool scatteredPortal);
  void configurePortalCaptureAndEffectType(std::uint32_t eventId,
                                           const game::ScenarioPortalAction &portal,
                                           bool arenaResolvedDirectly,
                                           MissionPortal &mp);
  void finalizeOpenedPortalEffects(const game::ScenarioPortalAction &portal,
                                   const MissionPortal &mp);
  void applyPortal(std::uint32_t eventId, const game::ScenarioPortalAction &portal);
  void applyDialogue(const game::ScenarioAction &action, const game::ScenarioDialogueAction &dlg);
  std::optional<cs::model::Cell> resolveHermesTargetArena(
      const game::ScenarioDialogueAction &dlg, cs::Continuation &c) const;
  std::optional<cs::model::Cell> initializeHermesActorAndStand(
      cs::Continuation &c, unsigned chosenSlot,
      const LoadedSpecies &hermesSp, cs::model::Cell targetArena);
  void upsertHermesActorBinding(unsigned chosenSlot, std::uint32_t chosenGen,
                                cs::model::Cell placedCell);
  void spawnHermesForDialogue(const game::ScenarioDialogueAction &dlg);
  void dispatchHermesDeparture(const game::ScenarioDialogueAction &dlg);
  void syncItemsAndPortals();
  void relocateCollectibleItemsOffOpenPortals();
  void capturePlayerPortalEntry();
  void advancePortalEntryAnimations();
  void advancePendingInteractions(std::uint32_t simTick);
  void completeCommandWithTaskPostPause(std::uint32_t eventId);
  bool executeInteractionAction(const MissionPendingInteraction &pi);
  void updateMissionOutcome();
  std::vector<game::DoorActorProbe> buildDoorActorProbes() const;
  game::DoorActorProbe buildDoorActorProbe(unsigned actorSlot) const;
  void applyDoorStepResult(const game::DoorStepResult &step);
  void applyDoorTerrainDeltas(const std::vector<game::DoorTerrainDelta> &deltas);
  bool isDynamicSavedPoolSlot(const cs::Continuation &c, unsigned slot,
                              unsigned firstCreatureSlot) const;
  void hydrateSavedCampaignFlagsAndRegions(
      const assets::SavedCampaignProgress &savedCampaign,
      OriginalBattleImportReport &report);
  void restoreSavedActorInventory(cs::Continuation &c,
                                  cs::model::AutonomousCreature &actor,
                                  unsigned chosenSlot, int nativeOwner,
                                  const assets::SavedWorldCreature &sc,
                                  MissionActorBinding &binding,
                                  OriginalBattleImportReport &report);
  void restoreSavedWizards(
      cs::Continuation &c, cs::model::OwnedCreatureCommands &commands,
      const assets::SavedWorld &savedWorld,
      const assets::SavedCampaignProgress &savedCampaign,
      unsigned firstCreatureSlot,
      const std::function<int(std::int32_t, std::string &)> &resolveNativeOwner,
      const std::map<std::int32_t, const assets::SavedScriptCharacter *> &scriptCharById,
      std::map<std::uint32_t, unsigned> &pe32IdToSlot,
      std::vector<MissionActorBinding> &newBindings,
      OriginalBattleImportReport &report);
  void restoreSavedCreatures(
      cs::Continuation &c, cs::model::OwnedCreatureCommands &commands,
      const assets::SavedWorld &savedWorld, unsigned firstCreatureSlot,
      const std::function<int(std::int32_t, std::string &)> &resolveNativeOwner,
      const std::map<std::int32_t, const assets::SavedScriptCharacter *> &scriptCharById,
      std::map<std::uint32_t, unsigned> &pe32IdToSlot,
      std::vector<MissionActorBinding> &newBindings,
      OriginalBattleImportReport &report);
  void restoreSavedWorldObjects(cs::Continuation &c,
                                const assets::SavedWorld &savedWorld,
                                OriginalBattleImportReport &report);
  void restoreSavedDoorStates(const assets::SavedWorld &savedWorld,
                              OriginalBattleImportReport &report);
  std::set<std::uint32_t> restoreSavedEventsAndDiplomacy(
      const assets::SavedWorld &savedWorld,
      const std::map<std::int32_t, std::string> &pe32OwnerName,
      OriginalBattleImportReport &report);
  void restoreSavedOpenPortals(
      const assets::SavedWorld &savedWorld,
      const std::set<std::uint32_t> &completedPortalEventIds,
      OriginalBattleImportReport &report);

  Profile profile_;
  std::shared_ptr<const cs::Runtime> runtime_;
  cs::LiveSession session_;
  game::ScenarioRunner runner_;
  CampaignMissionConfig config_;
  game::DoorGateSystem doors_;

  std::vector<MissionActorBinding> actors_;
  std::map<std::string, int> armyOwners_; // lowercase army name -> owner index 0..7
  std::vector<MissionPortal> portals_;
  std::vector<MissionDialogueRecord> dialogues_;
  std::vector<MissionPendingInteraction> pendingInteractions_;
  std::set<std::uint32_t> preservedContinuousCommandEventIds_;
  std::map<std::uint32_t, std::uint32_t> commandPostPauseResumeTick_;
  std::uint32_t activeStepTick_ = 0u;
  std::vector<MissionRewardNotice> rewardHistory_;
  std::vector<game::DoorEvent> doorEventHistory_;
  struct ChangedLocationSnapshot {
    std::string locationName;
    std::vector<std::pair<std::size_t, std::uint16_t>> baselineTiles;
  };
  std::vector<ChangedLocationSnapshot> changedLocationSnapshots_;
  std::set<std::uint32_t> knownActiveWorldObjects_;
  std::set<std::int32_t> gainedItems_;
  std::map<std::int32_t, std::int32_t> keyUsesRemaining_;
  std::set<std::int32_t> usedArtefacts_;
  std::set<std::int32_t> pickedUpArtefacts_;
  std::set<std::uint32_t> awardedIngredients_;
  std::int64_t totalExperience_ = 0;
  MissionOutcome outcome_ = MissionOutcome::inProgress;
  std::string defeatReason_;
  // Exact Chaos.exe 0x0046b133..0x0046b22e: when the local player wizard dies
  // without KeyCharacter=True in DependentCharacters, World::Update starts a
  // 120-tick (0x78) defeat countdown (0x100a8) before opening the defeat screen.
  std::optional<std::uint32_t> playerDefeatStartTick_;
  MissionExecutionStats stats_{};

  // Transient UI/player observation inputs for ScenarioWorldView.
  std::string selectedActorLower_;
  std::set<std::string> observedInterfaceCommands_;
  std::set<std::string> observedTutorialCommands_;
  std::optional<std::int32_t> selectedTutorialSpell_;
  std::optional<std::int32_t> highlightedTutorialSpell_;
  std::optional<std::int32_t> selectedCreatureType_;
  std::vector<std::int8_t> savedFowShroudGrid_;
  std::uint32_t savedWorldCounter_ = 0u;
  std::map<unsigned, SavedCreaturePrintFx> savedCreaturePrintFx_;
  std::array<std::uint32_t, 8> ownerMarkerColors_{{1u, 2u, 3u, 4u, 5u, 6u, 7u, 0u}};
  bool hasOwnerMarkerColors_ = false;
  std::vector<CampaignMissionCheckpoint::SavedLightningSegment> savedLightningSegments_;
  bool hasCustomEventAreas_ = false;
  std::vector<cs::model::Cell> illuminationStamps_;
  std::vector<bool> illuminationStampPreFow_;
  std::vector<std::pair<unsigned, cs::model::Cell>> preFowPositionOverrides_;
  bool recordingPreFowIllumination_ = false;
  std::vector<unsigned> lastStepPostFowDeployedSlots_;
  std::vector<CampaignMissionCheckpoint::SavedBlastSparkle> savedBlastSparkles_;
  std::vector<std::int32_t> preStepCreatureTargets_;
  std::vector<game::ScenarioAction> preStepAutoDismissActions_;
  bool preStepAutoDismissConsumed_ = false;
};

// Loads a real installed campaign mission (e.g., realm="Celtic", regionId=1 for
// "The Forest of Pain") from the game installation into a ready-to-step
// CampaignMissionSession backed by a full MNMBAT01 LiveSession (CMD1 v33).
struct InstalledMissionLoadOptions {
  std::string realm = "Celtic";
  std::int32_t regionId = 1;
  std::int32_t difficulty = 1;
  unsigned seed = 17;
  bool autoCompleteDialogue = false;
  std::uint32_t autoDialogueDismissDelayTicks = 0;
  bool startEnemyWizardDormant = true;
  unsigned poolCapacity = 96;
  unsigned startingMana = 0; // 0 = use full .wzd MaxMana (exact Chaos.exe campaign entry)
  // When true (default), stitches the full multi-section campaign region from
  // RegionRecipe (Specific + Random) with 1:1 EVT coordinates.
  bool stitchFullRegion = true;
  std::uint32_t regionSeed = 17;
  // When true (default), resolves and loads authentic per-wizard .wzd profiles
  // (Cornelius _start*.wzd + rival boss <Realm><regionId>1.wzd).
  bool loadCampaignWizardProfiles = true;
  // Optional campaign Spellbox loadout overrides forwarded into MNMBAT01.
  unsigned defaultCastWindup = 0;
  std::optional<std::array<unsigned, 3>> talismans{};
  std::vector<unsigned> grantIngredients{};
  std::vector<unsigned> extraSpells{};
  std::optional<std::array<int, 63>> playerTalismanAssignments{};
  unsigned playerControlLimit = 0;
  unsigned playerMaxHealth = 0;
  // Optional raw EVT / Script*.CFG text override (e.g. differential oracle scenarios
  // executing the exact same disposable script text as Chaos.exe).
  std::optional<std::string> scriptOverrideText{};
  // Optional relative .wzd override for the player wizard (e.g. "Wizards/_start.wzd").
  std::optional<std::string> playerWizardPathOverride{};
  // Opt-in official UK SP1 (v1.100) gameplay balance overlay (spells/creature/Greek WZDs).
  bool sp1Balance = false;
  // Opt-in oracle parity flag preserving unpatched retail v1.000 data (RBF-09..12/15).
  bool strictPe32V1000Data = false;
  // Exact Chaos.exe dual OwnerBrain (Brain 0 + Brain 1) AI engine (default true;
  // set false to opt out to legacy strategic AI).
  bool enablePe32DualOwnerBrain = true;
  // Conquered global campaign regions (1..36) forwarded into ScenarioWorldView::completedRegions.
  std::set<std::int32_t> completedRegions{};
  // Permanently dead campaign characters carried from prior missions (DEAD_IN_CAMPAIGN).
  std::set<std::string> deadCampaignCharacters{};
  // Campaign-persistent EVT script flags (0..59) carried from prior missions.
  std::set<std::int32_t> initialCampaignFlags{};
};

struct LoadedCampaignMission {
  Profile profile;
  assets::ScenarioScript script;
  game::ScenarioAreaIndex areas;
  game::ScenarioDiplomacyState diplomacy;
  game::ScenarioRunnerConfig runnerConfig;
  CampaignMissionConfig missionConfig;
  std::string realm;
  std::int32_t regionId = 1;
  std::int32_t difficulty = 1;
  std::string regionName;
  std::string scriptPath;
  std::string terrainSpriteDir; // e.g. "Realms/Celtic/Forest"
  unsigned numFlagLevels = 3u;
  unsigned startDetailLevel = 2u;

  CampaignMissionSession start(unsigned seed) const;
  CampaignMissionSession resume(const game::Bytes &checkpointBytes) const;
};

LoadedCampaignMission loadInstalledCampaignMission(
    const std::filesystem::path &installRoot,
    const InstalledMissionLoadOptions &options = {});

// Populates profile.wizardAnimMotionSamples and appends the deterministic per-wizard
// Creatures/*.ani banks to profile.native.animation (preserving stampedAnimationCount).
// Must be called after encounter::decodeInputs() when rehydrating a mission checkpoint
// so rival-wizard bodyAsset indices match the serialized checkpoint animation channels.
void populateWizardAnimMotionBanks(
    const std::filesystem::path &installRoot,
    Profile &profile);

// Populates InstalledMissionLoadOptions player progression, spellbook, talismans,
// ingredients, stats, and pool capacity from a decoded retail .SAV so callers
// that load + applyOriginalSavedWorld directly get the exact player spellbook
// and stat caps imported by importOriginalBattleCheckpoint.
void populateLoadOptionsFromSavedBattle(
    InstalledMissionLoadOptions &opts,
    const assets::SavedCampaignProgress &savedCampaign,
    const assets::SavedWorld &savedWorld);

// Builds a validated MNMMIS01 v2 native mission checkpoint directly from a
// decoded original 1998 mid-battle .SAV (worldMarker == 0x17) so pure-native
// battle sessions can resume inside the active battle without stripping it.
game::Bytes importOriginalBattleCheckpoint(
    const std::filesystem::path &installRoot,
    const assets::SavedCampaignProgress &savedCampaign,
    const assets::SavedWorld &savedWorld,
    const InstalledMissionLoadOptions &baseOptions = {},
    CampaignMissionSession::OriginalBattleImportReport *report = nullptr);

} // namespace mnm::encounter
