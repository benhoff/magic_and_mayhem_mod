#include "../game/simulation/doors_gates.hpp"
#include "../game/simulation/scenario_runner.hpp"
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

using namespace mnm::assets;
using namespace mnm::game;

void require(bool cond, const char* msg) {
    if (!cond)
        throw std::runtime_error(msg);
}

template <class Fn>
void requireThrows(Fn&& fn, const char* msg) {
    bool threw = false;
    try {
        fn();
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    require(threw, msg);
}

// 1. Canonical installed CFG/doors.cfg catalog + buildDoorCatalog conversion.
void testDoorCatalog() {
    const auto canon = canonicalInstalledDoorCatalog();
    require(canon.specs.size() == 4, "canonical door catalog must define DOOR_0..DOOR_3");
    const auto* d0 = canon.find(0);
    const auto* d1 = canon.find(1);
    const auto* d3 = canon.find(3);
    require(d0 && d0->tileHeight == 4 && d0->openAnim == 32 && d0->closeAnim == 38 &&
                d0->soundNum == 1012 && !d0->requiredObjectNum.has_value(),
            "DOOR_0 canonical parameters mismatch");
    require(d1 && d1->tileHeight == 4 && d1->openAnim == 98 && d1->closeAnim == 102 &&
                d1->soundNum == 1012 && !d1->requiredObjectNum.has_value(),
            "DOOR_1 canonical parameters mismatch");
    require(d3 && d3->openAnim == 98 && d3->closeAnim == 102, "DOOR_3 mismatch");
    require(canon.find(99) == nullptr, "unknown door type should return nullptr");

    DoorConfigCatalog cfg;
    cfg.validConfig = true;
    cfg.declaredCount = 2;
    cfg.doors.push_back({5u, 3, 50, 51, 1012, 120}); // Key-gated by The Grail (120)
    cfg.doors.push_back({2u, 6, 98, 102, 1012, std::nullopt});
    const auto built = buildDoorCatalog(cfg);
    require(built.specs.size() == 2 && built.specs[0].doorTypeId == 2u &&
                built.specs[1].doorTypeId == 5u &&
                built.specs[1].requiredObjectNum == 120,
            "buildDoorCatalog did not sort or preserve key ObjectNum");
}

// 2. Key-object locking, key consumption vs permanent relic, owner gate, and 3D column blocking.
void testKeyLocksAndColumnBlocking() {
    DoorCatalog cat = canonicalInstalledDoorCatalog();
    cat.specs[0].openDurationTicks = 2u;
    cat.specs[0].closeDurationTicks = 2u;

    DoorGateSystem sys(cat);

    // 2x1 doorway at (10..11, 5, z=2) with inherited height 4 -> 8 cells z=2..5.
    DoorInstance keyDoor;
    keyDoor.doorTypeId = 0u;
    keyDoor.name = "Vault Gate";
    keyDoor.minCorner = {10, 5, 2};
    keyDoor.maxCorner = {11, 5, 2};
    keyDoor.closedTileKind = 1334;
    keyDoor.openTileKind = 0;
    keyDoor.requiredObjectNum = 121; // Golden Fleece key
    keyDoor.consumeKeyOnUnlock = true;
    keyDoor.allowedOwner = 0; // Cornelius's faction only
    const std::uint32_t id = sys.addDoor(keyDoor);

    const auto* d = sys.findDoor(id);
    require(d && d->lockMode == DoorLockMode::keyObject && d->tileHeight == 4,
            "key door should auto-set keyObject lock mode and inherit height 4");
    require(d->occupiedCells().size() == 8u, "2x1x4 door must occupy 8 cells");
    require(sys.isCellBlocked({10, 5, 2}) && sys.isCellBlocked({11, 5, 5}) &&
                !sys.isCellBlocked({10, 5, 6}) && !sys.isCellBlocked({10, 5, 1}),
            "3D vertical column blocking bounds mismatch");
    require(sys.allBlockedCells().size() == 8u, "allBlockedCells count mismatch");

    // Unauthorized enemy owner rejected even with key.
    DoorActorProbe enemy{"Camulos", 1, {10, 4, 2}, true, {121}};
    require(sys.tryOpen(id, enemy) == DoorInteractionResult::unauthorizedOwner,
            "enemy owner should be rejected on owner-gated door");

    // Player without key rejected and emits blockedMissingKey.
    DoorActorProbe corneliusNoKey{"Cornelius", 0, {10, 4, 2}, true, {7, 26}};
    DoorStepResult resNoKey;
    require(sys.tryOpen(id, corneliusNoKey, &resNoKey) == DoorInteractionResult::lockedMissingKey,
            "player without required key must be refused");
    require(resNoKey.events.size() == 1 &&
                resNoKey.events[0].kind == DoorEventKind::blockedMissingKey &&
                resNoKey.events[0].objectId == 121,
            "missing key refusal did not emit blockedMissingKey event");
    require(sys.isCellBlocked({10, 5, 2}), "door must remain blocking when key is missing");

    // Player with key unlocks, consumes key, starts opening animation, and unblocks after 2 ticks.
    DoorActorProbe corneliusWithKey{"Cornelius", 0, {10, 4, 2}, true, {121}};
    DoorStepResult resOpen;
    require(sys.tryOpen(id, corneliusWithKey, &resOpen) == DoorInteractionResult::unlockedAndOpened,
            "player with key should unlock and open door");
    require(resOpen.consumedKeys.size() == 1 && resOpen.consumedKeys[0].first == "Cornelius" &&
                resOpen.consumedKeys[0].second == 121,
            "single-use key was not recorded in consumedKeys");
    require(sys.findDoor(id)->state == DoorState::opening && sys.isCellBlocked({10, 5, 2}),
            "opening door must keep blocking until animation completes");

    const auto s1 = sys.step({corneliusWithKey});
    require(sys.findDoor(id)->state == DoorState::opening && s1.terrainDeltas.empty(),
            "door opened prematurely on tick 1 of 2");
    const auto s2 = sys.step({corneliusWithKey});
    require(sys.findDoor(id)->state == DoorState::open && !sys.isCellBlocked({10, 5, 2}) &&
                sys.allBlockedCells().empty(),
            "door did not finish opening and unblock passage on tick 2");
    require(s2.terrainDeltas.size() == 8u && s2.terrainDeltas[0].passable &&
                s2.terrainDeltas[0].tileKind == 0,
            "door open did not emit 8 passable terrain deltas");
    require(s2.events.size() == 1 && s2.events[0].kind == DoorEventKind::opened &&
                s2.events[0].animationId == 32 && s2.events[0].soundId == 1012,
            "door open event missing OpenAnims=32 or SoundNum=1012");
}

// 3. Proximity auto-open, occupant-safe close refusal, mid-close re-open, and clear auto-close.
void testProximityAndOccupantSafeAutoClose() {
    DoorCatalog cat = canonicalInstalledDoorCatalog();
    cat.specs[1].openDurationTicks = 1u;
    cat.specs[1].closeDurationTicks = 2u;

    DoorGateSystem sys(cat);
    DoorInstance proxDoor;
    proxDoor.doorTypeId = 1u;
    proxDoor.name = "Temple Gate";
    proxDoor.minCorner = {20, 20, 1};
    proxDoor.maxCorner = {20, 21, 1};
    proxDoor.closedTileKind = 539;
    proxDoor.proximityAutoOpen = true;
    proxDoor.proximityRadius = 2;
    proxDoor.autoCloseDelayTicks = 2u;
    const std::uint32_t id = sys.addDoor(proxDoor);

    // Actor far away -> stays closed.
    DoorActorProbe farActor{"Cornelius", 0, {10, 10, 1}, true, {}};
    (void)sys.step({farActor});
    require(sys.findDoor(id)->state == DoorState::closed, "far actor must not trigger proximity door");

    // Actor walks within radius 2 -> begins opening on step 1, opens on step 2.
    DoorActorProbe nearActor{"Cornelius", 0, {18, 20, 1}, true, {}};
    const auto stApproach = sys.step({nearActor});
    require(sys.findDoor(id)->state == DoorState::opening && !stApproach.events.empty() &&
                stApproach.events[0].animationId == 98,
            "proximity actor should trigger DOOR_1 opening (anim 98)");
    (void)sys.step({nearActor});
    require(sys.findDoor(id)->state == DoorState::open, "proximity door did not reach open state");

    // Actor standing inside doorway blocks manual close and resets auto-close timer.
    DoorActorProbe insideActor{"Cornelius", 0, {20, 20, 1}, true, {}};
    DoorStepResult closeBlocked;
    require(sys.tryClose(id, {insideActor}, &closeBlocked) == DoorInteractionResult::blockedByOccupant,
            "manual close must refuse while actor occupies doorway");
    require(closeBlocked.events.size() == 1 &&
                closeBlocked.events[0].kind == DoorEventKind::closeDeferredOccupant,
            "blocked close did not emit closeDeferredOccupant");
    for (int i = 0; i < 4; ++i) {
        (void)sys.step({insideActor});
        require(sys.findDoor(id)->state == DoorState::open,
                "door must stay open while actor occupies doorway");
    }

    // Actor walks away -> after 2 clear ticks door starts closing (emitting blocking deltas).
    (void)sys.step({farActor});
    require(sys.findDoor(id)->state == DoorState::open, "auto-close fired before delay elapsed");
    const auto stStartClose = sys.step({farActor});
    require(sys.findDoor(id)->state == DoorState::closing && !stStartClose.terrainDeltas.empty() &&
                !stStartClose.terrainDeltas[0].passable &&
                stStartClose.terrainDeltas[0].tileKind == 539,
            "auto-close did not begin closing and emit blocking terrain deltas");

    // If actor rushes back into doorway mid-closing, door smoothly re-opens!
    const auto stReopen = sys.step({insideActor});
    require(sys.findDoor(id)->state == DoorState::open && !sys.isCellBlocked({20, 20, 1}) &&
                !stReopen.terrainDeltas.empty() && stReopen.terrainDeltas[0].passable,
            "mid-closing doorway entry must smoothly re-open door");

    // Actor leaves again -> finishes full close cycle to DoorState::closed.
    (void)sys.step({farActor}); // clear 1
    (void)sys.step({farActor}); // clear 2 -> closing (remaining=2)
    require(sys.findDoor(id)->state == DoorState::closing, "door did not restart closing");
    (void)sys.step({farActor}); // remaining=1
    const auto stClosed = sys.step({farActor}); // remaining=0 -> closed
    require(sys.findDoor(id)->state == DoorState::closed && sys.isCellBlocked({20, 20, 1}),
            "door did not finish closing");
    require(!stClosed.events.empty() && stClosed.events.back().kind == DoorEventKind::closed &&
                stClosed.events.back().animationId == 102,
            "closed event missing DOOR_1 CloseAnims=102");
}

// 4. Script-sealed doors + ScenarioRunner TerrainEvent DESTRUCTION / CREATION integration.
void testScenarioScriptDoorBridge() {
    ScenarioAreaIndex areas;
    areas.addArea("CV00 Multi Tavern Door", {30, 12, 2}, {31, 12, 2});
    areas.addArea("CF02 Percival's Door", {40, 18, 2}, {40, 19, 2});
    areas.addArea("CF52 Bridge Trigger", {5, 5, 2}, {6, 6, 2});

    ScenarioScript script;
    // E1: Open tavern door via TerrainEvent = DESTRUCTION on tick 1.
    {
        ScenarioEvent ev;
        ev.id = 1;
        ev.type = ScenarioEventType::trap;
        ev.comment = "Once Yoerick at door, open it.";
        ev.trap.trapTargetLocation = "CV00 Multi Tavern Door";
        ev.trap.terrainEvent = "DESTRUCTION";
        script.events.push_back(ev);
    }
    // E2: Seal Percival's Door via TerrainEvent = CREATION (CreatedTerrain = 1746) after E1.
    {
        ScenarioEvent ev;
        ev.id = 2;
        ev.type = ScenarioEventType::trap;
        ev.completeIds = {1};
        ev.comment = "Seal Percival's Door behind party.";
        ev.trap.trapTargetLocation = "CF02 Percival's Door";
        ev.trap.terrainEvent = "CREATION";
        ev.trap.createdTerrain = 1746;
        script.events.push_back(ev);
    }
    // E3: Non-door terrain event (bridge collapse) skipped when doorsAndGatesOnly=true.
    {
        ScenarioEvent ev;
        ev.id = 3;
        ev.type = ScenarioEventType::trap;
        ev.comment = "Collapse wooden bridge.";
        ev.trap.trapTargetLocation = "CF52 Bridge Trigger";
        ev.trap.terrainEvent = "DESTRUCTION";
        script.events.push_back(ev);
    }

    DoorGateSystem doors;
    const std::size_t registered = doors.registerDoorsFromScript(script, areas, 0u, true);
    require(registered == 2u, "expected exactly 2 door/gate locations registered from script");

    const auto* tavern = doors.findDoorByLocation("cv00 multi tavern door");
    const auto* percival = doors.findDoorByLocation("CF02 Percival's Door");
    require(tavern && tavern->state == DoorState::closed &&
                tavern->lockMode == DoorLockMode::scriptSealed,
            "DESTRUCTION script door should start closed + scriptSealed");
    require(percival && percival->state == DoorState::open &&
                percival->closedTileKind == 1746,
            "CREATION script door should start open with closedTileKind=1746");
    require(doors.findDoorByLocation("CF52 Bridge Trigger") == nullptr,
            "non-door bridge trap should be skipped when doorsAndGatesOnly=true");

    // Manual open on scriptSealed door must be refused with lockedScriptSealed.
    DoorActorProbe cornelius{"Cornelius", 0, {30, 11, 2}, true, {}};
    DoorStepResult sealedRes;
    require(doors.tryOpen(tavern->id, cornelius, &sealedRes) ==
                DoorInteractionResult::lockedScriptSealed,
            "script-sealed door must refuse manual open");
    require(sealedRes.events.size() == 1 &&
                sealedRes.events[0].kind == DoorEventKind::blockedScriptSealed,
            "script-sealed refusal did not emit blockedScriptSealed event");

    // Step ScenarioRunner and apply emitted ScenarioTrapActions to DoorGateSystem.
    RealmScenarioRegion region;
    region.id = 4;
    region.armies.push_back({0, "Cornelius", 0, {ArmyRelation::self}});
    ScenarioRunner runner(script, areas, ScenarioDiplomacyState::fromRegion(region));
    ScenarioWorldView view;
    const auto actions = runner.step(view);
    DoorStepResult trapOut;
    std::size_t appliedTotal = 0;
    for (const auto& act : actions) {
        if (act.type == ScenarioEventType::trap) {
            appliedTotal += doors.applyScenarioTrap(
                std::get<ScenarioTrapAction>(act.payload), &trapOut);
        }
    }
    require(appliedTotal == 2u, "expected both DESTRUCTION and CREATION traps applied");
    require(doors.findDoor(tavern->id)->state == DoorState::destroyed &&
                !doors.isCellBlocked({30, 12, 2}),
            "DESTRUCTION trap did not open/destroy tavern door");
    require(doors.findDoor(percival->id)->state == DoorState::closed &&
                doors.isCellBlocked({40, 18, 2}) &&
                doors.findDoor(percival->id)->closedTileKind == 1746,
            "CREATION trap did not seal/close Percival's Door with tile 1746");
    require(trapOut.terrainDeltas.size() == 16u,
            "expected 8 passable deltas (tavern) + 8 blocking deltas (Percival)");

    // Script unlock helper unlocks and opens a sealed door.
    DoorStepResult unlockOut;
    require(doors.unlockByScript(percival->id, true, &unlockOut), "unlockByScript failed");
    require(doors.findDoor(percival->id)->lockMode == DoorLockMode::unlocked &&
                doors.findDoor(percival->id)->state == DoorState::opening,
            "unlockByScript(alsoOpen=true) did not unlock and start opening");
}

// 5. Deterministic MNMDR01 binary checkpoint round-trip & strict corruption controls.
void testBinaryCheckpointAndNegatives() {
    DoorGateSystem sys;
    DoorInstance d1;
    d1.doorTypeId = 0u;
    d1.name = "Gate Alpha";
    d1.locationName = "Loc_Alpha";
    d1.minCorner = {4, 4, 1};
    d1.maxCorner = {5, 4, 1};
    d1.closedTileKind = 1333;
    d1.requiredObjectNum = 120;
    d1.consumeKeyOnUnlock = false;
    d1.allowedOwner = 0;
    d1.proximityAutoOpen = true;
    d1.proximityRadius = 2;
    d1.autoCloseDelayTicks = 5u;
    const auto id1 = sys.addDoor(d1);

    DoorActorProbe cornelius{"Cornelius", 0, {4, 3, 1}, true, {120}};
    (void)sys.tryOpen(id1, cornelius);
    (void)sys.step({cornelius});
    (void)sys.step({cornelius});

    const Bytes encoded = encodeDoorSystemState(sys);
    auto decoded = decodeDoorSystemState(encoded);
    require(encodeDoorSystemState(decoded) == encoded, "MNMDR01 canonical re-encode mismatch");
    require(decoded.tick() == sys.tick() && decoded.doors().size() == 1u &&
                decoded.findDoor(id1)->state == DoorState::opening &&
                decoded.findDoor(id1)->transitionRemainingTicks ==
                    sys.findDoor(id1)->transitionRemainingTicks,
            "MNMDR01 decoded state fields mismatch");

    // Post-resume determinism check: stepping both produces identical state bytes.
    for (int i = 0; i < 10; ++i) {
        (void)sys.step({cornelius});
        (void)decoded.step({cornelius});
    }
    require(encodeDoorSystemState(sys) == encodeDoorSystemState(decoded),
            "post-resume door stepping diverged");

    // Negative controls: truncation, bad magic, bad version, trailing byte, invalid enum.
    for (std::size_t cut : {std::size_t{0}, std::size_t{4}, std::size_t{8},
                            encoded.size() / 2, encoded.size() - 1}) {
        Bytes trunc(encoded.begin(), encoded.begin() + static_cast<std::ptrdiff_t>(cut));
        requireThrows([&] { (void)decodeDoorSystemState(trunc); },
                      "truncated MNMDR01 must throw");
    }
    {
        auto badMagic = encoded;
        badMagic[0] ^= 0xffu;
        requireThrows([&] { (void)decodeDoorSystemState(badMagic); },
                      "bad MNMDR01 magic must throw");
    }
    {
        auto badVer = encoded;
        badVer[8] = 99u;
        requireThrows([&] { (void)decodeDoorSystemState(badVer); },
                      "unsupported MNMDR01 version must throw");
    }
    {
        auto trailing = encoded;
        trailing.push_back(0x42u);
        requireThrows([&] { (void)decodeDoorSystemState(trailing); },
                      "trailing MNMDR01 byte must throw");
    }
    {
        // Reject oversized footprint span on addDoor.
        DoorInstance huge;
        huge.minCorner = {0, 0, 1};
        huge.maxCorner = {40, 0, 1};
        requireThrows([&] { (void)sys.addDoor(huge); },
                      "oversized door footprint must throw");
    }
}

// 6. Exact PE32 door rules: 0x004F35D0 recursive orthogonal chain, spanMultiplier,
//    hardcoded sound 813, 0x0050F850 wizard-only key 51/16 unlock, and COLLAPSE traps.
void testPe32DoorRulesAndCollapseTraps() {
    DoorGateSystem sys;
    sys.setPe32RulesEnabled(true);

    DoorInstance left;
    left.doorTypeId = 0u;
    left.name = "Arena Left Leaf";
    left.minCorner = {10, 10, 1};
    left.maxCorner = {10, 10, 1};
    left.tileHeight = 4;
    left.spanMultiplier = pe32DoorSpanMultiplier(1, 2, 1); // 2 -> 8 vertical slices
    left.lockMode = DoorLockMode::keyObject;
    left.requiredObjectNum = 51;
    left.consumeKeyOnUnlock = true;
    const auto leftId = sys.addDoor(left);

    DoorInstance right;
    right.doorTypeId = 0u;
    right.name = "Arena Right Leaf";
    right.minCorner = {11, 10, 1}; // Orthogonally adjacent (+1, 0)
    right.maxCorner = {11, 10, 1};
    right.tileHeight = 4;
    right.spanMultiplier = 2;
    right.lockMode = DoorLockMode::keyObject;
    right.requiredObjectNum = 51;
    const auto rightId = sys.addDoor(right);

    require(sys.findDoor(leftId)->occupiedCells().size() == 4u,
            "PE32 OpenDoor (0x004f372c..0x004f37c4) clears exactly Height (4) vertical slices");

    // Non-wizard creature (species 1 = Redcap) cannot unlock locked door even carrying key 51.
    DoorActorProbe redcap{"Redcap", 0, {10, 9, 1}, true, {51}, 1, false};
    require(sys.tryOpen(leftId, redcap) == DoorInteractionResult::lockedMissingKey,
            "non-wizard must be refused on PE32 locked door even when holding key 51");

    // Wizard (species 0) with Hand of Glory (16) unlocks left leaf, emits sound 813,
    // and recursively opens orthogonally adjacent right leaf in one step.
    DoorActorProbe wizard{"Cornelius", 0, {10, 9, 1}, true, {16}, 0, false};
    DoorStepResult chainOut;
    require(sys.tryOpen(leftId, wizard, &chainOut) == DoorInteractionResult::unlockedAndOpened,
            "wizard with key 16 must unlock PE32 locked door");
    require(sys.findDoor(leftId)->state == DoorState::open &&
                sys.findDoor(rightId)->state == DoorState::open,
            "PE32 OpenDoor must recursively open orthogonally adjacent door leaf");
    bool saw813 = false;
    for (const auto& ev : chainOut.events) {
        if (ev.kind == DoorEventKind::opened && ev.soundId == kPe32DoorHardcodedSoundId)
            saw813 = true;
    }
    require(saw813, "PE32 OpenDoor must emit hardcoded sound 813 (0x032D)");
    require(chainOut.terrainDeltas.size() == 8u,
            "opening both 1x1x4 leaves must emit 8 passable terrain deltas");

    // GAP-512B-31: toroidal XY wrap across map seam (x=0 <-> x=31) for proximity & chain.
    {
        DoorGateSystem wrapSys;
        wrapSys.setPe32RulesEnabled(true);
        wrapSys.setMapDimensions(32, 32);

        DoorInstance westSeam;
        westSeam.doorTypeId = 0u;
        westSeam.name = "West Seam Leaf";
        westSeam.minCorner = {0, 5, 1};
        westSeam.maxCorner = {0, 5, 1};
        westSeam.tileHeight = 2;
        westSeam.lockMode = DoorLockMode::unlocked;
        const auto westId = wrapSys.addDoor(westSeam);

        DoorInstance eastSeam;
        eastSeam.doorTypeId = 0u;
        eastSeam.name = "East Seam Leaf";
        eastSeam.minCorner = {31, 5, 1};
        eastSeam.maxCorner = {31, 5, 1};
        eastSeam.tileHeight = 2;
        eastSeam.lockMode = DoorLockMode::unlocked;
        const auto eastId = wrapSys.addDoor(eastSeam);

        // Actor at x=31, y=4 is diagonally/orthogonally adjacent across wrap to (0, 5).
        DoorActorProbe seamWalker{"Cornelius", 0, {31, 4, 1}, true, {}, 0, false};
        DoorStepResult wrapOut;
        require(wrapSys.tryOpen(westId, seamWalker, &wrapOut) == DoorInteractionResult::opened,
                "toroidal XY wrap must accept proximity across map x=31 <-> x=0 seam");
        require(wrapSys.findDoor(westId)->state == DoorState::open &&
                    wrapSys.findDoor(eastId)->state == DoorState::open,
                "toroidal XY wrap must chain orthogonal door open across x=0 <-> x=31 seam");
    }

    // Greek Arena COLLAPSE terrain trap registers and destroys door cleanly.
    ScenarioAreaIndex areas;
    areas.addArea("GA01 Cell Two Door", {20, 20, 1}, {21, 20, 1});
    ScenarioScript script;
    ScenarioEvent ev;
    ev.id = 1;
    ev.type = ScenarioEventType::trap;
    ev.comment = "Collapse door into cell 2";
    ev.trap.trapTargetLocation = "GA01 Cell Two Door";
    ev.trap.terrainEvent = "COLLAPSE";
    script.events.push_back(ev);

    DoorGateSystem arenaDoors;
    require(arenaDoors.registerDoorsFromScript(script, areas, 0u, true) == 1u,
            "COLLAPSE door trap must register in DoorGateSystem");
    ScenarioTrapAction trapAct;
    trapAct.trapTargetLocation = "GA01 Cell Two Door";
    trapAct.terrainEvent = "COLLAPSE";
    DoorStepResult collapseOut;
    require(arenaDoors.applyScenarioTrap(trapAct, &collapseOut) == 1u &&
                arenaDoors.findDoorByLocation("GA01 Cell Two Door")->state == DoorState::destroyed,
            "COLLAPSE trap must open/destroy registered door");

    // Medieval 7 regression: floor switches/buttons containing "Gate" (e.g. "M102 Gate Button"
    // / "Change switch graphic") must NOT be registered as blocking doors, while the actual
    // "M102 Main Gate" COLLAPSE trap must still register.
    ScenarioAreaIndex gardenAreas;
    gardenAreas.addArea("M102 Gate Button", {44, 71, 6}, {44, 71, 6});
    gardenAreas.addArea("M102 Main Gate", {46, 69, 6}, {53, 69, 14});
    ScenarioScript gardenScript;
    ScenarioEvent btnEv;
    btnEv.id = 64;
    btnEv.type = ScenarioEventType::trap;
    btnEv.comment = "Change switch graphic";
    btnEv.trap.trapTargetLocation = "M102 Gate Button";
    btnEv.trap.terrainEvent = "CREATION";
    btnEv.trap.createdTerrain = 2162;
    gardenScript.events.push_back(btnEv);
    ScenarioEvent gateEv;
    gateEv.id = 65;
    gateEv.type = ScenarioEventType::trap;
    gateEv.comment = "Collapse main gate";
    gateEv.trap.trapTargetLocation = "M102 Main Gate";
    gateEv.trap.terrainEvent = "COLLAPSE";
    gardenScript.events.push_back(gateEv);

    DoorGateSystem gardenDoors;
    require(gardenDoors.registerDoorsFromScript(gardenScript, gardenAreas, 0u, true) == 1u,
            "floor switch named 'M102 Gate Button' must not register as a blocking door");
    require(gardenDoors.findDoorByLocation("M102 Gate Button") == nullptr,
            "gate button switch must not be present in DoorGateSystem");
    require(gardenDoors.findDoorByLocation("M102 Main Gate") != nullptr,
            "actual M102 Main Gate COLLAPSE trap must register in DoorGateSystem");
}

} // namespace

int main() try {
    testDoorCatalog();
    testKeyLocksAndColumnBlocking();
    testProximityAndOccupantSafeAutoClose();
    testScenarioScriptDoorBridge();
    testBinaryCheckpointAndNegatives();
    testPe32DoorRulesAndCollapseTraps();
    std::cout << "doors-gates-test: all checks passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "doors-gates-test FAIL: " << e.what() << '\n';
    return 1;
}
