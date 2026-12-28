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
    // Exact Chaos.exe 0x0056ba90 ScriptManager::FindLocationCenter: floor z0 (2), not average (3).
    require(ctr && ctr->x == 10 && ctr->y == 6 && ctr->z == 2, "box center (0x0056ba90 floor z0)");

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
    // Event 5: Repeating event (NumberOfActions=-1, PostPause=2) while Event 4 incomplete
    // (Use flag rather than command here because Chaos.exe 0x005651fd..0x0056520d gates
    // EventType=COMMAND on elapsedTicks % 20 == 0.)
    {
        ScenarioEvent ev;
        ev.id = 5;
        ev.type = ScenarioEventType::flag;
        ev.numberOfActions = -1;
        ev.postPause = 2;
        ev.incompleteIds = {4};
        ev.flag.setFlag = 12;
        script.events.push_back(ev);
    }
    // Event 6: Verify exact Chaos.exe 0x005651fd..0x0056520d COMMAND cadence (tick % 20 == 0)
    {
        ScenarioEvent ev;
        ev.id = 6;
        ev.type = ScenarioEventType::command;
        ev.command.commandCharacter = "Camulos";
        script.events.push_back(ev);
    }

    ScenarioRunnerConfig cfg;
    cfg.autoCompleteDialogue = false;
    ScenarioRunner runner(std::move(script), {}, {}, cfg);
    ScenarioWorldView world;

    // Exact Chaos.exe 0x0046b90b (CheckEvents) -> 0x0046b915 (ScriptManager::Update):
    // PostPause decrements by 1 on the firing tick, so PostPause=2 spans 1 quiet tick.
    // Tick 1: Event 5 fires (1st repeat, PostPause 2 -> 1), Event 6 (COMMAND) waits for tick 20
    auto a1 = runner.step(world);
    require(a1.size() == 1 && a1[0].eventId == 5, "tick 1 repeat flag");
    require(!runner.isCompleted(6), "command event gated on tick % 20 == 0");
    // Tick 2: Event 5 PostPause 1 -> 0 (resets to Idle)
    auto a2 = runner.step(world);
    require(a2.empty(), "tick 2 post-pause");
    // Tick 3: Event 1 fires (1/2, PostPause 2 -> 1) & Event 5 fires (2nd repeat, PostPause 2 -> 1)
    auto a3 = runner.step(world);
    require(a3.size() == 2 && a3[0].eventId == 1 && a3[1].eventId == 5, "tick 3 trap 1/2 + repeat");
    require(!runner.isCompleted(1), "trap not complete after 1/2");
    // Tick 4: Event 1 PostPause 1 -> 0 (resets to Idle), Event 5 PostPause 1 -> 0
    (void)runner.step(world);
    // Tick 5: Event 1 fires (2/2) and enters PE32 CompleteEvent PostPause(2 -> 1) before completing
    auto a5 = runner.step(world);
    require(!runner.isCompleted(1) && runner.actionsExecuted(1) == 2,
            "trap 2/2 defers completion during PostPause");
    // Tick 6: Event 1 PostPause 1 -> 0 completes in Pass 2 (0x00564b47)
    (void)runner.step(world);
    require(runner.isCompleted(1) && runner.actionsExecuted(1) == 2, "trap completed at tick 6");
    require(!runner.pendingDialogueEventId().has_value(), "dialogue still idle until tick 7 Pass 1");
    // Tick 7: Event 2 arms PrePause(2) in Pass 1 and decrements 2 -> 1 in Pass 2
    (void)runner.step(world);
    require(!runner.pendingDialogueEventId().has_value(), "dialogue pre-pause tick 1");
    // Tick 8: Event 2 PrePause decrements 1 -> 0 in Pass 2 and fires, blocking for ack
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
    (void)runner.step(world); // tick 12
    (void)runner.step(world); // tick 13
    require(runner.actionsExecuted(5) == cmdCountBefore, "repeating event stopped after Event 4");
    for (int t = 14; t <= 19; ++t) {
        (void)runner.step(world);
        require(!runner.isCompleted(6), "command waits until tick 20");
    }
    auto a20 = runner.step(world); // tick 20
    bool sawEv6 = false;
    for (const auto& act : a20)
        if (act.eventId == 6) sawEv6 = true;
    require(sawEv6 && runner.isCompleted(6), "command fires on tick 20 (tick % 20 == 0)");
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

    // Move Cornelius into TrapZone; Camulos at {18, 18, 2} has PE32 0x004f4b30/2
    // octile distance (2*4 + 4 + 0)/2 = 6 > 5 (out of Range=5), whereas {17, 17, 2}
    // has octile distance (2*3 + 3 + 0)/2 = 4 <= 5.
    world.actors[1].position = {14, 14, 2};
    world.actors[2].position = {17, 17, 2};
    const auto a2 = runner.step(world);
    require(a2.size() == 2, "trap + xp fired");
    require(runner.totalExperiencePoints() == 25, "xp accumulated");
    require(runner.openedPortals().empty(), "portal not open yet");

    // Kill Camulos + give Cornelius artefact 19
    world.actors[2].status = ScenarioCharacterStatus::deadInBattle;
    world.actors[1].artefacts.push_back(19);
    const auto a3 = runner.step(world);
    require(a3.size() == 1 && a3[0].type == ScenarioEventType::portal, "portal fired");
    // Exact Chaos.exe 0x0056ba90 ScriptManager::FindLocationCenter: floor z0 (0), not average (2).
    require(runner.openedPortals().size() == 1 &&
                runner.openedPortals()[0].resolvedLocation == Point{21, 21, 0},
            "portal location resolved to ExitPad center (0x0056ba90 floor z0)");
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
    // Advance until event 1 dialogue fires and pauses (exact Chaos.exe 0x00564b47:
    // PrePause=2 arms in tick 1 Pass 1 and decrements 2->1 in Pass 2; tick 2 Pass 2 decrements 1->0 and fires).
    require(baseline.step({}).empty(), "prePause tick 1 arms and decrements 2->1");
    const auto d1 = baseline.step({});
    require(d1.size() == 1 && baseline.pendingDialogueEventId() == 1, "dialogue paused on tick 2");

    // Export MNMSCR01 snapshot mid-dialogue, verify round-trip and cold resume parity.
    const auto bytes = baseline.exportSnapshot();
    const auto decoded = decodeScenarioRunnerSnapshot(bytes);
    require(decoded.elapsedTicks == 2 && decoded.pendingDialogueEventId == 1, "decoded mid-dialogue state");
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

void testAll36RegionScriptSemanticsAndV2Snapshot() {
    ScenarioAreaIndex areas;
    areas.addArea("Altar", {5, 5, 0}, {7, 7, 2});
    areas.addArea("PressurePlate", {12, 12, 0}, {14, 14, 2});
    areas.addArea("JewelDepot", {20, 20, 0}, {22, 22, 2});
    areas.addArea("LordShrine", {28, 28, 0}, {30, 30, 2});

    RealmScenarioRegion reg;
    reg.armies.push_back({0, "Cornelius", 0, {ArmyRelation::self, ArmyRelation::friendly, ArmyRelation::enemy}});
    reg.armies.push_back({1, "Aeetes", 2, {ArmyRelation::friendly, ArmyRelation::self, ArmyRelation::friendly}});
    reg.armies.push_back({2, "Wandering", 3, {ArmyRelation::enemy, ArmyRelation::friendly, ArmyRelation::self}});

    ScenarioScript script;
    // Event 1: CharacterDiscovered=True + DependentArmy+IsInArmy=True + FirstArmy/SecondArmy/Hostile=False
    {
        ScenarioEvent ev;
        ev.id = 1;
        ev.type = ScenarioEventType::dialogue;
        ev.conditions.dependentCharacter = "Aeetes";
        ev.conditions.characterDiscovered = "True";
        ev.conditions.dependentArmy = "Aeetes";
        ev.conditions.isInArmy = "True";
        ev.diplomacy.firstArmy = "Aeetes";
        ev.diplomacy.secondArmy = "Cornelius";
        ev.diplomacy.hostile = false;
        ev.dialogue.speakingCharacter = "Aeetes";
        ev.dialogue.speech = "Welcome!";
        script.events.push_back(ev);
    }
    // Event 2: DIPLOMACY with FirstArmy/SecondArmy/Hostile=False condition + DiplomacyArmy/HostileArmy mutation
    {
        ScenarioEvent ev;
        ev.id = 2;
        ev.type = ScenarioEventType::diplomacy;
        ev.completeIds = {1};
        ev.diplomacy.firstArmy = "Aeetes";
        ev.diplomacy.secondArmy = "Cornelius";
        ev.diplomacy.hostile = false;
        ev.diplomacy.diplomacyArmy = "Aeetes";
        ev.diplomacy.hostileArmy = "Cornelius";
        script.events.push_back(ev);
    }
    // Event 3: DIPLOMACY ViewArmy + CanView shared vision
    {
        ScenarioEvent ev;
        ev.id = 3;
        ev.type = ScenarioEventType::diplomacy;
        ev.completeIds = {2};
        ev.diplomacy.diplomacyArmy = "Cornelius";
        ev.conditions.viewArmy = "Wandering";
        ev.conditions.canView = true;
        script.events.push_back(ev);
    }
    // Event 4: Simultaneous CharactersArtefact POSSESSED + DependentArtefact NOT_AT_LOCATION at ArtefactLocation
    //          + ItemGained=2 reward on EXPERIENCE!
    {
        ScenarioEvent ev;
        ev.id = 4;
        ev.type = ScenarioEventType::experience;
        ev.conditions.dependentCharacter = "Cornelius";
        ev.command.charactersArtefact = 99;
        ev.conditions.dependentArtefactStatus = "POSSESSED";
        ev.conditions.dependentArtefact = 99;
        ev.conditions.artefactStatus = "NOT_AT_LOCATION";
        ev.command.artefactLocation = "JewelDepot";
        ev.conditions.itemGained = 2;
        ev.experience.experienceCharacter = "Cornelius";
        ev.experience.experiencePoints = 40;
        ev.experience.experienceText = "Found Tincal";
        script.events.push_back(ev);
    }
    // Event 5: DeathActivate=True on TriggerLocation
    {
        ScenarioEvent ev;
        ev.id = 5;
        ev.type = ScenarioEventType::flag;
        ev.conditions.triggerLocation = "Altar";
        ev.conditions.triggerArmy = "Cornelius";
        ev.conditions.deathActivate = true;
        ev.flag.setFlag = 11;
        script.events.push_back(ev);
    }
    // Event 6: MinWeight=4 + TrapTarget=ACTIVE + Promotion=LORD
    {
        ScenarioEvent ev;
        ev.id = 6;
        ev.type = ScenarioEventType::trap;
        ev.conditions.triggerLocation = "PressurePlate";
        ev.conditions.triggerArmy = "Cornelius";
        ev.conditions.minWeight = 4;
        ev.trap.trapTarget = "ACTIVE";
        ev.trap.trapSpell = 100;
        ev.deployment.promotion = "LORD";
        script.events.push_back(ev);
    }
    // Event 7: Change=True + ChangedLocation
    {
        ScenarioEvent ev;
        ev.id = 7;
        ev.type = ScenarioEventType::trap;
        ev.trap.change = true;
        ev.trap.changedLocation = "PotBang";
        ev.trap.trapSpell = 62;
        script.events.push_back(ev);
    }
    // Event 8: TutorialCommand on DIALOGUE must NOT deadlock before firing
    {
        ScenarioEvent ev;
        ev.id = 8;
        ev.type = ScenarioEventType::dialogue;
        ev.conditions.tutorialCommand = "SPELL_SELECTED";
        ev.conditions.tutorialSpell = 14;
        ev.dialogue.speakingCharacter = "Hermes";
        ev.dialogue.speech = "Click Zombie";
        script.events.push_back(ev);
    }
    // Event 9: PORTAL with integer RangeFromCharacter
    {
        ScenarioEvent ev;
        ev.id = 9;
        ev.type = ScenarioEventType::portal;
        ev.completeIds = {5};
        ev.portal.portalPosition = "CHARACTER";
        ev.portal.portalCharacter = "Aeetes";
        ev.conditions.rangeFromCharacter = "6";
        script.events.push_back(ev);
    }

    ScenarioRunner runner(script, areas, ScenarioDiplomacyState::fromRegion(reg));
    ScenarioWorldView world;
    ScenarioActorState corn;
    corn.name = "Cornelius";
    corn.army = "Cornelius";
    corn.isWizard = true;
    corn.position = {0, 0, 1};
    corn.weight = 2;
    ScenarioActorState aeetes;
    aeetes.name = "Aeetes";
    aeetes.army = "Aeetes";
    aeetes.isWizard = true;
    aeetes.position = {10, 10, 1};
    aeetes.discovered = false;
    ScenarioActorState sacrifice;
    sacrifice.name = "Brownie1";
    sacrifice.army = "Cornelius";
    sacrifice.position = {6, 6, 1};
    sacrifice.status = ScenarioCharacterStatus::aliveInBattle;
    ScenarioActorState lightUnit;
    lightUnit.name = "Faun1";
    lightUnit.army = "Cornelius";
    lightUnit.position = {13, 13, 1};
    lightUnit.weight = 2; // < MinWeight 4
    world.actors = {corn, aeetes, sacrifice, lightUnit};
    world.groundArtefacts.push_back({99, {21, 21, 1}}); // Still at JewelDepot

    // Tick 1: Only Event 8 (tutorial dialogue prompt) fires; Aeetes undiscovered, Brownie alive,
    // Faun too light, Tincal still at depot, PotBang unchanged.
    const auto a1 = runner.step(world);
    require(a1.size() == 1 && a1[0].eventId == 8, "tutorial dialogue fires without deadlock");
    const auto* tutDlg = std::get_if<ScenarioDialogueAction>(&a1[0].payload);
    require(tutDlg && tutDlg->tutorialCommand == "SPELL_SELECTED" && tutDlg->tutorialSpell == 14,
            "tutorial dialogue carries command metadata");
    require(runner.diplomacy().areFriendly("Aeetes", "Cornelius"), "Aeetes still friendly");

    // Discover Aeetes -> Event 1 (dialogue), Event 2 (betrayal -> hostile), Event 3 (shared vision) fire!
    world.actors[1].discovered = true;
    const auto a2 = runner.step(world);
    require(a2.size() == 3, "discovery + betrayal + vision share fired");
    require(runner.diplomacy().areHostile("Aeetes", "Cornelius"), "Aeetes flipped hostile");
    require(runner.diplomacy().canView("Cornelius", "Wandering"), "shared vision applied");
    require(!runner.diplomacy().canView("Wandering", "Cornelius"), "vision share is directional");

    // Pick up Tincal (99) from JewelDepot, kill Brownie on Altar, place heavy Croc (weight 5) on plate,
    // and destroy PotBang.
    world.groundArtefacts.clear();
    world.actors[0].artefacts.push_back(99);
    world.actors[2].status = ScenarioCharacterStatus::deadInBattle;
    ScenarioActorState croc;
    croc.name = "Croc1";
    croc.army = "Cornelius";
    croc.speciesId = 17;
    croc.position = {13, 14, 1};
    croc.weight = 5;
    world.actors.push_back(croc);
    world.changedLocations.insert("potbang");

    const auto a3 = runner.step(world);
    require(a3.size() == 5, "XP+item, death altar flag, heavy trap, change trap, portal all fired");
    require(runner.totalExperiencePoints() == 40, "Tincal XP awarded");
    require(runner.gainedItems().size() == 1 && runner.gainedItems()[0] == 2, "ItemGained=2 recorded");
    require(runner.hasFlag(11), "DeathActivate set flag 11");
    bool checkedTrap = false;
    bool checkedPortal = false;
    for (const auto& act : a3) {
        if (act.eventId == 6) {
            const auto* tr = std::get_if<ScenarioTrapAction>(&act.payload);
            require(tr && tr->triggeringCharacter == "Croc1" &&
                        tr->resolvedTargetLocation == Point{13, 14, 1} && tr->promotion == "LORD",
                    "ACTIVE trap captured triggering Croc1 + promotion");
            checkedTrap = true;
        }
        if (act.eventId == 9) {
            const auto* po = std::get_if<ScenarioPortalAction>(&act.payload);
            require(po && po->rangeFromCharacter == 6 && po->resolvedLocation == Point{10, 10, 1},
                    "portal rangeFromCharacter parsed");
            checkedPortal = true;
        }
    }
    require(checkedTrap && checkedPortal, "trap and portal payloads verified");

    // Verify MNMSCR01 v2 snapshot preserves visionMatrix, gainedItems, itemGained, rangeFromCharacter!
    const auto bytes = runner.exportSnapshot();
    ScenarioRunner cold(script, areas, ScenarioDiplomacyState::fromRegion(reg));
    cold.importSnapshot(bytes);
    require(cold.diplomacy().canView("Cornelius", "Wandering"), "v2 snapshot preserved visionMatrix");
    require(!cold.diplomacy().canView("Wandering", "Cornelius"), "v2 snapshot preserved directional vision");
    require(cold.gainedItems().size() == 1 && cold.gainedItems()[0] == 2, "v2 snapshot preserved gainedItems");
    require(cold.openedPortals().size() == 1 && cold.openedPortals()[0].rangeFromCharacter == 6,
            "v2 snapshot preserved portal rangeFromCharacter");
    require(cold.awardedExperience().size() == 1 && cold.awardedExperience()[0].itemGained == 2,
            "v2 snapshot preserved experience itemGained");
    require(cold.exportSnapshot() == bytes, "v2 snapshot re-encodes byte-identically");
}

void testPe32EvtVmQuirksAndExtendedStatuses() {
    ScenarioScript script;
    // Event 1: COMMAND with PrePause=50 -> must bypass PrePause and fire on tick 1 (0x00566d87)
    {
        ScenarioEvent ev;
        ev.id = 1;
        ev.type = ScenarioEventType::command;
        ev.prePause = 50;
        ev.command.commandCharacter = "Camulos";
        script.events.push_back(ev);
    }
    // Event 2: FLAG clearing flag 5 FIRST then setting flag 5 (SetFlag wins!) + SoundDelay=3
    // (Exact Chaos.exe 0x0046b90b->0x0046b915: tick 1 decrements 3->2, tick 2 2->1, tick 3 1->0)
    {
        ScenarioEvent ev;
        ev.id = 2;
        ev.type = ScenarioEventType::flag;
        ev.soundDelay = 3;
        ev.flag.clearFlag = 5;
        ev.flag.setFlag = 5;
        script.events.push_back(ev);
    }
    // Event 3: FLAG clearing flag 5 and setting flag 59 after Event 2 completes (after SoundDelay=2)
    {
        ScenarioEvent ev;
        ev.id = 3;
        ev.type = ScenarioEventType::flag;
        ev.completeIds = {2};
        ev.flag.clearFlag = 5;
        ev.flag.setFlag = 59;
        script.events.push_back(ev);
    }
    // Event 4: FlagClear=5 + FlagSet=59 + TimeLimit=5 -> fires once Event 3 clears 5 and sets 59
    {
        ScenarioEvent ev;
        ev.id = 4;
        ev.type = ScenarioEventType::none;
        ev.timeElapsed = 2;
        ev.timeLimit = 5;
        ev.conditions.flagClear = 5;
        ev.conditions.flagSet = 59;
        script.events.push_back(ev);
    }
    // Event 5: TimeLimit=2 that cannot satisfy FlagSet=59 until tick 3 -> never fires!
    {
        ScenarioEvent ev;
        ev.id = 5;
        ev.type = ScenarioEventType::none;
        ev.timeLimit = 2;
        ev.conditions.flagSet = 59;
        script.events.push_back(ev);
    }
    // Event 6: Extended PE32 statuses: NOT_ALIVE_IN_BATTLE (absent actor), USED artefact, MAP_ROTATED
    {
        ScenarioEvent ev;
        ev.id = 6;
        ev.type = ScenarioEventType::none;
        ev.conditions.dependentCharacter = "MissingEnemy";
        ev.conditions.dependentCharacterStatus = "NOT_ALIVE_IN_BATTLE";
        ev.conditions.dependentArtefact = 19;
        ev.conditions.dependentArtefactStatus = "USED";
        ev.conditions.interfaceCommand = "MAP_ROTATED";
        script.events.push_back(ev);
    }
    // Event 7: Extended PE32 statuses: DEPLOYED_IN_BATTLE + PICKED_UP artefact
    {
        ScenarioEvent ev;
        ev.id = 7;
        ev.type = ScenarioEventType::none;
        ev.conditions.dependentCharacter = "Cornelius";
        ev.conditions.dependentCharacterStatus = "DEPLOYED_IN_BATTLE";
        ev.conditions.dependentArtefact = 21;
        ev.conditions.dependentArtefactStatus = "PICKED_UP";
        script.events.push_back(ev);
    }

    ScenarioRunner runner(std::move(script));
    // Verify 60-slot flag bounds (0..59 valid, -1 and 60 ignored)
    runner.setFlag(-1, true);
    runner.setFlag(60, true);
    require(!runner.hasFlag(-1) && !runner.hasFlag(60), "out-of-range flags ignored");
    runner.setFlag(5, true);
    require(runner.hasFlag(5), "flag 5 pre-set");

    ScenarioWorldView world;
    ScenarioActorState cornelius;
    cornelius.name = "Cornelius";
    cornelius.army = "Cornelius";
    cornelius.status = ScenarioCharacterStatus::deadInBattle; // Still deployed on battle map
    world.actors.push_back(cornelius);

    // Tick 1: Event 1 (COMMAND) waits for tick % 20 == 0 (0x005651fd..0x0056520d);
    // Event 2 fires (clears 5 then sets 5 -> flag 5 stays true), enters SoundDelay=3->2 wait!
    const auto t1 = runner.step(world);
    bool sawCmd1 = false;
    bool sawFlag2 = false;
    for (const auto& act : t1) {
        if (act.eventId == 1) sawCmd1 = true;
        if (act.eventId == 2) {
            const auto* fp = std::get_if<ScenarioFlagAction>(&act.payload);
            require(fp && fp->clearedFlagId == 5 && fp->setFlagId == 5 && fp->value,
                    "FLAG payload records both ClearFlag and SetFlag");
            sawFlag2 = true;
        }
    }
    require(!sawCmd1, "COMMAND gated on tick % 20 == 0 on tick 1");
    require(sawFlag2 && runner.hasFlag(5), "ClearFlag-before-SetFlag leaves flag 5 set");
    require(!runner.isCompleted(2), "SoundDelay=2 defers Event 2 completion");

    // Tick 2: Event 2 SoundDelay 2 -> 1
    (void)runner.step(world);
    require(!runner.isCompleted(2), "Event 2 still waiting in SoundDelay on tick 2");

    // Tick 3: Event 2 SoundDelay 1 -> 0 in Pass 2 (EventManager::Update 0x00564b47) -> completes!
    // Chained Event 3 (Complete1=2) observes completion on Tick 4 Pass 1 (CheckEvents 0x0046b90b).
    world.usedArtefacts.insert(19);
    world.pickedUpArtefacts.insert(21);
    world.observedInterfaceCommands.insert("MAP_ROTATED");
    (void)runner.step(world);
    require(runner.isCompleted(2), "Event 2 completed after SoundDelay=3 on tick 3");
    require(!runner.isCompleted(3), "Event 3 waits until tick 4 Pass 1 after tick 3 Pass 2 completion");
    require(runner.isCompleted(6), "Event 6 passed NOT_ALIVE_IN_BATTLE (absent), USED, MAP_ROTATED");
    require(runner.isCompleted(7), "Event 7 passed DEPLOYED_IN_BATTLE + PICKED_UP");

    // Tick 4: Event 3 fires (clears 5, sets 59)! Event 4 fires! Event 5 blocked by TimeLimit=2!
    (void)runner.step(world);
    require(runner.isCompleted(3) && !runner.hasFlag(5) && runner.hasFlag(59),
            "Event 3 cleared flag 5 and set flag 59");
    require(runner.isCompleted(4), "Event 4 passed FlagClear=5, FlagSet=59, TimeLimit=5");
    require(!runner.isCompleted(5), "Event 5 blocked by TimeLimit=2 on tick 4");

    // Ticks 5..19: Event 1 (COMMAND) waits for tick 20; on tick 20 it fires immediately,
    // bypassing PrePause=50 (Chaos.exe 0x00566d87)!
    for (int t = 5; t <= 19; ++t) {
        (void)runner.step(world);
        require(!runner.isCompleted(1), "COMMAND still gated before tick 20");
    }
    const auto t20 = runner.step(world);
    for (const auto& act : t20) {
        if (act.eventId == 1) sawCmd1 = true;
    }
    require(sawCmd1 && runner.isCompleted(1), "COMMAND bypassed PrePause=50 on tick 20");
}

void testPe32PostLoadInit0x5606f0() {
    ScenarioScript script;
    // Event 1: DEPLOYMENT with Temporary=True + KeyCharacter=True + DeployNextToCharacter
    {
        ScenarioEvent ev;
        ev.id = 1;
        ev.type = ScenarioEventType::deployment;
        ev.deployment.deployedCharacter = "AllyHero";
        ev.deployment.deployNextToCharacter = "Cornelius";
        ev.deployment.temporary = true;
        ev.deployment.keyCharacter = true;
        script.events.push_back(ev);
    }
    // Event 2: COMMAND referencing CommandCharacter, DestinationCharacter, TargetCharacter,
    // plus DependentCharacter and RangeCharacter
    {
        ScenarioEvent ev;
        ev.id = 2;
        ev.type = ScenarioEventType::command;
        ev.conditions.dependentCharacter = "DepNpc";
        ev.conditions.rangeCharacter = "RangeNpc";
        ev.command.commandCharacter = "AllyHero";
        ev.command.destinationCharacter = "DestNpc";
        ev.command.targetCharacter = "TargetNpc";
        script.events.push_back(ev);
    }
    // Event 3: TRAP with ChangedLocation + DIALOGUE TutorialCommand on Event 4
    {
        ScenarioEvent ev;
        ev.id = 3;
        ev.type = ScenarioEventType::trap;
        ev.trap.change = true;
        ev.trap.changedLocation = "BridgeWall";
        script.events.push_back(ev);
    }
    {
        ScenarioEvent ev;
        ev.id = 4;
        ev.type = ScenarioEventType::dialogue;
        ev.dialogue.speakingCharacter = "Hermes";
        ev.conditions.tutorialCommand = "MOVEMENT_ORDER";
        script.events.push_back(ev);
    }

    ScenarioDiplomacyState dip;
    dip.addArmy("Cornelius", 0);
    dip.addArmy("Allies", 2);
    dip.setRelation("Cornelius", "Allies", assets::ArmyRelation::friendly, true);

    ScenarioRunner runner(script, {}, dip);
    for (const char* expected :
         {"DepNpc", "RangeNpc", "AllyHero", "Cornelius", "DestNpc", "TargetNpc", "Hermes"}) {
        require(runner.isScriptRosterCharacter(expected),
                "0x005606f0 6-slot scan must register all script character references");
    }
    require(runner.isTemporaryCharacter("AllyHero") && !runner.isTemporaryCharacter("DestNpc"),
            "0x005606f0 Temporary flag must propagate from DEPLOYMENT event");
    require(runner.hasPendingCommandForCharacter("AllyHero") &&
                !runner.hasPendingCommandForCharacter("DestNpc"),
            "0x00564a40 must detect uncompleted COMMAND targeting AllyHero");
    require(runner.hasTutorialWatch(),
            "0x00560b34 must enable tutorial watch for DIALOGUE TutorialCommand");
    const auto changedLocs = runner.changedLocationNames();
    require(changedLocs.size() == 1u && changedLocs[0] == "BridgeWall",
            "0x0056094c must list ChangedLocation areas");
    const auto keyChars = runner.keyDeploymentCharacters();
    require(keyChars.size() == 1u && keyChars[0] == "AllyHero",
            "0x00560d20 must identify DEPLOYMENT KeyCharacter entries");

    require(!runner.diplomacy().isAllianceLocked("Cornelius", "Allies"),
            "alliance lock defaults false");
    runner.lockArmyAlliance("Allies", "Cornelius", true);
    require(runner.diplomacy().isAllianceLocked("Cornelius", "Allies") &&
                runner.diplomacy().isAllianceLocked("Allies", "Cornelius"),
            "0x00465650 alliance lock must be symmetric");
}

void testGroup1Pe32LocationCenterInterfaceCommandAndExitGate() {
    // 1. 0x0056ba90 toroidal wrapped area + floor z0
    {
        ScenarioAreaIndex idx;
        idx.setMapDimensions(80, 80);
        idx.addWrappedArea("SeamGate", {78, 76, 3}, {2, 6, 9});
        const auto c = idx.centerOf("SeamGate");
        require(c && c->x == 0 && c->y == 1 && c->z == 3,
                "0x0056ba90 centerOf must wrap seam-crossing XY and return floor z0");
        require(idx.contains("SeamGate", {79, 77, 5}, true),
                "wrapped box contains high-side seam point");
        require(idx.contains("SeamGate", {1, 4, 8}, true),
                "wrapped box contains low-side seam point");
        require(!idx.contains("SeamGate", {40, 40, 5}, true),
                "wrapped box excludes interior non-seam point");
    }

    // 2. 0x0056c060 headless tutorial dialogue auto-dismiss + transient InterfaceCommand dispatch
    {
        ScenarioScript script;
        // Event 1: Tutorial DIALOGUE waiting for SPELL_SELECTED(14)
        {
            ScenarioEvent ev;
            ev.id = 1;
            ev.type = ScenarioEventType::dialogue;
            ev.dialogue.speakingCharacter = "Hermes";
            ev.dialogue.speech = "Select Summon Brownie.";
            ev.conditions.tutorialCommand = "SPELL_SELECTED";
            ev.conditions.tutorialSpell = 14;
            ev.conditions.tutorialSelected = 99; // Ignored for SPELL_SELECTED per 0x0056c188!
            script.events.push_back(ev);
        }
        // Event 2: NULL event gated by InterfaceCommand=CREATURE_SELECTED, CreatureSelected=14
        {
            ScenarioEvent ev;
            ev.id = 2;
            ev.type = ScenarioEventType::none;
            ev.completeIds = {1};
            ev.conditions.interfaceCommand = "CREATURE_SELECTED";
            ev.conditions.creatureSelected = 14;
            script.events.push_back(ev);
        }
        // Event 3: NULL event gated by InterfaceCommand=ROOF_REMOVAL (ignores args)
        {
            ScenarioEvent ev;
            ev.id = 3;
            ev.type = ScenarioEventType::none;
            ev.completeIds = {2};
            ev.conditions.interfaceCommand = "ROOF_REMOVAL";
            script.events.push_back(ev);
        }

        ScenarioRunnerConfig cfg;
        cfg.autoCompleteDialogue = false;
        ScenarioRunner runner(script, {}, {}, cfg);
        require(runner.hasTutorialWatch(), "tutorial watch active initially");

        // Step 1: opens tutorial dialogue Event 1
        const auto a1 = runner.step({});
        require(a1.size() == 1u && a1[0].eventId == 1u && runner.pendingDialogueEventId() == 1u,
                "Event 1 dialogue should pause awaiting tutorial command");

        // Wrong spell (71) must NOT dismiss Event 1
        const auto badSpell = runner.handleInterfaceCommand("SPELL_SELECTED", 71, 0, {});
        require(!badSpell.dismissedDialogueEventId.has_value() && runner.pendingDialogueEventId() == 1u,
                "wrong spell must not dismiss SPELL_SELECTED(14) tutorial dialogue");

        // Right spell (14) MUST dismiss Event 1 even though creatureType != 99 (0x0056c188)
        const auto goodSpell = runner.handleInterfaceCommand("SPELL_SELECTED", 14, 0, {});
        require(goodSpell.dismissedDialogueEventId == 1u &&
                    !runner.pendingDialogueEventId().has_value() &&
                    runner.isCompleted(1),
                "0x0056c060 must dismiss matching SPELL_SELECTED(14) dialogue");

        // Dispatch ROOF_REMOVAL BEFORE Event 2 completes -> must NOT stick into later ticks!
        const auto earlyRoof = runner.handleInterfaceCommand("ROOF_REMOVAL", std::nullopt, std::nullopt, {});
        require(earlyRoof.triggeredActions.empty() && !runner.isCompleted(3),
                "ROOF_REMOVAL before Complete1=2 must not fire Event 3");

        // Wrong creature (10) must not fire Event 2; right creature (14) fires Event 2 immediately
        const auto badUnit = runner.handleInterfaceCommand("CREATURE_SELECTED", std::nullopt, 10, {});
        require(badUnit.triggeredActions.empty() && !runner.isCompleted(2),
                "wrong creature must not fire CREATURE_SELECTED(14)");
        const auto goodUnit = runner.handleInterfaceCommand("CREATURE_SELECTED", std::nullopt, 14, {});
        require(goodUnit.triggeredActions.size() == 1u &&
                    goodUnit.triggeredActions[0].eventId == 2u && runner.isCompleted(2),
                "matching CREATURE_SELECTED(14) must transiently fire Event 2");

        // Step normal tick: earlier ROOF_REMOVAL was transient so Event 3 must still NOT fire!
        const auto afterStep = runner.step({});
        require(afterStep.empty() && !runner.isCompleted(3) && runner.hasTutorialWatch(),
                "transient ROOF_REMOVAL must not stick across ticks");

        // Fresh ROOF_REMOVAL now fires Event 3 and clears hasTutorialWatch_ (0x0056c125)
        const auto goodRoof = runner.handleInterfaceCommand("ROOF_REMOVAL", std::nullopt, std::nullopt, {});
        require(goodRoof.triggeredActions.size() == 1u &&
                    goodRoof.triggeredActions[0].eventId == 3u && runner.isCompleted(3) &&
                    !runner.hasTutorialWatch(),
                "ROOF_REMOVAL fires Event 3 and clears hasTutorialWatch_");
    }

    // 3. 0x0056c7a0 ScriptManager::CheckCorneliusExit defeat gate
    {
        ScenarioScript script;
        // Event 10: rescue Lucan prerequisite
        {
            ScenarioEvent ev;
            ev.id = 10;
            ev.type = ScenarioEventType::none;
            ev.conditions.flagSet = 5;
            script.events.push_back(ev);
        }
        // Event 11: collect Fleece prerequisite
        {
            ScenarioEvent ev;
            ev.id = 11;
            ev.type = ScenarioEventType::none;
            ev.conditions.flagSet = 6;
            script.events.push_back(ev);
        }
        // Event 125: Cornelius exit gate 1 (Incomplete1=10 -> "Lucan was not freed.")
        {
            ScenarioEvent ev;
            ev.id = 125;
            ev.type = ScenarioEventType::dialogue;
            ev.incompleteIds = {10};
            ev.conditions.dependentCharacter = "Cornelius";
            ev.conditions.dependentCharacterStatus = "EXITED_FROM_BATTLE";
            ev.dialogue.speakingCharacter = "Cornelius";
            ev.dialogue.speakerStatus = "EXITED_FROM_BATTLE";
            ev.dialogue.speech = "Lucan was not freed.";
            script.events.push_back(ev);
        }
        // Event 136: Cornelius exit gate 2 (Incomplete1=11 -> "Did not collect Fleece.")
        {
            ScenarioEvent ev;
            ev.id = 136;
            ev.type = ScenarioEventType::dialogue;
            ev.incompleteIds = {11};
            ev.conditions.dependentCharacter = "Cornelius";
            ev.conditions.dependentCharacterStatus = "EXITED_FROM_BATTLE";
            ev.dialogue.speakingCharacter = "Cornelius";
            ev.dialogue.speakerStatus = "EXITED_FROM_BATTLE";
            ev.dialogue.speech = "Did not collect Fleece.";
            script.events.push_back(ev);
        }

        ScenarioWorldView exitedWorld;
        ScenarioActorState corn;
        corn.name = "Cornelius";
        corn.army = "Cornelius";
        corn.status = ScenarioCharacterStatus::exitedFromBattle;
        exitedWorld.actors.push_back(corn);

        // Case A: neither objective done -> BOTH exit gates trigger, speeches concatenated, both marked completed
        {
            ScenarioRunner runner(script);
            const auto gate = runner.evaluatePlayerExitGate(exitedWorld, "Cornelius");
            require(!gate.canExit, "unsatisfied exit gates must block victory");
            require(gate.triggeredEventIds.size() == 2u && gate.consumedEventIds.size() == 2u,
                    "both exit gate events triggered and consumed");
            require(gate.defeatReason == "Lucan was not freed. Did not collect Fleece. ",
                    "0x0056c8a0..0x0056c8f7 concatenates Speech + space in event order");
            require(runner.isCompleted(125) && runner.isCompleted(136),
                    "0x0056c8f9 marks exit-gate events COMPLETED (state=2)");
        }

        // Case B: both objectives completed -> exit allowed, both gate events still marked completed
        {
            ScenarioRunner runner(script);
            runner.setFlag(5, true);
            runner.setFlag(6, true);
            (void)runner.step({});
            require(runner.isCompleted(10) && runner.isCompleted(11), "prerequisites completed");
            const auto gate = runner.evaluatePlayerExitGate(exitedWorld, "Cornelius");
            require(gate.canExit && gate.triggeredEventIds.empty() && gate.consumedEventIds.size() == 2u,
                    "satisfied prerequisites allow portal victory and mark gate events completed");
            require(runner.isCompleted(125) && runner.isCompleted(136),
                    "non-triggered gate events are still marked COMPLETED (0x0056c8f9)");
        }
    }
}

void testGroup2Pe32EvtVmWiring100b() {
    // 1. 0x0056bea0 ArmyHasSpellCount wired into PossessingArmy + ArtefactNumber
    {
        ScenarioScript script;
        ScenarioEvent ev;
        ev.id = 10;
        ev.type = ScenarioEventType::none;
        ev.conditions.dependentArtefact = 26;
        ev.conditions.artefactStatus = "POSSESSED";
        ev.conditions.possessingArmy = "Cornelius";
        ev.command.artefactNumber = 2; // requires >= 2 active slots across alive army members
        script.events.push_back(ev);

        ScenarioRunner runner(script);
        ScenarioWorldView world;
        ScenarioActorState w1;
        w1.name = "Cornelius";
        w1.army = "Cornelius";
        w1.status = ScenarioCharacterStatus::aliveInBattle;
        w1.health = 100;
        w1.artefacts = {26};

        ScenarioActorState deadAlly;
        deadAlly.name = "FallenHero";
        deadAlly.army = "Cornelius";
        deadAlly.status = ScenarioCharacterStatus::deadInBattle;
        deadAlly.health = 0;
        deadAlly.artefacts = {26}; // dead actor must NOT count toward 0x0056bea0!

        world.actors = {w1, deadAlly};
        (void)runner.step(world);
        require(!runner.isCompleted(10),
                "0x0056bea0 must ignore dead army member so count=1 < ArtefactNumber=2");

        // Second living member in same army brings total to 2 -> fires!
        ScenarioActorState aliveAlly;
        aliveAlly.name = "AllyHero";
        aliveAlly.army = "Cornelius";
        aliveAlly.status = ScenarioCharacterStatus::aliveInBattle;
        aliveAlly.health = 80;
        aliveAlly.artefacts = {26};
        world.actors.push_back(aliveAlly);
        (void)runner.step(world);
        require(runner.isCompleted(10),
                "0x0056bea0 must sum matching slots across alive PossessingArmy members");
    }

    // 2. 0x0056c1b0 IsInterfaceCommandRestricted + 0x00568100 ProcessTriggerType10
    {
        ScenarioScript script;
        // Event 1: Active tutorial dialogue requiring SPELL_CAST(14)
        {
            ScenarioEvent ev;
            ev.id = 1;
            ev.type = ScenarioEventType::dialogue;
            ev.dialogue.speakingCharacter = "Hermes";
            ev.dialogue.speech = "Cast Summon Brownie.";
            ev.conditions.tutorialCommand = "SPELL_CAST";
            ev.conditions.tutorialSpell = 14;
            script.events.push_back(ev);
        }
        // Event 2: Chained follow-up dialogue (Complete1=1, PrePause=0)
        {
            ScenarioEvent ev;
            ev.id = 2;
            ev.type = ScenarioEventType::dialogue;
            ev.completeIds = {1};
            ev.dialogue.speakingCharacter = "Hermes";
            ev.dialogue.speech = "Well done!";
            script.events.push_back(ev);
        }
        // Event 3: Second chained dialogue (Complete1=2, PrePause=0)
        {
            ScenarioEvent ev;
            ev.id = 3;
            ev.type = ScenarioEventType::dialogue;
            ev.completeIds = {2};
            ev.dialogue.speakingCharacter = "Hermes";
            ev.dialogue.speech = "Onward!";
            script.events.push_back(ev);
        }

        ScenarioRunnerConfig cfg;
        cfg.autoCompleteDialogue = false;

        // Normal chain mode (skipDialogueChain == false)
        {
            ScenarioRunner runner(script, {}, {}, cfg);
            require(!runner.isInterfaceCommandRestricted("SPELL_CAST", 71, -1),
                    "no active tutorial dialogue yet -> not restricted");
            const auto a1 = runner.step({});
            require(a1.size() == 1u && runner.pendingDialogueEventId() == 1u,
                    "Event 1 dialogue paused");
            require(!runner.isInterfaceCommandRestricted("SPELL_CAST", 14, -1),
                    "0x0056c1b0 allows matching SPELL_CAST(14)");
            require(runner.isInterfaceCommandRestricted("SPELL_CAST", 71, -1),
                    "0x0056c1b0 restricts wrong spell 71");
            require(runner.isInterfaceCommandRestricted("MOVEMENT_ORDER", -1, 14),
                    "0x0056c1b0 restricts wrong command kind");

            require(runner.acknowledgeDialogue(1), "ack Event 1");
            const auto chain = runner.processDialogueChain({}, false);
            require(chain.keepDialogueBoxOpen && chain.chainedActions.size() == 1u &&
                        chain.chainedActions[0].eventId == 2u &&
                        runner.pendingDialogueEventId() == 2u,
                    "0x00568100 normal mode immediately chains Event 2 and keeps box open");
        }

        // Skip-chain mode (skipDialogueChain == true) drains Event 2 -> Event 3 via restart
        {
            ScenarioRunner runner(script, {}, {}, cfg);
            (void)runner.step({});
            require(runner.acknowledgeDialogue(1), "ack Event 1");
            const auto skip = runner.processDialogueChain({}, true);
            require(!skip.keepDialogueBoxOpen && skip.skippedEventIds.size() == 2u &&
                        skip.skippedEventIds[0] == 2u && skip.skippedEventIds[1] == 3u &&
                        runner.isCompleted(2) && runner.isCompleted(3),
                    "0x00568100 skip mode drains chained zero-PrePause dialogues and closes box");
        }
    }
}

void testSlice1bEvtSwitchesAndArtefactTriggers() {
    // 1. DEPLOYED_IN_BATTLE (6) accepts EXITED_FROM_BATTLE (4), strict ALIVE_IN_CAMPAIGN (3),
    //    SpeakerStatus (0x00566c30) Hermes case-1-only bypass & non-roster pass,
    //    EXISTS ground-only >= ArtefactNumber, and edge-triggered handleArtefactEvent (classes 6/7).
    ScenarioScript script;
    {
        ScenarioEvent ev;
        ev.id = 1;
        ev.type = ScenarioEventType::flag;
        ev.conditions.dependentCharacter = "Ariadne";
        ev.conditions.dependentCharacterStatus = "DEPLOYED_IN_BATTLE";
        ev.flag.setFlag = 40;
        script.events.push_back(ev);
    }
    {
        ScenarioEvent ev;
        ev.id = 2;
        ev.type = ScenarioEventType::dialogue;
        ev.dialogue.speakingCharacter = "Hermes";
        ev.dialogue.speakerStatus = "DEAD_IN_BATTLE";
        ev.dialogue.speech = "Should not fire while Hermes is alive";
        script.events.push_back(ev);
    }
    {
        ScenarioEvent ev;
        ev.id = 3;
        ev.type = ScenarioEventType::flag;
        ev.conditions.dependentArtefact = 25;
        ev.conditions.artefactStatus = "EXISTS";
        ev.command.artefactNumber = 2;
        ev.flag.setFlag = 41;
        script.events.push_back(ev);
    }
    {
        ScenarioEvent ev;
        ev.id = 4;
        ev.type = ScenarioEventType::flag;
        ev.conditions.dependentArtefact = 30;
        ev.conditions.artefactStatus = "USED";
        ev.conditions.possessingArmy = "Cornelius";
        ev.command.artefactNumber = 2;
        ev.flag.setFlag = 42;
        script.events.push_back(ev);
    }

    ScenarioRunner runner(script);
    ScenarioWorldView world;
    ScenarioActorState ariadne;
    ariadne.name = "Ariadne";
    ariadne.army = "Cornelius";
    ariadne.status = ScenarioCharacterStatus::exitedFromBattle;
    ScenarioActorState hermes;
    hermes.name = "Hermes";
    hermes.army = "Cornelius";
    hermes.status = ScenarioCharacterStatus::aliveInBattle;
    world.actors = {ariadne, hermes};
    world.groundArtefacts = {{25, {1, 1, 1}}};

    (void)runner.step(world);
    require(runner.hasFlag(40),
            "0x005657cc DEPLOYED_IN_BATTLE must accept EXITED_FROM_BATTLE");
    require(!runner.isCompleted(2),
            "0x00566c86 Hermes must NOT bypass SpeakerStatus=DEAD_IN_BATTLE");
    require(!runner.hasFlag(41),
            "0x00565f56 EXISTS must require ground count >= ArtefactNumber (1 < 2)");

    world.groundArtefacts.push_back({25, {2, 2, 1}});
    (void)runner.step(world);
    require(runner.hasFlag(41),
            "0x00565f56 EXISTS passes once 2 ground copies exist");

    // 0x00564feb class 7 (USED) with ArtefactNumber=2 requires 2 matching army uses
    const auto uWrongArmy = runner.handleArtefactEvent(
        simulation::Pe32EvtTriggerClass::ArtefactUsed, 30, "EnemyArmy", world);
    require(uWrongArmy.empty() && !runner.hasFlag(42),
            "0x00564feb ignores non-matching PossessingArmy");
    const auto u1 = runner.handleArtefactEvent(
        simulation::Pe32EvtTriggerClass::ArtefactUsed, 30, "Cornelius", world);
    require(u1.empty() && !runner.hasFlag(42),
            "0x0056603d counter 1 < ArtefactNumber 2 does not fire yet");
    const auto u2 = runner.handleArtefactEvent(
        simulation::Pe32EvtTriggerClass::ArtefactUsed, 30, "Cornelius", world);
    require(u2.size() == 1u && runner.hasFlag(42),
            "0x0056603d second matching use reaches ArtefactNumber 2 and fires");
}

void testSymmetricArmyDiplomacyLoad0x466044() {
    // Exact Chaos.exe 0x00466044..0x004660eb (Celtic R3 Cornelius/Twigkindle pattern):
    // Army_1 (Cornelius) declares F toward Army_3 (Twigkindle), then Army_3 (Twigkindle)
    // declares E toward Army_1 (Cornelius). Symmetric row-order overwrites BOTH [0][2] and [2][0] to E.
    assets::RealmScenarioRegion region{};
    {
        auto& a1 = region.armies.emplace_back();
        a1.name = "Cornelius";
        a1.controlCode = 0;
        a1.relations = {assets::ArmyRelation::friendly, assets::ArmyRelation::enemy,
                        assets::ArmyRelation::friendly};
        auto& a2 = region.armies.emplace_back();
        a2.name = "Wandering";
        a2.controlCode = 0;
        a2.relations = {assets::ArmyRelation::enemy, assets::ArmyRelation::friendly,
                        assets::ArmyRelation::enemy};
        auto& a3 = region.armies.emplace_back();
        a3.name = "Twigkindle";
        a3.controlCode = 0;
        a3.relations = {assets::ArmyRelation::enemy, assets::ArmyRelation::enemy,
                        assets::ArmyRelation::friendly};
    }

    const auto dip = ScenarioDiplomacyState::fromRegion(region);
    require(dip.relation("Cornelius", "Twigkindle") == assets::ArmyRelation::enemy,
            "0x00466044 later row E must overwrite earlier row F symmetrically (Cornelius->Twigkindle)");
    require(dip.relation("Twigkindle", "Cornelius") == assets::ArmyRelation::enemy,
            "0x00466044 Twigkindle->Cornelius must remain E");
}

void testEvtTrapsDiplomacyDiffParityFixes() {
    // 1. Two-pass CheckEvents -> EventManager::Update PrePause/PostPause cadence (0x0046b90b/0x0046b915):
    //    PrePause=3 arms in Pass 1 and decrements in Pass 2 on the same tick, firing at t+2 (3 total ticks
    //    inclusive of arming tick); PostPause=2 holds active across 2 ticks before resetting.
    {
        ScenarioScript script;
        ScenarioEvent ev;
        ev.id = 1;
        ev.type = ScenarioEventType::flag;
        ev.numberOfActions = 2;
        ev.prePause = 3;
        ev.postPause = 2;
        ev.flag.setFlag = 45;
        script.events.push_back(ev);

        ScenarioRunner runner(script);
        require(runner.step({}).empty() && runner.snapshot().slots.at(0).prePauseRemaining == 2,
                "tick 1 Pass 1 arms PrePause=3 and Pass 2 decrements to 2");
        require(runner.step({}).empty() && runner.snapshot().slots.at(0).prePauseRemaining == 1,
                "tick 2 Pass 2 decrements PrePause to 1");
        const auto a3 = runner.step({});
        require(a3.size() == 1u && a3[0].eventId == 1u && runner.hasFlag(45) &&
                    runner.snapshot().slots.at(0).postPauseRemaining == 2,
                "tick 3 Pass 2 reaches 0 and fires immediately with full PostPause=2");
        require(runner.step({}).empty() && runner.snapshot().slots.at(0).postPauseRemaining == 1,
                "tick 4 Pass 2 decrements PostPause to 1");
        require(runner.step({}).empty() && runner.snapshot().slots.at(0).postPauseRemaining == 0 &&
                    !runner.isCompleted(1),
                "tick 5 Pass 2 finishes PostPause and returns repeatable event to Idle");
    }

    // 2. DEPLOYMENT named character dead/exited gate (Chaos.exe 0x00566af0..0x00566b50):
    //    A DEPLOYMENT event with DeployedCharacter cannot fire once that character is
    //    DEAD_IN_BATTLE or EXITED_FROM_BATTLE unless DependentCharacter == DeployedCharacter
    //    and DependentCharacterStatus == DEAD_IN_BATTLE.
    {
        ScenarioScript script;
        {
            ScenarioEvent ev;
            ev.id = 1;
            ev.type = ScenarioEventType::deployment;
            ev.deployment.deployedCharacter = "WaveBrownie";
            ev.deployment.deployedArmy = "Camulos";
            script.events.push_back(ev);
        }
        {
            ScenarioEvent ev;
            ev.id = 2;
            ev.type = ScenarioEventType::deployment;
            ev.conditions.dependentCharacter = "WaveBrownie";
            ev.conditions.dependentCharacterStatus = "DEAD_IN_BATTLE";
            ev.deployment.deployedCharacter = "WaveBrownie";
            ev.deployment.deployedArmy = "Camulos";
            script.events.push_back(ev);
        }

        ScenarioRunner runner(script);
        ScenarioWorldView world;
        ScenarioActorState wb;
        wb.name = "WaveBrownie";
        wb.army = "Camulos";
        wb.status = ScenarioCharacterStatus::deadInBattle;
        world.actors.push_back(wb);

        const auto acts = runner.step(world);
        require(!runner.isCompleted(1),
                "0x00566af0 must block DEPLOYMENT when DeployedCharacter is DEAD_IN_BATTLE");
        require(acts.size() == 1u && acts[0].eventId == 2u && runner.isCompleted(2),
                "0x00566b30 must allow explicit dead-character redeploy when DependentCharacterStatus=DEAD_IN_BATTLE");
    }

    // 3. Deferred COMMAND lifecycle (activeCommand + hasActiveCommandEventForCharacter +
    //    snapshot v3 round-trip + chained PrePause COMMAND arming via pollBrainCommandEvents):
    {
        ScenarioScript script;
        {
            ScenarioEvent ev;
            ev.id = 5;
            ev.type = ScenarioEventType::command;
            ev.timeElapsed = 20;
            ev.command.commandCharacter = "CmdTroll";
            ev.command.destinationType = "CHARACTER";
            ev.command.destinationCharacter = "Cornelius";
            script.events.push_back(ev);
        }
        {
            ScenarioEvent ev;
            ev.id = 6;
            ev.type = ScenarioEventType::command;
            ev.completeIds = {5};
            ev.prePause = 30;
            ev.command.commandCharacter = "CmdTroll";
            ev.command.destinationType = "LOCATION";
            ev.command.destinationLocation = "Home";
            script.events.push_back(ev);
        }

        ScenarioRunnerConfig cfg;
        cfg.deferCommandCompletion = true;
        ScenarioRunner runner(script, {}, {}, cfg);
        for (int t = 1; t <= 19; ++t)
            (void)runner.step({});
        require(!runner.hasActiveCommandEventForCharacter("CmdTroll"),
                "no active COMMAND before tick 20");

        const auto pre20 = runner.pollBrainCommandEvents(
            {}, [](std::string_view) { return true; });
        require(pre20.size() == 1u && pre20[0].eventId == 5u &&
                    !runner.isCompleted(5) && runner.snapshot().slots.at(0).activeCommand &&
                    runner.hasActiveCommandEventForCharacter("CmdTroll"),
                "tick 20 pollBrainCommandEvents fires finite zero-PrePause COMMAND into activeCommand");

        // Snapshot v3 round-trip preserves activeCommand state.
        const auto snap = runner.snapshot();
        const auto wire = encodeScenarioRunnerSnapshot(snap);
        const auto decoded = decodeScenarioRunnerSnapshot(wire);
        ScenarioRunner restored(script, {}, {}, cfg);
        restored.restore(decoded);
        require(restored.snapshot().slots.at(0).activeCommand && !restored.isCompleted(5) &&
                    restored.hasActiveCommandEventForCharacter("CmdTroll"),
                "ScenarioRunner snapshot v3 wire round-trip must preserve activeCommand");

        (void)restored.step({}); // tick 20
        require(restored.completeActiveCommand(5) && restored.isCompleted(5) &&
                    !restored.hasActiveCommandEventForCharacter("CmdTroll"),
                "completeActiveCommand must complete deferred COMMAND");

        // Tick 21 (non-multiple of 20): chained PrePause COMMAND arms immediately via Brain 0
        // triggerClass=4 and consumes its first TaskKind5::Update decrement (30 -> 29, 0x004417a6).
        const auto pre21 = restored.pollBrainCommandEvents(
            {}, [](std::string_view) { return false; });
        require(pre21.empty() && restored.snapshot().slots.at(1).prePauseRemaining == 29 &&
                    restored.hasActiveCommandEventForCharacter("CmdTroll"),
                "chained PrePause COMMAND must arm on tick 21 and activate strategyGuard");

        // Exact Chaos.exe 0x005234da: a repeating COMMAND in PostPause has ev->state == 0
        // and must NOT keep hasActiveCommandEventForCharacter / strategyGuard active.
        {
            ScenarioScript postScript;
            ScenarioEvent rep;
            rep.id = 7;
            rep.type = ScenarioEventType::command;
            rep.numberOfActions = -1;
            rep.postPause = 100;
            rep.command.commandCharacter = "Pellinore";
            rep.command.destinationType = "CHARACTER";
            rep.command.destinationCharacter = "Unicorn";
            postScript.events.push_back(rep);

            ScenarioRunner repRunner(postScript, {}, {}, cfg);
            (void)repRunner.step({});
            const auto fired = repRunner.pollBrainCommandEvents(
                {}, [](std::string_view) { return true; });
            require(fired.size() == 1u &&
                        repRunner.hasActiveCommandEventForCharacter("Pellinore"),
                    "active repeating COMMAND must set strategyGuard while state == 1");
            require(repRunner.completeActiveCommand(7) &&
                        repRunner.snapshot().slots.at(0).postPauseRemaining == 100 &&
                        !repRunner.hasActiveCommandEventForCharacter("Pellinore"),
                    "completed repeating COMMAND in PostPause (state == 0) must clear strategyGuard");
        }
    }

    // 5. Dim-2 37-region EVT fixes:
    //    (a) resetOrphanActiveCommands resets state 1->0 without completing/decrementing;
    //    (b) finite zero-PrePause COMMAND dispatches on non-%20 ticks via Brain triggerClass=4;
    //    (c) advanceAutoDismissDialogues completes 2-tick SpeechBox + chained zero-PrePause
    //        dialogue before pollBrainCommandEvents without double-decrementing in step();
    //    (d) repeatable DEPLOYMENT is blocked when DeployedCharacter is already aliveInBattle.
    {
        assets::ScenarioScript script;

        assets::ScenarioEvent dlg1;
        dlg1.id = 2;
        dlg1.type = assets::ScenarioEventType::dialogue;
        dlg1.numberOfActions = 1;
        dlg1.timeElapsed = 3;
        dlg1.dialogue.speakerName = "Cornelius";
        dlg1.dialogue.speech = "First line.";
        script.events.push_back(dlg1);

        assets::ScenarioEvent dlg2;
        dlg2.id = 3;
        dlg2.type = assets::ScenarioEventType::dialogue;
        dlg2.numberOfActions = 1;
        dlg2.completeIds = {2};
        dlg2.dialogue.speakerName = "Cornelius";
        dlg2.dialogue.speech = "Chained zero-prepause line.";
        script.events.push_back(dlg2);

        assets::ScenarioEvent cmd;
        cmd.id = 4;
        cmd.type = assets::ScenarioEventType::command;
        cmd.numberOfActions = 1;
        cmd.completeIds = {3};
        cmd.command.commandCharacter = "Ariadne";
        cmd.command.destinationType = "LOCATION";
        cmd.command.destinationLocation = "Balcony";
        script.events.push_back(cmd);

        assets::ScenarioEvent dep;
        dep.id = 65;
        dep.type = assets::ScenarioEventType::deployment;
        dep.numberOfActions = -1;
        dep.deployment.deployedCharacter = "Hunter 1";
        dep.deployment.creatureType = 16;
        script.events.push_back(dep);

        ScenarioRunnerConfig cfg;
        cfg.deferCommandCompletion = true;
        cfg.autoCompleteDialogue = true;
        cfg.autoDialogueDismissDelayTicks = 2u;
        ScenarioRunner runner(script, {}, {}, cfg);

        ScenarioWorldView world;
        ScenarioActorState hunter;
        hunter.name = "Hunter 1";
        hunter.army = "Wandering";
        hunter.status = ScenarioCharacterStatus::aliveInBattle;
        world.actors.push_back(hunter);

        // Tick 1..3: repeatable DEPLOYMENT for already-alive Hunter 1 must NOT fire.
        for (int t = 1; t <= 3; ++t) {
            (void)runner.advanceAutoDismissDialogues(world);
            const auto acts = runner.step(world);
            for (const auto& a : acts) {
                require(a.eventId != 65u,
                        "repeatable DEPLOYMENT must not re-fire while character is already aliveInBattle");
            }
        }
        // Tick 3 fired dlg1 (dialogueDismissRemaining == 2, not yet completed).
        require(!runner.isCompleted(2) && runner.snapshot().slots.at(0).dialogueDismissRemaining == 2,
                "dlg1 must enter 2-tick SpeechBox auto-dismiss on tick 3");

        // Tick 4: advanceAutoDismissDialogues decrements 2 -> 1; step() must NOT double-decrement!
        const auto pre4 = runner.advanceAutoDismissDialogues(world);
        require(pre4.empty() && !runner.isCompleted(2) &&
                    runner.snapshot().slots.at(0).dialogueDismissRemaining == 1,
                "tick 4 advanceAutoDismissDialogues decrements 2 -> 1");
        (void)runner.step(world);
        require(!runner.isCompleted(2) &&
                    runner.snapshot().slots.at(0).dialogueDismissRemaining == 1,
                "tick 4 step() must not double-decrement dialogueDismissRemaining");

        // Tick 5 (non-multiple of 20!): dlg1 completes, chained dlg2 completes immediately,
        // and finite zero-PrePause COMMAND event 4 fires immediately in pollBrainCommandEvents!
        const auto pre5 = runner.advanceAutoDismissDialogues(world);
        require(runner.isCompleted(2) && runner.isCompleted(3) &&
                    pre5.size() == 1u && pre5[0].eventId == 3u,
                "tick 5 advanceAutoDismissDialogues must complete dlg1 and chained dlg2");
        const auto brain5 = runner.pollBrainCommandEvents(
            world, [](std::string_view) { return true; });
        require(brain5.size() == 1u && brain5[0].eventId == 4u &&
                    runner.snapshot().slots.at(2).activeCommand && !runner.isCompleted(4),
                "finite zero-PrePause COMMAND must fire on tick 5 without % 20 gate");

        // resetOrphanActiveCommands clears activeCommand without completing event 4.
        require(runner.resetOrphanActiveCommands({}) &&
                    !runner.snapshot().slots.at(2).activeCommand && !runner.isCompleted(4),
                "resetOrphanActiveCommands must clear state 1 -> 0 without calling FinishEvent");
    }

    // 7. Repeating (NumberOfActions < 0) DEPLOYMENT targeting an already aliveInBattle
    //    character (Chaos.exe 0x00566af0..0x00566afb + 0x005688e4 -> 0x00568be0,
    //    MedievalScript14 EVENT_3 Ariadne poison):
    //    - Fires when carrying an in-place directive (InitialPoison / DeploymentType=CHARACTER).
    //    - Remains suppressed when bare DeploymentType=LOCATION with no directive (Hunter 1 typo).
    {
        ScenarioScript script;
        ScenarioEvent e1;
        e1.id = 1;
        e1.valid = true;
        e1.type = ScenarioEventType::deployment;
        e1.numberOfActions = -1;
        e1.deployment.deployedCharacter = "Ariadne";
        e1.deployment.deploymentType = "LOCATION";
        e1.deployment.deployedArmy = "Cornelius";
        e1.deployment.initialPoison = 30;
        script.events.push_back(e1);

        ScenarioEvent e2;
        e2.id = 2;
        e2.valid = true;
        e2.type = ScenarioEventType::deployment;
        e2.numberOfActions = -1;
        e2.deployment.deployedCharacter = "Hunter 1";
        e2.deployment.deploymentType = "LOCATION";
        e2.deployment.deployedArmy = "Wandering";
        script.events.push_back(e2);

        ScenarioRunner runner(script);
        ScenarioWorldView world;
        ScenarioActorState ariadne;
        ariadne.name = "Ariadne";
        ariadne.army = "Cornelius";
        ariadne.status = ScenarioCharacterStatus::aliveInBattle;
        ariadne.health = 100;
        ariadne.maxHealth = 100;
        ScenarioActorState hunter;
        hunter.name = "Hunter 1";
        hunter.army = "Wandering";
        hunter.status = ScenarioCharacterStatus::aliveInBattle;
        hunter.health = 100;
        hunter.maxHealth = 100;
        world.actors = {ariadne, hunter};

        const auto actions = runner.step(world);
        require(actions.size() == 1u && actions[0].eventId == 1u,
                "repeating in-place DEPLOYMENT with InitialPoison must fire on aliveInBattle character");
        require(runner.actionsExecuted(1) == 1u && runner.actionsExecuted(2) == 0u,
                "bare repeating LOCATION DEPLOYMENT without directive must stay suppressed while alive");
    }

    // 8. Chained PrePause > 0 COMMAND event (Chaos.exe 0x00440a50..0x004413dc -> 0x00441702,
    //    Celtic_R5 EVENT_59 Percival -> Cornelius): TaskKind5::ConsiderCandidate must gate
    //    on isActorIdle AND isEventAllowed (reachability/guard/interrupt checks) BEFORE
    //    TaskKind5::Init arms PrePause.
    {
        ScenarioScript script;
        ScenarioEvent prereq;
        prereq.id = 48;
        prereq.valid = true;
        prereq.type = ScenarioEventType::flag;
        prereq.numberOfActions = 1;
        prereq.flag.setFlag = 1;
        script.events.push_back(prereq);

        ScenarioEvent cmd;
        cmd.id = 59;
        cmd.valid = true;
        cmd.type = ScenarioEventType::command;
        cmd.numberOfActions = 1;
        cmd.prePause = 50;
        cmd.completeIds = {48};
        cmd.command.commandCharacter = "Percival";
        cmd.command.destinationType = "CHARACTER";
        cmd.command.destinationCharacter = "Cornelius";
        script.events.push_back(cmd);

        ScenarioRunnerConfig cfg;
        cfg.deferCommandCompletion = true;
        ScenarioRunner runner(script, {}, {}, cfg);
        ScenarioWorldView world;
        (void)runner.step(world); // completes EVENT_48
        require(runner.isCompleted(48), "prereq EVENT_48 must complete on tick 1");

        // Blocked by isEventAllowed == false (e.g. unreachable destination) -> must NOT arm PrePause.
        (void)runner.pollBrainCommandEvents(
            world,
            [](std::string_view) { return true; },
            [](const ScenarioEvent&) { return false; });
        require(runner.snapshot().slots.at(1).prePauseRemaining < 0,
                "chained PrePause COMMAND must not arm when isEventAllowed rejects it");

        // Allowed (even if non-idle, since 0x00441719 calls Creature::Reset) -> arms PrePause (50 -> 49).
        (void)runner.pollBrainCommandEvents(
            world,
            [](std::string_view) { return false; },
            [](const ScenarioEvent&) { return true; });
        require(runner.snapshot().slots.at(1).prePauseRemaining == 49,
                "chained PrePause COMMAND must arm once isEventAllowed passes");
    }
}

} // namespace

int main() try {
    testAreaIndexAndRotations();
    testDiplomacyAndMutations();
    testTimersRepeatingAndOrGatesAndInteractiveDialogue();
    testSpatialRangeArtefactAndOutcomePredicates();
    testSnapshotRoundTripAndRefusals();
    testAll36RegionScriptSemanticsAndV2Snapshot();
    testPe32EvtVmQuirksAndExtendedStatuses();
    testPe32PostLoadInit0x5606f0();
    testGroup1Pe32LocationCenterInterfaceCommandAndExitGate();
    testGroup2Pe32EvtVmWiring100b();
    testSlice1bEvtSwitchesAndArtefactTriggers();
    testSymmetricArmyDiplomacyLoad0x466044();
    testEvtTrapsDiplomacyDiffParityFixes();
    std::cout << "scenario-runner-test: all checks passed\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << "scenario-runner-test failed: " << error.what() << '\n';
    return 1;
}
