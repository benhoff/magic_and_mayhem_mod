#include "scenario_script.hpp"
#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <limits>
#include <new>
#include <set>
#include <sstream>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

namespace mnm::assets {
namespace {

[[noreturn]] void fail(ScenarioErrorCode code,
                       std::size_t offset,
                       std::size_t lineNumber,
                       std::string detail) {
    throw ScenarioError{code, offset, lineNumber, std::move(detail), std::nullopt};
}

std::string trim(const std::string& s) {
    const auto a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos)
        return {};
    const auto b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

std::string asciiLower(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z')
            c = char(c - 'A' + 'a');
    }
    return s;
}

std::string asciiUpper(std::string s) {
    for (char& c : s) {
        if (c >= 'a' && c <= 'z')
            c = char(c - 'a' + 'A');
    }
    return s;
}

std::optional<std::int32_t> parseInt32(const std::string& raw) {
    std::string s = trim(raw);
    if (s.empty())
        return std::nullopt;
    if (s.front() == '+') {
        s.erase(s.begin());
        if (s.empty() || s.front() == '-' || s.front() == '+')
            return std::nullopt;
    }
    std::int32_t value = 0;
    const auto result = std::from_chars(s.data(), s.data() + s.size(), value);
    if (result.ec != std::errc{} || result.ptr != s.data() + s.size())
        return std::nullopt;
    return value;
}

std::optional<std::uint32_t> parseUint32(const std::string& raw) {
    const std::string s = trim(raw);
    if (s.empty())
        return std::nullopt;
    std::uint32_t value = 0;
    const auto result = std::from_chars(s.data(), s.data() + s.size(), value);
    if (result.ec != std::errc{} || result.ptr != s.data() + s.size())
        return std::nullopt;
    return value;
}

std::optional<double> parseDouble(const std::string& raw) {
    const std::string s = trim(raw);
    if (s.empty())
        return std::nullopt;
    char* end = nullptr;
    const double v = std::strtod(s.c_str(), &end);
    if (end != s.c_str() + s.size())
        return std::nullopt;
    return v;
}

std::optional<bool> parseBool(const std::string& raw) {
    const std::string low = asciiLower(trim(raw));
    if (low == "true" || low == "1")
        return true;
    if (low == "false" || low == "0")
        return false;
    return std::nullopt;
}

ScenarioEventType parseEventType(const std::string& raw) {
    const std::string up = asciiUpper(trim(raw));
    if (up == "NULL")
        return ScenarioEventType::none;
    if (up == "DIALOGUE")
        return ScenarioEventType::dialogue;
    if (up == "DEPLOYMENT")
        return ScenarioEventType::deployment;
    if (up == "TRAP")
        return ScenarioEventType::trap;
    if (up == "COMMAND")
        return ScenarioEventType::command;
    if (up == "DIPLOMACY")
        return ScenarioEventType::diplomacy;
    if (up == "EXPERIENCE")
        return ScenarioEventType::experience;
    if (up == "PORTAL")
        return ScenarioEventType::portal;
    if (up == "FLAG")
        return ScenarioEventType::flag;
    return ScenarioEventType::unknown;
}

std::string normalizeCharacterStatus(const std::string& value,
                                     std::uint32_t eventId,
                                     std::size_t lineNumber,
                                     const std::string& key,
                                     std::vector<ScenarioDiagnostic>& diagnostics) {
    const std::string up = asciiUpper(trim(value));
    if (up == "ALIVE_IN BATTLE") {
        diagnostics.push_back({ScenarioDiagnosticCode::typoEnumAlias, eventId, lineNumber, key,
                               "Normalized shipped typo 'ALIVE_IN BATTLE' to 'ALIVE_IN_BATTLE'"});
        return "ALIVE_IN_BATTLE";
    }
    if (up == "AILIVE_IN_BATTLE") {
        diagnostics.push_back({ScenarioDiagnosticCode::typoEnumAlias, eventId, lineNumber, key,
                               "Normalized shipped typo 'AILIVE_IN_BATTLE' to 'ALIVE_IN_BATTLE'"});
        return "ALIVE_IN_BATTLE";
    }
    return up;
}

void chargeDecodedBytes(std::uint64_t& used,
                        std::uint64_t delta,
                        std::uint64_t limit,
                        std::size_t offset,
                        std::size_t lineNumber) {
    if (delta > limit || used > limit - delta)
        fail(ScenarioErrorCode::limitExceeded, offset, lineNumber,
             "Decoded scenario storage limit exceeded");
    used += delta;
}

void applyField(ScenarioEvent& ev,
                const std::string& rawKey,
                const std::string& rawValue,
                std::size_t lineNumber,
                std::vector<ScenarioDiagnostic>& diagnostics) {
    const std::string key = asciiLower(trim(rawKey));
    const std::string value = trim(rawValue);

    auto diagEmpty = [&] {
        diagnostics.push_back({ScenarioDiagnosticCode::emptyFieldValue, ev.id, lineNumber, rawKey,
                               "Empty field value ignored"});
    };
    auto diagMalformed = [&](const char* expected) {
        diagnostics.push_back({ScenarioDiagnosticCode::malformedFieldValue, ev.id, lineNumber,
                               rawKey,
                               std::string("Expected ") + expected + ", got '" + value + "'"});
    };
    auto setInt = [&](std::optional<std::int32_t>& target) {
        if (value.empty()) {
            diagEmpty();
            return;
        }
        if (const auto parsed = parseInt32(value))
            target = *parsed;
        else
            diagMalformed("signed 32-bit integer");
    };
    auto setBool = [&](std::optional<bool>& target) {
        if (value.empty()) {
            diagEmpty();
            return;
        }
        if (const auto parsed = parseBool(value))
            target = *parsed;
        else
            diagMalformed("boolean (True/False)");
    };
    auto setStr = [&](std::optional<std::string>& target) {
        if (value.empty()) {
            diagEmpty();
            return;
        }
        target = value;
    };

    if (key == "comment" || key == "comments") {
        if (key == "comments") {
            diagnostics.push_back({ScenarioDiagnosticCode::typoKeyAlias, ev.id, lineNumber, rawKey,
                                   "Accepted shipped alias 'Comments' as 'COMMENT'"});
        }
        ev.comment = value;
        return;
    }
    if (key == "valid") {
        // Exact Chaos.exe 0x0055aa49..0x0055aa73: Valid truncates at ';'/' ' and checks
        // case-sensitive strstr(val, "True") (0x005ecee0), so CelticScript9.CFG EVENT_65
        // ("Valid = TRUE ") is treated as invalid (valid=false, eventType=0).
        if (value == "True") {
            ev.valid = true;
        } else if (const auto parsed = parseBool(value)) {
            if (*parsed) {
                diagnostics.push_back({ScenarioDiagnosticCode::malformedFieldValue, ev.id,
                                       lineNumber, rawKey,
                                       "Non-canonical Valid token '" + value +
                                           "' treated as False per Chaos.exe strstr(\"True\")"});
            }
            ev.valid = false;
        } else if (parseEventType(value) != ScenarioEventType::unknown) {
            // Known shipped swap in GreekScript8.CFG EVENT_49: Valid = NULL, EventType = False.
            diagnostics.push_back({ScenarioDiagnosticCode::swappedValidAndEventType, ev.id,
                                   lineNumber, rawKey,
                                   "Valid contains EventType token '" + value + "'"});
            ev.valid = false;
        } else {
            diagMalformed("boolean (True/False)");
        }
        return;
    }
    if (key == "eventtype") {
        ev.rawEventType = value;
        const auto parsedType = parseEventType(value);
        if (parsedType == ScenarioEventType::unknown) {
            if (const auto boolVal = parseBool(value)) {
                diagnostics.push_back({ScenarioDiagnosticCode::swappedValidAndEventType, ev.id,
                                       lineNumber, rawKey,
                                       "EventType contains boolean token '" + value + "'"});
                ev.valid = *boolVal;
                ev.type = ScenarioEventType::none;
            } else {
                diagnostics.push_back({ScenarioDiagnosticCode::unknownEventType, ev.id, lineNumber,
                                       rawKey, "Unknown EventType '" + value + "'"});
                ev.type = ScenarioEventType::unknown;
            }
        } else {
            ev.type = parsedType;
        }
        return;
    }

    // Common timing / dependency / difficulty fields
    if (key == "numberofactions") { setInt(ev.numberOfActions); return; }
    if (key == "timeelapsed") { setInt(ev.timeElapsed); return; }
    if (key == "timelimit") { setInt(ev.timeLimit); return; }
    if (key == "prepause") { setInt(ev.prePause); return; }
    if (key == "postpause") { setInt(ev.postPause); return; }
    if (key == "sounddelay") { setInt(ev.soundDelay); return; }
    if (key == "minimumdifficulty") { setInt(ev.minimumDifficulty); return; }
    if (key == "maximumdifficulty") { setInt(ev.maximumDifficulty); return; }
    if (key == "allcomplete") { setBool(ev.allComplete); return; }
    if (key == "allincomplete") { setBool(ev.allIncomplete); return; }
    if (key == "completion dependencies") {
        diagnostics.push_back({ScenarioDiagnosticCode::typoKeyAlias, ev.id, lineNumber, rawKey,
                               "Ignored shipped editor-comment key 'Completion Dependencies'"});
        if (value.empty())
            diagEmpty();
        return;
    }
    if (key.rfind("complete", 0) == 0 && key.size() > 8) {
        if (const auto idx = parseUint32(key.substr(8)); idx && *idx >= 1) {
            if (value.empty()) {
                diagEmpty();
            } else if (const auto id = parseUint32(value)) {
                ev.completeIds.push_back(*id);
            } else {
                diagMalformed("unsigned event ID");
            }
            return;
        }
    }
    if (key.rfind("incomplete", 0) == 0 && key.size() > 10) {
        if (const auto idx = parseUint32(key.substr(10)); idx && *idx >= 1) {
            if (value.empty()) {
                diagEmpty();
            } else if (const auto id = parseUint32(value)) {
                ev.incompleteIds.push_back(*id);
            } else {
                diagMalformed("unsigned event ID");
            }
            return;
        }
    }

    // Trigger / condition predicates
    auto& cond = ev.conditions;
    if (key == "dependentcharacter") { setStr(cond.dependentCharacter); return; }
    if (key == "dependentcharacterstatus") {
        if (value.empty()) diagEmpty();
        else cond.dependentCharacterStatus = normalizeCharacterStatus(value, ev.id, lineNumber, rawKey, diagnostics);
        return;
    }
    if (key == "dependentlocation") { setStr(cond.dependentLocation); return; }
    if (key == "notatlocation") { setBool(cond.notAtLocation); return; }
    if (key == "dependentarmy") { setStr(cond.dependentArmy); return; }
    if (key == "dependentartefact") { setInt(cond.dependentArtefact); return; }
    if (key == "dependentartefactstatus") { setStr(cond.dependentArtefactStatus); return; }
    if (key == "artefactstatus") { setStr(cond.artefactStatus); return; }
    if (key == "rangecharacter") { setStr(cond.rangeCharacter); return; }
    if (key == "range") { setInt(cond.range); return; }
    if (key == "outofrange") { setBool(cond.outOfRange); return; }
    if (key == "rangefromcharacter") { setStr(cond.rangeFromCharacter); return; }
    if (key == "rangetoartefact") { setInt(cond.rangeToArtefact); return; }
    if (key == "triggerlocation") { setStr(cond.triggerLocation); return; }
    if (key == "triggertarget") { setStr(cond.triggerTarget); return; }
    if (key == "triggerarmy") { setStr(cond.triggerArmy); return; }
    if (key == "triggercharacter") { setStr(cond.triggerCharacter); return; }
    if (key == "triggercreaturetype") { setInt(cond.triggerCreatureType); return; }
    if (key == "excludecreaturetype") { setInt(cond.excludeCreatureType); return; }
    if (key == "minimumhealth") { setInt(cond.minimumHealth); return; }
    if (key == "maximumhealth") { setInt(cond.maximumHealth); return; }
    if (key == "minimummana") { setInt(cond.minimumMana); return; }
    if (key == "maximummana") { setInt(cond.maximumMana); return; }
    if (key == "characterdiscovered") { setStr(cond.characterDiscovered); return; }
    if (key == "viewarmy") { setStr(cond.viewArmy); return; }
    if (key == "canview") { setBool(cond.canView); return; }
    if (key == "flagset") { setInt(cond.flagSet); return; }
    if (key == "flagclear") { setInt(cond.flagClear); return; }
    if (key == "regioncomplete") { setInt(cond.regionComplete); return; }
    if (key == "regionincomplete") { setInt(cond.regionIncomplete); return; }
    if (key == "interfacecommand") { setStr(cond.interfaceCommand); return; }
    if (key == "tutorialcommand") { setStr(cond.tutorialCommand); return; }
    if (key == "tutorialselected") { setInt(cond.tutorialSelected); return; }
    if (key == "tutorialspell") { setInt(cond.tutorialSpell); return; }
    if (key == "creatureselected") { setInt(cond.creatureSelected); return; }
    if (key == "minweight") { setInt(cond.minWeight); return; }
    if (key == "threshold") { setInt(cond.threshold); return; }
    if (key == "isaligned") { setStr(cond.isAligned); return; }
    if (key == "notaligned") { setStr(cond.notAligned); return; }
    if (key == "isinarmy") { setStr(cond.isInArmy); return; }
    if (key == "possessingarmy") { setStr(cond.possessingArmy); return; }
    if (key == "itemgained") { setInt(cond.itemGained); return; }
    if (key == "deathactivate") { setBool(cond.deathActivate); return; }

    // Dialogue payload
    auto& dlg = ev.dialogue;
    if (key == "speakingcharacter") { setStr(dlg.speakingCharacter); return; }
    if (key == "speakername") { setStr(dlg.speakerName); return; }
    if (key == "speakerstatus") {
        if (value.empty()) diagEmpty();
        else dlg.speakerStatus = normalizeCharacterStatus(value, ev.id, lineNumber, rawKey, diagnostics);
        return;
    }
    if (key == "speech") { setStr(dlg.speech); return; }
    if (key == "speechlocation") { setStr(dlg.speechLocation); return; }
    if (key == "speechartefact") { setStr(dlg.speechArtefact); return; }
    if (key == "portrait") { setStr(dlg.portrait); return; }
    if (key == "scrolltype") { setInt(dlg.scrollType); return; }
    if (key == "illuminate") { setBool(dlg.illuminate); return; }
    if (key == "dontscrollback") { setBool(dlg.dontScrollBack); return; }
    if (key == "disembodied") { setBool(dlg.disembodied); return; }
    if (key == "hermesatcharacter") { setBool(dlg.hermesAtCharacter); return; }
    if (key == "hermeswait" || key == "hermes wait") {
        if (key == "hermes wait") {
            diagnostics.push_back({ScenarioDiagnosticCode::typoKeyAlias, ev.id, lineNumber, rawKey,
                                   "Accepted shipped alias 'Hermes Wait' as 'HermesWait'"});
        }
        setBool(dlg.hermesWait);
        return;
    }
    if (key == "interrupt") { setBool(dlg.interrupt); return; }

    // Deployment payload
    auto& dep = ev.deployment;
    if (key == "deployedcharacter") { setStr(dep.deployedCharacter); return; }
    if (key == "deployedarmy") { setStr(dep.deployedArmy); return; }
    if (key == "deploymenttype") { setStr(dep.deploymentType); return; }
    if (key == "deploymentlocation") { setStr(dep.deploymentLocation); return; }
    if (key == "deploynexttocharacter") { setStr(dep.deployNextToCharacter); return; }
    if (key == "deploynexttoartefact") { setBool(dep.deployNextToArtefact); return; }
    if (key == "creaturetype") { setInt(dep.creatureType); return; }
    if (key == "wizard") { setBool(dep.wizard); return; }
    if (key == "temporary" || key == "temporay") {
        if (key == "temporay") {
            diagnostics.push_back({ScenarioDiagnosticCode::typoKeyAlias, ev.id, lineNumber, rawKey,
                                   "Accepted shipped typo 'Temporay' as 'Temporary'"});
        }
        setBool(dep.temporary);
        return;
    }
    if (key == "initialhealth") { setInt(dep.initialHealth); return; }
    if (key == "initialmana" || key == "initalmana") {
        if (key == "initalmana") {
            diagnostics.push_back({ScenarioDiagnosticCode::typoKeyAlias, ev.id, lineNumber, rawKey,
                                   "Accepted shipped typo 'InitalMana' as 'InitialMana'"});
            dep.initialManaFromTypo = true;
        } else {
            dep.initialManaFromTypo = false;
        }
        setInt(dep.initialMana);
        return;
    }
    if (key == "initialpoison") { setInt(dep.initialPoison); return; }
    if (key == "rank") { setStr(dep.rank); return; }
    if (key == "aggression") { setInt(dep.aggression); return; }
    if (key == "guard") { setBool(dep.guard); return; }
    if (key == "wandermode") { setInt(dep.wanderMode); return; }
    if (key == "wanderrange") { setInt(dep.wanderRange); return; }
    if (key == "wanderdistance") { setInt(dep.wanderDistance); return; }
    if (key == "wanderdelay") { setInt(dep.wanderDelay); return; }
    if (key == "equipment") { setStr(dep.equipment); return; }
    if (key == "artefact1" || key == "artefact2" || key == "artefact3") {
        if (value.empty()) {
            diagEmpty();
        } else if (const auto id = parseInt32(value)) {
            dep.artefacts.push_back(*id);
        } else {
            diagMalformed("signed 32-bit artefact ID");
        }
        return;
    }
    if (key == "deployedartefact") { setInt(dep.deployedArtefact); return; }
    if (key == "keycharacter") { setBool(dep.keyCharacter); return; }
    if (key == "illusion") { setBool(dep.illusion); return; }
    if (key == "undead") { setBool(dep.undead); return; }
    if (key == "invisibility") { setInt(dep.invisibility); return; }
    if (key == "ironskin") { setInt(dep.ironSkin); return; }
    if (key == "haste") { setInt(dep.haste); return; }
    if (key == "bloodlust") { setInt(dep.bloodlust); return; }
    if (key == "levitation") { setInt(dep.levitation); return; }
    if (key == "gorgonstare") { setInt(dep.gorgonStare); return; }
    if (key == "earthbind") { setInt(dep.earthBind); return; }
    if (key == "maxspeed") { setInt(dep.maxSpeed); return; }
    if (key == "manaboost") { setBool(dep.manaBoost); return; }
    if (key == "unsummonduration") { setInt(dep.unsummonDuration); return; }
    if (key == "cancastonallies") { setBool(dep.canCastOnAllies); return; }
    if (key == "safearmy") { setStr(dep.safeArmy); return; }
    if (key == "saferoute") { setBool(dep.safeRoute); return; }
    if (key == "promotion") { setStr(dep.promotion); return; }

    // Trap payload (also handles Sound shared with Dialogue)
    auto& trap = ev.trap;
    if (key == "sound") {
        if (ev.type == ScenarioEventType::trap) setStr(trap.sound);
        else setStr(dlg.sound);
        return;
    }
    if (key == "traptarget") { setStr(trap.trapTarget); return; }
    if (key == "traptargetlocation") { setStr(trap.trapTargetLocation); return; }
    if (key == "traptargetcharacter") { setStr(trap.trapTargetCharacter); return; }
    if (key == "sourcelocation") { setStr(trap.sourceLocation); return; }
    if (key == "trapspell") { setInt(trap.trapSpell); return; }
    if (key == "terrainevent") { setStr(trap.terrainEvent); return; }
    if (key == "createdterrain") { setInt(trap.createdTerrain); return; }
    if (key == "poisoncharacter") { setInt(trap.poisonCharacter); return; }
    if (key == "change") { setBool(trap.change); return; }
    if (key == "changedlocation") { setStr(trap.changedLocation); return; }
    if (key == "centre") { setBool(trap.centre); return; }

    // Command payload (Rating can appear on Command or Deployment)
    auto& cmd = ev.command;
    if (key == "rating") {
        if (ev.type == ScenarioEventType::command) setInt(cmd.rating);
        else setInt(dep.rating);
        return;
    }
    if (key == "commandcharacter") { setStr(cmd.commandCharacter); return; }
    if (key == "commandartefact") { setInt(cmd.commandArtefact); return; }
    if (key == "destinationtype") { setStr(cmd.destinationType); return; }
    if (key == "destinationlocation") { setStr(cmd.destinationLocation); return; }
    if (key == "destinationcharacter") { setStr(cmd.destinationCharacter); return; }
    if (key == "destinationartefact") { setInt(cmd.destinationArtefact); return; }
    if (key == "targetcharacter") { setStr(cmd.targetCharacter); return; }
    if (key == "spelltocast") { setInt(cmd.spellToCast); return; }
    if (key == "spelltarget") { setStr(cmd.spellTarget); return; }
    if (key == "dropartefact") { setBool(cmd.dropArtefact); return; }
    if (key == "giveartefact") { setBool(cmd.giveArtefact); return; }
    if (key == "artefactlocation") { setStr(cmd.artefactLocation); return; }
    if (key == "artefactnumber") { setInt(cmd.artefactNumber); return; }
    if (key == "charactersartefact") { setInt(cmd.charactersArtefact); return; }

    // Diplomacy payload
    auto& dip = ev.diplomacy;
    if (key == "diplomacyarmy") { setStr(dip.diplomacyArmy); return; }
    if (key == "diplomacycharacter") { setStr(dip.diplomacyCharacter); return; }
    if (key == "newarmy") { setStr(dip.newArmy); return; }
    if (key == "firstarmy") { setStr(dip.firstArmy); return; }
    if (key == "secondarmy") { setStr(dip.secondArmy); return; }
    if (key == "friendlyarmy") { setStr(dip.friendlyArmy); return; }
    if (key == "hostilearmy") { setStr(dip.hostileArmy); return; }
    if (key == "hostile") { setBool(dip.hostile); return; }

    // Experience payload
    auto& xp = ev.experience;
    if (key == "experiencecharacter") { setStr(xp.experienceCharacter); return; }
    if (key == "experiencepoints") { setInt(xp.experiencePoints); return; }
    if (key == "experiencetext") { setStr(xp.experienceText); return; }
    if (key == "experiencetype") { setStr(xp.experienceType); return; }

    // Portal payload
    auto& portal = ev.portal;
    if (key == "portalposition") { setStr(portal.portalPosition); return; }
    if (key == "portallocation") { setStr(portal.portalLocation); return; }
    if (key == "portalcharacter") { setStr(portal.portalCharacter); return; }
    if (key == "portalcountdown") { setInt(portal.portalCountdown); return; }

    // Flag payload
    auto& flag = ev.flag;
    if (key == "setflag") { setInt(flag.setFlag); return; }
    if (key == "clearflag") { setInt(flag.clearFlag); return; }

    diagnostics.push_back({ScenarioDiagnosticCode::unrecognizedKey, ev.id, lineNumber, rawKey,
                           "Unrecognized scenario event key preserved in rawFields"});
}

bool isContinuationKey(const std::string& lowerKey) {
    return lowerKey == "speech" || lowerKey == "comment" || lowerKey == "comments";
}

ArmyRelation parseArmyRelation(const std::string& token) {
    const std::string up = asciiUpper(trim(token));
    if (up == "X")
        return ArmyRelation::self;
    if (up == "F")
        return ArmyRelation::friendly;
    if (up == "E")
        return ArmyRelation::enemy;
    return ArmyRelation::unknown;
}

} // namespace

const char* scenarioEventTypeName(ScenarioEventType type) {
    switch (type) {
    case ScenarioEventType::none: return "NULL";
    case ScenarioEventType::dialogue: return "DIALOGUE";
    case ScenarioEventType::deployment: return "DEPLOYMENT";
    case ScenarioEventType::trap: return "TRAP";
    case ScenarioEventType::command: return "COMMAND";
    case ScenarioEventType::diplomacy: return "DIPLOMACY";
    case ScenarioEventType::experience: return "EXPERIENCE";
    case ScenarioEventType::portal: return "PORTAL";
    case ScenarioEventType::flag: return "FLAG";
    case ScenarioEventType::unknown: return "UNKNOWN";
    }
    return "UNKNOWN";
}

const char* scenarioDiagnosticCodeName(ScenarioDiagnosticCode code) {
    switch (code) {
    case ScenarioDiagnosticCode::duplicateEventId: return "duplicate_event_id";
    case ScenarioDiagnosticCode::emptyEventSection: return "empty_event_section";
    case ScenarioDiagnosticCode::typoKeyAlias: return "typo_key_alias";
    case ScenarioDiagnosticCode::typoEnumAlias: return "typo_enum_alias";
    case ScenarioDiagnosticCode::swappedValidAndEventType: return "swapped_valid_and_event_type";
    case ScenarioDiagnosticCode::emptyFieldValue: return "empty_field_value";
    case ScenarioDiagnosticCode::unknownEventType: return "unknown_event_type";
    case ScenarioDiagnosticCode::unrecognizedKey: return "unrecognized_key";
    case ScenarioDiagnosticCode::malformedFieldValue: return "malformed_field_value";
    }
    return "unknown";
}

void applyRetailScenarioScriptFixups(ScenarioScript& script) {
    auto optEq = [](const std::optional<std::string>& opt, std::string_view expected) {
        return opt.has_value() && *opt == expected;
    };
    auto findEvent = [&](std::uint32_t id) -> ScenarioEvent* {
        for (auto& ev : script.events) {
            if (ev.id == id)
                return &ev;
        }
        return nullptr;
    };

    // INTENTIONAL NATIVE FIX (RBF-09, see docs/retail-bug-fixes.md):
    // Official UK SP1 (v1.100) renames Lucan -> UndeadLucan across 12 events in
    // MedievalScript16.CFG (Dinas Emrys) while preserving Portrait/SpeakerName = Lucan,
    // fixing the Wizard-difficulty secret ending where dead Lucan failed to deploy.
    if (const auto* e73 = findEvent(73);
        e73 && e73->type == ScenarioEventType::deployment &&
        optEq(e73->deployment.deployedCharacter, "Lucan") &&
        optEq(e73->deployment.deployedArmy, "Lucan") &&
        optEq(e73->deployment.deployNextToCharacter, "Cornelius")) {
        if (const auto* e120 = findEvent(120);
            e120 && e120->type == ScenarioEventType::diplomacy &&
            e120->minimumDifficulty == 3 &&
            optEq(e120->diplomacy.diplomacyArmy, "Lucan") &&
            optEq(e120->diplomacy.friendlyArmy, "Wandering")) {
            constexpr std::array<std::uint32_t, 12> kSp1LucanEvents = {
                73u, 74u, 76u, 79u, 80u, 84u, 86u, 87u, 113u, 120u, 130u, 134u};
            for (auto& ev : script.events) {
                if (std::find(kSp1LucanEvents.begin(), kSp1LucanEvents.end(), ev.id) ==
                    kSp1LucanEvents.end()) {
                    continue;
                }
                if (optEq(ev.deployment.deployedCharacter, "Lucan"))
                    ev.deployment.deployedCharacter = "UndeadLucan";
                if (optEq(ev.deployment.deployedArmy, "Lucan"))
                    ev.deployment.deployedArmy = "UndeadLucan";
                if (optEq(ev.diplomacy.diplomacyArmy, "Lucan"))
                    ev.diplomacy.diplomacyArmy = "UndeadLucan";
                if (optEq(ev.dialogue.speakingCharacter, "Lucan"))
                    ev.dialogue.speakingCharacter = "UndeadLucan";
                if (optEq(ev.conditions.dependentCharacter, "Lucan"))
                    ev.conditions.dependentCharacter = "UndeadLucan";
            }
        }
    }

    // INTENTIONAL NATIVE FIX (RBF-10, see docs/retail-bug-fixes.md):
    // Official UK SP1 (v1.100) marks allied Lucan/Ariadne deployments Temporary=True
    // across 11 campaign scripts (GreekScript11, MedievalScript1/4/5/6/7/8/9/14/15)
    // so temporary ally deaths do not permanently break later missions. Deliberately
    // excludes MedievalScript8 EVENT_2 (Lucan's story death in Carbonek) and
    // MedievalScript14 EVENT_88 (InitialHealth=0 if Cornelius abandons Ariadne).
    bool isMedievalScript9 = false;
    for (auto& ev : script.events) {
        if (!ev.valid || ev.type != ScenarioEventType::deployment)
            continue;
        if (ev.id == 1 && optEq(ev.deployment.deployedCharacter, "Lucan") &&
            (optEq(ev.deployment.deploymentLocation, "GF06 Deploy Lucan") ||
             optEq(ev.deployment.deploymentLocation, "M101 Deploy Lucan"))) {
            ev.deployment.temporary = true;
        } else if (ev.id == 2 && optEq(ev.deployment.deployedCharacter, "Ariadne") &&
                   (optEq(ev.deployment.deploymentLocation, "GF06 Deploy Ariadne") ||
                    optEq(ev.deployment.deploymentLocation, "M101 Deploy Ariadne"))) {
            ev.deployment.temporary = true;
        } else if (ev.id == 1 && optEq(ev.deployment.deployedCharacter, "Ariadne") &&
                   (optEq(ev.deployment.deploymentLocation, "MS14 Deploy Ariadne") ||
                    optEq(ev.deployment.deploymentLocation, "MM04 Deploy Ariadne") ||
                    optEq(ev.deployment.deploymentLocation, "M150 Deploy Ariadne") ||
                    optEq(ev.deployment.deploymentLocation, "M228 Deploy Ariadne") ||
                    optEq(ev.deployment.deploymentLocation, "MC01 Deploy Ariadne") ||
                    optEq(ev.deployment.deploymentLocation, "MM00 Deploy Ariadne"))) {
            ev.deployment.temporary = true;
            if (optEq(ev.deployment.deploymentLocation, "MC01 Deploy Ariadne"))
                isMedievalScript9 = true;
        }
    }
    if (isMedievalScript9) {
        for (const std::uint32_t id : {2u, 29u}) {
            if (auto* ev = findEvent(id);
                ev && ev->valid && ev->type == ScenarioEventType::deployment &&
                optEq(ev->deployment.deployedCharacter, "Ariadne") &&
                optEq(ev->deployment.deployNextToCharacter, "Ariadne")) {
                ev->deployment.temporary = true;
            }
        }
    }
    if (auto* e1 = findEvent(1);
        e1 && e1->valid && e1->type == ScenarioEventType::deployment &&
        optEq(e1->deployment.deployedCharacter, "Ariadne") &&
        optEq(e1->deployment.deployNextToCharacter, "Cornelius") &&
        e1->deployment.wizard == true) {
        // MedievalScript6: EVENT_2 deploys Esclados at MF56 Deploy Esclados.
        if (const auto* e2 = findEvent(2);
            e2 && e2->type == ScenarioEventType::deployment &&
            optEq(e2->deployment.deployedCharacter, "Esclados") &&
            optEq(e2->deployment.deploymentLocation, "MF56 Deploy Esclados")) {
            e1->deployment.temporary = true;
        }
        // MedievalScript14 (Carleon): EVENT_2 redeploys poisoned Ariadne (InitialPoison=10).
        if (const auto* e2 = findEvent(2);
            e2 && e2->type == ScenarioEventType::deployment &&
            optEq(e2->deployment.deployedCharacter, "Ariadne") &&
            optEq(e2->deployment.deployNextToCharacter, "Ariadne") &&
            e2->deployment.initialPoison == 10) {
            for (const std::uint32_t id : {1u, 2u, 3u, 4u, 5u, 59u}) {
                if (auto* ev = findEvent(id);
                    ev && ev->valid && ev->type == ScenarioEventType::deployment &&
                    optEq(ev->deployment.deployedCharacter, "Ariadne") &&
                    ev->deployment.initialHealth != 0) {
                    ev->deployment.temporary = true;
                }
            }
        }
    }

    // INTENTIONAL NATIVE FIX (RBF-11, see docs/retail-bug-fixes.md):
    // Official UK SP1 (v1.100) fixes Carbonek (MedievalScript8.CFG EVENT_84)
    // Overlord death portal scatter by setting RangeFromCharacter from 10 to 0.
    if (auto* e84 = findEvent(84);
        e84 && e84->valid && e84->type == ScenarioEventType::portal &&
        optEq(e84->conditions.dependentCharacter, "Overlord") &&
        optEq(e84->conditions.dependentCharacterStatus, "DEAD_IN_BATTLE") &&
        optEq(e84->portal.portalPosition, "CHARACTER") &&
        optEq(e84->portal.portalCharacter, "Overlord") &&
        optEq(e84->conditions.rangeFromCharacter, "10")) {
        e84->conditions.rangeFromCharacter = "0";
    }

    // INTENTIONAL NATIVE FIX (RBF-12, see docs/retail-bug-fixes.md):
    // Unpatched even in SP1: MedievalScript14.CFG (Carleon) EVENT_114 references
    // non-existent "MV26 Door Trigger 1" / "MV26 Door 1", whereas MVsec26.evt
    // defines "MV26 Door" flanked by two "MV26 Door Trigger" boxes. Remap
    // EVENT_114 so the village door opens from either side, and disable the
    // orphaned second-door duplicate EVENT_115 ("MV26 Door Trigger 2" / "MV26 Door 2").
    if (auto* e114 = findEvent(114);
        e114 && e114->valid && e114->type == ScenarioEventType::trap &&
        optEq(e114->conditions.dependentLocation, "MV26 Door Trigger 1") &&
        optEq(e114->trap.trapTargetLocation, "MV26 Door 1") &&
        optEq(e114->trap.terrainEvent, "DESTRUCTION")) {
        e114->conditions.dependentLocation = "MV26 Door Trigger";
        e114->trap.trapTargetLocation = "MV26 Door";
    }
    if (auto* e115 = findEvent(115);
        e115 && e115->valid && e115->type == ScenarioEventType::trap &&
        optEq(e115->conditions.dependentLocation, "MV26 Door Trigger 2") &&
        optEq(e115->trap.trapTargetLocation, "MV26 Door 2") &&
        optEq(e115->trap.terrainEvent, "DESTRUCTION")) {
        e115->valid = false;
    }

    // INTENTIONAL NATIVE FIX (RBF-15, see docs/retail-bug-fixes.md):
    // GreekScript3.CFG (The Elysian Fields) EVENT_32 (Ariadne's EXITED_FROM_BATTLE
    // parting threat) omits Complete1 = 33 (unlike Camulos in CelticScript1 EVENT_17
    // and Medea in GreekScript8 EVENT_108). Chain EVENT_32 to Death Portal EVENT_33.
    if (auto* e32 = findEvent(32);
        e32 && e32->valid && e32->type == ScenarioEventType::dialogue &&
        e32->completeIds.empty() &&
        optEq(e32->conditions.dependentCharacter, "Ariadne") &&
        optEq(e32->conditions.dependentCharacterStatus, "EXITED_FROM_BATTLE") &&
        optEq(e32->dialogue.speakingCharacter, "Ariadne") &&
        optEq(e32->dialogue.speakerStatus, "EXITED_FROM_BATTLE")) {
        if (const auto* e33 = findEvent(33);
            e33 && e33->valid && e33->type == ScenarioEventType::portal &&
            optEq(e33->conditions.dependentCharacter, "Ariadne") &&
            optEq(e33->conditions.dependentCharacterStatus, "DEAD_IN_BATTLE") &&
            optEq(e33->portal.portalPosition, "CHARACTER") &&
            optEq(e33->portal.portalCharacter, "Ariadne")) {
            e32->completeIds.push_back(33u);
        }
    }
}

ScenarioResult<ScenarioScript> decodeScenarioScript(const std::vector<std::uint8_t>& bytes,
                                                    const ScenarioScriptLimits& limits,
                                                    bool strictPe32V1000Data) try {
    if (bytes.size() > limits.inputBytes)
        fail(ScenarioErrorCode::limitExceeded, 0, 0, "Scenario script input limit exceeded");
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        if (bytes[i] == 0)
            fail(ScenarioErrorCode::malformedData, i, 0, "NUL byte in scenario script");
    }

    ScenarioScript script;
    script.sourceBytes = bytes.size();
    std::uint64_t decodedBytes = 0;
    std::unordered_set<std::uint32_t> seenIds;

    ScenarioEvent* current = nullptr;
    std::string lastRawKeyLower;

    auto finalizeCurrent = [&] {
        if (!current)
            return;
        if (current->rawFields.empty()) {
            script.diagnostics.push_back({ScenarioDiagnosticCode::emptyEventSection, current->id,
                                          current->lineNumber, {},
                                          "Event section contains no key-value fields"});
            current->valid = false;
            current = nullptr;
            lastRawKeyLower.clear();
            return;
        }
        // Apply EventType first if present so shared keys (Sound, Rating) bind to the right payload.
        for (const auto& kv : current->rawFields) {
            if (asciiLower(trim(kv.key)) == "eventtype")
                applyField(*current, kv.key, kv.value, kv.lineNumber, script.diagnostics);
        }
        for (const auto& kv : current->rawFields) {
            if (asciiLower(trim(kv.key)) == "eventtype")
                continue;
            applyField(*current, kv.key, kv.value, kv.lineNumber, script.diagnostics);
        }
        current = nullptr;
        lastRawKeyLower.clear();
    };

    std::size_t lineNumber = 0;
    std::size_t pos = 0;
    while (pos <= bytes.size()) {
        std::size_t end = pos;
        while (end < bytes.size() && bytes[end] != '\n' && bytes[end] != '\r')
            ++end;
        if (pos == bytes.size() && end == bytes.size())
            break;
        ++lineNumber;
        if (lineNumber > limits.lines)
            fail(ScenarioErrorCode::limitExceeded, pos, lineNumber,
                 "Scenario script line limit exceeded");

        std::string rawLine(reinterpret_cast<const char*>(bytes.data() + pos), end - pos);
        const std::size_t lineOffset = pos;
        if (end < bytes.size()) {
            if (bytes[end] == '\r' && end + 1 < bytes.size() && bytes[end + 1] == '\n')
                pos = end + 2;
            else
                pos = end + 1;
        } else {
            pos = bytes.size();
        }

        const std::string stripped = trim(rawLine);
        if (stripped.empty() || stripped.front() == ';')
            continue;

        if (stripped.front() == '[') {
            if (stripped.back() != ']')
                fail(ScenarioErrorCode::malformedData, lineOffset, lineNumber,
                     "Unterminated section header");
            finalizeCurrent();
            const std::string header = trim(stripped.substr(1, stripped.size() - 2));
            const std::string lowHeader = asciiLower(header);
            if (lowHeader.rfind("event_", 0) != 0)
                fail(ScenarioErrorCode::malformedData, lineOffset, lineNumber,
                     "Unsupported scenario section header '[" + header + "]'");
            const auto parsedId = parseUint32(lowHeader.substr(6));
            if (!parsedId)
                fail(ScenarioErrorCode::malformedData, lineOffset, lineNumber,
                     "Invalid EVENT_N section id in '[" + header + "]'");
            if (script.events.size() >= limits.events)
                fail(ScenarioErrorCode::limitExceeded, lineOffset, lineNumber,
                     "Scenario script event limit exceeded");
            chargeDecodedBytes(decodedBytes, sizeof(ScenarioEvent), limits.decodedBytes,
                               lineOffset, lineNumber);
            if (!seenIds.insert(*parsedId).second) {
                script.diagnostics.push_back({ScenarioDiagnosticCode::duplicateEventId, *parsedId,
                                              lineNumber, {},
                                              "Duplicate EVENT_" + std::to_string(*parsedId) +
                                                  " section retained in file order"});
            }
            script.events.emplace_back();
            current = &script.events.back();
            current->id = *parsedId;
            current->lineNumber = lineNumber;
            continue;
        }

        if (!current) {
            fail(ScenarioErrorCode::malformedData, lineOffset, lineNumber,
                 "Line outside any [EVENT_N] section");
        }

        const auto eq = stripped.find('=');
        if (eq == std::string::npos) {
            if (!current->rawFields.empty() && isContinuationKey(lastRawKeyLower)) {
                chargeDecodedBytes(decodedBytes, stripped.size() + 1, limits.decodedBytes,
                                   lineOffset, lineNumber);
                auto& prevVal = current->rawFields.back().value;
                if (!prevVal.empty())
                    prevVal.push_back('\n');
                prevVal += stripped;
                continue;
            }
            fail(ScenarioErrorCode::malformedData, lineOffset, lineNumber,
                 "Expected 'Key = Value' inside [EVENT_" + std::to_string(current->id) + "]");
        }

        if (current->rawFields.size() >= limits.fieldsPerEvent) {
            fail(ScenarioErrorCode::limitExceeded, lineOffset, lineNumber,
                 "Scenario event field limit exceeded");
        }
        const std::string key = trim(stripped.substr(0, eq));
        const std::string value = trim(stripped.substr(eq + 1));
        if (key.empty()) {
            fail(ScenarioErrorCode::malformedData, lineOffset, lineNumber,
                 "Empty key before '=' in [EVENT_" + std::to_string(current->id) + "]");
        }
        chargeDecodedBytes(decodedBytes, sizeof(ScenarioKeyValue) + key.size() + value.size(),
                           limits.decodedBytes, lineOffset, lineNumber);
        current->rawFields.push_back({key, value, lineNumber});
        lastRawKeyLower = asciiLower(key);
    }

    finalizeCurrent();
    if (!strictPe32V1000Data)
        applyRetailScenarioScriptFixups(script);
    return script;
} catch (const ScenarioError& error) {
    return error;
} catch (const std::bad_alloc&) {
    return ScenarioError{ScenarioErrorCode::limitExceeded, 0, 0,
                         "Scenario script allocation failed", std::nullopt};
} catch (const std::length_error&) {
    return ScenarioError{ScenarioErrorCode::limitExceeded, 0, 0,
                         "Scenario script allocation too large", std::nullopt};
}

ScenarioResult<ScenarioScript> loadScenarioScript(AssetFile& file,
                                                  const ScenarioScriptLimits& limits,
                                                  bool strictPe32V1000Data) {
    if (limits.inputBytes > std::uint64_t(std::numeric_limits<std::int64_t>::max())) {
        return ScenarioError{ScenarioErrorCode::invalidArgument, 0, 0,
                             "Scenario script input limit exceeds file API range", std::nullopt};
    }
    auto bytes = readWhole(file, static_cast<std::int64_t>(limits.inputBytes));
    if (const auto* error = std::get_if<Error>(&bytes)) {
        return ScenarioError{ScenarioErrorCode::assetInput, 0, 0, error->detail, *error};
    }
    return decodeScenarioScript(std::get<std::vector<std::uint8_t>>(bytes), limits,
                                strictPe32V1000Data);
}

std::vector<ScenarioLocationRef> collectScenarioLocationRefs(const ScenarioScript& script) {
    std::vector<ScenarioLocationRef> refs;
    for (const auto& ev : script.events) {
        auto add = [&](const char* field, const std::optional<std::string>& loc) {
            if (loc && !loc->empty())
                refs.push_back({ev.id, field, *loc});
        };
        add("DeploymentLocation", ev.deployment.deploymentLocation);
        add("TriggerLocation", ev.conditions.triggerLocation);
        add("TrapTargetLocation", ev.trap.trapTargetLocation);
        add("SourceLocation", ev.trap.sourceLocation);
        add("SpeechLocation", ev.dialogue.speechLocation);
        add("DestinationLocation", ev.command.destinationLocation);
        add("DependentLocation", ev.conditions.dependentLocation);
        add("PortalLocation", ev.portal.portalLocation);
        add("ArtefactLocation", ev.command.artefactLocation);
        add("ChangedLocation", ev.trap.changedLocation);
    }
    return refs;
}

std::vector<ScenarioDependencyIssue> validateScenarioDependencies(const ScenarioScript& script) {
    std::unordered_set<std::uint32_t> defined;
    defined.reserve(script.events.size());
    for (const auto& ev : script.events)
        defined.insert(ev.id);

    std::vector<ScenarioDependencyIssue> issues;
    for (const auto& ev : script.events) {
        for (const auto depId : ev.completeIds) {
            if (depId == ev.id)
                issues.push_back({ev.id, depId, false, true});
            else if (defined.find(depId) == defined.end())
                issues.push_back({ev.id, depId, false, false});
        }
        for (const auto depId : ev.incompleteIds) {
            if (depId == ev.id)
                issues.push_back({ev.id, depId, true, true});
            else if (defined.find(depId) == defined.end())
                issues.push_back({ev.id, depId, true, false});
        }
    }
    return issues;
}

ScenarioEvtCrossCheck crossCheckScenarioLocations(const ScenarioScript& script,
                                                  const std::vector<EvtAsset>& evtAssets) {
    std::unordered_set<std::string> knownNames;
    for (const auto& evt : evtAssets) {
        for (const auto& area : evt.areas) {
            const std::string name = asciiLower(trim(evtAreaName(area)));
            if (!name.empty())
                knownNames.insert(name);
        }
    }

    ScenarioEvtCrossCheck result;
    const auto refs = collectScenarioLocationRefs(script);
    result.totalRefs = refs.size();
    for (const auto& ref : refs) {
        if (knownNames.find(asciiLower(trim(ref.locationName))) != knownNames.end())
            ++result.resolvedRefs;
        else
            result.unresolved.push_back(ref);
    }
    return result;
}

char armyRelationChar(ArmyRelation relation) {
    switch (relation) {
    case ArmyRelation::self: return 'X';
    case ArmyRelation::friendly: return 'F';
    case ArmyRelation::enemy: return 'E';
    case ArmyRelation::unknown: return '?';
    }
    return '?';
}

ScenarioResult<RealmScenarioCatalog> decodeRealmScenarioCatalog(
    const std::vector<std::uint8_t>& bytes,
    const ScenarioScriptLimits& limits,
    bool strictPe32V1000Data) try {
    if (bytes.size() > limits.inputBytes)
        fail(ScenarioErrorCode::limitExceeded, 0, 0, "Realm scenario input limit exceeded");
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        if (bytes[i] == 0)
            fail(ScenarioErrorCode::malformedData, i, 0, "NUL byte in realm scenario CFG");
    }

    RealmScenarioCatalog catalog;
    catalog.sourceBytes = bytes.size();
    std::uint64_t decodedBytes = 0;
    RealmScenarioRegion* active = nullptr;
    std::unordered_set<std::uint32_t> seenRegions;

    std::size_t lineNumber = 0;
    std::size_t pos = 0;
    while (pos <= bytes.size()) {
        std::size_t end = pos;
        while (end < bytes.size() && bytes[end] != '\n' && bytes[end] != '\r')
            ++end;
        if (pos == bytes.size() && end == bytes.size())
            break;
        ++lineNumber;
        if (lineNumber > limits.lines)
            fail(ScenarioErrorCode::limitExceeded, pos, lineNumber,
                 "Realm scenario CFG line limit exceeded");

        std::string rawLine(reinterpret_cast<const char*>(bytes.data() + pos), end - pos);
        const std::size_t lineOffset = pos;
        if (end < bytes.size()) {
            if (bytes[end] == '\r' && end + 1 < bytes.size() && bytes[end + 1] == '\n')
                pos = end + 2;
            else
                pos = end + 1;
        } else {
            pos = bytes.size();
        }

        const auto semi = rawLine.find(';');
        if (semi != std::string::npos)
            rawLine.resize(semi);
        const std::string line = trim(rawLine);
        if (line.empty() || line.front() == '#')
            continue;

        if (line.front() == '[') {
            if (line.back() != ']')
                fail(ScenarioErrorCode::malformedData, lineOffset, lineNumber,
                     "Unterminated realm section header");
            active = nullptr;
            const std::string header = asciiLower(trim(line.substr(1, line.size() - 2)));
            if (header.rfind("region", 0) == 0 && header.size() > 6) {
                const auto id = parseUint32(header.substr(6));
                if (!id)
                    fail(ScenarioErrorCode::malformedData, lineOffset, lineNumber,
                         "Invalid REGION id in '[" + header + "]'");
                if (!seenRegions.insert(*id).second) {
                    fail(ScenarioErrorCode::malformedData, lineOffset, lineNumber,
                         "Duplicate REGION" + std::to_string(*id) + " section");
                }
                if (catalog.regions.size() >= limits.events) {
                    fail(ScenarioErrorCode::limitExceeded, lineOffset, lineNumber,
                         "Realm region count limit exceeded");
                }
                chargeDecodedBytes(decodedBytes, sizeof(RealmScenarioRegion), limits.decodedBytes,
                                   lineOffset, lineNumber);
                catalog.regions.emplace_back();
                active = &catalog.regions.back();
                active->id = *id;
            }
            continue;
        }

        if (!active)
            continue;

        const auto eq = line.find('=');
        if (eq == std::string::npos)
            continue;
        const std::string rawKey = trim(line.substr(0, eq));
        const std::string key = asciiLower(rawKey);
        const std::string value = trim(line.substr(eq + 1));

        auto setInt = [&](std::optional<std::int32_t>& target) {
            if (const auto v = parseInt32(value))
                target = *v;
            else
                catalog.diagnostics.push_back({ScenarioDiagnosticCode::malformedFieldValue,
                                               active->id, lineNumber, rawKey,
                                               "Expected integer, got '" + value + "'"});
        };
        auto setDbl = [&](std::optional<double>& target) {
            if (const auto v = parseDouble(value))
                target = *v;
            else
                catalog.diagnostics.push_back({ScenarioDiagnosticCode::malformedFieldValue,
                                               active->id, lineNumber, rawKey,
                                               "Expected number, got '" + value + "'"});
        };

        if (key == "name") { active->name = value; continue; }
        if (key == "path") { active->path = value; continue; }
        if (key == "spritepath" || key == "sptitepath" || key == "spritpath") {
            if (key != "spritepath") {
                catalog.diagnostics.push_back({ScenarioDiagnosticCode::typoKeyAlias, active->id,
                                               lineNumber, rawKey,
                                               "Accepted shipped typo '" + rawKey +
                                                   "' as 'SpritePath'"});
            }
            active->spritePath = value;
            continue;
        }
        if (key == "sectionprefix") { active->sectionPrefix = value; continue; }
        if (key == "mapsize") {
            // Parse "(cols,rows)"
            if (value.size() >= 5 && value.front() == '(' && value.back() == ')') {
                const auto comma = value.find(',');
                if (comma != std::string::npos) {
                    const auto cols = parseInt32(value.substr(1, comma - 1));
                    const auto rows = parseInt32(value.substr(comma + 1, value.size() - comma - 2));
                    if (cols && rows) {
                        active->columns = *cols;
                        active->rows = *rows;
                        continue;
                    }
                }
            }
            catalog.diagnostics.push_back({ScenarioDiagnosticCode::malformedFieldValue, active->id,
                                           lineNumber, rawKey,
                                           "Malformed MapSize tuple '" + value + "'"});
            continue;
        }
        if (key == "waterlevel") { setInt(active->waterLevel); continue; }
        if (key == "minwaterlevel") { setInt(active->minWaterLevel); continue; }
        if (key == "maxwaterlevel") { setInt(active->maxWaterLevel); continue; }
        if (key == "avlandheight") { setInt(active->avLandHeight); continue; }
        if (key == "redfactor") { setDbl(active->redFactor); continue; }
        if (key == "greenfactor") { setDbl(active->greenFactor); continue; }
        if (key == "bluefactor") { setDbl(active->blueFactor); continue; }
        if (key == "maxregionofpower") { setInt(active->maxRegionOfPower); continue; }
        if (key == "maxmanasprites") { setInt(active->maxManaSprites); continue; }
        if (key == "manaspriteregenrate") { setInt(active->manaSpriteRegenRate); continue; }
        if (key == "maxwanderingcreatures") { setInt(active->maxWanderingCreatures); continue; }
        if (key == "chaoslawoffset") { setInt(active->chaosLawOffset); continue; }
        if (key == "numflaglevels") { setInt(active->numFlagLevels); continue; }
        if (key == "startlevel") { setInt(active->startLevel); continue; }
        if (key == "winddirection") { active->windDirection = value; continue; }

        if (key.rfind("army_", 0) == 0 && key.size() > 5) {
            const auto armyIdx = parseUint32(key.substr(5));
            if (!armyIdx) {
                catalog.diagnostics.push_back({ScenarioDiagnosticCode::malformedFieldValue,
                                               active->id, lineNumber, rawKey,
                                               "Invalid Army_N index"});
                continue;
            }
            std::vector<std::string> parts;
            std::stringstream ss(value);
            std::string tok;
            while (std::getline(ss, tok, ','))
                parts.push_back(trim(tok));
            // Shipped files occasionally have a trailing comma (e.g., Celtic REGION2 Army_3).
            while (!parts.empty() && parts.back().empty())
                parts.pop_back();
            if (parts.size() < 2) {
                catalog.diagnostics.push_back({ScenarioDiagnosticCode::malformedFieldValue,
                                               active->id, lineNumber, rawKey,
                                               "Army entry requires at least name and control code"});
                continue;
            }
            const auto control = parseInt32(parts[1]);
            if (!control) {
                catalog.diagnostics.push_back({ScenarioDiagnosticCode::malformedFieldValue,
                                               active->id, lineNumber, rawKey,
                                               "Invalid army control code '" + parts[1] + "'"});
                continue;
            }
            RealmArmy army;
            army.index = *armyIdx;
            army.name = parts[0];
            army.controlCode = *control;
            for (std::size_t i = 2; i < parts.size(); ++i)
                army.relations.push_back(parseArmyRelation(parts[i]));
            chargeDecodedBytes(decodedBytes, sizeof(RealmArmy) + army.name.size(),
                               limits.decodedBytes, lineOffset, lineNumber);
            active->armies.push_back(std::move(army));
            continue;
        }

        if (key.rfind("creaturedeployoffset_", 0) == 0 && key.size() > 21) {
            const auto speciesId = parseInt32(key.substr(21));
            const auto offsetVal = parseInt32(value);
            if (speciesId && offsetVal) {
                active->creatureDeployOffsets.push_back({*speciesId, *offsetVal});
            } else {
                catalog.diagnostics.push_back({ScenarioDiagnosticCode::malformedFieldValue,
                                               active->id, lineNumber, rawKey,
                                               "Invalid CreatureDeployOffset entry"});
            }
            continue;
        }

        if (key.rfind("artefactdeployoffset_", 0) == 0 && key.size() > 21) {
            const auto itemId = parseInt32(key.substr(21));
            const auto offsetVal = parseInt32(value);
            if (itemId && offsetVal) {
                active->artefactDeployOffsets.push_back({*itemId, *offsetVal});
            } else {
                catalog.diagnostics.push_back({ScenarioDiagnosticCode::malformedFieldValue,
                                               active->id, lineNumber, rawKey,
                                               "Invalid ArtefactDeployOffset entry"});
            }
            continue;
        }
    }

    for (auto& region : catalog.regions) {
        if (region.spritePath.empty())
            region.spritePath = region.path;
        // INTENTIONAL NATIVE FIX (RBF-09, see docs/retail-bug-fixes.md):
        // Official UK SP1 (v1.100) renames Medieval.cfg [REGION16] (Dinas Emrys)
        // Army_3 from "Lucan" to "UndeadLucan" to match Medieval164.wzd and
        // MedievalScript16.CFG so the Wizard-difficulty secret ending triggers.
        if (!strictPe32V1000Data &&
            region.id == 16 &&
            region.name == "Dinas Emrys." &&
            asciiLower(region.path) == "realms\\medieval\\dinas") {
            bool hasChaos = false, hasNeutral = false, hasLaw = false;
            RealmArmy* lucanArmy = nullptr;
            for (auto& army : region.armies) {
                if (army.name == "ChaosOverlord") hasChaos = true;
                else if (army.name == "NeutralOverlord") hasNeutral = true;
                else if (army.name == "LawOverlord") hasLaw = true;
                else if (army.index == 3 && army.name == "Lucan") lucanArmy = &army;
            }
            if (hasChaos && hasNeutral && hasLaw && lucanArmy)
                lucanArmy->name = "UndeadLucan";
        }
    }

    if (catalog.regions.empty())
        fail(ScenarioErrorCode::malformedData, 0, 0, "No [REGIONN] sections found");
    return catalog;
} catch (const ScenarioError& error) {
    return error;
} catch (const std::bad_alloc&) {
    return ScenarioError{ScenarioErrorCode::limitExceeded, 0, 0,
                         "Realm scenario catalog allocation failed", std::nullopt};
} catch (const std::length_error&) {
    return ScenarioError{ScenarioErrorCode::limitExceeded, 0, 0,
                         "Realm scenario catalog allocation too large", std::nullopt};
}

ScenarioResult<RealmScenarioCatalog> loadRealmScenarioCatalog(AssetFile& file,
                                                              const ScenarioScriptLimits& limits,
                                                              bool strictPe32V1000Data) {
    if (limits.inputBytes > std::uint64_t(std::numeric_limits<std::int64_t>::max())) {
        return ScenarioError{ScenarioErrorCode::invalidArgument, 0, 0,
                             "Realm scenario input limit exceeds file API range", std::nullopt};
    }
    auto bytes = readWhole(file, static_cast<std::int64_t>(limits.inputBytes));
    if (const auto* error = std::get_if<Error>(&bytes)) {
        return ScenarioError{ScenarioErrorCode::assetInput, 0, 0, error->detail, *error};
    }
    return decodeRealmScenarioCatalog(std::get<std::vector<std::uint8_t>>(bytes), limits,
                                      strictPe32V1000Data);
}

const char* mpsSemanticKindName(MpsSemanticKind kind) {
    switch (kind) {
    case MpsSemanticKind::undefined: return "undefined";
    case MpsSemanticKind::friendlyWizard: return "friendly_wizard";
    case MpsSemanticKind::enemyWizard: return "enemy_wizard";
    case MpsSemanticKind::multiplayerWizard: return "multiplayer_wizard";
    case MpsSemanticKind::creature: return "creature";
    case MpsSemanticKind::artifact: return "artifact";
    case MpsSemanticKind::placeOfPower: return "place_of_power";
    case MpsSemanticKind::unknown: return "unknown";
    }
    return "unknown";
}

ClassifiedMpsPlacement classifyMpsPlacement(const MpsPlacement& placement) {
    ClassifiedMpsPlacement out;
    out.position = placement.position;
    out.rawKind = static_cast<std::int32_t>(placement.kind);
    out.rawParameters = placement.parameters;
    out.flag4 = placement.parameters[4];
    out.flag5 = placement.parameters[5];

    switch (out.rawKind) {
    case 0: out.semanticKind = MpsSemanticKind::undefined; break;
    case 1: out.semanticKind = MpsSemanticKind::friendlyWizard; break;
    case 2: out.semanticKind = MpsSemanticKind::enemyWizard; break;
    case 3: out.semanticKind = MpsSemanticKind::multiplayerWizard; break;
    case 4: out.semanticKind = MpsSemanticKind::creature; break;
    case 5: out.semanticKind = MpsSemanticKind::artifact; break;
    case 6: out.semanticKind = MpsSemanticKind::placeOfPower; break;
    default: out.semanticKind = MpsSemanticKind::unknown; break;
    }

    if (out.rawKind >= 1 && out.rawKind <= 6) {
        out.spawnChancePercent = placement.parameters[1];
        out.armyOrGroupHint = placement.parameters[2];
    }
    if (out.semanticKind == MpsSemanticKind::creature) {
        out.creatureSpeciesId = placement.parameters[0];
        out.wanderRadiusHint = placement.parameters[3];
    } else if (out.semanticKind == MpsSemanticKind::artifact) {
        out.artifactItemId = placement.parameters[0];
    }
    return out;
}

MpsSummary summarizeMpsAsset(const MpsAsset& asset) {
    MpsSummary summary;
    summary.totalRecords = asset.placements.size();
    std::set<std::int32_t> creatures;
    std::set<std::int32_t> artifacts;

    for (const auto& placement : asset.placements) {
        const auto c = classifyMpsPlacement(placement);
        switch (c.semanticKind) {
        case MpsSemanticKind::friendlyWizard: ++summary.friendlyWizards; break;
        case MpsSemanticKind::enemyWizard: ++summary.enemyWizards; break;
        case MpsSemanticKind::multiplayerWizard: ++summary.multiplayerWizards; break;
        case MpsSemanticKind::creature:
            ++summary.creatures;
            if (c.creatureSpeciesId)
                creatures.insert(*c.creatureSpeciesId);
            break;
        case MpsSemanticKind::artifact:
            ++summary.artifacts;
            if (c.artifactItemId)
                artifacts.insert(*c.artifactItemId);
            break;
        case MpsSemanticKind::placeOfPower: ++summary.placesOfPower; break;
        case MpsSemanticKind::undefined: ++summary.undefinedRecords; break;
        case MpsSemanticKind::unknown: ++summary.unknownKindRecords; break;
        }
        if (!summary.hasBounds) {
            summary.hasBounds = true;
            summary.minPosition = placement.position;
            summary.maxPosition = placement.position;
        } else {
            for (std::size_t axis = 0; axis < 3; ++axis) {
                summary.minPosition[axis] = std::min(summary.minPosition[axis], placement.position[axis]);
                summary.maxPosition[axis] = std::max(summary.maxPosition[axis], placement.position[axis]);
            }
        }
    }

    summary.distinctCreatureIds.assign(creatures.begin(), creatures.end());
    summary.distinctArtifactIds.assign(artifacts.begin(), artifacts.end());
    return summary;
}

std::vector<Pe32EventValidationIssue> validatePe32ScenarioEvents(
    const ScenarioScript& script,
    bool checkMissingIdGaps) {
    std::vector<Pe32EventValidationIssue> issues;
    // Exact 0x00560ecd (G01): 0 loaded events -> return immediately.
    if (script.events.empty())
        return issues;

    std::unordered_map<std::uint32_t, const ScenarioEvent*> byId;
    std::set<std::string> deployedCharsLower;
    std::uint32_t maxId = 0u;
    for (const auto& ev : script.events) {
        byId[ev.id] = &ev;
        maxId = std::max(maxId, ev.id);
        if (ev.valid && ev.type == ScenarioEventType::deployment &&
            ev.deployment.deployedCharacter && !ev.deployment.deployedCharacter->empty()) {
            deployedCharsLower.insert(asciiLower(*ev.deployment.deployedCharacter));
        }
    }

    // Exact 0x0055a94f (LoadEventScript G03): ValidateScripts missing-ID gap alert.
    if (checkMissingIdGaps && maxId > 0u && maxId <= 8192u) {
        for (std::uint32_t id = 1u; id <= maxId; ++id) {
            if (byId.find(id) == byId.end()) {
                issues.push_back({Pe32EventValidationCode::missingEventIdGap, id,
                                  "SCRIPT ERROR: Event " + std::to_string(id) + " missing"});
            }
        }
    }

    auto isKnownBuiltInChar = [](const std::string& lc) {
        return lc == "cornelius" || lc == "player" || lc == "wizard" || lc == "hermes";
    };

    for (const auto& ev : script.events) {
        // Exact 0x00560ede (G02): skip invalid event slot.
        if (!ev.valid)
            continue;

        const std::string prefix = "Script " + std::to_string(ev.id);

        // Exact 0x00560f65 (G03): EventType dispatch switch (1..9 excluding gap 7).
        if (ev.type == ScenarioEventType::none || ev.type == ScenarioEventType::unknown) {
            issues.push_back({Pe32EventValidationCode::noValidEventType, ev.id,
                              prefix + ":No valid event type"});
        }

        // Exact 0x005611c1 (G04): COMMAND DestinationType switch (1=CHAR, 2=LOC, 3=ART, 4=RAND, 5=PORTAL).
        if (ev.type == ScenarioEventType::command && ev.command.destinationType) {
            const std::string dt = asciiLower(trim(*ev.command.destinationType));
            if (dt == "character" || dt == "char") {
                if (ev.command.destinationCharacter && !ev.command.destinationCharacter->empty()) {
                    const std::string dc = asciiLower(trim(*ev.command.destinationCharacter));
                    if (!isKnownBuiltInChar(dc) &&
                        deployedCharsLower.find(dc) == deployedCharsLower.end()) {
                        issues.push_back({Pe32EventValidationCode::undeployedCharacterRef, ev.id,
                                          prefix + ":DestinationCharacter '" +
                                              *ev.command.destinationCharacter + "' not deployed"});
                    }
                }
            } else if (dt != "location" && dt != "loc" && dt != "artefact" && dt != "art" &&
                       dt != "random" && dt != "rand" && dt != "portal") {
                issues.push_back({Pe32EventValidationCode::invalidDestinationType, ev.id,
                                  prefix + ":Destination Type invalid (" +
                                      *ev.command.destinationType + ")"});
            }
        }

        // Exact 0x00561e29 (G05): DIALOGUE disembodied scroll-type guard.
        if (ev.type == ScenarioEventType::dialogue &&
            ev.dialogue.disembodied.value_or(false) &&
            ev.dialogue.scrollType.value_or(0) == 0) {
            issues.push_back({Pe32EventValidationCode::disembodiedScrollTypeNotSet, ev.id,
                              prefix + ":Disembodied Scroll Type not set"});
        }

        // Exact 0x005620e1 (G06): DEPLOYMENT type dispatch (1=CHAR, 2=LOC, 3=ART).
        if (ev.type == ScenarioEventType::deployment && ev.deployment.deploymentType) {
            const std::string depT = asciiLower(trim(*ev.deployment.deploymentType));
            if (depT == "character" || depT == "char") {
                if (ev.deployment.deployNextToCharacter &&
                    !ev.deployment.deployNextToCharacter->empty()) {
                    const std::string refC = asciiLower(trim(*ev.deployment.deployNextToCharacter));
                    if (!isKnownBuiltInChar(refC) &&
                        deployedCharsLower.find(refC) == deployedCharsLower.end()) {
                        issues.push_back({Pe32EventValidationCode::undeployedCharacterRef, ev.id,
                                          prefix + ":DeployNextToCharacter '" +
                                              *ev.deployment.deployNextToCharacter +
                                              "' not deployed"});
                    }
                }
            } else if (depT != "location" && depT != "loc" &&
                       depT != "artefact" && depT != "art") {
                issues.push_back({Pe32EventValidationCode::invalidDeploymentType, ev.id,
                                  prefix + ":Deployment Type invalid (" +
                                      *ev.deployment.deploymentType + ")"});
            }
        }

        // Exact 0x005626c9 (G07): TRAP TrapTarget switch (1=CHAR, 2=LOC, 6=CREATURE_TYPE, 7=ACTIVE).
        if (ev.type == ScenarioEventType::trap && ev.trap.trapTarget) {
            const std::string tt = asciiLower(trim(*ev.trap.trapTarget));
            const bool validTarget =
                (tt == "character" || tt == "char" || tt == "location" || tt == "loc" ||
                 tt == "creature_type" || tt == "creaturetype" || tt == "active" ||
                 tt == "1" || tt == "2" || tt == "6" || tt == "7");
            if (!validTarget) {
                issues.push_back({Pe32EventValidationCode::invalidTrapTarget, ev.id,
                                  prefix + ":TrapTarget invalid (" + *ev.trap.trapTarget + ")"});
            }
        }

        // Exact 0x005638f2 (G08): Complete1..5 / Incomplete1..5 referenced-event validity.
        auto checkDeps = [&](const std::vector<std::uint32_t>& ids, const char* kindName) {
            for (const std::uint32_t depId : ids) {
                const auto it = byId.find(depId);
                if (it == byId.end() || !it->second->valid) {
                    issues.push_back({Pe32EventValidationCode::danglingDependency, ev.id,
                                      prefix + ":SCRIPT ERROR dangling " + kindName +
                                          " dependency Event " + std::to_string(depId)});
                }
            }
        };
        checkDeps(ev.completeIds, "Complete");
        checkDeps(ev.incompleteIds, "Incomplete");
    }

    return issues;
}

} // namespace mnm::assets
