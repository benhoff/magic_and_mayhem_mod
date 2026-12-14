#pragma once
/* Unified guarded state-only scene pass composing SM03–SM12 native-owned
 * subsystems for No-CD 40209ca7 (SM13).
 *
 * Composes:
 *   - SM03–SM08: effect stale-head unlink (0x49bd20 / 0x49a600), creature
 *     occupancy bit-0 repair (cell+10 |= 1), local first-discovery sight
 *     propagation (0x506220 / 0x466870 / 0x508ca0), advancing World support
 *   - SM09: native-owned visual history ring, attachments, target markers,
 *     selection markers and health-bar placements (scene_visual_state.h)
 *   - SM10: native-owned 3-bit terrain occlusion flags, view/dirty/complete
 *     cache, reverse-visibility sweep and water-layer nonWaterCount
 *     (scene_terrain_occlusion.h)
 *   - SM11: native-owned ground/creature/artifact picking, RLE hit tests,
 *     mode-3 box-select marks (actor+0x74), Raise-Dead (spell == 52)
 *     eligibility, hover resolution and publication of ONLY the 6 interaction
 *     globals (scene_picking_state.h)
 *   - SM12: queue retirement, optional active target-marker clear, deferred
 *     CW/CCW camera rotation (0x508a10 / 0x4945f0 / 0x556330) and ambient
 *     water volume derivation from SM10's nonWaterCount (scene_consumer_retire.h)
 *
 * Original draw-queue rows (scene+0x229), queue cursor/count (scene+0x22d/+0x231),
 * submission counter (0x6e8db0), queue-slot globals (0x6c3750, 0x657d40),
 * scene pick scratch (scene+0x1e9..+0x1f4), PE32 terrain occlusion bits/cache
 * and PE32 actor visual history (+0x754..+0x777) remain untouched.
 */
#include "scene_visual_state.h"
#include "scene_terrain_occlusion.h"
#include "scene_picking_state.h"
#include "scene_consumer_retire.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    MnmCreatureDrawMemory mem;
    int (*ownsReviewedInput)(void* context, MnmDrawU32 sceneAddr);
    int (*unlinkEffect)(void* context, MnmDrawU32 effectAddr, MnmDrawU32 cellAddr);
    int (*cutEffect)(void* context, MnmDrawU32 effectAddr, MnmDrawU32 cellAddr);
    int (*isLocalActor)(void* context, MnmDrawU32 actorAddr);
    MnmDrawU32 (*findCommander)(void* context, MnmDrawU32 ownerTable, MnmDrawU32 player);
    int (*propagateSight)(void* context, MnmDrawU32 actorAddr, MnmDrawU32 flag,
                          MnmDrawU32 player, MnmDrawU32 source);
    int (*refreshActor)(void* context, MnmDrawU32 actorAddr);
    int (*refreshEffect)(void* context, MnmDrawU32 effectAddr);
    int (*refreshRotHelper)(void* context, MnmDrawU32 helperAddr, MnmDrawU32 newView);
    int (*applyWaterVolume)(void* context, int nonWaterCount);
} MnmGuardedPassServices;

typedef struct {
    MnmVisualHistoryStore history;
    MnmTargetMarkerStore markers;
    MnmNativeBarQueue bars;
    MnmTerrainOcclusionState occlusion;
    MnmScenePickState pick;
    MnmSceneConsumerState consumer;

    MnmTerrainQueueRow* terrainRows;
    MnmDrawU32 terrainRowCount;
    MnmDrawU32 terrainRowCapacity;

    int frameActive;
    MnmDrawU32 frameTick;
    MnmDrawU32 view;
    MnmDrawU32 cutLevel;
    MnmDrawU32 localPlayer;
    MnmDrawU32 mapAddr;
    MnmDrawU32 mapCellsBase;
    MnmDrawU32 mapWidth;
    MnmDrawU32 mapHeight;
    MnmDrawU32 mapLevels;
    int occlusionEnabled;
    int waterEnabled;
    MnmDrawU32 waterLayer;
    MnmDrawU32 fogEnabled;
    int clearActiveMarkers;

    /* Per-frame telemetry and last native actor visual output. */
    MnmDrawU32 cellsVisited;
    MnmDrawU32 effectsUnlinked;
    MnmDrawU32 effectsCut;
    MnmDrawU32 occupancyRepaired;
    MnmDrawU32 sightDiscoveries;
    MnmDrawU32 actorsVisited;
    MnmDrawU32 artifactsVisited;
    MnmDrawU32 boxSelectedCount;
    MnmDrawU32 lastSwept;
    MnmDrawU32 lastCulled;
    MnmActorVisualOutput lastActorVisual;
} MnmSceneGuardedPass;

typedef struct {
    MnmDrawU32 cellAddr;
    MnmDrawU32 cellIndex;
    MnmDrawU32 cellX;
    MnmDrawU32 cellY;
    MnmDrawU32 level;
    int anchorX;
    int anchorY;

    MnmDrawU32 terrainCatalog;
    MnmDrawU32 terrainBag;
    int basePriority;
    int light;
    int layerRamp;
    int shadeQuantum;
    MnmDrawU32 palette;
    MnmDrawU32 concealMode;
    MnmDrawU32 concealPlayer;

    MnmDrawU32 actorPoolAddr;
    MnmDrawU32 effectPoolAddr;
    MnmDrawU32 artPoolAddr;
    MnmDrawU32 artDefTable;
    MnmDrawU32 artBag;
    MnmDrawU32 actorBag;

    MnmDrawU32 artView;
    int wrap;
    MnmDrawU32 generation;
    int allowRepeat;
    MnmDrawU32 suppress6899c9;
    MnmDrawU32 ownerTableAddr;
    MnmDrawU32 typeTableAddr;
    MnmDrawU32 table5e586cAddr;
} MnmGuardedCellVisitParams;

static inline int mnm_gp_read16(MnmCreatureDrawMemory m, MnmDrawU32 p,
                                MnmDrawU32 offset, MnmDrawU32* value) {
    MnmDrawU8 b[2];
    if (!m.read || p > 0xffffffffu - offset || !m.read(m.context, p + offset, b, 2u))
        return 0;
    *value = (MnmDrawU32)b[0] | ((MnmDrawU32)b[1] << 8);
    return 1;
}

static inline int mnm_gp_write16(MnmCreatureDrawMemory m, MnmDrawU32 p,
                                 MnmDrawU32 offset, MnmDrawU32 value) {
    MnmDrawU8 b[2];
    if (!m.write || p > 0xffffffffu - offset) return 0;
    b[0] = (MnmDrawU8)(value & 0xffu);
    b[1] = (MnmDrawU8)((value >> 8) & 0xffu);
    return m.write(m.context, p + offset, b, 2u);
}

static inline int mnm_gp_pick_write_adapter(void* context, MnmDrawU32 address,
                                            const void* src, MnmDrawU32 size) {
    MnmCreatureDrawMemory* m = (MnmCreatureDrawMemory*)context;
    if (!m || !m->write) return 0;
    return m->write(m->context, address, src, size);
}

static inline int mnm_guarded_pass_init(MnmSceneGuardedPass* pass,
                                        MnmVisualHistorySlot* historySlots,
                                        MnmDrawU32 historyCapacity,
                                        MnmDrawU32* markerCounts,
                                        MnmDrawU32 markerCapacity,
                                        MnmNativeBarEntry* barEntries,
                                        MnmDrawU32 barCapacity,
                                        MnmDrawU8* occCellFlags,
                                        MnmDrawU32 occCellCapacity,
                                        MnmDrawU8* occMask,
                                        MnmDrawU32 occMaskBytes,
                                        MnmTerrainQueueRow* terrainRows,
                                        MnmDrawU32 terrainRowCapacity,
                                        MnmClipRect viewport) {
    if (!pass) return 0;
    if ((!historySlots && historyCapacity) || (!markerCounts && markerCapacity) ||
        (!barEntries && barCapacity) || (!terrainRows && terrainRowCapacity)) {
        return 0;
    }
    if (viewport.left > viewport.right || viewport.top > viewport.bottom) return 0;
    if (!occCellFlags && occCellCapacity) return 0;
    if (!occMask || occMaskBytes < MNM_TERRAIN_OCC_MASK_BYTES) return 0;

    MnmSceneConsumerState tmpConsumer;
    if (!mnm_consumer_init(&tmpConsumer, viewport)) return 0;

    pass->history.slots = historySlots;
    pass->history.capacity = historyCapacity;
    mnm_visual_history_init(&pass->history);

    pass->markers.counts = markerCounts;
    pass->markers.capacity = markerCapacity;
    pass->markers.inactiveHits = 0u;
    if (!mnm_target_markers_begin(&pass->markers)) return 0;

    pass->bars.entries = barEntries;
    pass->bars.count = 0u;
    pass->bars.capacity = barCapacity;

    if (!mnm_terrain_occ_init(&pass->occlusion, occCellFlags, occCellCapacity,
                              occMask, occMaskBytes)) {
        return 0;
    }

    pass->consumer = tmpConsumer;
    pass->terrainRows = terrainRows;
    pass->terrainRowCount = 0u;
    pass->terrainRowCapacity = terrainRowCapacity;

    pass->frameActive = 0;
    pass->frameTick = 0u;
    pass->view = 0u;
    pass->cutLevel = 0u;
    pass->localPlayer = 0u;
    pass->mapAddr = 0u;
    pass->mapCellsBase = 0u;
    pass->mapWidth = 0u;
    pass->mapHeight = 0u;
    pass->mapLevels = 0u;
    pass->occlusionEnabled = 0;
    pass->waterEnabled = 0;
    pass->waterLayer = 0u;
    pass->fogEnabled = 0u;
    pass->clearActiveMarkers = 0;

    pass->cellsVisited = 0u;
    pass->effectsUnlinked = 0u;
    pass->effectsCut = 0u;
    pass->occupancyRepaired = 0u;
    pass->sightDiscoveries = 0u;
    pass->actorsVisited = 0u;
    pass->artifactsVisited = 0u;
    pass->boxSelectedCount = 0u;
    pass->lastSwept = 0u;
    pass->lastCulled = 0u;
    return 1;
}

/* Pre-traversal guarded frame setup. Strictly side-effect free on refusal. */
static inline MnmVisitResult mnm_guarded_pass_begin_frame(
        MnmGuardedPassServices svc,
        MnmSceneGuardedPass* pass,
        MnmDrawU32 sceneAddr,
        MnmDrawU32 mapAddr,
        MnmDrawU32 actorPoolAddr,
        MnmDrawU32 tick,
        MnmDrawU32 col,
        MnmDrawU32 row,
        MnmDrawU32 cutLevel,
        MnmDrawU32 view,
        MnmDrawU32 localPlayer,
        int mouseX,
        int mouseY,
        int proxRadius,
        MnmDrawU32 mode,
        int boxLeft,
        int boxTop,
        int boxRight,
        int boxBottom,
        int occlusionEnabled,
        int waterEnabled,
        MnmDrawU32 waterLayer,
        MnmDrawU32 fogEnabled,
        int clearActiveMarkers) {
    if (!pass || pass->frameActive || !sceneAddr || !mapAddr ||
        !svc.mem.read || !svc.mem.write || !svc.ownsReviewedInput) {
        return MNM_VISIT_REFUSED;
    }
    if (!svc.ownsReviewedInput(svc.mem.context, sceneAddr)) return MNM_VISIT_REFUSED;
    if (view >= 4u || localPlayer >= 8u || proxRadius < 0) return MNM_VISIT_REFUSED;

    MnmDrawU32 mapW = 0u, mapH = 0u, mapL = 0u, mapCells = 0u;
    if (!mnm_draw_read32(svc.mem, mapAddr, 4u, &mapW) ||
        !mnm_draw_read32(svc.mem, mapAddr, 8u, &mapH) ||
        !mnm_draw_read32(svc.mem, mapAddr, 12u, &mapL) ||
        !mnm_draw_read32(svc.mem, mapAddr, 0x4cu, &mapCells)) {
        return MNM_VISIT_REFUSED;
    }
    if (!mapW || !mapH || !mapL || !mapCells || mapW > 512u || mapH > 512u || mapL > 32u) {
        return MNM_VISIT_REFUSED;
    }
    const MnmDrawU32 totalCells = mapW * mapH * mapL;
    if (totalCells > pass->occlusion.cellCapacity) return MNM_VISIT_REFUSED;

    /* Validate actor pool header before clearing actor+0x74 marks. */
    MnmDrawU32 actorBase = 0u, actorActiveCap = 0u, actorPoolCap = 0u;
    if (actorPoolAddr) {
        if (!mnm_draw_read32(svc.mem, actorPoolAddr, 0u, &actorBase) ||
            !mnm_draw_read32(svc.mem, actorPoolAddr, 4u, &actorPoolCap) ||
            !mnm_draw_read32(svc.mem, actorPoolAddr, 0x228u, &actorActiveCap)) {
            return MNM_VISIT_REFUSED;
        }
        if (actorActiveCap > actorPoolCap || (actorActiveCap > 0u && !actorBase)) {
            return MNM_VISIT_REFUSED;
        }
    }

    /* Refusal above is strictly side-effect free. Now begin the native frame. */
    if (!mnm_target_markers_begin(&pass->markers)) return MNM_VISIT_DISCARD;
    mnm_native_bars_reset(&pass->bars);

    if (actorPoolAddr && actorBase) {
        for (MnmDrawU32 i = 0u; i < actorActiveCap; ++i) {
            const MnmDrawU32 a = actorBase + i * MNM_PICK_ACTOR_STRIDE;
            MnmDrawU32 active = 0u;
            if (!mnm_draw_read32(svc.mem, a, 4u, &active)) return MNM_VISIT_DISCARD;
            if (active) {
                /* Exact 0x4fcfb8..0x4fd015 pre-pass box-mark clear. */
                if (!mnm_draw_write32(svc.mem, a, 0x74u, 0u)) return MNM_VISIT_DISCARD;
                /* Prepare native target markers read-only (SM09). */
                if (pass->markers.capacity > 0u) {
                    if (!mnm_target_markers_prepare_actor(
                            svc.mem, a, actorBase, actorPoolCap, &pass->markers)) {
                        return MNM_VISIT_DISCARD;
                    }
                }
            }
        }
    }

    if (!mnm_terrain_occ_begin_frame(&pass->occlusion, col, row, cutLevel, view, localPlayer)) {
        return MNM_VISIT_DISCARD;
    }
    if (!mnm_pick_begin(&pass->pick, (int)mapW, mouseX, mouseY, proxRadius, mode,
                        boxLeft, boxTop, boxRight, boxBottom)) {
        return MNM_VISIT_DISCARD;
    }

    pass->terrainRowCount = 0u;
    pass->frameActive = 1;
    pass->frameTick = tick;
    pass->view = view;
    pass->cutLevel = cutLevel;
    pass->localPlayer = localPlayer;
    pass->mapAddr = mapAddr;
    pass->mapCellsBase = mapCells;
    pass->mapWidth = mapW;
    pass->mapHeight = mapH;
    pass->mapLevels = mapL;
    pass->occlusionEnabled = occlusionEnabled ? 1 : 0;
    pass->waterEnabled = waterEnabled ? 1 : 0;
    pass->waterLayer = waterLayer;
    pass->fogEnabled = fogEnabled;
    pass->clearActiveMarkers = clearActiveMarkers ? 1 : 0;

    pass->cellsVisited = 0u;
    pass->effectsUnlinked = 0u;
    pass->effectsCut = 0u;
    pass->occupancyRepaired = 0u;
    pass->sightDiscoveries = 0u;
    pass->actorsVisited = 0u;
    pass->artifactsVisited = 0u;
    pass->boxSelectedCount = 0u;
    pass->lastSwept = 0u;
    pass->lastCulled = 0u;
    return MNM_VISIT_ADVANCED;
}

/* Unified guarded per-cell visit combining SM03–SM11 without PE32 draw submission. */
static inline MnmVisitResult mnm_guarded_pass_visit_cell(
        MnmGuardedPassServices svc,
        MnmSceneGuardedPass* pass,
        const MnmGuardedCellVisitParams* p) {
    if (!pass || !pass->frameActive || !p || !p->cellAddr || !svc.mem.read || !svc.mem.write) {
        return MNM_VISIT_REFUSED;
    }
    if (p->cellX >= pass->mapWidth || p->cellY >= pass->mapHeight ||
        p->level >= pass->mapLevels || p->cellIndex >= pass->occlusion.cellCapacity) {
        return MNM_VISIT_REFUSED;
    }

    MnmDrawU32 defId = 0u, effHead = 0xffffu, actorId = 0xffffu, artHead = 0xffffu;
    MnmDrawU32 flags8 = 0u, flags10 = 0u;
    if (!mnm_gp_read16(svc.mem, p->cellAddr, 0u, &defId) ||
        !mnm_gp_read16(svc.mem, p->cellAddr, 2u, &effHead) ||
        !mnm_gp_read16(svc.mem, p->cellAddr, 4u, &actorId) ||
        !mnm_gp_read16(svc.mem, p->cellAddr, 6u, &artHead) ||
        !mnm_gp_read16(svc.mem, p->cellAddr, 8u, &flags8) ||
        !mnm_gp_read16(svc.mem, p->cellAddr, 10u, &flags10)) {
        return MNM_VISIT_REFUSED;
    }

    /* Validate effect chain BEFORE mutating anything if effects are present. */
    MnmDrawU32 effBase = 0u, effCap = 0u, effChainLen = 0u;
    if (effHead != 0xffffu && p->effectPoolAddr != 0u) {
        if (!svc.unlinkEffect ||
            !mnm_draw_read32(svc.mem, p->effectPoolAddr, 0u, &effBase) ||
            !mnm_draw_read32(svc.mem, p->effectPoolAddr, 4u, &effCap) ||
            !effBase || effCap == 0u) {
            return MNM_VISIT_REFUSED;
        }
        for (MnmDrawU32 slot = effHead; slot != 0xffffu; ) {
            if (slot >= effCap || ++effChainLen > effCap) return MNM_VISIT_REFUSED;
            const MnmDrawU32 ep = effBase + slot * MNM_CONSUMER_EFFECT_STRIDE;
            MnmDrawU32 nextSlot = 0xffffu;
            if (!mnm_gp_read16(svc.mem, ep, 0x1a0u, &nextSlot)) return MNM_VISIT_REFUSED;
            slot = nextSlot;
        }
    }

    /* 1. Terrain occlusion admission, native terrain rows & ground pick (SM10 + SM11). */
    int admitted = 1;
    if (p->terrainCatalog != 0u) {
        MnmTerrainQueueRow rows[4];
        MnmDrawU32 rowCount = 0u;
        if (!mnm_terrain_occ_visit_cell(
                svc.mem, &pass->occlusion, p->cellAddr, p->cellIndex,
                p->cellX, p->cellY, p->level, pass->view, pass->cutLevel,
                p->concealMode, p->concealPlayer, p->terrainCatalog, p->terrainBag,
                p->anchorX, p->anchorY, p->basePriority, p->light, p->layerRamp,
                p->shadeQuantum, p->palette, (MnmDrawU32)pass->waterEnabled,
                pass->waterLayer, pass->fogEnabled, rows, &rowCount, &admitted)) {
            return MNM_VISIT_DISCARD;
        }
        for (MnmDrawU32 i = 0u; i < rowCount; ++i) {
            if (pass->terrainRows && pass->terrainRowCount < pass->terrainRowCapacity) {
                pass->terrainRows[pass->terrainRowCount++] = rows[i];
            }
        }
        if (admitted && p->terrainBag != 0u) {
            const MnmDrawU32 def = p->terrainCatalog + defId * 356u;
            MnmDrawU32 bodyIdx = 0u, firstIdx = 0u, secondIdx = 0u;
            if (!mnm_draw_read32(svc.mem, def, 0x84u + 4u * pass->view, &bodyIdx) ||
                !mnm_draw_read32(svc.mem, def, 0xd0u + 4u * pass->view, &firstIdx) ||
                !mnm_draw_read32(svc.mem, def, 0xe0u + 4u * pass->view, &secondIdx)) {
                return MNM_VISIT_DISCARD;
            }
            const MnmDrawU8 occBits = pass->occlusion.cellFlags[p->cellIndex];
            const int forceVis = pass->occlusion.forceVisible != 0u;
            if (bodyIdx != 0u && (forceVis || !(occBits & MNM_TERRAIN_OCC_BODY))) {
                MnmDrawU32 bodySpr = 0u, firstSpr = 0u, secondSpr = 0u;
                if (!mnm_visual_resolve_frame(svc.mem, p->terrainBag, bodyIdx, &bodySpr))
                    return MNM_VISIT_DISCARD;
                if (firstIdx != 0u && (forceVis || !(occBits & MNM_TERRAIN_OCC_FIRST)) &&
                    !mnm_visual_resolve_frame(svc.mem, p->terrainBag, firstIdx, &firstSpr))
                    return MNM_VISIT_DISCARD;
                if (secondIdx != 0u && (forceVis || !(occBits & MNM_TERRAIN_OCC_SECOND)) &&
                    !mnm_visual_resolve_frame(svc.mem, p->terrainBag, secondIdx, &secondSpr))
                    return MNM_VISIT_DISCARD;
                int bodyDepth = 0;
                if (!mnm_terrain_occ_depth(svc.mem, pass->view,
                                           (p->cellX << 5) + 16u, (p->cellY << 5) + 16u,
                                           p->level << 4u, p->basePriority, &bodyDepth)) {
                    return MNM_VISIT_DISCARD;
                }
                int hit = 0;
                if (!mnm_pick_test_terrain(svc.mem, &pass->pick,
                                           (int)p->cellX, (int)p->cellY, (int)p->level,
                                           p->anchorX, p->anchorY, bodyDepth,
                                           bodySpr, firstSpr, secondSpr, &hit)) {
                    return MNM_VISIT_DISCARD;
                }
            }
        }
    }

    /* 2. Effect chain unlink/cut maintenance (SM03/SM06). */
    if (effHead != 0xffffu && p->effectPoolAddr != 0u) {
        MnmDrawU32 rem = effChainLen;
        for (MnmDrawU32 slot = effHead; slot != 0xffffu; ) {
            if (!rem || slot >= effCap) return MNM_VISIT_DISCARD;
            --rem;
            const MnmDrawU32 ep = effBase + slot * MNM_CONSUMER_EFFECT_STRIDE;
            MnmDrawU32 active = 0u, ex = 0u, ey = 0u, ez = 0u;
            if (!mnm_draw_read32(svc.mem, ep, 4u, &active) ||
                !mnm_draw_read32(svc.mem, ep, 8u, &ex) ||
                !mnm_draw_read32(svc.mem, ep, 12u, &ey) ||
                !mnm_draw_read32(svc.mem, ep, 16u, &ez)) {
                return MNM_VISIT_DISCARD;
            }
            if (!active || ex != p->cellX || ey != p->cellY || ez != p->level) {
                if (!svc.unlinkEffect(svc.mem.context, ep, p->cellAddr))
                    return MNM_VISIT_DISCARD;
                pass->effectsUnlinked += 1u;
            } else if (svc.cutEffect && svc.cutEffect(svc.mem.context, ep, p->cellAddr)) {
                pass->effectsCut += 1u;
                break;
            }
            if (!mnm_gp_read16(svc.mem, ep, 0x1a0u, &slot)) return MNM_VISIT_DISCARD;
        }
    }

    /* 3. Artifact picking (SM11: exact 0x4f9637..0x4f99d7; stride 0x7e,
     *    next at +0x28, desc at +0x32, asset at +0x4a -> bag at +0x110). */
    if (admitted && artHead != 0xffffu && p->artPoolAddr != 0u) {
        MnmDrawU32 artBase = 0u, artCap = 0u;
        if (!mnm_draw_read32(svc.mem, p->artPoolAddr, 0u, &artBase) ||
            !mnm_draw_read32(svc.mem, p->artPoolAddr, 4u, &artCap) ||
            !artBase || !artCap) {
            return MNM_VISIT_DISCARD;
        }
        MnmDrawU32 guardCount = 0u;
        int isFirst = 1;
        for (MnmDrawU32 aslot = artHead; aslot != 0xffffu; ) {
            if (aslot >= artCap || ++guardCount > artCap) return MNM_VISIT_DISCARD;
            const MnmDrawU32 artAddr = artBase + aslot * 0x7eu;
            MnmDrawU32 artDesc = 0u, artAsset = 0u, artBag = 0u, artFrame = 0u, artSpr = 0u;
            MnmDrawU32 artX = 0u, artY = 0u, artZ = 0u, artNext = 0xffffu;
            if (!mnm_draw_read32(svc.mem, artAddr, 8u, &artX) ||
                !mnm_draw_read32(svc.mem, artAddr, 12u, &artY) ||
                !mnm_draw_read32(svc.mem, artAddr, 16u, &artZ) ||
                !mnm_gp_read16(svc.mem, artAddr, 0x28u, &artNext) ||
                !mnm_draw_read32(svc.mem, artAddr, 0x32u, &artDesc)) {
                return MNM_VISIT_DISCARD;
            }
            if (artDesc) {
                if (p->artBag != 0u) {
                    artBag = p->artBag;
                } else {
                    if (!mnm_draw_read32(svc.mem, artAddr, 0x4au, &artAsset) || !artAsset ||
                        !mnm_draw_read32(svc.mem, artAsset, 0x110u, &artBag) || !artBag) {
                        return MNM_VISIT_DISCARD;
                    }
                }
                MnmDrawU32 dxRaw = 0u, dyRaw = 0u;
                if (!mnm_draw_read32(svc.mem, artDesc, 4u, &artFrame) ||
                    !mnm_draw_read32(svc.mem, artDesc, 8u, &dxRaw) ||
                    !mnm_draw_read32(svc.mem, artDesc, 12u, &dyRaw) ||
                    !mnm_visual_resolve_frame(svc.mem, artBag, artFrame, &artSpr)) {
                    return MNM_VISIT_DISCARD;
                }
                int artDepth = 0;
                if (!mnm_terrain_occ_depth(svc.mem, pass->view,
                                           (artX << 5) + 16u, (artY << 5) + 16u,
                                           artZ << 4u, p->basePriority + 2, &artDepth)) {
                    return MNM_VISIT_DISCARD;
                }
                int hit = 0;
                if (!mnm_pick_test_artifact(svc.mem, &pass->pick, artAddr, artSpr,
                                            p->anchorX + mnm_visual_i32(dxRaw),
                                            p->anchorY + mnm_visual_i32(dyRaw),
                                            artDepth, isFirst, &hit)) {
                    return MNM_VISIT_DISCARD;
                }
                pass->artifactsVisited += 1u;
            }
            isFirst = 0;
            if (artNext != 0xffffu && artNext < artCap) {
                MnmDrawU32 nextActive = 0u;
                if (!mnm_draw_read32(svc.mem, artBase + artNext * 0x7eu, 4u, &nextActive))
                    return MNM_VISIT_DISCARD;
                if (!nextActive) artNext = 0xffffu;
            }
            aslot = artNext;
        }
    }

    /* 4. Creature gameplay state (SM03–SM08), native visual state (SM09),
     *    and creature picking/box-selection (SM11). */
    if (actorId != 0xffffu && p->actorPoolAddr != 0u) {
        MnmDrawU32 actorBase = 0u, actorCap = 0u;
        if (!mnm_draw_read32(svc.mem, p->actorPoolAddr, 0u, &actorBase) ||
            !mnm_draw_read32(svc.mem, p->actorPoolAddr, 4u, &actorCap) ||
            !actorBase || actorId >= actorCap) {
            return MNM_VISIT_DISCARD;
        }
        const MnmDrawU32 a = actorBase + actorId * MNM_PICK_ACTOR_STRIDE;
        MnmDrawU32 ax = 0u, ay = 0u, az = 0u, behavior = 0u;
        if (!mnm_draw_read32(svc.mem, a, 8u, &ax) ||
            !mnm_draw_read32(svc.mem, a, 12u, &ay) ||
            !mnm_draw_read32(svc.mem, a, 16u, &az) ||
            !mnm_draw_read32(svc.mem, a, 0x5ecu, &behavior)) {
            return MNM_VISIT_DISCARD;
        }
        if (ax >= pass->mapWidth || ay >= pass->mapHeight || az >= pass->mapLevels) {
            return MNM_VISIT_DISCARD;
        }
        const MnmDrawU32 occCell =
            pass->mapCellsBase + ((az * pass->mapHeight + ay) * pass->mapWidth + ax) * 12u;
        MnmDrawU32 occFlags10 = 0u;
        if (!mnm_gp_read16(svc.mem, occCell, 10u, &occFlags10)) return MNM_VISIT_DISCARD;

        /* 4a. Occupancy bit-0 repair (SM03/SM07/SM08): selector 1 repairs bit 0
         * at the actor's current XYZ without altering occupant index. */
        if (behavior == 1u && !(occFlags10 & 1u)) {
            if (!mnm_gp_write16(svc.mem, occCell, 10u, occFlags10 | 1u))
                return MNM_VISIT_DISCARD;
            pass->occupancyRepaired += 1u;
        }

        /* 4b. Local first-discovery sight propagation (SM03/SM04). */
        const MnmDrawU32 sightAddr = a + 0x24u + pass->localPlayer * 4u;
        MnmDrawU32 sight = 0u;
        if (!mnm_draw_read32(svc.mem, sightAddr, 0u, &sight)) return MNM_VISIT_DISCARD;
        if (!sight && svc.isLocalActor && svc.findCommander && svc.propagateSight) {
            if (svc.isLocalActor(svc.mem.context, a)) {
                const MnmDrawU32 ownerTbl =
                    p->ownerTableAddr ? p->ownerTableAddr : MNM_PICK_ADDR_PLAYER_TABLE;
                const MnmDrawU32 source =
                    svc.findCommander(svc.mem.context, ownerTbl, pass->localPlayer);
                if (!svc.propagateSight(svc.mem.context, a, 1u, pass->localPlayer, source))
                    return MNM_VISIT_DISCARD;
                pass->sightDiscoveries += 1u;
                if (!mnm_draw_read32(svc.mem, sightAddr, 0u, &sight))
                    return MNM_VISIT_DISCARD;
            }
        }

        /* Reload visited cell+10 in case occCell == cellAddr was repaired. */
        if (!mnm_gp_read16(svc.mem, p->cellAddr, 10u, &flags10)) return MNM_VISIT_DISCARD;
        const int isBodyVisit = (occCell == p->cellAddr) || ((flags10 & 1u) != 0u);
        if (admitted && isBodyVisit && sight != 0u) {
            MnmDrawU32 descriptor = 0u, definition = 0u, width = 1u;
            MnmDrawU32 wx = 0u, wy = 0u, wz = 0u;
            if (!mnm_draw_read32(svc.mem, a, 0xb4u, &descriptor) ||
                !mnm_draw_read32(svc.mem, a, 0xacu, &definition) ||
                !mnm_draw_read32(svc.mem, a, 20u, &wx) ||
                !mnm_draw_read32(svc.mem, a, 24u, &wy) ||
                !mnm_draw_read32(svc.mem, a, 28u, &wz)) {
                return MNM_VISIT_DISCARD;
            }
            if (descriptor && definition) {
                MnmDrawU32 descFrame = 0u, dxRaw = 0u, dyRaw = 0u;
                if (!mnm_draw_read32(svc.mem, descriptor, 4u, &descFrame) ||
                    !mnm_draw_read32(svc.mem, descriptor, 8u, &dxRaw) ||
                    !mnm_draw_read32(svc.mem, descriptor, 12u, &dyRaw) ||
                    !mnm_draw_read32(svc.mem, definition, 8u, &width)) {
                    return MNM_VISIT_DISCARD;
                }
                int bodyX = p->anchorX + mnm_visual_i32(dxRaw);
                int bodyY = p->anchorY + mnm_visual_i32(dyRaw);
                if (width == 2u) {
                    if (p->artView == 1u) { bodyX += 32; bodyY -= 16; }
                    else if (p->artView == 2u) { bodyY -= 32; }
                    else if (p->artView == 3u) { bodyX -= 32; bodyY -= 16; }
                }

                /* 4c. Native visual history, attachments, target/selection markers
                 *     and bars (SM09) when slot is bound in native history store. */
                if (pass->history.slots && actorId < pass->history.capacity &&
                    pass->history.slots[actorId].bound &&
                    pass->history.slots[actorId].generation == p->generation) {
                    const MnmDrawU32 ownerTbl =
                        p->ownerTableAddr ? p->ownerTableAddr : MNM_PICK_ADDR_PLAYER_TABLE;
                    const MnmDrawU32 typeTbl =
                        p->typeTableAddr ? p->typeTableAddr : 0x6a5f80u;
                    const MnmDrawU32 tbl5e =
                        p->table5e586cAddr ? p->table5e586cAddr : 0x5e586cu;
                    if (!mnm_visual_compute_actor(
                            svc.mem, a, actorId, p->generation, pass->frameTick,
                            p->anchorX, p->anchorY, bodyX, bodyY,
                            pass->view, p->artView, p->wrap, pass->localPlayer,
                            ownerTbl, typeTbl, tbl5e, p->suppress6899c9,
                            p->allowRepeat, &pass->history, &pass->markers,
                            &pass->bars, &pass->lastActorVisual)) {
                        return MNM_VISIT_DISCARD;
                    }
                }

                /* 4d. Creature picking & box-selection (SM11). */
                if (p->actorBag != 0u) {
                    int eligible = 0;
                    const MnmDrawU32 ownerTbl =
                        p->ownerTableAddr ? p->ownerTableAddr : MNM_PICK_ADDR_PLAYER_TABLE;
                    if (!mnm_pick_actor_eligible(
                            svc.mem, a, (int)pass->localPlayer, ownerTbl,
                            p->actorPoolAddr, p->actorPoolAddr + 4u, &eligible)) {
                        return MNM_VISIT_DISCARD;
                    }
                    MnmDrawU32 bodySpr = 0u;
                    if (!mnm_visual_resolve_frame(svc.mem, p->actorBag, descFrame, &bodySpr))
                        return MNM_VISIT_DISCARD;
                    int bodyDepth = 0;
                    if (!mnm_terrain_occ_depth(svc.mem, pass->view,
                                               (ax << 5) + 16u, (ay << 5) + 16u,
                                               az << 4u, p->basePriority + 6, &bodyDepth)) {
                        return MNM_VISIT_DISCARD;
                    }
                    int picked = 0, boxSel = 0;
                    if (!mnm_pick_test_actor(svc.mem, &pass->pick, a, bodySpr,
                                             bodyX, bodyY, bodyDepth, eligible,
                                             &picked, &boxSel)) {
                        return MNM_VISIT_DISCARD;
                    }
                    if (boxSel) {
                        if (!mnm_draw_write32(svc.mem, a, 0x74u, 1u))
                            return MNM_VISIT_DISCARD;
                        pass->boxSelectedCount += 1u;
                    }
                }
                pass->actorsVisited += 1u;
            }
        }
    }

    pass->cellsVisited += 1u;
    return MNM_VISIT_ADVANCED;
}

/* Post-traversal native reverse-visibility sweep (SM10), hover resolution &
 * interaction global publication (SM11), and retirement/rotation/water audio
 * continuation (SM12). Refuses side-effect free if no frame is active. */
static inline MnmVisitResult mnm_guarded_pass_finish_frame(
        MnmGuardedPassServices svc,
        MnmSceneGuardedPass* pass,
        MnmDrawU32 sceneAddr,
        MnmDrawU32 actorPoolAddr,
        MnmDrawU32 effectPoolAddr,
        MnmDrawU32 rotHelperAddr,
        MnmDrawU32 col,
        MnmDrawU32 row,
        int tall,
        MnmDrawU32 terrainCatalog,
        MnmDrawU32 terrainBag) {
    if (!pass || !pass->frameActive || !sceneAddr || !svc.mem.read || !svc.mem.write) {
        return MNM_VISIT_REFUSED;
    }

    /* 1. Native reverse-visibility sweep and cache update (SM10). */
    mnm_terrain_occ_sort_rows(pass->terrainRows, pass->terrainRowCount);
    if (!mnm_terrain_occ_sweep(
            svc.mem, &pass->occlusion, pass->terrainRows, pass->terrainRowCount,
            pass->terrainRowCapacity, pass->view, tall, terrainCatalog, terrainBag,
            pass->occlusionEnabled, &pass->lastSwept, &pass->lastCulled)) {
        pass->frameActive = 0;
        return MNM_VISIT_DISCARD;
    }
    if (!mnm_terrain_occ_end_frame(&pass->occlusion, col, row, pass->cutLevel,
                                   pass->view, pass->localPlayer,
                                   pass->occlusionEnabled)) {
        pass->frameActive = 0;
        return MNM_VISIT_DISCARD;
    }

    /* 2. Hover resolution & commit ONLY the 6 interaction globals (SM11). */
    int pickedOwner = -1;
    if (pass->pick.pickedActor != 0u) {
        MnmDrawU32 ownerRaw = 0u;
        if (!mnm_draw_read32(svc.mem, pass->pick.pickedActor, 0x174u, &ownerRaw)) {
            pass->frameActive = 0;
            return MNM_VISIT_DISCARD;
        }
        pickedOwner = mnm_pick_i32(ownerRaw);
    }
    if (!mnm_pick_resolve_hover(&pass->pick, (int)pass->localPlayer, pickedOwner)) {
        pass->frameActive = 0;
        return MNM_VISIT_DISCARD;
    }
    MnmPickWriteMemory pw;
    pw.context = &svc.mem;
    pw.write = mnm_gp_pick_write_adapter;
    if (!mnm_pick_commit_interaction_outputs(pw, &pass->pick)) {
        pass->frameActive = 0;
        return MNM_VISIT_DISCARD;
    }

    /* 3. Queue retirement, active marker clear, deferred rotation & water audio (SM12). */
    MnmConsumerServices csvc;
    csvc.mem = svc.mem;
    csvc.refreshActor = svc.refreshActor;
    csvc.refreshEffect = svc.refreshEffect;
    csvc.refreshRotHelper = svc.refreshRotHelper;
    if (!mnm_consumer_retire_and_finish(
            csvc, &pass->consumer, sceneAddr, actorPoolAddr, effectPoolAddr,
            rotHelperAddr, pass->clearActiveMarkers, pass->waterEnabled,
            (int)pass->occlusion.nonWaterCount)) {
        pass->frameActive = 0;
        return MNM_VISIT_DISCARD;
    }
    if (pass->waterEnabled && svc.applyWaterVolume) {
        if (!svc.applyWaterVolume(svc.mem.context, (int)pass->occlusion.nonWaterCount)) {
            pass->frameActive = 0;
            return MNM_VISIT_DISCARD;
        }
    }

    pass->frameActive = 0;
    return MNM_VISIT_ADVANCED;
}

#ifdef __cplusplus
}
#endif
