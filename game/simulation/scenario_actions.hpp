#pragma once
#include "../../assets/scenario_script.hpp"
#include "pe32_doors_traps.hpp"
#include "world.hpp"
#include <cstddef>
#include <map>
#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace mnm::game {

struct ScenarioDeploymentAction {
    std::string characterName;
    std::string army;
    std::string deploymentType;
    std::string locationName;
    std::optional<Point> resolvedLocation;
    std::string deployNextToCharacter;
    std::optional<std::int32_t> creatureType;
    bool wizard = false;
    bool temporary = false;
    std::optional<std::int32_t> initialHealth;
    std::optional<std::int32_t> initialMana;
    bool initialManaFromTypo = false;
    std::optional<std::int32_t> initialPoison;
    std::string rank;
    std::optional<std::int32_t> aggression;
    bool guard = false;
    std::optional<std::int32_t> wanderMode;
    std::optional<std::int32_t> wanderRange;
    std::optional<std::int32_t> wanderDistance;
    std::optional<std::int32_t> wanderDelay;
    std::string equipment;
    std::vector<std::int32_t> artefacts;
    std::optional<std::int32_t> deployedArtefact;
    bool keyCharacter = false;
    bool illusion = false;
    bool undead = false;
    std::optional<std::int32_t> invisibilityTicks;
    std::optional<std::int32_t> ironSkinTicks;
    std::optional<std::int32_t> hasteTicks;
    std::optional<std::int32_t> bloodlustTicks;
    std::optional<std::int32_t> levitationTicks;
    std::optional<std::int32_t> gorgonStareTicks;
    std::optional<std::int32_t> earthBindTicks;
    std::optional<std::int32_t> maxSpeed;
    bool manaBoost = false;
    std::optional<std::int32_t> unsummonDuration;
    std::string promotion;
    bool deployNextToArtefact = false;
    std::optional<std::int32_t> deployNextToArtefactId;
    std::optional<std::int32_t> rating;
    std::optional<bool> canCastOnAllies;
    std::string safeArmy;
    std::optional<bool> safeRoute;
};

struct ScenarioDialogueAction {
    std::string speakingCharacter;
    std::string speakerName;
    std::string speech;
    std::string portrait;
    std::optional<std::int32_t> scrollType;
    bool illuminate = false;
    bool dontScrollBack = false;
    bool disembodied = false;
    std::string sound;
    std::string locationName;
    std::optional<Point> resolvedLocation;
    bool hermesAtCharacter = false;
    bool hermesWait = false;
    bool interrupt = false;
    std::string speechArtefact;
    std::string tutorialCommand;
    std::optional<std::int32_t> tutorialSpell;
    std::optional<std::int32_t> tutorialSelected;
};

struct ScenarioTrapAction {
    std::string trapTarget;
    std::string trapTargetCharacter;
    std::string trapTargetLocation;
    std::optional<Point> resolvedTargetLocation;
    std::string sourceLocation;
    std::optional<Point> resolvedSourceLocation;
    std::optional<std::int32_t> trapSpell;
    std::string terrainEvent;
    std::optional<std::int32_t> createdTerrain;
    std::optional<std::int32_t> poisonCharacter;
    std::string sound;
    std::optional<std::int32_t> soundDelay;
    bool centre = false;
    std::string triggeringCharacter;
    std::string promotion;
    bool change = false;
    std::string changedLocation;

    Pe32TrapTarget pe32Target() const noexcept { return pe32TrapParseTarget(trapTarget); }
    Pe32TrapTerrainEvent pe32TerrainEvent() const noexcept {
        return pe32TrapParseTerrainEvent(terrainEvent);
    }
    Pe32TrapPromotion pe32Promotion() const noexcept { return pe32TrapParsePromotion(promotion); }
    Pe32TrapSpellDispatch pe32SpellDispatch() const noexcept {
        return trapSpell ? pe32TrapClassifySpell(*trapSpell) : Pe32TrapSpellDispatch::None;
    }
};

struct ScenarioCommandAction {
    std::string commandCharacter;
    std::string destinationType;
    std::string destinationLocation;
    std::optional<Point> resolvedDestination;
    std::string destinationCharacter;
    std::string targetCharacter;
    std::optional<std::int32_t> spellToCast;
    std::string spellTarget;
    bool manaBoost = false;
    bool dropArtefact = false;
    bool giveArtefact = false;
    std::optional<std::int32_t> rating;
    std::optional<std::int32_t> commandArtefact;
    std::optional<std::int32_t> destinationArtefact;
    std::optional<std::int32_t> rangeToArtefact;
    std::optional<std::int32_t> threshold;
    std::optional<bool> interrupt;
    std::optional<bool> safeRoute;
};

struct ScenarioDiplomacyAction {
    std::string diplomacyArmy;
    std::string diplomacyCharacter;
    std::string newArmy;
    std::string firstArmy;
    std::string secondArmy;
    std::string friendlyArmy;
    std::string hostileArmy;
    std::optional<bool> hostile;
    std::string viewArmy;
    std::optional<bool> canView;
};

struct ScenarioExperienceAction {
    std::string character;
    std::int32_t points = 0;
    std::string text;
    std::string experienceType;
    std::optional<std::int32_t> itemGained;
};

struct ScenarioPortalAction {
    std::string portalPosition;
    std::string portalLocation;
    std::string portalCharacter;
    std::string dependentCharacter;
    std::string dependentCharacterStatus;
    std::optional<std::int32_t> portalArtefact;
    std::optional<Point> resolvedLocation;
    std::optional<std::int32_t> countdown;
    std::optional<std::int32_t> rangeFromCharacter;
    std::string sound;
    std::optional<std::int32_t> soundDelay;
};

struct ScenarioFlagAction {
    std::int32_t flagId = 0;
    bool value = false;
    std::optional<std::int32_t> clearedFlagId;
    std::optional<std::int32_t> setFlagId;
};

struct ScenarioGateAction {};

using ScenarioActionPayload = std::variant<
    ScenarioGateAction,
    ScenarioDialogueAction,
    ScenarioDeploymentAction,
    ScenarioTrapAction,
    ScenarioCommandAction,
    ScenarioDiplomacyAction,
    ScenarioExperienceAction,
    ScenarioPortalAction,
    ScenarioFlagAction>;

struct ScenarioAction {
    std::uint32_t eventId = 0;
    std::uint64_t tick = 0;
    assets::ScenarioEventType type = assets::ScenarioEventType::none;
    ScenarioActionPayload payload = ScenarioGateAction{};
};

struct ScenarioRunnerConfig {
    std::int32_t difficulty = 1; // 0 = Easy/Tutorial, 1 = Normal, 2 = Hard, 3 = Very Hard
    bool autoCompleteDialogue = true;
    bool strictAreaZ = false;
    bool deferCommandCompletion = false;
    std::uint32_t maxActionsPerTick = 256;
    // Optional non-pausing SpeechBox auto-dismiss delay (ticks) for differential
    // parity with Chaos.exe g_auto_dismiss_dialogue (2 ticks). 0 = immediate.
    std::uint32_t autoDialogueDismissDelayTicks = 0;
};

struct ScenarioEventSlotSnapshot {
    std::uint32_t actionsExecuted = 0;
    std::int32_t prePauseRemaining = -1;
    std::int32_t postPauseRemaining = 0;
    bool completed = false;
    bool activeCommand = false;
    bool activeDialogue = false;
    std::int32_t artefactTriggerCount = 0;
    std::int32_t dialogueDismissRemaining = 0;
};

struct ScenarioDiplomacySnapshot {
    std::vector<std::string> armyNames;
    std::vector<std::int32_t> controlCodes;
    std::vector<std::vector<assets::ArmyRelation>> matrix;
    std::vector<std::vector<std::uint8_t>> visionMatrix;
    std::vector<std::vector<std::uint8_t>> allianceLockMatrix;
};

struct ScenarioRunnerSnapshot {
    std::uint64_t elapsedTicks = 0;
    ScenarioRunnerConfig config;
    std::vector<ScenarioEventSlotSnapshot> slots;
    std::vector<std::int32_t> activeFlags;
    std::optional<std::uint32_t> pendingDialogueEventId;
    std::optional<std::size_t> pendingDialogueSlot;
    ScenarioDiplomacySnapshot diplomacy;
    std::vector<ScenarioExperienceAction> awardedExperience;
    std::int64_t totalExperiencePoints = 0;
    std::vector<ScenarioPortalAction> openedPortals;
    std::vector<std::int32_t> gainedItems;
    std::map<std::string, Point> lastActorPositions;
};

Bytes encodeScenarioRunnerSnapshot(const ScenarioRunnerSnapshot& snapshot);
ScenarioRunnerSnapshot decodeScenarioRunnerSnapshot(const Bytes& bytes);

} // namespace mnm::game
