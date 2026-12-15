#include "simulation/scenario_runner.hpp"
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
using namespace mnm;
using namespace mnm::assets;
using namespace mnm::game;

void require(bool cond, const char* msg) {
    if (!cond)
        throw std::runtime_error(msg);
}

void testAreaIndexAndRotations() {
    ScenarioAreaIndex idx;
    // Reversed endpoints should normalize cleanly.
    idx.addArea("Bridge", {12, 8, 5}, {8, 4, 2});
    require(idx.hasArea("bridge"), "case-insensitive lookup");
    require(idx.contains("BRIDGE", {10, 6, 3}), "inside box");
    require(idx.contains("BRIDGE", {10, 6, 99}, false), "non-strict Z ignores elevation");
    require(!idx.contains("BRIDGE", {10, 6, 99}, true), "strict Z rejects out-of-range Z");
    const auto ctr = idx.centerOf("Bridge");
    require(ctr && ctr->x == 10 && ctr->y == 6 && ctr->z == 3, "box center");

    // Quarter-turn rotation of EvtArea inside 20x20 section at origin (40, 20, 0).
    EvtAsset evt;
    EvtArea a{};
    a.first = {2, 3, 1};
    a.second = {2, 3, 1};
    const char* nm = "RotSpot";
    for (std::size_t i = 0; nm[i]; ++i)
        a.nameBytes[i] = static_cast<std::uint8_t>(nm[i]);
    evt.areas.push_back(a);
    idx.addEvtAsset(evt, {40, 20, 0}, 1, 20, 20);
    // rot=1: rx = (20-1)-3 = 16, ry = 2 -> (56, 22, 1)
    const auto rc = idx.centerOf("RotSpot");
    require(rc && rc->x == 56 && rc->y == 22 && rc->z == 1, "rotated evt center");
}

void testDiplomacyAndMutations() {
    RealmScenarioRegion reg;
    reg.armies.push_back({0, "Cornelius", 0,
                          {ArmyRelation::self, ArmyRelation::enemy, ArmyRelation::enemy}});
    reg.armies.push_back({1, "Camulos", 1,
                          {ArmyRelation::enemy, ArmyRelation::self, ArmyRelation::friendly}});
    reg.armies.push_back({2, "Wandering", 3,
                          {ArmyRelation::enemy, ArmyRelation::friendly, ArmyRelation::self}});

    auto dip = ScenarioDiplomacyState::fromRegion(reg);
    require(dip.armyCount() == 3, "3 armies");
    require(dip.areHostile("Cornelius", "Camulos"), "initially hostile");
    require(dip.areFriendly("Camulos", "Wandering"), "initially friendly");
    require(dip.areFriendly("Cornelius", "cornelius"), "self is friendly");

    // Run a DIPLOMACY event flipping Cornelius <-> Wandering to friendly.
    ScenarioScript script;
    ScenarioEvent ev;
    ev.id = 1;
    ev.type = ScenarioEventType::diplomacy;
    ev.diplomacy.firstArmy = "Cornelius";
    ev.diplomacy.secondArmy = "Wandering";
    ev.diplomacy.hostile = false;
    script.events.push_back(ev);

    ScenarioRunner runner(std::move(script), {}, dip);
    const auto acts = runner.step({});
    require(acts.size() == 1 && acts[0].type == ScenarioEventType::diplomacy, "diplomacy fired");
    require(runner.diplomacy().areFriendly("Cornelius", "Wandering"), "now friendly");
    require(!runner.diplomacy().areHostile("Wandering", "Cornelius"), "symmetric flip");
}

void testTimersRepeatingAndOrGatesAndInteractiveDialogue() {
    ScenarioScript script;

    // Event 1: Fireball trap, TimeElapsed=3, NumberOfActions=2, PostPause=2
    {
        ScenarioEvent ev;
        ev.id = 1;
        ev.type = ScenarioEventType::trap;
        ev.timeElapsed = 3;
        ev.numberOfActions = 2;
        ev.postPause = 2;
        ev.trap.trapSpell = 71;
        script.events.push_back(ev);
    }
    // Event 2: Dialogue gated on Complete1=1, PrePause=2 (interactive ack!)
    {
        ScenarioEvent ev;
        ev.id = 2;
        ev.type = ScenarioEventType::dialogue;
        ev.completeIds = {1};
        ev.prePause = 2;
        ev.dialogue.speakerName = "Hermes";
        ev.dialogue.speech = "Watch out!";
        script.events.push_back(ev);
    }
    // Event 3: Dialogue gated on Complete1=2 (must wait for ack!)
    {
        ScenarioEvent ev;
        ev.id = 3;
        ev.type = ScenarioEventType::dialogue;
        ev.completeIds = {2};
        ev.dialogue.speakerName = "Cornelius";
        ev.dialogue.speech = "Got it.";
        script.events.push_back(ev);
    }
    // Event 4: OR gate (AllComplete=False): Complete1=99 OR Complete2=3
    {
        ScenarioEvent ev;
        ev.id = 4;
        ev.type = ScenarioEventType::flag;
        ev.completeIds = {99, 3};
        ev.allComplete = false;
        ev.flag.setFlag = 7;
        script.events.push_back(ev);
    }
    // Event 5: Repeating command (NumberOfActions=-1, PostPause=1) while Event 4 incomplete
    {
        ScenarioEvent ev;
        ev.id = 5;
        ev.type = ScenarioEventType::command;
        ev.numberOfActions = -1;
        ev.postPause = 1;
        ev.incompleteIds = {4};
        ev.command.commandCharacter = "Camulos";
        script.events.push_back(ev);
    }

    ScenarioRunnerConfig cfg;
    cfg.autoCompleteDialogue = false;
    ScenarioRunner runner(std::move(script), {}, {}, cfg);
    ScenarioWorldView world;

    // Tick 1: Event 5 fires (1st repeat), Event 1 waits for TimeElapsed=3
    auto a1 = runner.step(world);
    require(a1.size() == 1 && a1[0].eventId == 5, "tick 1 repeat cmd");
    // Tick 2: Event 5 in PostPause(1)
    auto a2 = runner.step(world);
    require(a2.empty(), "tick 2 post-pause");
    // Tick 3: Event 1 fires (1/2) & Event 5 fires (2nd repeat)
    auto a3 = runner.step(world);
    require(a3.size() == 2 && a3[0].eventId == 1 && a3[1].eventId == 5, "tick 3 trap 1/2 + cmd");
    require(!runner.isCompleted(1), "trap not complete after 1/2");
    // Tick 4..5: Event 1 PostPause=2
    (void)runner.step(world);
    (void)runner.step(world);
    // Tick 6: Event 1 fires (2/2) -> completes! Event 2 arms PrePause(2 -> remaining 1)
    auto a6 = runner.step(world);
    require(runner.isCompleted(1) && runner.actionsExecuted(1) == 2, "trap completed at tick 6");
    require(!runner.pendingDialogueEventId().has_value(), "dialogue still in pre-pause");
    // Tick 7: Event 2 PrePause decrements 1 -> 0
    (void)runner.step(world);
    require(!runner.pendingDialogueEventId().has_value(), "dialogue pre-pause tick 2");
    // Tick 8: Event 2 fires and blocks waiting for acknowledgeDialogue(2)
    auto a8 = runner.step(world);
    bool sawEv2 = false;
    for (const auto& act : a8)
        if (act.eventId == 2) sawEv2 = true;
    require(sawEv2 && runner.pendingDialogueEventId() == 2u, "dialogue 2 pending ack");
    require(!runner.isCompleted(2), "dialogue 2 not complete until acked");

    // Tick 9 before ack: Event 3 must NOT fire
    auto a9 = runner.step(world);
    for (const auto& act : a9)
        require(act.eventId != 3, "dialogue 3 waits for ack of 2");

    require(runner.acknowledgeDialogue(2), "ack dialogue 2");
    require(runner.isCompleted(2), "dialogue 2 completed after ack");

    // Tick 10: Event 3 fires and blocks waiting for ack
    auto a10 = runner.step(world);
    bool sawEv3 = false;
    for (const auto& act : a10)
        if (act.eventId == 3) sawEv3 = true;
    require(sawEv3 && runner.pendingDialogueEventId() == 3u, "dialogue 3 fired");
    require(runner.acknowledgeDialogue(3), "ack dialogue 3");

    // Tick 11: Event 4 (OR gate) fires -> sets flag 7 -> stops Event 5!
    auto a11 = runner.step(world);
    bool sawEv4 = false;
    for (const auto& act : a11)
        if (act.eventId == 4) sawEv4 = true;
    require(sawEv4 && runner.hasFlag(7), "OR gate fired and set flag 7");
    const auto cmdCountBefore = runner.actionsExecuted(5);
    (void)runner.step(world);
    (void)runner.step(world);
    require(runner.actionsExecuted(5) == cmdCountBefore, "repeating command stopped after Event 4");
}

void testSpatialRangeArtefactAndOutcomePredicates() {
    ScenarioAreaIndex areas;
    areas.addArea("TrapZone", {10, 10, 0}, {15, 15, 4});
    areas.addArea("ExitPad", {20, 20, 0}, {22, 22, 4});

    ScenarioScript script;
    // Event 1: TriggerLocation + TriggerArmy + ExcludeCreatureType=10
    {
        ScenarioEvent ev;
        ev.id = 1;
        ev.type = ScenarioEventType::trap;
        ev.conditions.triggerLocation = "TrapZone";
        ev.conditions.triggerArmy = "Cornelius";
        ev.conditions.excludeCreatureType = 10;
        ev.trap.terrainEvent = "DESTRUCTION";
        ev.trap.trapTargetLocation = "TrapZone";
        script.events.push_back(ev);
    }
    // Event 2: Range <= 5 between Cornelius and Camulos
    {
        ScenarioEvent ev;
        ev.id = 2;
        ev.type = ScenarioEventType::experience;
        ev.conditions.dependentCharacter = "Cornelius";
        ev.conditions.rangeCharacter = "Camulos";
        ev.conditions.range = 5;
        ev.experience.experienceCharacter = "Cornelius";
        ev.experience.experiencePoints = 25;
        ev.experience.experienceText = "Met rival";
        script.events.push_back(ev);
    }
    // Event 3: Artefact 19 possessed by Cornelius + Camulos DEAD_IN_BATTLE -> open portal
    {
        ScenarioEvent ev;
        ev.id = 3;
        ev.type = ScenarioEventType::portal;
        ev.conditions.dependentCharacter = "Camulos";
        ev.conditions.dependentCharacterStatus = "DEAD_IN_BATTLE";
        ev.conditions.dependentArtefact = 19;
        ev.conditions.dependentArtefactStatus = "POSSESSED";
        ev.conditions.possessingArmy = "Cornelius";
        ev.portal.portalPosition = "LOCATION";
        ev.portal.portalLocation = "ExitPad";
        script.events.push_back(ev);
    }

    ScenarioRunner runner(std::move(script), areas);
    ScenarioWorldView world;
    auto makeActor = [](std::string name, std::string army, std::int32_t species, bool wiz, Point pos) {
        ScenarioActorState a;
        a.name = std::move(name);
        a.army = std::move(army);
        a.speciesId = species;
        a.isWizard = wiz;
        a.position = pos;
        return a;
    };
    // Redcap (species 10) inside TrapZone should be excluded by ExcludeCreatureType=10
    world.actors.push_back(makeActor("Redcap", "Cornelius", 10, false, {12, 12, 2}));
    world.actors.push_back(makeActor("Cornelius", "Cornelius", 0, true, {0, 0, 2}));
    world.actors.push_back(makeActor("Camulos", "Camulos", 0, true, {20, 20, 2}));
    require(runner.step(world).empty(), "excluded species and far rival trigger nothing");

    // Move Cornelius into TrapZone and close to Camulos
    world.actors[1].position = {14, 14, 2};
    world.actors[2].position = {18, 18, 2}; // Chebyshev dist 4 <= 5
    const auto a2 = runner.step(world);
    require(a2.size() == 2, "trap + xp fired");
    require(runner.totalExperiencePoints() == 25, "xp accumulated");
    require(runner.openedPortals().empty(), "portal not open yet");

    // Kill Camulos + give Cornelius artefact 19
    world.actors[2].status = ScenarioCharacterStatus::deadInBattle;
    world.actors[1].artefacts.push_back(19);
    const auto a3 = runner.step(world);
    require(a3.size() == 1 && a3[0].type == ScenarioEventType::portal, "portal fired");
    require(runner.openedPortals().size() == 1 &&
                runner.openedPortals()[0].resolvedLocation == Point{21, 21, 2},
            "portal location resolved to ExitPad center");
}

void testSnapshotRoundTripAndRefusals() {
    ScenarioScript script;
    // Event 1: PrePause=2 dialogue + flag + diplomacy + delayed follow-up
    {
        ScenarioEvent ev;
        ev.id = 1;
        ev.type = ScenarioEventType::dialogue;
        ev.prePause = 2;
        ev.dialogue.speakingCharacter = "Hermes";
        ev.dialogue.speech = "Checkpoint test";
        script.events.push_back(ev);
    }
    {
        ScenarioEvent ev;
        ev.id = 2;
        ev.type = ScenarioEventType::flag;
        ev.completeIds = {1};
        ev.flag.setFlag = 7;
        script.events.push_back(ev);
    }
    {
        ScenarioEvent ev;
        ev.id = 3;
        ev.type = ScenarioEventType::diplomacy;
        ev.completeIds = {2};
        ev.diplomacy.firstArmy = "Cornelius";
        ev.diplomacy.secondArmy = "Camulos";
        ev.diplomacy.hostile = false;
        script.events.push_back(ev);
    }
    {
        ScenarioEvent ev;
        ev.id = 4;
        ev.type = ScenarioEventType::experience;
        ev.completeIds = {3};
        ev.postPause = 3;
        ev.numberOfActions = 2;
        ev.experience.experiencePoints = 15;
        script.events.push_back(ev);
    }

    RealmScenarioRegion region;
    region.id = 1;
    region.armies.push_back({0, "Cornelius", 0, {ArmyRelation::self, ArmyRelation::enemy}});
    region.armies.push_back({1, "Camulos", 2, {ArmyRelation::enemy, ArmyRelation::self}});

    ScenarioRunnerConfig cfg;
    cfg.difficulty = 2;
    cfg.autoCompleteDialogue = false;

    ScenarioRunner baseline(script, {}, ScenarioDiplomacyState::fromRegion(region), cfg);
    // Advance until event 1 dialogue fires and pauses (PrePause=2 arms on tick 1, counts down on tick 2, fires on tick 3).
    require(baseline.step({}).empty(), "prePause tick 1 arms");
    require(baseline.step({}).empty(), "prePause tick 2 counts down");
    const auto d1 = baseline.step({});
    require(d1.size() == 1 && baseline.pendingDialogueEventId() == 1, "dialogue paused on tick 3");

    // Export MNMSCR01 snapshot mid-dialogue, verify round-trip and cold resume parity.
    const auto bytes = baseline.exportSnapshot();
    const auto decoded = decodeScenarioRunnerSnapshot(bytes);
    require(decoded.elapsedTicks == 3 && decoded.pendingDialogueEventId == 1, "decoded mid-dialogue state");
    require(encodeScenarioRunnerSnapshot(decoded) == bytes, "canonical MNMSCR01 re-encode matches");

    ScenarioRunner resumed(script, {}, ScenarioDiplomacyState::fromRegion(region), cfg);
    resumed.importSnapshot(bytes);

    require(baseline.acknowledgeDialogue(1) && resumed.acknowledgeDialogue(1), "both acknowledge dialogue");
    for (int t = 0; t < 10; ++t) {
        const auto ba = baseline.step({});
        const auto ra = resumed.step({});
        require(ba.size() == ra.size(), "resumed runner emits identical action counts");
        for (std::size_t i = 0; i < ba.size(); ++i)
            require(ba[i].eventId == ra[i].eventId && ba[i].type == ra[i].type, "resumed actions match");
    }
    require(baseline.totalExperiencePoints() == 30 && resumed.totalExperiencePoints() == 30,
            "repeating XP actions identical after cold resume");
    require(resumed.hasFlag(7) && resumed.diplomacy().areFriendly("Cornelius", "Camulos"),
            "flag and diplomacy state preserved across snapshot");
    require(baseline.exportSnapshot() == resumed.exportSnapshot(),
            "post-resume final snapshots are byte-identical");

    // Strict refusal controls: every truncation length, bad magic, bad version, trailing byte.
    for (std::size_t cut = 0; cut < bytes.size(); ++cut) {
        Bytes truncated(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(cut));
        bool rejected = false;
        try {
            (void)decodeScenarioRunnerSnapshot(truncated);
        } catch (const std::invalid_argument&) {
            rejected = true;
        }
        require(rejected, "truncated MNMSCR01 snapshot must be rejected");
    }
    {
        auto badMagic = bytes;
        badMagic[0] ^= 0xffu;
        bool rejected = false;
        try { (void)decodeScenarioRunnerSnapshot(badMagic); }
        catch (const std::invalid_argument&) { rejected = true; }
        require(rejected, "bad magic rejected");
    }
    {
        auto badVersion = bytes;
        badVersion[8] = 99u;
        bool rejected = false;
        try { (void)decodeScenarioRunnerSnapshot(badVersion); }
        catch (const std::invalid_argument&) { rejected = true; }
        require(rejected, "bad version rejected");
    }
    {
        auto trailing = bytes;
        trailing.push_back(0x00u);
        bool rejected = false;
        try { (void)decodeScenarioRunnerSnapshot(trailing); }
        catch (const std::invalid_argument&) { rejected = true; }
        require(rejected, "trailing byte rejected");
    }
    {
        // Mismatched event slot count against another script must fail closed.
        ScenarioScript shorter;
        shorter.events.push_back(script.events.front());
        ScenarioRunner wrongScript(shorter, {}, ScenarioDiplomacyState::fromRegion(region), cfg);
        bool rejected = false;
        try { wrongScript.importSnapshot(bytes); }
        catch (const std::invalid_argument&) { rejected = true; }
        require(rejected, "slot count mismatch rejected");
    }
}

} // namespace

int main() try {
    testAreaIndexAndRotations();
    testDiplomacyAndMutations();
    testTimersRepeatingAndOrGatesAndInteractiveDialogue();
    testSpatialRangeArtefactAndOutcomePredicates();
    testSnapshotRoundTripAndRefusals();
    std::cout << "scenario-runner-test: all checks passed\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << "scenario-runner-test failed: " << error.what() << '\n';
    return 1;
}
