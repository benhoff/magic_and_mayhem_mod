#include "scenario_script.hpp"
#include "../game/simulation/scenario_runner.hpp"
#include <algorithm>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace mnm::assets;
using namespace mnm::game;

void require(bool cond, const char* msg) {
    if (!cond)
        throw std::runtime_error(msg);
}

ScenarioActorState makeActor(std::string name, std::string army, std::int32_t species, bool wiz, Point pos) {
    ScenarioActorState a;
    a.name = std::move(name);
    a.army = std::move(army);
    a.speciesId = species;
    a.isWizard = wiz;
    a.position = pos;
    return a;
}

void testSyntheticDecodeAndRun() {
    const std::string scriptText =
        "[EVENT_1]\n"
        "Valid = True\n"
        "EventType = DEPLOYMENT\n"
        "DeployedCharacter = Guard1\n"
        "DeployedArmy = Wandering\n"
        "DeploymentLocation = Bridge\n"
        "CreatureType = 10\n"
        "\n"
        "[EVENT_2]\n"
        "Valid = True\n"
        "EventType = EXPERIENCE\n"
        "Complete1 = 1\n"
        "ExperienceCharacter = Cornelius\n"
        "ExperiencePoints = 15\n"
        "ExperienceText = Started\n";

    std::vector<std::uint8_t> bytes(scriptText.begin(), scriptText.end());
    const auto decoded = decodeScenarioScript(bytes);
    require(std::holds_alternative<ScenarioScript>(decoded), "synthetic script decoded");

    ScenarioAreaIndex areas;
    areas.addArea("Bridge", {4, 4, 2}, {6, 6, 2});

    ScenarioRunner runner(std::get<ScenarioScript>(decoded), std::move(areas));
    const auto a1 = runner.step({});
    require(a1.size() == 2, "deployment + immediate follow-up XP fired");
    const auto* dep = std::get_if<ScenarioDeploymentAction>(&a1[0].payload);
    require(dep && dep->resolvedLocation == Point{5, 5, 2} && dep->creatureType == 10,
            "deployment resolved");
    require(runner.totalExperiencePoints() == 15, "XP recorded");
}

void testRealCelticForestOfPainReplay(const std::filesystem::path& installRoot) {
    auto configured = AssetStore::create(installRoot);
    require(std::holds_alternative<AssetStore>(configured), "AssetStore created");
    auto store = std::get<AssetStore>(std::move(configured));

    // Load Realms/Celtic/Celtic.cfg -> REGION1 (The Forest of Pain)
    auto realmFile = store.open("Realms/Celtic/Celtic.cfg");
    require(std::holds_alternative<std::unique_ptr<AssetFile>>(realmFile), "open Celtic.cfg");
    auto realmDecoded = loadRealmScenarioCatalog(*std::get<std::unique_ptr<AssetFile>>(realmFile));
    require(std::holds_alternative<RealmScenarioCatalog>(realmDecoded), "decode Celtic.cfg");
    const auto& catalog = std::get<RealmScenarioCatalog>(realmDecoded);
    const RealmScenarioRegion* region1 = nullptr;
    for (const auto& r : catalog.regions) {
        if (r.id == 1) {
            region1 = &r;
            break;
        }
    }
    require(region1 != nullptr && region1->armies.size() == 3, "REGION1 found with 3 armies");

    // Load Realms/Celtic/CelticScript1.CFG
    auto scriptFile = store.open("Realms/Celtic/CelticScript1.CFG");
    require(std::holds_alternative<std::unique_ptr<AssetFile>>(scriptFile), "open CelticScript1");
    auto scriptDecoded = loadScenarioScript(*std::get<std::unique_ptr<AssetFile>>(scriptFile));
    require(std::holds_alternative<ScenarioScript>(scriptDecoded), "decode CelticScript1");
    const auto& script = std::get<ScenarioScript>(scriptDecoded);
    require(script.events.size() >= 40, "CelticScript1 has full event deck");

    // Place CFsec50..58 .evt files at exact REGION1 Specific=(sec,rot,col,row) coordinates:
    // Specific = (50,0,0,3)(51,0,0,2)(52,0,1,2)(53,0,1,1)(54,0,2,1)(55,0,0,1)(56,0,0,0)(57,0,1,0)(58,0,1,3)
    struct Placement { int sec, col, row; };
    const Placement placements[] = {
        {50, 0, 3}, {51, 0, 2}, {52, 1, 2}, {53, 1, 1}, {54, 2, 1},
        {55, 0, 1}, {56, 0, 0}, {57, 1, 0}, {58, 1, 3},
    };
    ScenarioAreaIndex areas;
    for (const auto& p : placements) {
        const std::string path = "Realms/Celtic/Forest/CFsec" + std::to_string(p.sec) + ".evt";
        auto evtFile = store.open(path);
        require(std::holds_alternative<std::unique_ptr<AssetFile>>(evtFile), "open CFsec evt");
        auto evtDecoded = loadEvt(*std::get<std::unique_ptr<AssetFile>>(evtFile));
        require(std::holds_alternative<EvtAsset>(evtDecoded), "decode CFsec evt");
        areas.addEvtAsset(std::get<EvtAsset>(evtDecoded), {p.col * 20, p.row * 20, 0}, 0, 20, 20);
    }
    require(areas.hasArea("CF50 Redcap1_1") && areas.hasArea("CF54 PoP") &&
                areas.hasArea("CF52 Bridge Trigger"),
            "key Forest of Pain EVT areas indexed");

    // --- Playthrough 1: Normal difficulty (1) ---
    {
        ScenarioRunnerConfig cfg;
        cfg.difficulty = 1;
        cfg.autoCompleteDialogue = true;
        ScenarioRunner runner(script, areas, ScenarioDiplomacyState::fromRegion(*region1), cfg);

        require(runner.diplomacy().areHostile("Cornelius", "Camulos"), "Cornelius vs Camulos hostile");
        require(runner.diplomacy().areFriendly("Camulos", "Wandering"), "Camulos allied with Wandering");

        ScenarioWorldView world;
        const auto startPos = areas.centerOf("CF50 Hermes1").value_or(Point{5, 65, 2});
        world.actors.push_back(makeActor("Cornelius", "Cornelius", 0, true, startPos));

        bool deployedRedcap1 = false;
        bool deployedBridgeRedcap = false;
        bool deployedCamulos = false;
        int fireballTraps = 0;

        for (int t = 1; t <= 510; ++t) {
            const auto actions = runner.step(world);
            for (const auto& act : actions) {
                if (act.eventId == 1) {
                    const auto* d = std::get_if<ScenarioDeploymentAction>(&act.payload);
                    require(d && d->characterName == "Redcap1_1" && d->creatureType == 10 &&
                                d->resolvedLocation.has_value(),
                            "EVENT_1 Redcap1_1 deployed at real EVT box");
                    deployedRedcap1 = true;
                    world.actors.push_back(makeActor(d->characterName, d->army, 10, false, *d->resolvedLocation));
                } else if (act.eventId == 2) {
                    const auto* tr = std::get_if<ScenarioTrapAction>(&act.payload);
                    require(tr && tr->trapSpell == 71 && tr->resolvedSourceLocation.has_value(),
                            "EVENT_2 Fireball trap fired");
                    ++fireballTraps;
                } else if (act.eventId == 5) {
                    deployedBridgeRedcap = true;
                } else if (act.eventId == 7) {
                    const auto* d = std::get_if<ScenarioDeploymentAction>(&act.payload);
                    require(d && d->characterName == "Camulos" && d->wizard &&
                                d->resolvedLocation.has_value(),
                            "EVENT_7 Camulos deployed at CF54 PoP");
                    deployedCamulos = true;
                    world.actors.push_back(makeActor("Camulos", "Camulos", 0, true, *d->resolvedLocation));
                }
            }
        }
        require(deployedRedcap1 && deployedBridgeRedcap, "opening redcaps deployed");
        require(fireballTraps == 2 && runner.isCompleted(2), "EVENT_2 fired twice and completed");
        require(runner.isCompleted(3) && runner.isCompleted(4) && runner.isCompleted(8),
                "Hermes intro dialogue chain (3 -> 4 -> 8) completed");
        require(deployedCamulos && runner.actionsExecuted(15) >= 1,
                "Camulos deployed and repeating hold-PoP command (EVENT_15) active");
        require(!runner.isCompleted(25), "Hard-only EVENT_25 stayed inactive on difficulty 1");

        // Move Cornelius within range 10 of Camulos -> triggers confrontation dialogue (9..14) + 10 XP (20)
        const auto camPos = areas.centerOf("CF54 PoP").value();
        world.actors[0].position = Point{camPos.x - 4, camPos.y, camPos.z};
        for (int t = 0; t < 10; ++t)
            (void)runner.step(world);
        require(runner.isCompleted(9) && runner.isCompleted(14), "Camulos dialogue 9..14 completed");
        require(runner.isCompleted(20) && runner.totalExperiencePoints() == 10,
                "EVENT_20 awarded +10 XP for talking to Camulos");

        // Defeat Camulos -> DEAD_IN_BATTLE triggers EVENT_16 portal at Camulos
        for (auto& actor : world.actors) {
            if (actor.name == "Camulos")
                actor.status = ScenarioCharacterStatus::deadInBattle;
        }
        (void)runner.step(world);
        require(runner.isCompleted(16) && runner.openedPortals().size() == 1 &&
                    runner.openedPortals()[0].resolvedLocation == camPos,
                "EVENT_16 opened exit portal on Camulos");

        // Camulos exits battle -> EVENT_17 final threat + EVENT_21 +40 XP (total 50 XP)
        for (auto& actor : world.actors) {
            if (actor.name == "Camulos")
                actor.status = ScenarioCharacterStatus::exitedFromBattle;
        }
        (void)runner.step(world);
        require(runner.isCompleted(17) && runner.isCompleted(21),
                "EVENT_17 threat and EVENT_21 defeat XP fired");
        require(runner.totalExperiencePoints() == 50, "total 50 XP awarded across Forest of Pain");
    }

    // --- Playthrough 2: Hardest difficulty (3) -> immediate Camulos (EVENT_25) + Bridge collapse (18 -> 19) ---
    {
        ScenarioRunnerConfig cfg;
        cfg.difficulty = 3;
        ScenarioRunner runner(script, areas, ScenarioDiplomacyState::fromRegion(*region1), cfg);
        ScenarioWorldView world;
        const auto bridgeTrigger = areas.centerOf("CF52 Bridge Trigger").value();
        world.actors.push_back(makeActor("Cornelius", "Cornelius", 0, true, bridgeTrigger));

        // Tick 1 deploys Camulos immediately (EVENT_25) and arms bridge collapse (EVENT_18, PrePause=600)
        (void)runner.step(world);
        require(runner.isCompleted(25), "EVENT_25 immediate Camulos on difficulty 3");
        require(!runner.isCompleted(18), "EVENT_18 bridge collapse waiting in PrePause=600");

        for (int t = 0; t < 615; ++t)
            (void)runner.step(world);
        require(runner.isCompleted(18) && runner.isCompleted(19),
                "EVENT_18 + EVENT_19 bridge collapse fired after PrePause");
    }
}

} // namespace

int main(int argc, char** argv) try {
    testSyntheticDecodeAndRun();
    if (argc >= 2)
        testRealCelticForestOfPainReplay(argv[1]);
    std::cout << "scenario-script-replay-test: all checks passed\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << "scenario-script-replay-test failed: " << error.what() << '\n';
    return 1;
}
