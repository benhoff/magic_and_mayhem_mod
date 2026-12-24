#pragma once
#include "asset_file.hpp"
#include "evt.hpp"
#include "mps.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace mnm::assets {

enum class ScenarioEventType {
    none = 0,
    dialogue,
    deployment,
    trap,
    command,
    diplomacy,
    experience,
    portal,
    flag,
    unknown,
};

const char* scenarioEventTypeName(ScenarioEventType type);

enum class ScenarioDiagnosticCode {
    duplicateEventId,
    emptyEventSection,
    typoKeyAlias,
    typoEnumAlias,
    swappedValidAndEventType,
    emptyFieldValue,
    unknownEventType,
    unrecognizedKey,
    malformedFieldValue,
};

const char* scenarioDiagnosticCodeName(ScenarioDiagnosticCode code);

struct ScenarioDiagnostic {
    ScenarioDiagnosticCode code = ScenarioDiagnosticCode::unrecognizedKey;
    std::uint32_t eventId = 0;
    std::size_t lineNumber = 0;
    std::string key;
    std::string detail;
};

struct ScenarioKeyValue {
    std::string key;
    std::string value;
    std::size_t lineNumber = 0;
};

struct ScenarioTriggerConditions {
    std::optional<std::string> dependentCharacter;
    std::optional<std::string> dependentCharacterStatus;
    std::optional<std::string> dependentLocation;
    std::optional<bool> notAtLocation;
    std::optional<std::string> dependentArmy;
    std::optional<std::int32_t> dependentArtefact;
    std::optional<std::string> dependentArtefactStatus;
    std::optional<std::string> artefactStatus;
    std::optional<std::string> rangeCharacter;
    std::optional<std::int32_t> range;
    std::optional<bool> outOfRange;
    std::optional<std::string> rangeFromCharacter;
    std::optional<std::int32_t> rangeToArtefact;
    std::optional<std::string> triggerLocation;
    std::optional<std::string> triggerTarget;
    std::optional<std::string> triggerArmy;
    std::optional<std::string> triggerCharacter;
    std::optional<std::int32_t> triggerCreatureType;
    std::optional<std::int32_t> excludeCreatureType;
    std::optional<std::int32_t> minimumHealth;
    std::optional<std::int32_t> maximumHealth;
    std::optional<std::int32_t> minimumMana;
    std::optional<std::int32_t> maximumMana;
    std::optional<std::string> characterDiscovered;
    std::optional<std::string> viewArmy;
    std::optional<bool> canView;
    std::optional<std::int32_t> flagSet;
    std::optional<std::int32_t> flagClear;
    std::optional<std::int32_t> regionComplete;
    std::optional<std::int32_t> regionIncomplete;
    std::optional<std::string> interfaceCommand;
    std::optional<std::string> tutorialCommand;
    std::optional<std::int32_t> tutorialSelected;
    std::optional<std::int32_t> tutorialSpell;
    std::optional<std::int32_t> creatureSelected;
    std::optional<std::int32_t> minWeight;
    std::optional<std::int32_t> threshold;
    std::optional<std::string> isAligned;
    std::optional<std::string> notAligned;
    std::optional<std::string> isInArmy;
    std::optional<std::string> possessingArmy;
    std::optional<std::int32_t> itemGained;
    std::optional<bool> deathActivate;
};

struct ScenarioDialoguePayload {
    std::optional<std::string> speakingCharacter;
    std::optional<std::string> speakerName;
    std::optional<std::string> speakerStatus;
    std::optional<std::string> speech;
    std::optional<std::string> speechLocation;
    std::optional<std::string> speechArtefact;
    std::optional<std::string> portrait;
    std::optional<std::int32_t> scrollType;
    std::optional<bool> illuminate;
    std::optional<bool> dontScrollBack;
    std::optional<bool> disembodied;
    std::optional<std::string> sound;
    std::optional<bool> hermesAtCharacter;
    std::optional<bool> hermesWait;
    std::optional<bool> interrupt;
};

struct ScenarioDeploymentPayload {
    std::optional<std::string> deployedCharacter;
    std::optional<std::string> deployedArmy;
    std::optional<std::string> deploymentType;
    std::optional<std::string> deploymentLocation;
    std::optional<std::string> deployNextToCharacter;
    std::optional<bool> deployNextToArtefact;
    std::optional<std::int32_t> creatureType;
    std::optional<bool> wizard;
    std::optional<bool> temporary;
    std::optional<std::int32_t> initialHealth;
    std::optional<std::int32_t> initialMana;
    bool initialManaFromTypo = false;
    std::optional<std::int32_t> initialPoison;
    std::optional<std::string> rank;
    std::optional<std::int32_t> aggression;
    std::optional<bool> guard;
    std::optional<std::int32_t> wanderMode;
    std::optional<std::int32_t> wanderRange;
    std::optional<std::int32_t> wanderDistance;
    std::optional<std::int32_t> wanderDelay;
    std::optional<std::string> equipment;
    std::vector<std::int32_t> artefacts;
    std::optional<std::int32_t> deployedArtefact;
    std::optional<bool> keyCharacter;
    std::optional<bool> illusion;
    std::optional<bool> undead;
    std::optional<std::int32_t> invisibility;
    std::optional<std::int32_t> ironSkin;
    std::optional<std::int32_t> haste;
    std::optional<std::int32_t> bloodlust;
    std::optional<std::int32_t> levitation;
    std::optional<std::int32_t> gorgonStare;
    std::optional<std::int32_t> earthBind;
    std::optional<std::int32_t> maxSpeed;
    std::optional<bool> manaBoost;
    std::optional<std::int32_t> unsummonDuration;
    std::optional<std::int32_t> rating;
    std::optional<bool> canCastOnAllies;
    std::optional<std::string> safeArmy;
    std::optional<bool> safeRoute;
    std::optional<std::string> promotion;
};

struct ScenarioTrapPayload {
    std::optional<std::string> trapTarget;
    std::optional<std::string> trapTargetLocation;
    std::optional<std::string> trapTargetCharacter;
    std::optional<std::string> sourceLocation;
    std::optional<std::int32_t> trapSpell;
    std::optional<std::string> terrainEvent;
    std::optional<std::int32_t> createdTerrain;
    std::optional<std::int32_t> poisonCharacter;
    std::optional<bool> change;
    std::optional<std::string> changedLocation;
    std::optional<std::string> sound;
    std::optional<bool> centre;
};

struct ScenarioCommandPayload {
    std::optional<std::string> commandCharacter;
    std::optional<std::int32_t> commandArtefact;
    std::optional<std::string> destinationType;
    std::optional<std::string> destinationLocation;
    std::optional<std::string> destinationCharacter;
    std::optional<std::int32_t> destinationArtefact;
    std::optional<std::string> targetCharacter;
    std::optional<std::int32_t> spellToCast;
    std::optional<std::string> spellTarget;
    std::optional<bool> dropArtefact;
    std::optional<bool> giveArtefact;
    std::optional<std::string> artefactLocation;
    std::optional<std::int32_t> artefactNumber;
    std::optional<std::int32_t> charactersArtefact;
    std::optional<std::int32_t> rating;
};

struct ScenarioDiplomacyPayload {
    std::optional<std::string> diplomacyArmy;
    std::optional<std::string> diplomacyCharacter;
    std::optional<std::string> newArmy;
    std::optional<std::string> firstArmy;
    std::optional<std::string> secondArmy;
    std::optional<std::string> friendlyArmy;
    std::optional<std::string> hostileArmy;
    std::optional<bool> hostile;
};

struct ScenarioExperiencePayload {
    std::optional<std::string> experienceCharacter;
    std::optional<std::int32_t> experiencePoints;
    std::optional<std::string> experienceText;
    std::optional<std::string> experienceType;
};

struct ScenarioPortalPayload {
    std::optional<std::string> portalPosition;
    std::optional<std::string> portalLocation;
    std::optional<std::string> portalCharacter;
    std::optional<std::int32_t> portalCountdown;
};

struct ScenarioFlagPayload {
    std::optional<std::int32_t> setFlag;
    std::optional<std::int32_t> clearFlag;
};

struct ScenarioEvent {
    std::uint32_t id = 0;
    std::size_t lineNumber = 0;
    bool valid = true;
    ScenarioEventType type = ScenarioEventType::none;
    std::string rawEventType;
    std::string comment;
    std::optional<std::int32_t> numberOfActions;
    std::optional<std::int32_t> timeElapsed;
    std::optional<std::int32_t> timeLimit;
    std::optional<std::int32_t> prePause;
    std::optional<std::int32_t> postPause;
    std::optional<std::int32_t> soundDelay;
    std::optional<std::int32_t> minimumDifficulty;
    std::optional<std::int32_t> maximumDifficulty;
    std::vector<std::uint32_t> completeIds;
    std::optional<bool> allComplete;
    std::vector<std::uint32_t> incompleteIds;
    std::optional<bool> allIncomplete;
    ScenarioTriggerConditions conditions;
    ScenarioDialoguePayload dialogue;
    ScenarioDeploymentPayload deployment;
    ScenarioTrapPayload trap;
    ScenarioCommandPayload command;
    ScenarioDiplomacyPayload diplomacy;
    ScenarioExperiencePayload experience;
    ScenarioPortalPayload portal;
    ScenarioFlagPayload flag;
    std::vector<ScenarioKeyValue> rawFields;
};

struct ScenarioScript {
    std::uint64_t sourceBytes = 0;
    std::vector<ScenarioEvent> events;
    std::vector<ScenarioDiagnostic> diagnostics;
};

struct ScenarioScriptLimits {
    std::uint64_t inputBytes = 4u * 1024u * 1024u;
    std::uint64_t decodedBytes = 16u * 1024u * 1024u;
    std::uint32_t lines = 131072u;
    std::uint32_t events = 8192u;
    std::uint32_t fieldsPerEvent = 256u;
};

enum class ScenarioErrorCode {
    invalidArgument,
    malformedData,
    limitExceeded,
    assetInput,
};

struct ScenarioError {
    ScenarioErrorCode code = ScenarioErrorCode::malformedData;
    std::size_t offset = 0;
    std::size_t lineNumber = 0;
    std::string detail;
    std::optional<Error> input;
};

template <typename T>
using ScenarioResult = std::variant<T, ScenarioError>;

// Read-only owned parser for installed *Script*.CFG event definitions.
// Preserves all raw fields, handles multi-line Speech/Comment continuations,
// and records shipped authoring anomalies/typos in diagnostics without executing scripts.
// INTENTIONAL NATIVE FIX (RBF-09, RBF-10, RBF-11, RBF-12, see docs/retail-bug-fixes.md):
// When strictPe32V1000Data=false (native default), applies official UK SP1
// script bug fixes (Dinas Emrys UndeadLucan, allied Temporary=True, Carbonek
// Overlord portal RangeFromCharacter=0) and Carleon MV26 Door EVT area repair.
// Pass strictPe32V1000Data=true for unpatched v1.000 oracle parity.
ScenarioResult<ScenarioScript> decodeScenarioScript(
    const std::vector<std::uint8_t>& bytes,
    const ScenarioScriptLimits& limits = {},
    bool strictPe32V1000Data = false);
ScenarioResult<ScenarioScript> loadScenarioScript(
    AssetFile& file,
    const ScenarioScriptLimits& limits = {},
    bool strictPe32V1000Data = false);

struct ScenarioLocationRef {
    std::uint32_t eventId = 0;
    std::string field;
    std::string locationName;
};

struct ScenarioDependencyIssue {
    std::uint32_t eventId = 0;
    std::uint32_t referencedEventId = 0;
    bool isIncomplete = false;
    bool selfReference = false;
};

struct ScenarioEvtCrossCheck {
    std::size_t totalRefs = 0;
    std::size_t resolvedRefs = 0;
    std::vector<ScenarioLocationRef> unresolved;
};

std::vector<ScenarioLocationRef> collectScenarioLocationRefs(const ScenarioScript& script);
std::vector<ScenarioDependencyIssue> validateScenarioDependencies(const ScenarioScript& script);
ScenarioEvtCrossCheck crossCheckScenarioLocations(
    const ScenarioScript& script,
    const std::vector<EvtAsset>& evtAssets);

// Exact Chaos.exe 0x00560eb0 ScriptManager::ValidateEvent (G01..G08) +
// 0x0055a94f ValidateScripts missing-event-ID gap check (GAP-14).
enum class Pe32EventValidationCode {
    missingEventIdGap,          // 0x0055a94f: SCRIPT ERROR Event %d missing
    noValidEventType,           // 0x00560f65: :No valid event type
    invalidDestinationType,     // 0x005611c1: :Destination Type invalid
    undeployedCharacterRef,     // 0x005611c1 / 0x005621c1: referenced char never deployed
    disembodiedScrollTypeNotSet,// 0x00561e29: :Disembodied Scroll Type not set
    invalidDeploymentType,      // 0x005620e1: :Deployment Type invalid
    invalidTrapTarget,          // 0x005626c9: out-of-range TrapTarget (not 1/2/6/7)
    danglingDependency,         // 0x005638f2: Complete1..5 / Incomplete1..5 missing or !valid
};

struct Pe32EventValidationIssue {
    Pe32EventValidationCode code = Pe32EventValidationCode::noValidEventType;
    std::uint32_t eventId = 0;
    std::string detail;
};

std::vector<Pe32EventValidationIssue> validatePe32ScenarioEvents(
    const ScenarioScript& script,
    bool checkMissingIdGaps = true);

// Realm scenario/diplomacy/economy metadata from Celtic.cfg, Greek.cfg,
// Medieval.cfg, and Multiplayer.cfg (complements assets/region_recipe.hpp).
enum class ArmyRelation {
    self,
    friendly,
    enemy,
    unknown,
};

char armyRelationChar(ArmyRelation relation);

struct RealmArmy {
    std::uint32_t index = 0;
    std::string name;
    std::int32_t controlCode = 0;
    std::vector<ArmyRelation> relations;
};

struct RealmScenarioRegion {
    std::uint32_t id = 0;
    std::string name;
    std::string path;
    std::string spritePath;
    std::string sectionPrefix;
    std::int32_t columns = 0;
    std::int32_t rows = 0;
    std::optional<std::int32_t> waterLevel;
    std::optional<std::int32_t> minWaterLevel;
    std::optional<std::int32_t> maxWaterLevel;
    std::optional<std::int32_t> avLandHeight;
    std::optional<double> redFactor;
    std::optional<double> greenFactor;
    std::optional<double> blueFactor;
    std::optional<std::int32_t> maxRegionOfPower;
    std::optional<std::int32_t> maxManaSprites;
    std::optional<std::int32_t> manaSpriteRegenRate;
    std::optional<std::int32_t> maxWanderingCreatures;
    std::optional<std::int32_t> chaosLawOffset;
    std::optional<std::int32_t> numFlagLevels;
    std::optional<std::int32_t> startLevel;
    std::optional<std::string> windDirection;
    std::vector<RealmArmy> armies;
    std::vector<std::pair<std::int32_t, std::int32_t>> creatureDeployOffsets;
    std::vector<std::pair<std::int32_t, std::int32_t>> artefactDeployOffsets;
};

struct RealmScenarioCatalog {
    std::uint64_t sourceBytes = 0;
    std::vector<RealmScenarioRegion> regions;
    std::vector<ScenarioDiagnostic> diagnostics;
};

// INTENTIONAL NATIVE FIX (RBF-09, see docs/retail-bug-fixes.md):
// When strictPe32V1000Data=false (native default), Medieval.cfg [REGION16]
// (Dinas Emrys) Army_3 is normalized from "Lucan" to SP1's "UndeadLucan".
// Pass strictPe32V1000Data=true for unpatched v1.000 oracle parity.
ScenarioResult<RealmScenarioCatalog> decodeRealmScenarioCatalog(
    const std::vector<std::uint8_t>& bytes,
    const ScenarioScriptLimits& limits = {},
    bool strictPe32V1000Data = false);
ScenarioResult<RealmScenarioCatalog> loadRealmScenarioCatalog(
    AssetFile& file,
    const ScenarioScriptLimits& limits = {},
    bool strictPe32V1000Data = false);

// Read-only semantic view over decoded MpsPlacement / MpsAsset records.
// Leaves assets/mps.{hpp,cpp} unchanged while exposing kind 6 (Place of Power)
// and observed parameter projections for S7 scenario/spawning consumers.
enum class MpsSemanticKind : std::int32_t {
    unknown = -1,
    undefined = 0,
    friendlyWizard = 1,
    enemyWizard = 2,
    multiplayerWizard = 3,
    creature = 4,
    artifact = 5,
    placeOfPower = 6,
};

const char* mpsSemanticKindName(MpsSemanticKind kind);

struct ClassifiedMpsPlacement {
    std::array<std::int32_t, 3> position{};
    std::int32_t rawKind = 0;
    MpsSemanticKind semanticKind = MpsSemanticKind::undefined;
    std::optional<std::int32_t> spawnChancePercent;
    std::optional<std::int32_t> creatureSpeciesId;
    std::optional<std::int32_t> artifactItemId;
    std::optional<std::int32_t> armyOrGroupHint;
    std::optional<std::int32_t> wanderRadiusHint;
    std::int32_t flag4 = 0;
    std::int32_t flag5 = 0;
    std::array<std::int32_t, 6> rawParameters{};
};

struct MpsSummary {
    std::size_t totalRecords = 0;
    std::size_t friendlyWizards = 0;
    std::size_t enemyWizards = 0;
    std::size_t multiplayerWizards = 0;
    std::size_t creatures = 0;
    std::size_t artifacts = 0;
    std::size_t placesOfPower = 0;
    std::size_t undefinedRecords = 0;
    std::size_t unknownKindRecords = 0;
    std::vector<std::int32_t> distinctCreatureIds;
    std::vector<std::int32_t> distinctArtifactIds;
    bool hasBounds = false;
    std::array<std::int32_t, 3> minPosition{};
    std::array<std::int32_t, 3> maxPosition{};
};

ClassifiedMpsPlacement classifyMpsPlacement(const MpsPlacement& placement);
MpsSummary summarizeMpsAsset(const MpsAsset& asset);

} // namespace mnm::assets
