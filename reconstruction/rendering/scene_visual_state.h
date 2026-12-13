#pragma once
/* Native-owned visual history, attachment geometry, target markers and
 * selected-bar placements for No-CD 40209ca7 scene visits.
 *
 * All addresses are PE32 value tokens read through caller-owned bounds-checked
 * memory accessors. Native presentation state lives in caller-owned structs
 * outside original game memory so visual-only updates never mutate PE32 actor
 * history (+0x754..+0x777), target marker counters (+0x6e4), or bar fields
 * (+0x6b4+8/+12, scene+0xf5..+0x1e5).
 */
#include "creature_drawing.h"
#include "scene_state_visit.h"

typedef struct {
    MnmDrawU32 x;
    MnmDrawU32 y;
    MnmDrawU32 frame;
} MnmVisualHistoryEntry;

typedef struct {
    MnmDrawU32 generation;
    MnmDrawU32 lastTick;
    MnmDrawU32 hasTick;
    MnmDrawU32 bound;
    MnmVisualHistoryEntry entries[3];
} MnmVisualHistorySlot;

typedef struct {
    MnmVisualHistorySlot* slots;
    MnmDrawU32 capacity;
} MnmVisualHistoryStore;

typedef struct {
    MnmDrawU32 x;
    MnmDrawU32 y;
    MnmDrawU32 frame;
    MnmDrawU32 hasFrame;
    MnmDrawU32 kind;
    int priorityDelta;
} MnmAfterimageAttachment;

typedef struct {
    MnmDrawU32* counts;
    MnmDrawU32 capacity;
    MnmDrawU32 inactiveHits;
} MnmTargetMarkerStore;

typedef struct {
    MnmDrawU32 frame;
    int x;
    int y;
    int priorityDelta;
} MnmCornerMarkerRow;

typedef struct {
    MnmDrawU32 slot;
    int x;
    int y;
} MnmNativeBarEntry;

typedef struct {
    MnmNativeBarEntry* entries;
    MnmDrawU32 count;
    MnmDrawU32 capacity;
} MnmNativeBarQueue;

typedef struct {
    MnmDrawU32 historyAdvanced;
    MnmDrawU32 afterimageCount;
    MnmAfterimageAttachment afterimages[3];
    int attach1X;
    int attach1Y;
    int attach2X;
    int attach2Y;
    MnmDrawU32 hasSpecial7cc;
    MnmDrawU32 special7ccSprite;
    int special7ccX;
    int special7ccY;
    MnmDrawU32 targetMarkerCount;
    MnmCornerMarkerRow targetMarkers[4];
    MnmDrawU32 selectionMarkerCount;
    MnmCornerMarkerRow selectionMarkers[5];
    MnmDrawU32 hasBar;
    MnmNativeBarEntry bar;
} MnmActorVisualOutput;

static inline int mnm_visual_i32(MnmDrawU32 bits) {
    return (int)bits;
}

static inline void mnm_visual_history_clear_entries(MnmVisualHistorySlot* s) {
    for (MnmDrawU32 k = 0; k < 3; ++k) {
        s->entries[k].x = 0xffffffffu;
        s->entries[k].y = 0xffffffffu;
        s->entries[k].frame = 0xffffffffu;
    }
}

static inline void mnm_visual_history_init(MnmVisualHistoryStore* store) {
    if (!store || (!store->slots && store->capacity)) return;
    for (MnmDrawU32 i = 0; i < store->capacity; ++i) {
        store->slots[i].generation = 0;
        store->slots[i].lastTick = 0;
        store->slots[i].hasTick = 0;
        store->slots[i].bound = 0;
        mnm_visual_history_clear_entries(&store->slots[i]);
    }
}

static inline int mnm_visual_history_bind(MnmVisualHistoryStore* store,
                                          MnmDrawU32 slot,
                                          MnmDrawU32 generation) {
    if (!store || !store->slots || slot >= store->capacity || !generation)
        return 0;
    MnmVisualHistorySlot* s = &store->slots[slot];
    s->generation = generation;
    s->lastTick = 0;
    s->hasTick = 0;
    s->bound = 1;
    mnm_visual_history_clear_entries(s);
    return 1;
}

static inline int mnm_visual_history_release(MnmVisualHistoryStore* store,
                                             MnmDrawU32 slot) {
    if (!store || !store->slots || slot >= store->capacity) return 0;
    MnmVisualHistorySlot* s = &store->slots[slot];
    s->generation = 0;
    s->lastTick = 0;
    s->hasTick = 0;
    s->bound = 0;
    mnm_visual_history_clear_entries(s);
    return 1;
}

/* Native equivalent of 0051fa60 keyed by (slot, generation). When allowRepeat
 * is zero, a second presentation for the same advancing World tick leaves the
 * ring untouched so repeated presentation cannot double-rotate history. */
static inline int mnm_visual_history_record(MnmVisualHistoryStore* store,
                                            MnmDrawU32 slot,
                                            MnmDrawU32 generation,
                                            MnmDrawU32 tick,
                                            MnmDrawU32 x,
                                            MnmDrawU32 y,
                                            MnmDrawU32 frame,
                                            int allowRepeat,
                                            MnmDrawU32* advanced) {
    if (advanced) *advanced = 0;
    if (!store || !store->slots || slot >= store->capacity || !generation)
        return 0;
    MnmVisualHistorySlot* s = &store->slots[slot];
    if (!s->bound || s->generation != generation) return 0;
    if (!allowRepeat && s->hasTick && s->lastTick == tick) return 1;
    s->entries[2] = s->entries[1];
    s->entries[1] = s->entries[0];
    s->entries[0].x = x;
    s->entries[0].y = y;
    s->entries[0].frame = frame;
    s->lastTick = tick;
    s->hasTick = 1;
    if (advanced) *advanced = 1;
    return 1;
}

/* Native equivalent of 004fa849..004fa9bc + 0051faa0 reading pre-jitter history. */
static inline int mnm_visual_history_afterimages(
        const MnmVisualHistoryStore* store,
        MnmDrawU32 slot,
        MnmDrawU32 generation,
        MnmDrawU32 actorType,
        MnmDrawU32 flag8c,
        MnmDrawU32 haste778,
        MnmDrawU32 suppress6899c9,
        MnmAfterimageAttachment out[3],
        MnmDrawU32* outCount) {
    if (!out || !outCount) return 0;
    *outCount = 0;
    if (!store || !store->slots || slot >= store->capacity || !generation)
        return 0;
    const MnmVisualHistorySlot* s = &store->slots[slot];
    if (!s->bound || s->generation != generation) return 0;
    if (!haste778 || suppress6899c9) return 1;
    for (MnmDrawU32 k = 0; k < 3; ++k) {
        const MnmVisualHistoryEntry e = s->entries[k];
        if (e.x == 0xffffffffu) break;
        MnmAfterimageAttachment row;
        row.x = e.x;
        row.y = e.y;
        row.frame = e.frame;
        row.hasFrame = e.frame != 0xffffffffu ? 1u : 0u;
        if (actorType == 13u || flag8c) row.kind = 3u;
        else row.kind = k == 0u ? 5u : (k == 1u ? 4u : 3u);
        row.priorityDelta = 6 + (int)k;
        out[*outCount] = row;
        *outCount += 1u;
    }
    return 1;
}

/* Resolve a sprite frame from a collection record matching 0051faa0 / 004f8960. */
static inline int mnm_visual_resolve_frame(MnmCreatureDrawMemory m,
                                           MnmDrawU32 collection,
                                           MnmDrawU32 number,
                                           MnmDrawU32* outSprite) {
    MnmDrawU32 header, maxIndex, table, base, entry;
    if (!outSprite || !collection) return 0;
    if (!mnm_draw_read32(m, collection, 0, &header) || !header ||
        !mnm_draw_read32(m, header, 12, &maxIndex))
        return 0;
    if (number > maxIndex) number = 0;
    if (!mnm_draw_read32(m, collection, 8, &table) ||
        !mnm_draw_read32(m, collection, 12, &base) ||
        number > (0xffffffffu - table) / 4u ||
        !mnm_draw_read32(m, table, number * 4u, &entry))
        return 0;
    *outSprite = entry + base;
    return 1;
}

/* Native-owned target marker lifecycle replacing 0051e260 / 0052ab80 writes to
 * PE32 actor+0x6e4. Evaluates the exact 0051e260 predicate read-only and tracks
 * inactive targets (+4 == 0, +e4 != 0) explicitly without leaking across frames. */
static inline int mnm_target_markers_begin(MnmTargetMarkerStore* store) {
    if (!store || (!store->counts && store->capacity)) return 0;
    for (MnmDrawU32 i = 0; i < store->capacity; ++i) store->counts[i] = 0;
    store->inactiveHits = 0;
    return 1;
}

static inline int mnm_target_markers_prepare_actor(MnmCreatureDrawMemory m,
                                                   MnmDrawU32 creature,
                                                   MnmDrawU32 poolBase,
                                                   MnmDrawU32 poolCount,
                                                   MnmTargetMarkerStore* store) {
    MnmDrawU32 action, subtype, type, value, definition, target, live, active;
    MnmDrawU8 flag;
    int enabled = 0;
    if (!store || !store->counts) return 0;
    if (!mnm_draw_read32(m, creature, 0x5ec, &action)) return 0;
    if (action == 11u) {
        if (!mnm_draw_read32(m, creature, 0x684, &subtype)) return 0;
        enabled = (subtype == 1u || subtype == 5u);
    }
    if (action == 3u || action == 9u || action == 10u) enabled = 1;
    if (!enabled) {
        if (creature > 0xffffffffu - 0x723u ||
            !m.read(m.context, creature + 0x723u, &flag, 1))
            return 0;
        if (flag) {
            if (!mnm_draw_read32(m, creature, 0xa8, &type)) return 0;
            if (type == 18u) {
                if (!mnm_draw_read32(m, creature, 0x108, &value)) return 0;
                if (value) goto selected;
            }
            if (!mnm_draw_read32(m, creature, 0xac, &definition) ||
                !mnm_draw_read32(m, definition, 0x34, &value))
                return 0;
            enabled = (value != 0u);
        }
    }
selected:
    if (!mnm_draw_read32(m, creature, 0x68, &value)) return 0;
    if (!value || !enabled) return 1;
    if (!mnm_draw_read32(m, creature, 0x64c, &target)) return 0;
    if (target == 0xffffffffu) return 1;
    if (target >= poolCount || target >= store->capacity || !poolBase ||
        target > (0xffffffffu - poolBase) / 0xe4bu)
        return 0;
    const MnmDrawU32 targetPtr = poolBase + target * 0xe4bu;
    if (!mnm_draw_read32(m, targetPtr, 0xe4, &live) ||
        !mnm_draw_read32(m, targetPtr, 4, &active))
        return 0;
    if (!live) return 1;
    store->counts[target] += 1u;
    if (!active) store->inactiveHits += 1u;
    return 1;
}

/* Prepare native target markers across the active creature pool, matching
 * 004fd29f..004fd313: when allOwners6e1f0c is zero, only local-player active
 * creatures (owner == player, matching 00506220) run 0051e260; otherwise all
 * active creatures (matching 00491270) participate. */
static inline int mnm_target_markers_prepare_pool(MnmCreatureDrawMemory m,
                                                  MnmDrawU32 poolEnvelope,
                                                  MnmDrawU32 player,
                                                  MnmDrawU32 allOwners6e1f0c,
                                                  MnmTargetMarkerStore* store) {
    MnmDrawU32 base, poolCount, highWater, active, owner;
    if (!mnm_target_markers_begin(store)) return 0;
    if (!mnm_draw_read32(m, poolEnvelope, 0, &base) ||
        !mnm_draw_read32(m, poolEnvelope, 4, &poolCount) ||
        !mnm_draw_read32(m, poolEnvelope, 0x228, &highWater))
        return 0;
    if (highWater > poolCount) return 0;
    for (MnmDrawU32 i = 0; i < highWater; ++i) {
        if (!base || i > (0xffffffffu - base) / 0xe4bu) return 0;
        const MnmDrawU32 actor = base + i * 0xe4bu;
        if (!mnm_draw_read32(m, actor, 4, &active)) return 0;
        if (!active) continue;
        if (!allOwners6e1f0c) {
            if (!mnm_draw_read32(m, actor, 0x174, &owner)) return 0;
            if (owner != player) continue;
        }
        if (!mnm_target_markers_prepare_actor(m, actor, base, poolCount, store))
            return 0;
    }
    return 1;
}

static inline int mnm_target_markers_finish(MnmTargetMarkerStore* store) {
    return mnm_target_markers_begin(store);
}

/* Native equivalent of 00507250 (secondPoint==0) and 005072c0 (secondPoint!=0). */
static inline int mnm_attachment_point(MnmCreatureDrawMemory m,
                                       MnmDrawU32 actor,
                                       MnmDrawU32 artView,
                                       int secondPoint,
                                       int* outX,
                                       int* outY) {
    MnmDrawU32 descriptor, definition, width, rx, ry;
    if (!outX || !outY || artView >= 4u) return 0;
    if (!mnm_draw_read32(m, actor, 0xb4, &descriptor) || !descriptor ||
        !mnm_draw_read32(m, actor, 0xac, &definition) || !definition ||
        !mnm_draw_read32(m, descriptor, secondPoint ? 0x24u : 0x1cu, &rx) ||
        !mnm_draw_read32(m, descriptor, secondPoint ? 0x28u : 0x20u, &ry) ||
        !mnm_draw_read32(m, definition, 8, &width))
        return 0;
    int x = mnm_visual_i32(rx);
    int y = mnm_visual_i32(ry);
    if (width == 2u) {
        if (artView == 1u) { x += 32; y -= 16; }
        else if (artView == 2u) { y -= 32; }
        else if (artView == 3u) { x -= 32; y -= 16; }
    }
    *outX = x;
    *outY = y;
    return 1;
}

/* Native equivalent of 00505aa0 using the recovered 005e4dec orientation table. */
static inline int mnm_corner_offset(MnmCreatureDrawMemory m,
                                    MnmDrawU32 typeBase,
                                    MnmDrawU32 view,
                                    MnmDrawU32 direction,
                                    MnmDrawU32 cornerIndex,
                                    int* outX,
                                    int* outY) {
    MnmDrawU32 rx, ry;
    if (!outX || !outY || view >= 4u || direction >= 8u || cornerIndex >= 4u)
        return 0;
    const MnmDrawU32 tableIdx = (direction & 1u) == 0u
        ? 1u
        : ((((direction >> 1) ^ view) & 1u) ? 2u : 0u);
    const MnmDrawU32 tableOffset = tableIdx == 0u ? 0x78u : (tableIdx == 1u ? 0xb8u : 0x98u);
    const MnmDrawU32 offset = tableOffset + cornerIndex * 8u;
    if (!mnm_draw_read32(m, typeBase, offset, &rx) ||
        !mnm_draw_read32(m, typeBase, offset + 4u, &ry))
        return 0;
    *outX = mnm_visual_i32(rx);
    *outY = mnm_visual_i32(ry);
    return 1;
}

/* Native equivalent of 00520540 (special attachment gated by +e4 && byte(+7cc)). */
static inline int mnm_special_attachment_7cc(MnmCreatureDrawMemory m,
                                             MnmDrawU32 actor,
                                             MnmDrawU32 table5e586c,
                                             MnmDrawU32* outSprite,
                                             int* outX,
                                             int* outY) {
    MnmDrawU32 ref, frame, asset, collection, sprite, type;
    MnmDrawU32 refX, refY, tabX, tabY, spriteH;
    if (!outSprite || !outX || !outY) return 0;
    if (!mnm_draw_read32(m, actor, 0x7a0, &ref) || !ref ||
        !mnm_draw_read32(m, ref, 4, &frame) ||
        !mnm_draw_read32(m, actor, 0x7b8, &asset) || !asset ||
        !mnm_draw_read32(m, asset, 0x110, &collection) ||
        !mnm_visual_resolve_frame(m, collection, frame, &sprite) || !sprite ||
        !mnm_draw_read32(m, actor, 0xa8, &type) ||
        type > (0xffffffffu - table5e586c) / 8u ||
        !mnm_draw_read32(m, ref, 8, &refX) ||
        !mnm_draw_read32(m, ref, 12, &refY) ||
        !mnm_draw_read32(m, table5e586c, type * 8u, &tabX) ||
        !mnm_draw_read32(m, table5e586c, type * 8u + 4u, &tabY) ||
        !mnm_draw_read32(m, sprite, 8, &spriteH))
        return 0;
    *outSprite = sprite;
    *outX = mnm_visual_i32(tabX) + mnm_visual_i32(refX);
    *outY = mnm_visual_i32(tabY) + (int)(spriteH >> 1) + mnm_visual_i32(refY);
    return 1;
}

static inline void mnm_native_bars_reset(MnmNativeBarQueue* queue) {
    if (queue) queue->count = 0;
}

static inline int mnm_native_bars_push(MnmNativeBarQueue* queue,
                                       MnmDrawU32 slot,
                                       int x,
                                       int y) {
    if (!queue || !queue->entries || queue->count >= queue->capacity) return 0;
    queue->entries[queue->count].slot = slot;
    queue->entries[queue->count].x = x;
    queue->entries[queue->count].y = y;
    queue->count += 1u;
    return 1;
}

/* Compute all SM09 native-owned visual state for one visited actor without
 * writing to PE32 visual history (+0x754..+0x777), target markers (+0x6e4),
 * or bar fields (+0x6b4+8/+12, scene+0xf5..+0x1e5). */
static inline int mnm_visual_compute_actor(
        MnmCreatureDrawMemory m,
        MnmDrawU32 actor,
        MnmDrawU32 slot,
        MnmDrawU32 generation,
        MnmDrawU32 tick,
        int anchorX,
        int anchorY,
        int bodyX,
        int bodyY,
        MnmDrawU32 view,
        MnmDrawU32 artView,
        int wrap,
        MnmDrawU32 player,
        MnmDrawU32 armyTableBase,
        MnmDrawU32 typeTableBase,
        MnmDrawU32 table5e586c,
        MnmDrawU32 suppress6899c9,
        int allowRepeat,
        MnmVisualHistoryStore* history,
        const MnmTargetMarkerStore* markers,
        MnmNativeBarQueue* bars,
        MnmActorVisualOutput* out) {
    MnmDrawU32 descriptor, frame, actorType, flag8c, haste778, live;
    MnmDrawU32 selected68, selected70, direction, task, owner, definition, width;
    MnmDrawU8 flag7cc;
    if (!out || !history || !markers || slot >= markers->capacity) return 0;
    out->historyAdvanced = 0;
    out->afterimageCount = 0;
    out->hasSpecial7cc = 0;
    out->special7ccSprite = 0;
    out->special7ccX = 0;
    out->special7ccY = 0;
    out->targetMarkerCount = 0;
    out->selectionMarkerCount = 0;
    out->hasBar = 0;

    if (!mnm_draw_read32(m, actor, 0xb4, &descriptor) || !descriptor ||
        !mnm_draw_read32(m, descriptor, 4, &frame) ||
        !mnm_draw_read32(m, actor, 0xa8, &actorType) ||
        !mnm_draw_read32(m, actor, 0x8c, &flag8c) ||
        !mnm_draw_read32(m, actor, 0x778, &haste778) ||
        !mnm_draw_read32(m, actor, 0xe4, &live) ||
        !mnm_draw_read32(m, actor, 0x68, &selected68) ||
        !mnm_draw_read32(m, actor, 0x70, &selected70) ||
        !mnm_draw_read32(m, actor, 0x608, &direction) ||
        !mnm_draw_read32(m, actor, 0x8e9, &task) ||
        !mnm_draw_read32(m, actor, 0x174, &owner) ||
        !mnm_draw_read32(m, actor, 0xac, &definition) || !definition ||
        !mnm_draw_read32(m, definition, 8, &width))
        return 0;
    if (actor > 0xffffffffu - 0x7ccu ||
        !m.read(m.context, actor + 0x7ccu, &flag7cc, 1))
        return 0;

    /* 1. Visual history (pre-jitter) + afterimage attachments (0051fa60/0051faa0). */
    if (!mnm_visual_history_record(history, slot, generation, tick,
                                   (MnmDrawU32)bodyX, (MnmDrawU32)bodyY, frame,
                                   allowRepeat, &out->historyAdvanced))
        return 0;
    if (!mnm_visual_history_afterimages(history, slot, generation, actorType,
                                        flag8c, haste778, suppress6899c9,
                                        out->afterimages, &out->afterimageCount))
        return 0;

    /* 2. Attachment points 1 & 2 (00507250 / 005072c0) + 0x7cc (00520540). */
    if (!mnm_attachment_point(m, actor, artView, 0, &out->attach1X, &out->attach1Y) ||
        !mnm_attachment_point(m, actor, artView, 1, &out->attach2X, &out->attach2Y))
        return 0;
    if (live && flag7cc) {
        int vx = 0, vy = 0;
        if (!mnm_special_attachment_7cc(m, actor, table5e586c,
                                        &out->special7ccSprite, &vx, &vy))
            return 0;
        out->hasSpecial7cc = 1u;
        out->special7ccX = vx + out->attach2X + anchorX;
        out->special7ccY = vy + out->attach2Y + anchorY;
    }

    const MnmDrawU32 typeBase = typeTableBase + actorType * 0x5c9u;
    /* 3. Native-owned target corner markers (004fb602..004fb840). */
    if (markers->counts[slot]) {
        for (MnmDrawU32 k = 0; k < 4u; ++k) {
            int cx = 0, cy = 0;
            if (!mnm_corner_offset(m, typeBase, view, direction, k, &cx, &cy))
                return 0;
            out->targetMarkers[k].frame = k + 4u;
            out->targetMarkers[k].x = cx + out->attach2X + anchorX;
            out->targetMarkers[k].y = cy + out->attach2Y + anchorY;
            out->targetMarkers[k].priorityDelta = 5000 + wrap;
        }
        out->targetMarkerCount = 4u;
    }

    /* 4. Selection corner markers, task icon and native bar queue (004fb84c..004fbc50). */
    if (selected68 || selected70) {
        MnmDrawU32 base = 12u;
        if (player != 0xffffffffu) {
            if (owner == player) {
                base = (width == 2u) ? 8u : 0u;
            } else {
                const MnmDrawU32 army = owner == 0xffffffffu
                    ? 0u : armyTableBase + owner * 0x154u;
                MnmDrawU8 allied = 0;
                if (army && (!m.read(m.context, army + player + 24u, &allied, 1)))
                    return 0;
                if (allied) base = 34u;
            }
        }
        int cx = 0, cy = 0;
        if (!mnm_corner_offset(m, typeBase, view, direction, 0u, &cx, &cy)) return 0;
        out->selectionMarkers[out->selectionMarkerCount].frame = base;
        out->selectionMarkers[out->selectionMarkerCount].x = cx + out->attach2X + anchorX;
        out->selectionMarkers[out->selectionMarkerCount].y = cy + out->attach2Y + anchorY;
        out->selectionMarkers[out->selectionMarkerCount].priorityDelta = 5000 + wrap;
        out->selectionMarkerCount += 1u;

        if (!mnm_corner_offset(m, typeBase, view, direction, 1u, &cx, &cy)) return 0;
        out->selectionMarkers[out->selectionMarkerCount].frame = base + 1u;
        out->selectionMarkers[out->selectionMarkerCount].x = cx + out->attach2X + anchorX;
        out->selectionMarkers[out->selectionMarkerCount].y = cy + out->attach2Y + anchorY;
        out->selectionMarkers[out->selectionMarkerCount].priorityDelta = 5000 + wrap;
        out->selectionMarkerCount += 1u;

        if (task != 0xffffffffu) {
            out->selectionMarkers[out->selectionMarkerCount].frame = task + 16u;
            out->selectionMarkers[out->selectionMarkerCount].x = cx + out->attach2X + anchorX;
            out->selectionMarkers[out->selectionMarkerCount].y = cy + out->attach2Y + anchorY;
            out->selectionMarkers[out->selectionMarkerCount].priorityDelta = 5000 + wrap;
            out->selectionMarkerCount += 1u;
        }
        const int barX = cx + out->attach2X + 2 + anchorX;
        const int barY = cy + out->attach2Y + anchorY;
        if (bars && !mnm_native_bars_push(bars, slot, barX, barY)) return 0;
        out->hasBar = 1u;
        out->bar.slot = slot;
        out->bar.x = barX;
        out->bar.y = barY;

        if (!mnm_corner_offset(m, typeBase, view, direction, 2u, &cx, &cy)) return 0;
        out->selectionMarkers[out->selectionMarkerCount].frame = base + 2u;
        out->selectionMarkers[out->selectionMarkerCount].x = cx + out->attach2X + anchorX;
        out->selectionMarkers[out->selectionMarkerCount].y = cy + out->attach2Y + anchorY;
        out->selectionMarkers[out->selectionMarkerCount].priorityDelta = 5000 + wrap;
        out->selectionMarkerCount += 1u;

        if (!mnm_corner_offset(m, typeBase, view, direction, 3u, &cx, &cy)) return 0;
        out->selectionMarkers[out->selectionMarkerCount].frame = base + 3u;
        out->selectionMarkers[out->selectionMarkerCount].x = cx + out->attach2X + anchorX;
        out->selectionMarkers[out->selectionMarkerCount].y = cy + out->attach2Y + anchorY;
        out->selectionMarkers[out->selectionMarkerCount].priorityDelta = 5000 + wrap;
        out->selectionMarkerCount += 1u;
    }
    return 1;
}

/* Guarded state-only cell visit with native visual state ownership.
 * Retains simulation-required occupancy, local sighting and particle R250
 * jitter while keeping PE32 history (+0x754..+0x777), target markers (+0x6e4),
 * bars (+0x6b4+8/+12, scene+0xf5..+0x1e5), queue rows and attempt count
 * completely untouched. */
typedef struct {
    MnmCellServices cell;
    MnmCreatureDrawMemory memory;
    MnmVisualHistoryStore* history;
    const MnmTargetMarkerStore* markers;
    MnmNativeBarQueue* bars;
    MnmDrawU32 generation;
    MnmDrawU32 tick;
    int allowRepeat;
    MnmActorVisualOutput* lastOutput;
} MnmNativeVisualServices;

static inline MnmVisitResult mnm_visit_native_visual(MnmNativeVisualServices* v,
                                                     MnmDrawU32 scene) {
    typedef MnmDrawU32 U;
    const U actors = 0x6def58u, ownerTable = 0x643a80u, rng = 0x6574c8u;
    if (!v || !v->history || !v->markers || !v->lastOutput) return MNM_VISIT_REFUSED;
    MnmCellServices b = v->cell;
    void* ctx = b.context;
    if (!b.ownsReviewedInput || !b.r || !b.r16 || !b.w16 || !b.local ||
        !b.commander || !b.sight || !b.particleWord ||
        !b.ownsReviewedInput(ctx, scene))
        return MNM_VISIT_REFUSED;

    const U cell = b.r(ctx, scene + 0x79u), player = b.r(ctx, 0x644520u);
    const U view = b.r(ctx, scene + 0x31u);
    if (cell != b.r(ctx, 0x6c54dcu) || view >= 4u || player >= 8u ||
        b.r(ctx, scene + 0x7du) || b.r(ctx, scene + 0x81u) ||
        b.r(ctx, scene + 0x85u) || b.r(ctx, scene + 0x75u) ||
        b.r(ctx, scene + 0x6du) || b.r16(ctx, cell) ||
        b.r(ctx, b.r(ctx, 0x65660cu) + 0x84u) || b.r16(ctx, cell + 2u) != 0xffffu ||
        b.r16(ctx, cell + 6u) != 0xffffu || (b.r16(ctx, cell + 10u) & 0x2000u) ||
        b.r(ctx, 0x6a49ccu))
        return MNM_VISIT_REFUSED;

    const U id = b.r16(ctx, cell + 4u);
    if (id != 0u || id >= b.r(ctx, actors + 4u) || !b.r(ctx, actors))
        return MNM_VISIT_REFUSED;
    const U a = b.r(ctx, actors) + id * 0xe4bu;
    const U descriptor = b.r(ctx, a + 0xb4u), style = b.r(ctx, a + 0xcf7u);
    const U definition = b.r(ctx, a + 0xacu);
    if (!descriptor || !style || !definition ||
        b.r(ctx, a + 8u) || b.r(ctx, a + 12u) || b.r(ctx, a + 16u) ||
        b.r(ctx, a + 20u) || b.r(ctx, a + 24u) || b.r(ctx, a + 28u) ||
        b.r(ctx, a + 0xb7bu) || b.r(ctx, a + 0xb7fu) || b.r(ctx, a + 0x618u) ||
        b.r(ctx, a + 0x108u) || b.r(ctx, a + 0x855u) || b.r(ctx, a + 0xbf3u) ||
        b.r(ctx, a + 0x5ecu) != 1u || b.r(ctx, a + 0x174u) != player ||
        b.r(ctx, scene + 0x89u) || b.r(ctx, scene + 0x8du) ||
        b.r(ctx, rng) >= 250u || b.r(ctx, rng + 4u) >= 250u ||
        b.r(ctx, style + 120u) != ~0u || b.r(ctx, style + 240u) != ~0u ||
        b.r(ctx, style + 360u) != ~0u)
        return MNM_VISIT_REFUSED;

    const U artView = b.r(ctx, 0x6e9850u);
    if (artView >= 4u) return MNM_VISIT_REFUSED;
    if (id >= v->history->capacity || !v->history->slots ||
        !v->history->slots[id].bound ||
        v->history->slots[id].generation != v->generation)
        return MNM_VISIT_REFUSED;
    const U flags = b.r16(ctx, cell + 10u);
    const U sight = a + 0x24u + player * 4u;
    if (!b.r(ctx, sight)) return MNM_VISIT_REFUSED;

    /* Refusal above is side-effect free. From here on, a failure discards. */
    if (!(flags & 1u)) b.w16(ctx, cell + 10u, flags | 1u);
    if (b.local(ctx, a) && !b.r(ctx, sight)) {
        const U source = b.commander(ctx, ownerTable, player);
        b.sight(ctx, a, 1u, player, source);
    }
    if (b.r(ctx, scene + 0x79u) != cell || b.r16(ctx, cell + 4u) != id ||
        !(b.r16(ctx, cell + 10u) & 1u))
        return MNM_VISIT_DISCARD;

    /* 507190 stationary body offsets with 2x2 artView adjustment. */
    int bodyX = mnm_visual_i32(b.r(ctx, descriptor + 8u));
    int bodyY = mnm_visual_i32(b.r(ctx, descriptor + 12u));
    if (b.r(ctx, definition + 8u) == 2u) {
        if (artView == 1u) { bodyX += 32; bodyY -= 16; }
        else if (artView == 2u) { bodyY -= 32; }
        else if (artView == 3u) { bodyX -= 32; bodyY -= 16; }
    }

    /* Native visual history, attachments, target markers and selection bars
     * run BEFORE particle jitter so history/afterimages see pre-jitter XY. */
    if (!mnm_visual_compute_actor(
            v->memory, a, id, v->generation, v->tick,
            0, 0, bodyX, bodyY, view, artView, 0, player,
            ownerTable, 0x6a5f80u, 0x5e586cu, b.r(ctx, 0x6899c9u),
            v->allowRepeat, v->history, v->markers, v->bars, v->lastOutput))
        return MNM_VISIT_DISCARD;

    /* Preserve conditional particle R250 jitter draw (0054e200). */
    if (b.r(ctx, a + 0x798u) && b.r(ctx, a + 0xa0u) != 1u &&
        b.r(ctx, a + 0x7cdu) != 3u)
        b.particleWord(ctx, rng);

    return MNM_VISIT_ADVANCED;
}
