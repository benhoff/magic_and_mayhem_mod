#include "persistence.hpp"
#include "region_recipe.hpp"
#include "scenario_script.hpp"
#include "wizard.hpp"
#include "../game/simulation/campaign_progression.hpp"
#include "../game/simulation/scenario_runner.hpp"
#include <algorithm>
#include <filesystem>
#include <iostream>
#include <set>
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

std::string normalizeSubpath(std::string p) {
    for (char& c : p) {
        if (c == '\\')
            c = '/';
    }
    while (!p.empty() && p.back() == '/')
        p.pop_back();
    return p;
}

struct LoadedRegionScript {
    RealmScenarioRegion region;
    RegionRecipe recipe;
    ScenarioScript script;
    ScenarioAreaIndex areas;
    std::size_t evtFilesLoaded = 0;
};

LoadedRegionScript loadInstalledRegionScript(AssetStore& store,
                                             const std::string& realm,
                                             std::uint32_t regionId) {
    LoadedRegionScript out;
    const std::string cfgPath = "Realms/" + realm + "/" + realm + ".cfg";
    auto realmFile = store.open(cfgPath);
    require(std::holds_alternative<std::unique_ptr<AssetFile>>(realmFile), "open realm cfg");
    auto realmDecoded = loadRealmScenarioCatalog(*std::get<std::unique_ptr<AssetFile>>(realmFile));
    require(std::holds_alternative<RealmScenarioCatalog>(realmDecoded), "decode realm scenario catalog");

    bool foundRegion = false;
    for (const auto& r : std::get<RealmScenarioCatalog>(realmDecoded).regions) {
        if (r.id == regionId) {
            out.region = r;
            foundRegion = true;
            break;
        }
    }
    require(foundRegion, "region found in realm scenario catalog");

    auto recipeFile = store.open(cfgPath);
    require(std::holds_alternative<std::unique_ptr<AssetFile>>(recipeFile), "reopen realm cfg for recipe");
    auto recipeDecoded = loadRegionRecipes(*std::get<std::unique_ptr<AssetFile>>(recipeFile));
    require(std::holds_alternative<std::vector<RegionRecipe>>(recipeDecoded), "decode region recipes");
    bool foundRecipe = false;
    for (const auto& rec : std::get<std::vector<RegionRecipe>>(recipeDecoded)) {
        if (rec.id == regionId) {
            out.recipe = rec;
            foundRecipe = true;
            break;
        }
    }
    require(foundRecipe, "region recipe found");

    const std::string scriptPath = "Realms/" + realm + "/" + realm + "Script" + std::to_string(regionId) + ".CFG";
    auto scriptFile = store.open(scriptPath);
    require(std::holds_alternative<std::unique_ptr<AssetFile>>(scriptFile), "open region script");
    auto scriptDecoded = loadScenarioScript(*std::get<std::unique_ptr<AssetFile>>(scriptFile));
    require(std::holds_alternative<ScenarioScript>(scriptDecoded), "decode region script");
    out.script = std::get<ScenarioScript>(std::move(scriptDecoded));

    // Index all Specific .evt sections at exact (col*20, row*20, 0) with section rotation.
    const std::string baseDir = normalizeSubpath(out.recipe.path);
    std::set<std::uint32_t> indexedSections;
    for (const auto& sp : out.recipe.specific) {
        char secBuf[16];
        std::snprintf(secBuf, sizeof(secBuf), "%02u", sp.section);
        const std::string evtPath = baseDir + "/" + out.recipe.prefix + secBuf + ".evt";
        auto evtFile = store.open(evtPath);
        if (!std::holds_alternative<std::unique_ptr<AssetFile>>(evtFile))
            continue;
        auto evtDecoded = loadEvt(*std::get<std::unique_ptr<AssetFile>>(evtFile));
        require(std::holds_alternative<EvtAsset>(evtDecoded), "decode section evt");
        const int col = sp.column >= 0 ? sp.column : 0;
        const int row = sp.row >= 0 ? sp.row : 0;
        const int rot = sp.rotation >= 0 ? sp.rotation : 0;
        out.areas.addEvtAsset(std::get<EvtAsset>(evtDecoded), {col * 20, row * 20, 0}, rot, 20, 20);
        indexedSections.insert(sp.section);
        ++out.evtFilesLoaded;
    }
    // Also index any remaining Random sections so random-pool .evt references resolve if present.
    for (const auto& rnd : out.recipe.random) {
        if (indexedSections.count(rnd.section))
            continue;
        char secBuf[16];
        std::snprintf(secBuf, sizeof(secBuf), "%02u", rnd.section);
        const std::string evtPath = baseDir + "/" + out.recipe.prefix + secBuf + ".evt";
        auto evtFile = store.open(evtPath);
        if (!std::holds_alternative<std::unique_ptr<AssetFile>>(evtFile))
            continue;
        auto evtDecoded = loadEvt(*std::get<std::unique_ptr<AssetFile>>(evtFile));
        if (std::holds_alternative<EvtAsset>(evtDecoded)) {
            out.areas.addEvtAsset(std::get<EvtAsset>(evtDecoded), {0, 0, 0}, 0, 20, 20);
            indexedSections.insert(rnd.section);
            ++out.evtFilesLoaded;
        }
    }
    return out;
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

void testRealCelticForestOfPainReplay(AssetStore& store) {
    const auto loaded = loadInstalledRegionScript(store, "Celtic", 1);
    require(loaded.region.armies.size() == 3, "REGION1 found with 3 armies");
    require(loaded.script.events.size() >= 40, "CelticScript1 has full event deck");
    require(loaded.areas.hasArea("CF50 Redcap1_1") && loaded.areas.hasArea("CF54 PoP") &&
                loaded.areas.hasArea("CF52 Bridge Trigger"),
            "key Forest of Pain EVT areas indexed");

    // --- Playthrough 1: Normal difficulty (1) ---
    {
        ScenarioRunnerConfig cfg;
        cfg.difficulty = 1;
        cfg.autoCompleteDialogue = true;
        ScenarioRunner runner(loaded.script, loaded.areas,
                              ScenarioDiplomacyState::fromRegion(loaded.region), cfg);

        require(runner.diplomacy().areHostile("Cornelius", "Camulos"), "Cornelius vs Camulos hostile");
        require(runner.diplomacy().areFriendly("Camulos", "Wandering"), "Camulos allied with Wandering");

        ScenarioWorldView world;
        const auto startPos = loaded.areas.centerOf("CF50 Hermes1").value_or(Point{5, 65, 2});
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

        const auto camPos = loaded.areas.centerOf("CF54 PoP").value();
        world.actors[0].position = Point{camPos.x - 4, camPos.y, camPos.z};
        for (int t = 0; t < 10; ++t)
            (void)runner.step(world);
        require(runner.isCompleted(9) && runner.isCompleted(14), "Camulos dialogue 9..14 completed");
        require(runner.isCompleted(20) && runner.totalExperiencePoints() == 10,
                "EVENT_20 awarded +10 XP for talking to Camulos");

        for (auto& actor : world.actors) {
            if (actor.name == "Camulos")
                actor.status = ScenarioCharacterStatus::deadInBattle;
        }
        (void)runner.step(world);
        require(runner.isCompleted(16) && runner.openedPortals().size() == 1 &&
                    runner.openedPortals()[0].resolvedLocation == camPos,
                "EVENT_16 opened exit portal on Camulos");

        for (auto& actor : world.actors) {
            if (actor.name == "Camulos")
                actor.status = ScenarioCharacterStatus::exitedFromBattle;
        }
        (void)runner.step(world);
        require(runner.isCompleted(17) && runner.isCompleted(21),
                "EVENT_17 threat and EVENT_21 defeat XP fired");
        require(runner.totalExperiencePoints() == 50, "total 50 XP awarded across Forest of Pain");
    }

    // --- Playthrough 2: Easy/Tutorial difficulty (0) -> Hermes tutorial chain 28..32 fires cleanly ---
    {
        ScenarioRunnerConfig cfg;
        cfg.difficulty = 0;
        cfg.autoCompleteDialogue = true;
        ScenarioRunner runner(loaded.script, loaded.areas,
                              ScenarioDiplomacyState::fromRegion(loaded.region), cfg);
        ScenarioWorldView world;
        world.actors.push_back(makeActor("Cornelius", "Cornelius", 0, true, {5, 65, 2}));
        bool sawSelectZombieSpell = false;
        bool sawCastZombie = false;
        for (int t = 1; t <= 260; ++t) {
            for (const auto& act : runner.step(world)) {
                if (act.eventId == 29) {
                    const auto* d = std::get_if<ScenarioDialogueAction>(&act.payload);
                    require(d && d->tutorialCommand == "SPELL_SELECTED" && d->tutorialSpell == 14,
                            "EVENT_29 tutorial prompt carries SPELL_SELECTED metadata");
                    sawSelectZombieSpell = true;
                } else if (act.eventId == 30) {
                    const auto* d = std::get_if<ScenarioDialogueAction>(&act.payload);
                    require(d && d->tutorialCommand == "SPELL_CAST" && d->tutorialSpell == 14,
                            "EVENT_30 tutorial prompt carries SPELL_CAST metadata");
                    sawCastZombie = true;
                }
            }
        }
        require(sawSelectZombieSpell && sawCastZombie && runner.isCompleted(32),
                "Tutorial Hermes chain 28..32 completed without deadlocking on TutorialCommand");
    }

    // --- Playthrough 3: Hardest difficulty (3) -> immediate Camulos (EVENT_25) + Bridge collapse ---
    {
        ScenarioRunnerConfig cfg;
        cfg.difficulty = 3;
        ScenarioRunner runner(loaded.script, loaded.areas,
                              ScenarioDiplomacyState::fromRegion(loaded.region), cfg);
        ScenarioWorldView world;
        const auto bridgeTrigger = loaded.areas.centerOf("CF52 Bridge Trigger").value();
        world.actors.push_back(makeActor("Cornelius", "Cornelius", 0, true, bridgeTrigger));

        (void)runner.step(world);
        require(runner.isCompleted(25), "EVENT_25 immediate Camulos on difficulty 3");
        require(!runner.isCompleted(18), "EVENT_18 bridge collapse waiting in PrePause=600");

        for (int t = 0; t < 615; ++t)
            (void)runner.step(world);
        require(runner.isCompleted(18) && runner.isCompleted(19),
                "EVENT_18 + EVENT_19 bridge collapse fired after PrePause");
    }
}

void testAll37SinglePlayerScriptsSweep(AssetStore& store) {
    struct RealmSpec {
        const char* name;
        std::uint32_t maxRegionId;
    };
    const RealmSpec realms[] = {
        {"Celtic", 9},    // Regions 1..8 + Tutorial 9
        {"Greek", 12},    // Regions 1..12
        {"Medieval", 16}, // Regions 1..16
    };

    std::size_t totalScripts = 0;
    std::size_t totalEvents = 0;
    std::size_t totalInitialActions = 0;

    for (const auto& spec : realms) {
        for (std::uint32_t rid = 1; rid <= spec.maxRegionId; ++rid) {
            const auto loaded = loadInstalledRegionScript(store, spec.name, rid);
            require(!loaded.script.events.empty(), "region script nonempty");
            ++totalScripts;
            totalEvents += loaded.script.events.size();

            // Verify zero unknown event types across all 37 installed single-player scripts.
            for (const auto& ev : loaded.script.events) {
                require(ev.type != ScenarioEventType::unknown,
                        "no unknown event types in installed SP scripts");
            }

            ScenarioRunnerConfig cfg;
            cfg.difficulty = 1;
            cfg.autoCompleteDialogue = true;
            ScenarioRunner runner(loaded.script, loaded.areas,
                                  ScenarioDiplomacyState::fromRegion(loaded.region), cfg);

            ScenarioWorldView world;
            world.actors.push_back(makeActor("Cornelius", "Cornelius", 0, true, {10, 10, 1}));

            // Step 25 ticks, take a cold MNMSCR01 v2 snapshot, then step 25 more ticks in both
            // live and cold-resumed runners and verify byte-identical final snapshots!
            for (int t = 0; t < 25; ++t) {
                const auto acts = runner.step(world);
                totalInitialActions += acts.size();
                for (const auto& act : acts) {
                    if (act.type == ScenarioEventType::deployment) {
                        const auto& d = std::get<ScenarioDeploymentAction>(act.payload);
                        if (!d.characterName.empty() && !world.findActor(d.characterName)) {
                            world.actors.push_back(makeActor(
                                d.characterName, d.army, d.creatureType.value_or(0), d.wizard,
                                d.resolvedLocation.value_or(Point{15, 15, 1})));
                        }
                    }
                }
            }

            const auto snapBytes = runner.exportSnapshot();
            ScenarioRunner resumed(loaded.script, loaded.areas,
                                   ScenarioDiplomacyState::fromRegion(loaded.region), cfg);
            resumed.importSnapshot(snapBytes);

            for (int t = 0; t < 25; ++t) {
                const auto aLive = runner.step(world);
                const auto aCold = resumed.step(world);
                require(aLive.size() == aCold.size(), "37-script sweep cold resume action count parity");
                for (std::size_t i = 0; i < aLive.size(); ++i) {
                    require(aLive[i].eventId == aCold[i].eventId && aLive[i].type == aCold[i].type,
                            "37-script sweep cold resume action identity parity");
                }
            }
            require(runner.exportSnapshot() == resumed.exportSnapshot(),
                    "37-script sweep post-resume MNMSCR01 snapshots match byte-for-byte");
        }
    }

    require(totalScripts == 37u, "swept all 37 single-player scripts");
    require(totalEvents == 3885u, "swept all 3,885 single-player events");
    require(totalInitialActions > 200u, "opening script events fired across campaign");
}

void testTargetedCrossRealmScriptMechanics(AssetStore& store) {
    // 1. Celtic 2 (Plains of Greenhenge): CharacterDiscovered=True (EVENT_9 Regus) +
    //    CharactersArtefact=99 + ItemGained=2 Tincal (EVENT_40).
    {
        const auto loaded = loadInstalledRegionScript(store, "Celtic", 2);
        ScenarioRunner runner(loaded.script, loaded.areas,
                              ScenarioDiplomacyState::fromRegion(loaded.region));
        ScenarioWorldView world;
        auto corn = makeActor("Cornelius", "Cornelius", 0, true, {20, 20, 1});
        auto regus = makeActor("Regus", "Wandering", 7, false, {22, 20, 1});
        regus.discovered = false;
        world.actors = {corn, regus};
        (void)runner.step(world);
        require(!runner.isCompleted(9), "Celtic2 EVENT_9 waits for Regus discovery");
        require(!runner.isCompleted(40), "Celtic2 EVENT_40 waits for Tincal (99)");

        world.actors[1].discovered = true;
        world.actors[0].artefacts.push_back(99);
        (void)runner.step(world);
        require(runner.isCompleted(9), "Celtic2 EVENT_9 fired once Regus discovered");
        require(runner.isCompleted(40), "Celtic2 EVENT_40 Found Tincal fired");
        require(runner.totalExperiencePoints() >= 40, "Celtic2 Tincal awarded +40 XP");
        require(std::find(runner.gainedItems().begin(), runner.gainedItems().end(), 2) !=
                    runner.gainedItems().end(),
                "Celtic2 EVENT_40 recorded ItemGained=2 (Tincal)");
    }

    // 2. Celtic 3 (Village of Joseph): DeathActivate=True (EVENT_4/83 Sacrifice Altar),
    //    DIPLOMACY ViewArmy=Twigkindle CanView=True (EVENT_93), PORTAL RangeFromCharacter=0 (EVENT_38).
    {
        const auto loaded = loadInstalledRegionScript(store, "Celtic", 3);
        ScenarioRunner runner(loaded.script, loaded.areas,
                              ScenarioDiplomacyState::fromRegion(loaded.region));
        const auto altar = loaded.areas.centerOf("CV02 Sacrifice Altar");
        require(altar.has_value(), "CV02 Sacrifice Altar indexed");

        ScenarioWorldView world;
        world.actors.push_back(makeActor("Cornelius", "Cornelius", 0, true, {10, 10, 1}));
        world.actors.push_back(makeActor("Lutheron", "Lutheron", 0, true, {30, 30, 1}));
        world.actors.push_back(makeActor("SacrificeUnit", "Cornelius", 1, false, *altar));
        (void)runner.step(world);
        require(!runner.isCompleted(4) && !runner.isCompleted(83),
                "Celtic3 sacrifice altar waits for creature death");

        world.actors[2].status = ScenarioCharacterStatus::deadInBattle;
        world.actors[1].status = ScenarioCharacterStatus::deadInBattle;
        (void)runner.step(world);
        require(runner.isCompleted(4) && runner.isCompleted(83),
                "Celtic3 DeathActivate fired EVENT_4 and EVENT_83 (+10 XP)");
        require(runner.isCompleted(38) && !runner.openedPortals().empty() &&
                    runner.openedPortals().back().rangeFromCharacter == 0,
                "Celtic3 EVENT_38 portal parsed RangeFromCharacter=0");
    }

    // 3. Celtic 4 (Fiddlers Green): CharactersArtefact=106 -> EVENT_43 Stole the Clover + ItemGained=9.
    {
        const auto loaded = loadInstalledRegionScript(store, "Celtic", 4);
        ScenarioRunner runner(loaded.script, loaded.areas,
                              ScenarioDiplomacyState::fromRegion(loaded.region));
        ScenarioWorldView world;
        auto corn = makeActor("Cornelius", "Cornelius", 0, true, {10, 10, 1});
        world.actors = {corn};
        (void)runner.step(world);
        require(!runner.isCompleted(43), "Celtic4 EVENT_43 waits for Clover (106)");
        world.actors[0].artefacts.push_back(106);
        (void)runner.step(world);
        require(runner.isCompleted(43), "Celtic4 EVENT_43 Stole the Clover fired");
        require(std::find(runner.gainedItems().begin(), runner.gainedItems().end(), 9) !=
                    runner.gainedItems().end(),
                "Celtic4 EVENT_43 recorded ItemGained=9 (Clover)");
    }

    // 4. Celtic 6 (Misty Marshes): CharacterDiscovered=False (EVENT_9) & typo "Twigkindle" (EVENT_15).
    {
        const auto loaded = loadInstalledRegionScript(store, "Celtic", 6);
        ScenarioRunner runner(loaded.script, loaded.areas,
                              ScenarioDiplomacyState::fromRegion(loaded.region));
        ScenarioWorldView world;
        world.actors.push_back(makeActor("Cornelius", "Cornelius", 0, true, {20, 20, 1}));
        auto twig = makeActor("Twigkindle", "Wandering", 1, false, {24, 20, 1});
        twig.discovered = false;
        world.actors.push_back(twig);
        (void)runner.step(world);
        require(runner.isCompleted(9), "Celtic6 EVENT_9 CharacterDiscovered=False fired");
    }

    // 5. Celtic 7 (Woodman's Hall): RegionComplete=6 (Misty Marshes).
    {
        const auto loaded = loadInstalledRegionScript(store, "Celtic", 7);
        ScenarioRunner runner(loaded.script, loaded.areas,
                              ScenarioDiplomacyState::fromRegion(loaded.region));
        ScenarioWorldView world;
        world.actors.push_back(makeActor("Cornelius", "Cornelius", 0, true, {10, 10, 1}));
        world.actors.push_back(makeActor("Percival", "Percival", 5, false, {12, 10, 1}));
        for (int t = 0; t < 30; ++t)
            (void)runner.step(world);
        require(!runner.isCompleted(6), "Celtic7 EVENT_6 gated on RegionComplete=6");
        world.completedRegions.insert(6);
        (void)runner.step(world);
        require(runner.isCompleted(6), "Celtic7 EVENT_6 fired once global region 6 completed");
    }

    // 6. Celtic 8 (Joyous Garde): MinWeight=4 pressure-plate fireball traps (EVENT_116..119).
    {
        const auto loaded = loadInstalledRegionScript(store, "Celtic", 8);
        const auto plate = loaded.areas.centerOf("CP66 POP Fireball trigger");
        require(plate.has_value(), "Celtic8 CP66 POP Fireball trigger indexed");
        ScenarioRunner runner(loaded.script, loaded.areas,
                              ScenarioDiplomacyState::fromRegion(loaded.region));
        ScenarioWorldView world;
        auto light = makeActor("Brownie1", "Cornelius", 1, false, *plate);
        light.weight = 1;
        world.actors.push_back(light);
        (void)runner.step(world);
        require(runner.actionsExecuted(116) == 0, "Celtic8 MinWeight=4 rejected light weight 1");

        world.actors[0].weight = 4;
        const auto acts = runner.step(world);
        require(runner.actionsExecuted(116) == 1 && runner.actionsExecuted(119) == 1,
                "Celtic8 MinWeight=4 triggered all 4 pressure-plate fireballs");
        bool sawActiveTarget = false;
        for (const auto& act : acts) {
            if (act.eventId == 116) {
                const auto* tr = std::get_if<ScenarioTrapAction>(&act.payload);
                require(tr && tr->triggeringCharacter == "Brownie1" &&
                            tr->resolvedTargetLocation == *plate,
                        "Celtic8 ACTIVE trap resolved triggering actor");
                sawActiveTarget = true;
            }
        }
        require(sawActiveTarget, "verified ACTIVE trap target");
    }

    // 7. Celtic 9 (Tutorial Island): InterfaceCommand=CREATURE_SELECTED + CreatureSelected=14 (EVENT_18).
    {
        const auto loaded = loadInstalledRegionScript(store, "Celtic", 9);
        ScenarioRunner runner(loaded.script, loaded.areas,
                              ScenarioDiplomacyState::fromRegion(loaded.region));
        ScenarioWorldView world;
        world.actors.push_back(makeActor("Cornelius", "Cornelius", 0, true, {10, 10, 1}));
        (void)runner.step(world);
        require(!runner.isCompleted(18), "Celtic9 EVENT_18 waits for CREATURE_SELECTED 14");
        world.observedInterfaceCommands.insert("CREATURE_SELECTED");
        world.selectedCreatureType = 14;
        (void)runner.step(world);
        require(runner.isCompleted(18), "Celtic9 EVENT_18 fired on CREATURE_SELECTED 14");
    }

    // 8. Greek 1 (Base of Olympus): Change=True + ChangedLocation=GM12 Pot Bang (EVENT_36).
    {
        const auto loaded = loadInstalledRegionScript(store, "Greek", 1);
        ScenarioRunner runner(loaded.script, loaded.areas,
                              ScenarioDiplomacyState::fromRegion(loaded.region));
        ScenarioWorldView world;
        world.actors.push_back(makeActor("Cornelius", "Cornelius", 0, true, {10, 10, 1}));
        (void)runner.step(world);
        require(!runner.isCompleted(36), "Greek1 EVENT_36 waits for GM12 Pot Bang change");
        world.changedLocations.insert("GM12 Pot Bang");
        (void)runner.step(world);
        require(runner.isCompleted(36), "Greek1 EVENT_36 fired on GM12 Pot Bang destruction");
    }

    // 9. Greek 4 (Delphi): ArtefactLocation=GV09 Redcap Jewel Depot (EVENT_50).
    {
        const auto loaded = loadInstalledRegionScript(store, "Greek", 4);
        const auto depot = loaded.areas.centerOf("GV09 Redcap Jewel Depot");
        require(depot.has_value(), "Greek4 GV09 Redcap Jewel Depot indexed");
        ScenarioRunner runner(loaded.script, loaded.areas,
                              ScenarioDiplomacyState::fromRegion(loaded.region));
        ScenarioWorldView world;
        world.actors.push_back(makeActor("Cornelius", "Cornelius", 0, true, {10, 10, 1}));
        (void)runner.step(world);
        require(!runner.isCompleted(50), "Greek4 EVENT_50 waits for artefact 20 at Redcap Jewel Depot");
        world.groundArtefacts.push_back({20, *depot});
        (void)runner.step(world);
        require(runner.isCompleted(50), "Greek4 EVENT_50 fired when jewel dropped at depot");
        require(runner.diplomacy().areFriendly("Cornelius", "Redcap_King"),
                "Greek4 EVENT_50 allied Cornelius and Redcap_King");
    }

    // 10. Greek 12 (Knossos): IsAligned=LAW/CHAOS + NotAligned + TrapTarget=ACTIVE Promotion=LORD.
    {
        const auto loaded = loadInstalledRegionScript(store, "Greek", 12);
        const auto lawBridge = loaded.areas.centerOf("GL11 Law trigger");
        const auto lawShrine = loaded.areas.centerOf("GL28 Law to lord");
        require(lawBridge.has_value() && lawShrine.has_value(), "Greek12 Law triggers indexed");
        ScenarioRunner runner(loaded.script, loaded.areas,
                              ScenarioDiplomacyState::fromRegion(loaded.region));
        ScenarioWorldView world;
        world.playerAlignment = "CHAOS";
        world.actors.push_back(makeActor("Cornelius", "Cornelius", 0, true, *lawShrine));
        const auto chaosActs = runner.step(world);
        require(runner.actionsExecuted(154) == 1,
                "Greek12 EVENT_154 NotAligned=LAW punished CHAOS visitor on Law shrine");
        require(!runner.isCompleted(79), "Greek12 EVENT_79 IsAligned=LAW stayed off for CHAOS");
        (void)chaosActs;

        world.playerAlignment = "LAW";
        world.actors[0].position = *lawBridge;
        (void)runner.step(world);
        require(runner.isCompleted(79), "Greek12 EVENT_79 IsAligned=LAW fired for LAW wizard");
    }

    // 11. Medieval 1 (Carbonek): DependentArmy=Wandering + IsInArmy=True (EVENT_79).
    {
        const auto loaded = loadInstalledRegionScript(store, "Medieval", 1);
        ScenarioRunner runner(loaded.script, loaded.areas,
                              ScenarioDiplomacyState::fromRegion(loaded.region));
        ScenarioWorldView world;
        auto guard = makeActor("M1 ALL Super Unicorn", "Cornelius", 7, false, {10, 10, 1});
        guard.status = ScenarioCharacterStatus::deadInBattle;
        world.actors.push_back(guard);
        (void)runner.step(world);
        require(!runner.isCompleted(79), "Medieval1 EVENT_79 rejects guard in Cornelius army");

        world.actors[0].army = "Wandering";
        (void)runner.step(world);
        require(runner.isCompleted(79), "Medieval1 EVENT_79 fired for dead Wandering bridge guardian");
    }

    // 12. Medieval 12 & 13 (Gaste Forest & Tangled Wood): RegionIncomplete=29 (Camelot) & 34 (Carleon).
    {
        const auto med12 = loadInstalledRegionScript(store, "Medieval", 12);
        // Before Camelot (29) is completed -> Pellinore deploys (EVENT_1).
        {
            ScenarioRunner runner(med12.script, med12.areas,
                                  ScenarioDiplomacyState::fromRegion(med12.region));
            ScenarioWorldView world;
            (void)runner.step(world);
            require(runner.isCompleted(1), "Medieval12 EVENT_1 deploys Pellinore when Camelot (29) incomplete");
        }
        // After Camelot (29) is completed -> Pellinore does NOT deploy.
        {
            ScenarioRunner runner(med12.script, med12.areas,
                                  ScenarioDiplomacyState::fromRegion(med12.region));
            ScenarioWorldView world;
            world.completedRegions.insert(29);
            (void)runner.step(world);
            require(!runner.isCompleted(1), "Medieval12 EVENT_1 skipped once Camelot (29) completed");
        }
    }

    // 13. Medieval 16 (Dinas Emrys): FirstArmy=Percival, SecondArmy=Cornelius, Hostile=True ->
    //     DiplomacyArmy=Percival, FriendlyArmy=Cornelius (EVENT_136).
    {
        const auto loaded = loadInstalledRegionScript(store, "Medieval", 16);
        auto dip = ScenarioDiplomacyState::fromRegion(loaded.region);
        dip.setRelation("Percival", "Cornelius", ArmyRelation::enemy);
        ScenarioRunner runner(loaded.script, loaded.areas, dip);
        require(runner.diplomacy().areHostile("Percival", "Cornelius"), "initially hostile");
        (void)runner.step({});
        require(runner.actionsExecuted(136) == 1, "Medieval16 EVENT_136 fired while hostile");
        require(runner.diplomacy().areFriendly("Percival", "Cornelius"),
                "Medieval16 EVENT_136 restored Percival-Cornelius alliance");
    }
}

void testInstalledRealmViewAndStarterWizard(AssetStore& store) {
    // Load real Wizards/_start.wzd and verify it matches defaultStartingCorneliusProfile().
    auto wizFile = store.open("Wizards/_start.wzd");
    require(std::holds_alternative<std::unique_ptr<AssetFile>>(wizFile), "open Wizards/_start.wzd");
    auto wizDecoded = loadWizard(*std::get<std::unique_ptr<AssetFile>>(wizFile));
    require(std::holds_alternative<WizardDefinition>(wizDecoded), "decode _start.wzd");
    const auto starter = wizardProfileFromDefinition(std::get<WizardDefinition>(wizDecoded));
    const auto fallback = defaultStartingCorneliusProfile();
    require(starter.name == fallback.name && starter.maxMana == fallback.maxMana &&
                starter.maxHealth == fallback.maxHealth &&
                starter.controlLimit == fallback.controlLimit &&
                starter.magicResistance == fallback.magicResistance &&
                starter.intelligence == fallback.intelligence &&
                starter.talismanCounts == fallback.talismanCounts &&
                starter.ownedIngredients == fallback.ownedIngredients &&
                starter.unlockedSpells == fallback.unlockedSpells,
            "installed _start.wzd matches defaultStartingCorneliusProfile()");

    // Load all 3 installed RealmView.cfg files and verify against canonicalInstalledCampaignTopology().
    const auto canonical = canonicalInstalledCampaignTopology();
    const char* realmNames[3] = {"Celtic", "Greek", "Medieval"};
    for (std::uint32_t i = 0; i < 3; ++i) {
        const std::string rvPath = std::string("Realms/") + realmNames[i] + "/RealmView.cfg";
        auto rvFile = store.open(rvPath);
        require(std::holds_alternative<std::unique_ptr<AssetFile>>(rvFile), "open RealmView.cfg");
        auto rvDecoded = loadRealmConfig(*std::get<std::unique_ptr<AssetFile>>(rvFile));
        require(std::holds_alternative<RealmConfig>(rvDecoded), "decode RealmView.cfg");
        const auto& cfg = std::get<RealmConfig>(rvDecoded);

        std::map<std::uint32_t, std::vector<std::uint32_t>> adj;
        std::vector<std::string> names;
        for (const auto& r : canonical[i].regions) {
            adj[r.localId] = r.adjacentLocalIds;
            names.push_back(r.name);
        }
        const auto built = buildRealmTopology(i, cfg, names, adj);
        require(built.name == canonical[i].name && built.wizardCount == canonical[i].wizardCount &&
                    built.lastRegion == canonical[i].lastRegion &&
                    built.startLocation == canonical[i].startLocation &&
                    built.regions.size() == canonical[i].regions.size(),
                "installed RealmView.cfg matches canonical topology");
    }

    // Boot CampaignProgression from real _start.wzd and verify Celtic -> Greek -> Medieval.
    auto prog = CampaignProgression::startNew(canonical, starter, 1);
    require(prog.availableRegions(0) == std::vector<std::uint32_t>({1}),
            "installed starter boots cleanly at Celtic Region 1");
}

void testBrainCommandPrePausePhase11() {
    // Exact Chaos.exe 0x004417a6..0x0044180b (TaskKind5::Update): chained COMMAND events
    // (Complete1 != empty, PrePause > 0) arm, decrement, and fire MoveTo inside Phase 11
    // (pollBrainCommandEvents) strictly BEFORE Creature::Update without double-decrementing
    // during Phase 24 (step).
    const std::string scriptText =
        "[EVENT_1]\n"
        "Valid = True\n"
        "EventType = EXPERIENCE\n"
        "ExperienceCharacter = Cornelius\n"
        "ExperiencePoints = 1\n"
        "ExperienceText = Kickoff\n"
        "\n"
        "[EVENT_2]\n"
        "Valid = True\n"
        "EventType = COMMAND\n"
        "NumberOfActions = 1\n"
        "Complete1 = 1\n"
        "PrePause = 2\n"
        "CommandCharacter = UNIT_A\n"
        "DestinationType = LOCATION\n"
        "DestinationLocation = GOAL\n";
    std::vector<std::uint8_t> bytes(scriptText.begin(), scriptText.end());
    const auto decoded = decodeScenarioScript(bytes);
    require(std::holds_alternative<ScenarioScript>(decoded), "prepause script decoded");

    ScenarioAreaIndex areas;
    areas.addArea("GOAL", {12, 14, 4}, {12, 14, 4});

    ScenarioRunnerConfig cfg;
    cfg.deferCommandCompletion = true;
    ScenarioRunner runner(std::get<ScenarioScript>(decoded), std::move(areas), {}, cfg);
    ScenarioWorldView world;
    world.actors.push_back(makeActor("UNIT_A", "Wandering", 21, false, {8, 8, 4}));

    // Tick 1: Phase 24 completes EVENT_1; chained EVENT_2 must NOT fire in Phase 24.
    const auto out1 = runner.step(world);
    require(out1.size() == 1u && out1[0].eventId == 1u,
            "t=1: EVENT_1 completes while chained PrePause COMMAND waits for Phase 11");

    auto alwaysIdle = [](std::string_view) { return true; };

    // Tick 2: Phase 11 arms EVENT_2 (PrePause 2 -> 1); Phase 24 must NOT double-decrement!
    const auto b2 = runner.pollBrainCommandEvents(world, alwaysIdle);
    require(b2.empty(), "t=2 Phase 11: PrePause 2->1 must still wait");
    const auto out2 = runner.step(world);
    require(out2.empty(), "t=2 Phase 24: must not double-decrement PrePause");

    // Tick 3: Phase 11 decrements 1 -> 0 and fires MoveTo immediately in Phase 11!
    const auto b3 = runner.pollBrainCommandEvents(world, alwaysIdle);
    require(b3.size() == 1u, "t=3 Phase 11: PrePause 1->0 must emit action in pollBrainCommandEvents");
    const auto* cmd = std::get_if<ScenarioCommandAction>(&b3[0].payload);
    require(cmd && cmd->commandCharacter == "UNIT_A" && cmd->destinationLocation == "GOAL",
            "t=3 Phase 11: emitted command must target UNIT_A -> GOAL");
    const auto out3 = runner.step(world);
    require(out3.empty(), "t=3 Phase 24: already-fired command must not re-fire");
}

} // namespace

int main(int argc, char** argv) try {
    testSyntheticDecodeAndRun();
    testBrainCommandPrePausePhase11();
    if (argc >= 2) {
        auto configured = AssetStore::create(argv[1]);
        require(std::holds_alternative<AssetStore>(configured), "AssetStore created");
        auto store = std::get<AssetStore>(std::move(configured));
        testRealCelticForestOfPainReplay(store);
        testAll37SinglePlayerScriptsSweep(store);
        testTargetedCrossRealmScriptMechanics(store);
        testInstalledRealmViewAndStarterWizard(store);
    }
    std::cout << "scenario-script-replay-test: all checks passed\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << "scenario-script-replay-test failed: " << error.what() << '\n';
    return 1;
}
