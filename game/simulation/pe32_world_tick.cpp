#include "pe32_world_tick.hpp"

namespace mnm::game {

std::string_view pe32WorldTickPhaseName(Pe32WorldTickPhase phase) noexcept {
    switch (phase) {
    case Pe32WorldTickPhase::netProcessFrame: return "net_process_frame";
    case Pe32WorldTickPhase::incFrameCounter: return "inc_frame_counter";
    case Pe32WorldTickPhase::incGameTick: return "inc_game_tick";
    case Pe32WorldTickPhase::periodic512Check: return "periodic_512_check";
    case Pe32WorldTickPhase::globalHousekeeping: return "global_housekeeping";
    case Pe32WorldTickPhase::netComposeSend: return "net_compose_send";
    case Pe32WorldTickPhase::creatureBaseTick: return "creature_base_tick";
    case Pe32WorldTickPhase::teamControllers8: return "team_controllers_8";
    case Pe32WorldTickPhase::pathfindingScheduler: return "pathfinding_scheduler";
    case Pe32WorldTickPhase::creaturePoolAiCombat: return "creature_pool_ai_combat";
    case Pe32WorldTickPhase::corridorObstacles: return "corridor_obstacles";
    case Pe32WorldTickPhase::worldActorStep: return "world_actor_step";
    case Pe32WorldTickPhase::spellPoolTick: return "spell_pool_tick";
    case Pe32WorldTickPhase::magicMist: return "magic_mist";
    case Pe32WorldTickPhase::mapTilesAndLighting: return "map_tiles_and_lighting";
    case Pe32WorldTickPhase::vfxParticles: return "vfx_particles";
    case Pe32WorldTickPhase::worldObjects: return "world_objects";
    case Pe32WorldTickPhase::battleVictoryCheck: return "battle_victory_check";
    case Pe32WorldTickPhase::soundListener: return "sound_listener";
    case Pe32WorldTickPhase::netHostPump: return "net_host_pump";
    case Pe32WorldTickPhase::periodicMapUpdate: return "periodic_map_update";
    case Pe32WorldTickPhase::fowGrid: return "fow_grid";
    case Pe32WorldTickPhase::evtScriptVm: return "evt_script_vm";
    case Pe32WorldTickPhase::postSimHudRefresh: return "post_sim_hud_refresh";
    }
    return "unknown";
}

std::vector<Pe32WorldTickPhase> pe32OrderedWorldTickPhases(bool paused, bool fowEnabled) {
    std::vector<Pe32WorldTickPhase> phases;
    phases.reserve(24u);
    phases.push_back(Pe32WorldTickPhase::netProcessFrame);
    phases.push_back(Pe32WorldTickPhase::incFrameCounter);
    if (!paused) {
        phases.push_back(Pe32WorldTickPhase::incGameTick);
        phases.push_back(Pe32WorldTickPhase::periodic512Check);
    }
    phases.push_back(Pe32WorldTickPhase::globalHousekeeping);
    phases.push_back(Pe32WorldTickPhase::netComposeSend);
    phases.push_back(Pe32WorldTickPhase::creatureBaseTick);
    phases.push_back(Pe32WorldTickPhase::teamControllers8);
    phases.push_back(Pe32WorldTickPhase::pathfindingScheduler);
    phases.push_back(Pe32WorldTickPhase::creaturePoolAiCombat);
    phases.push_back(Pe32WorldTickPhase::corridorObstacles);
    phases.push_back(Pe32WorldTickPhase::worldActorStep);
    phases.push_back(Pe32WorldTickPhase::spellPoolTick);
    if (!paused) {
        phases.push_back(Pe32WorldTickPhase::magicMist);
        phases.push_back(Pe32WorldTickPhase::mapTilesAndLighting);
        phases.push_back(Pe32WorldTickPhase::vfxParticles);
        phases.push_back(Pe32WorldTickPhase::worldObjects);
        phases.push_back(Pe32WorldTickPhase::battleVictoryCheck);
        phases.push_back(Pe32WorldTickPhase::soundListener);
        phases.push_back(Pe32WorldTickPhase::netHostPump);
        phases.push_back(Pe32WorldTickPhase::periodicMapUpdate);
        if (fowEnabled)
            phases.push_back(Pe32WorldTickPhase::fowGrid);
        phases.push_back(Pe32WorldTickPhase::evtScriptVm);
    }
    return phases;
}

Pe32WorldTickReport executePe32WorldTick(Pe32WorldTickState& state,
                                         const Pe32WorldTickCallbacks& callbacks,
                                         bool recordPhases) {
    Pe32WorldTickReport report;
    auto mark = [&](Pe32WorldTickPhase phase) {
        if (recordPhases)
            report.executedPhases.push_back(phase);
    };

    // Pre-Phase 1 (0x0046afd8, G01): cmp [esi+0xfd62], 0; jne 0x0046b0d8.
    // Run first-tick lockstep/log bootstrap only on frame 0; skip directly to Phase 1 thereafter.
    if (state.frameCounter == 0u) {
        report.firstTickBootstrapRan = true;
        if (callbacks.firstTickBootstrap)
            callbacks.firstTickBootstrap();
    }

    // Phase 1: Lockstep command drain BEFORE frameCounter / g_gameTick increment (0x0046b444).
    mark(Pe32WorldTickPhase::netProcessFrame);
    if (callbacks.netProcessFrame && !callbacks.netProcessFrame(state.frameCounter)) {
        report.stalledByNetClient = true;
        report.frameCounterAfter = state.frameCounter;
        report.gameTickAfter = state.gameTick;
        return report;
    }

    // Phase 2: Monotonic frame counter increment (world->0xfd62, 0x0046b45c).
    mark(Pe32WorldTickPhase::incFrameCounter);
    ++state.frameCounter;

    // Phase 3 & Phase 6: Live-only g_gameTick increment (0x0046b488) and 512-tick hook (0x0046b5e8).
    if (!state.paused) {
        mark(Pe32WorldTickPhase::incGameTick);
        ++state.gameTick;
        if (state.stopTickCap != 0u && state.gameTick == state.stopTickCap)
            report.quitRequested = true;

        mark(Pe32WorldTickPhase::periodic512Check);
        if (pe32ShouldRunPeriodic512Hook(state.gameTick)) {
            report.periodic512Ran = true;
            if (callbacks.periodic512Hook)
                callbacks.periodic512Hook(state.gameTick);
        }
    }

    // Phase 7: Global mana/balance/system housekeeping (0x0046b60e).
    mark(Pe32WorldTickPhase::globalHousekeeping);
    if (callbacks.globalHousekeeping)
        callbacks.globalHousekeeping();

    // Phase 8: Outgoing lockstep frame compose/send (0x0046b65c..0x0046b70c).
    mark(Pe32WorldTickPhase::netComposeSend);
    if (callbacks.netComposeSend)
        callbacks.netComposeSend(state.frameCounter);

    // Phase 9: Per-creature base tick (0x0046b735 -> 0x00509e50).
    mark(Pe32WorldTickPhase::creatureBaseTick);
    if (callbacks.creatureBaseTick)
        callbacks.creatureBaseTick();

    // Phase 10: 8 team/wizard controller slots in ascending order (0x0046b74f..0x0046b795).
    mark(Pe32WorldTickPhase::teamControllers8);
    if (callbacks.teamController) {
        for (std::uint32_t slot = 0u; slot < kPe32TeamControllerCount; ++slot)
            callbacks.teamController(slot);
    }

    // Phase 11: Pathfinding scheduler (0x0046b79f -> 0x0052a780).
    mark(Pe32WorldTickPhase::pathfindingScheduler);
    if (callbacks.pathfindingScheduler)
        callbacks.pathfindingScheduler();

    // Phase 12: Creature pool AI / movement / melee combat (0x0046b7a9 -> 0x0052a9f0).
    mark(Pe32WorldTickPhase::creaturePoolAiCombat);
    if (callbacks.creaturePoolAiCombat)
        callbacks.creaturePoolAiCombat();

    // Phase 13: Corridor obstacle update (0, 1, or 10 steps, 0x0046b7bb / 0x0046b7d4).
    mark(Pe32WorldTickPhase::corridorObstacles);
    const std::uint32_t corridorSteps =
        pe32CorridorStepsForTick(state.corridorSingleFlag, state.corridorBurstFlag);
    report.corridorStepsRun = corridorSteps;
    if (callbacks.corridorObstacleStep) {
        for (std::uint32_t stepIdx = 0u; stepIdx < corridorSteps; ++stepIdx)
            callbacks.corridorObstacleStep(stepIdx);
    }

    // Phase 14: World-level actor/hazard step (0x0046b7de -> 0x004724c0).
    mark(Pe32WorldTickPhase::worldActorStep);
    if (callbacks.worldActorStep)
        callbacks.worldActorStep();

    // Phase 15: Spell/missile pool tick (0x0046b805 live, 0x0046b828 fixed 125 slots paused).
    mark(Pe32WorldTickPhase::spellPoolTick);
    const std::size_t spellSlots = pe32SpellPoolSlotCount(state.paused, state.activeSpellSlotCount);
    report.spellSlotsProcessed = spellSlots;
    if (callbacks.spellPoolTick)
        callbacks.spellPoolTick(spellSlots);

    // Phases 16..24: Gated on !paused (world->0xfd5a == 0).
    if (!state.paused) {
        // Phase 16: Magic Mist / fog cloud grid update (0x0046b847).
        mark(Pe32WorldTickPhase::magicMist);
        if (callbacks.magicMist)
            callbacks.magicMist();

        // Phase 17: Map animated tiles & dynamic lighting (0x0046b851, 0x0046b85b).
        mark(Pe32WorldTickPhase::mapTilesAndLighting);
        if (callbacks.mapTilesAndLighting)
            callbacks.mapTilesAndLighting();

        // Phase 18: Visual effects / particle pool update (0x0046b865).
        mark(Pe32WorldTickPhase::vfxParticles);
        if (callbacks.vfxParticles)
            callbacks.vfxParticles();

        // Phase 19a: World object/projectile systems (0x0046b86d, 0x0046b878).
        mark(Pe32WorldTickPhase::worldObjects);
        if (callbacks.worldObjects)
            callbacks.worldObjects();

        // Phase 19b: Battle victory/defeat evaluation (0x0046b87f -> 0x0046f5d0).
        mark(Pe32WorldTickPhase::battleVictoryCheck);
        if (callbacks.battleVictoryCheck)
            callbacks.battleVictoryCheck();

        // Phase 20: 3D sound listener update (0x0046b899 -> 0x00571300).
        mark(Pe32WorldTickPhase::soundListener);
        if (callbacks.soundListener)
            callbacks.soundListener();

        // Phase 21: Multiplayer host frame pump (0x0046b8ac -> 0x00536f00).
        mark(Pe32WorldTickPhase::netHostPump);
        if (callbacks.netHostPump && !callbacks.netHostPump(state.frameCounter)) {
            report.stalledByNetHost = true;
            report.frameCounterAfter = state.frameCounter;
            report.gameTickAfter = state.gameTick;
            return report;
        }

        // Phase 22: Periodic map update iff gameTick > world->0xfdea (0x0046b8ce).
        mark(Pe32WorldTickPhase::periodicMapUpdate);
        if (state.gameTick > state.nextPeriodicMapUpdateTick) {
            report.periodicMapUpdateRan = true;
            state.nextPeriodicMapUpdateTick = state.gameTick + state.mapUpdateInterval;
            if (callbacks.periodicMapUpdate)
                callbacks.periodicMapUpdate(state.gameTick);
        }

        // Phase 23: Fog-of-War grid update iff FOW enabled (0x0046b8f7).
        if (state.fowEnabled) {
            mark(Pe32WorldTickPhase::fowGrid);
            report.fowUpdated = true;
            if (callbacks.fowGrid)
                callbacks.fowGrid();
        }

        // Phase 24: EVT Script VM tick LAST in simulation core (0x0046b90b, 0x0046b915).
        mark(Pe32WorldTickPhase::evtScriptVm);
        report.evtVmRan = true;
        if (callbacks.evtScriptVm)
            callbacks.evtScriptVm();
    }

    // Phase 25: Post-simulation HUD, minimap, camera, and cursor refresh (0x0046b95f..0x0046ba49).
    if (callbacks.postSimHudRefresh) {
        mark(Pe32WorldTickPhase::postSimHudRefresh);
        callbacks.postSimHudRefresh();
    }

    report.frameCounterAfter = state.frameCounter;
    report.gameTickAfter = state.gameTick;
    return report;
}

std::optional<Pe32WorldObjectCoord> pe32FindFirstWorldObjectOfType(
    const std::vector<Pe32WorldObjectRecord>& objects,
    std::int32_t objectType) noexcept {
    // Exact 0x0056bf90..0x0056bff2: scan active world object pool 0x006b1248
    // in slot order via 0x00544d60, returning the first object with +0x2a == type.
    for (const auto& obj : objects) {
        if (obj.active && obj.objectType == objectType)
            return Pe32WorldObjectCoord{obj.x, obj.y, obj.z};
    }
    return std::nullopt;
}

bool pe32TerrainMorphChainHasIndestructibleOrCycle(
    std::uint32_t terrainId,
    const std::vector<Pe32TerrainMorphEntry>& terrainCatalog) noexcept {
    // Exact 0x00472e30..0x00472e89: walk destroyedMorphKind (+0xa4) on TerrainDef[]
    // (0x656608, stride 0x164 / 356 B); return true on blastResistance (+0x9c) == 0xff
    // or self-loop (next == cur) / cycle, false on null morph (next == 0).
    if (terrainId >= terrainCatalog.size())
        return false;
    std::uint32_t cur = terrainId;
    for (std::size_t step = 0u; step < terrainCatalog.size(); ++step) {
        const auto& rec = terrainCatalog[cur];
        if (rec.blastResistance9c == kPe32TerrainIndestructibleBlastResistance)
            return true;
        const std::uint32_t next = rec.destroyedMorphKindA4;
        if (next == 0u)
            return false;
        if (next == cur)
            return true;
        if (next >= terrainCatalog.size())
            return false;
        cur = next;
    }
    // Multi-node cycle in destroyedMorphKind chain -> never terminates at air (0).
    return true;
}

} // namespace mnm::game
