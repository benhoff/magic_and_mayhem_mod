/* SM14: Live PE32 original-drawing producer, sort and reverse-visibility bypass
 * for No-CD 40209ca7 (included by runtime/terrain-handoff/world_snapshot.h).
 *
 * Activated ONLY when MNM_LIVE_SCENE_PE32_PRODUCER_BYPASS=1 alongside
 * MNM_LIVE_SCENE_FOREST_PRESENT=1, MNM_LIVE_SCENE_PE32_DRAW_BYPASS=1, and
 * host-side bypass (MNM_LIVE_SCENE_COMPARE_FRAMES unset or 0).
 *
 * When a World's v24 LiveSceneWorld snapshot is published cleanly and all
 * admission guards pass:
 *   - Replaces all 8 0x4f8960 call sites across views 0..3 with a guarded
 *     state-only visitor (SM03-SM13) that submits ZERO draw-queue rows while
 *     preserving:
 *       1. Water-layer nonWaterCount (scene+0x1f5) for 0x4ff1d0 water audio
 *       2. Terrain RLE ground picking (0x57dcf0 / scene_picking_state.h)
 *       3. Effect stale-head unlink (0x49bd20) and cut check (0x49a600)
 *       4. Artifact 30px proximity & chained RLE picking
 *       5. Creature occupancy bit-0 repair, local first-discovery sight
 *          propagation (0x506220 / 0x466870 / 0x508ca0), creature/Raise-Dead/
 *          mode-3 box picking (actor+0x74), and conditional particle jitter RNG
 *   - Skips 0x545990 (particle queue submit) and 0x4e0f50 (trail queue submit)
 *     while preserving SM12's exact 3-vtable particle-RNG parity scan
 *   - Skips 0x4fff60 (queue sort) and 0x5015f0 (reverse-visibility occlusion)
 *     on the resulting empty queue (queue.count == 0)
 *   - Exports TerrainHandoffProducerBypassV1(queue) so MnmScene.dll emits the
 *     fail-closed MNM_WORLD_BATCH_FULL_SCENE_BYPASS /
 *     MNM_WORLD_RETURN_FULL_SCENE_BYPASS wire mode.
 *
 * Any admission failure falls back cleanly per World to the unmodified PE32
 * producer/sort/sweep path.
 */
#include "../../reconstruction/rendering/scene_picking_state.h"

typedef struct {
    int active;
    u32 receiver;
    u32 queue;
    u32 view;
    u32 local_player;
    u32 definitions;
    u32 water_enabled;
    u32 water_layer;
    u32 conceal_mode;
    u32 conceal_player;
    u32 non_water_count;
    Grid grid;

    /* Validated once per frame at admission to avoid per-cell VirtualQuery. */
    u32 terrain_bag_hdr;
    u32 terrain_bag_max;
    u32 terrain_bag_tbl;
    u32 terrain_bag_base;

    u32 actor_base;
    u32 actor_cap;
    u32 effect_base;
    u32 effect_cap;
    u32 art_base;
    u32 art_cap;
    u32 art_view;

    MnmScenePickState pick;
} WorldProducerBypassState;

static int live_scene_producer_bypass_installed;
static WorldProducerBypassState wp_bypass;

static int wp_mem_read(void* ctx, MnmDrawU32 address, void* dst, MnmDrawU32 size) {
    (void)ctx;
    if (!address || size > 0xffffffffu - address) return 0;
    /* Fast path: pointers inside already-validated frame tables skip VirtualQuery. */
    const u32 end = address + size;
    if ((address >= wp_bypass.grid.cells && end <= wp_bypass.grid.cells + wp_bypass.grid.bytes) ||
        (address >= wp_bypass.grid.catalog &&
         end <= wp_bypass.grid.catalog + wp_bypass.definitions * CATALOG_STRIDE) ||
        (wp_bypass.actor_base && address >= wp_bypass.actor_base &&
         end <= wp_bypass.actor_base + wp_bypass.actor_cap * 0xe4bu) ||
        (address >= 0x643a80u && end <= 0x643a80u + 8u * 0x154u) ||
        (address >= 0x6def58u && end <= 0x6def60u)) {
        copy((u8*)dst, (const u8*)address, size);
        return 1;
    }
    if (!readable(address, size)) return 0;
    copy((u8*)dst, (const u8*)address, size);
    return 1;
}

static int wp_mem_refuse_write(void* ctx, MnmDrawU32 address, const void* src, MnmDrawU32 size) {
    (void)ctx; (void)address; (void)src; (void)size;
    return 0;
}

static MnmCreatureDrawMemory wp_read_mem(void) {
    MnmCreatureDrawMemory m = { 0, wp_mem_read, wp_mem_refuse_write };
    return m;
}

static int wp_resolve_bag_sprite(u32 bag, u32 idx, u32* out_spr) {
    if (!bag || !out_spr || !readable(bag, 16u)) return 0;
    const u32 hdr = word((void*)bag);
    const u32 tbl = word((void*)(bag + 8u));
    const u32 base = word((void*)(bag + 12u));
    if (!hdr || !tbl || !base || !readable(hdr, 16u)) return 0;
    const u32 max_idx = word((void*)(hdr + 12u));
    if (idx > max_idx) idx = 0u;
    if (idx > (0xffffffffu - tbl) / 4u || !readable(tbl + idx * 4u, 4u)) return 0;
    const u32 off = word((void*)(tbl + idx * 4u));
    if (off > 0xffffffffu - base) return 0;
    *out_spr = base + off;
    return 1;
}

static int wp_resolve_terrain_sprite(u32 idx, u32* out_spr) {
    if (idx > wp_bypass.terrain_bag_max) idx = 0u;
    const u32 off = word((void*)(wp_bypass.terrain_bag_tbl + idx * 4u));
    if (off > 0xffffffffu - wp_bypass.terrain_bag_base) return 0;
    *out_spr = wp_bypass.terrain_bag_base + off;
    return 1;
}

static int wp_depth(u32 view, u32 wx, u32 wy, u32 wz, int priority) {
    int h = 0;
    if ((int)wz >= 500) {
        h = (int)((wz * 82u) / 100u);
    } else {
        h = (int)word((void*)(0x6e818cu + wz * 4u));
    }
    u32 base = 0u;
    if ((int)wz >= 500 || view == 0u) base = wx + wy + (u32)h;
    else if (view == 1u) base = wy - wx + (u32)h;
    else if (view == 2u) base = (u32)h - wx - wy;
    else base = wx - wy + (u32)h;
    return (int)(base + (u32)priority);
}

static void wp_project_delta(u32 view, int dx, int dy, int* out_x, int* out_y) {
    if (view == 0u) { *out_x = dx - dy; *out_y = (dx + dy) / 2; }
    else if (view == 1u) { *out_x = dx + dy; *out_y = (dy - dx) / 2; }
    else if (view == 2u) { *out_x = dy - dx; *out_y = -((dx + dy) / 2); }
    else { *out_x = -(dx + dy); *out_y = (dx - dy) / 2; }
}

/* Verify prologue bytes of the exact PE32 gameplay callbacks used by SM14. */
static int wp_verify_prologues(void) {
    static const u8 rng_prologue[10] = {0x8b,0x01,0x56,0x8b,0x14,0x85,0x40,0xb9,0x5e,0x00};
    if (!readable(0x54e200u, sizeof rng_prologue) ||
        !same((const void*)0x54e200u, rng_prologue, sizeof rng_prologue))
        return 0;
    if (!readable(0x49bd20u, 4u) || !readable(0x49a600u, 4u) ||
        !readable(0x506220u, 4u) || !readable(0x466870u, 4u) ||
        !readable(0x508ca0u, 4u))
        return 0;
    return 1;
}

static int live_scene_producer_bypass_begin(u32 receiver, u32 view, u32 scene_bytes) {
    wp_bypass.active = 0;
    wp_bypass.queue = 0;
    if (!live_scene_producer_bypass_enabled || !live_scene_producer_bypass_installed ||
        !scene_bytes || scene_bytes < MNM_LSW_HEADER || view >= 4u)
        return 0;
    if (GetCurrentThreadId() != owner || !active || edit_depth) return 0;
    if (!readable(0x6e1f24u, 4u) || word((void*)0x6e1f24u) ||
        !readable(0x6e1f88u, 4u) || word((void*)0x6e1f88u) ||
        !readable(0x644520u, 4u) || !readable(0x6903e8u, 4u) ||
        !readable(0x690438u, 16u) || !readable(0x6e9850u, 4u) ||
        !readable(0x6e818cu, 500u * 4u) || !readable(0x643a80u, 8u * 0x154u))
        return 0;
    const u32 local_player = word((void*)0x644520u);
    const u32 art_view = word((void*)0x6e9850u);
    if ((local_player >= 8u && local_player != ~0u) || art_view >= 4u) return 0;

    if (!readable(receiver, 0x240u) || word((void*)(receiver + 0x21u)) != MAP ||
        word((void*)(receiver + 0x25u)) != MAP)
        return 0;
    /* Queue MUST be empty at traversal entry for zero-queue producer bypass. */
    const u32 q = receiver + WORLD_QUEUE;
    if (word((void*)(q + 8u)) != 0u) return 0;

    Grid g;
    if (!grid(&g) || g.cells != owned_cells) return 0;

    const u32 terrain = mnm_thr_committed(ring);
    if (!terrain || terrain != sequence) return 0;
    const u8* record = ring + MNM_THR_HEADER + ((terrain - 1u) % MNM_THR_SLOTS) * MNM_THR_STRIDE;
    const u32 defs = word(record + MNM_TH_DEFINITIONS);
    if (!defs || defs > 4096u || !readable(g.catalog, defs * CATALOG_STRIDE)) return 0;

    const u32 tbag = word((void*)(receiver + 0x2du));
    if (!tbag || !readable(tbag, 16u)) return 0;
    const u32 thdr = word((void*)tbag);
    const u32 ttbl = word((void*)(tbag + 8u));
    const u32 tbase = word((void*)(tbag + 12u));
    if (!thdr || !ttbl || !tbase || !readable(thdr, 16u)) return 0;
    const u32 tmax = word((void*)(thdr + 12u));
    if (!tmax || tmax > 4096u || !readable(ttbl, (tmax + 1u) * 4u)) return 0;

    const u32 abase = word((void*)0x6def58u), acap = word((void*)0x6def5cu);
    if (acap > MNM_LSW_ACTORS || (acap && (!abase || !readable(abase, acap * 0xe4bu))))
        return 0;
    const u32 ebase = word((void*)0x689498u), ecap = word((void*)0x68949cu);
    if (ecap > MNM_LSW_EFFECTS || (ecap && (!ebase || !readable(ebase, ecap * 0x22eu))))
        return 0;
    const u32 artbase = word((void*)0x6b1248u), artcap = word((void*)0x6b124cu);
    if (artcap > 1024u || (artcap && (!artbase || !readable(artbase, artcap * 0x7eu))))
        return 0;

    if (!wp_verify_prologues()) return 0;

    if (!mnm_pick_begin(&wp_bypass.pick,
                        (int)g.width,
                        (int)word((void*)(receiver + 0x91u)),
                        (int)word((void*)(receiver + 0x95u)),
                        (int)word((void*)(receiver + 0xc1u)),
                        word((void*)0x6903e8u),
                        (int)word((void*)0x690438u),
                        (int)word((void*)0x69043cu),
                        (int)word((void*)0x690440u),
                        (int)word((void*)0x690444u)))
        return 0;

    wp_bypass.active = 1;
    wp_bypass.receiver = receiver;
    wp_bypass.queue = q;
    wp_bypass.view = view;
    wp_bypass.local_player = local_player;
    wp_bypass.definitions = defs;
    wp_bypass.water_enabled = word((void*)(receiver + 0x75u));
    wp_bypass.water_layer = word((void*)(MAP + 0x7f0u));
    wp_bypass.conceal_mode = word((void*)(receiver + 0x6du));
    wp_bypass.conceal_player = word((void*)(receiver + 0x65u));
    wp_bypass.non_water_count = 0u;
    wp_bypass.grid = g;
    wp_bypass.terrain_bag_hdr = thdr;
    wp_bypass.terrain_bag_max = tmax;
    wp_bypass.terrain_bag_tbl = ttbl;
    wp_bypass.terrain_bag_base = tbase;
    wp_bypass.actor_base = abase;
    wp_bypass.actor_cap = acap;
    wp_bypass.effect_base = ebase;
    wp_bypass.effect_cap = ecap;
    wp_bypass.art_base = artbase;
    wp_bypass.art_cap = artcap;
    wp_bypass.art_view = art_view;
    return 1;
}

static void live_scene_producer_bypass_after_traversal(u32 receiver) {
    if (!wp_bypass.active || wp_bypass.receiver != receiver) return;
    /* Publish pre-hover pick outputs and water nonWaterCount so 0x4fd160..0x4fd255
     * resolves 0x6a5134, updates 0x4a3c70/0x4a5850 cursor, and updates 0x4ff1d0! */
    put((u8*)(receiver + 0x1e9u), (u32)wp_bypass.pick.actorDepth);
    put((u8*)(receiver + 0x1edu), (u32)wp_bypass.pick.groundDepth);
    put((u8*)(receiver + 0x1f1u), (u32)wp_bypass.pick.artifactDepth);
    put((u8*)(receiver + 0x1f5u), wp_bypass.non_water_count);
    put((u8*)0x6c5488u, (u32)wp_bypass.pick.groundX);
    put((u8*)0x6c5484u, (u32)wp_bypass.pick.groundY);
    put((u8*)0x6cbb64u, (u32)wp_bypass.pick.groundZ);
    put((u8*)0x656600u, wp_bypass.pick.pickedActor);
    put((u8*)0x6dbea4u, wp_bypass.pick.pickedArtifact);
    /* Keep forceVisible=1 (0x5e41b0) and visibilityComplete=0 (map+0x66ce)
     * so SceneSession never depends on PE32 occlusion bits. */
    put((u8*)0x5e41b0u, 1u);
    put((u8*)(MAP + 0x66ceu), 0u);
}

static void wp_visit_cell(u32 receiver) {
    const u32 here = word((void*)(receiver + 0x79u));
    const Grid* g = &wp_bypass.grid;
    if (here < g->cells || here >= g->cells + g->bytes || (here - g->cells) % 12u != 0u)
        return;

    const u32 cx = word((void*)(receiver + 0x7du));
    const u32 cy = word((void*)(receiver + 0x81u));
    const u32 cz = word((void*)(receiver + 0x85u));
    const int ax = (int)word((void*)(receiver + 0x89u));
    const int ay = (int)word((void*)(receiver + 0x8du));
    const int base_prio = (int)word((void*)(receiver + 0x9du));

    const u32 def_id = half((const u8*)here);
    const u32 eff_head = half((const u8*)(here + 2u));
    const u32 actor_id = half((const u8*)(here + 4u));
    const u32 art_head = half((const u8*)(here + 6u));
    const u32 flags8 = half((const u8*)(here + 8u));
    const u32 flags10 = half((const u8*)(here + 10u));

    MnmCreatureDrawMemory mem = wp_read_mem();
    int admitted = 1;
    if (wp_bypass.conceal_mode == 1u && wp_bypass.conceal_player < (flags8 & 3u)) {
        admitted = 0;
    }

    /* 1. Terrain water-layer nonWaterCount (SM10 -> 0x4ff1d0) & ground picking (SM11). */
    if (def_id < wp_bypass.definitions) {
        const u32 def = g->catalog + def_id * CATALOG_STRIDE;
        if (wp_bypass.water_enabled && wp_bypass.water_layer && cz == wp_bypass.water_layer) {
            if (!(*(const u8*)(def + 0xa8u) & 0x20u)) {
                wp_bypass.non_water_count += 1u;
            }
        }
        if (admitted) {
            const u32 body_idx = word((void*)(def + 0x84u + 4u * wp_bypass.view));
            if (body_idx != 0u) {
                /* Fast coarse screen-space reject: terrain sprites sit within [-128,+128] of anchor. */
                const int mdx = wp_bypass.pick.mouseX - ax;
                const int mdy = wp_bypass.pick.mouseY - ay;
                if (mdx >= -128 && mdx <= 128 && mdy >= -128 && mdy <= 128) {
                    u32 body_spr = 0u, first_spr = 0u, second_spr = 0u;
                    const u32 first_idx = word((void*)(def + 0xd0u + 4u * wp_bypass.view));
                    const u32 second_idx = word((void*)(def + 0xe0u + 4u * wp_bypass.view));
                    if (wp_resolve_terrain_sprite(body_idx, &body_spr)) {
                        if (first_idx) wp_resolve_terrain_sprite(first_idx, &first_spr);
                        if (second_idx) wp_resolve_terrain_sprite(second_idx, &second_spr);
                        const int body_depth = wp_depth(
                            wp_bypass.view, (cx << 5) + 16u, (cy << 5) + 16u, cz << 4, base_prio);
                        int hit = 0;
                        mnm_pick_test_terrain(mem, &wp_bypass.pick,
                                              (int)cx, (int)cy, (int)cz,
                                              ax, ay, body_depth,
                                              body_spr, first_spr, second_spr, &hit);
                    }
                }
            }
        }
    }

    /* 2. Effect chain maintenance (SM03/SM06: 0x49bd20 stale unlink, 0x49a600 cut). */
    if (eff_head != 0xffffu && wp_bypass.effect_base && wp_bypass.effect_cap) {
        u32 guard = 0u;
        for (u32 slot = eff_head; slot != 0xffffu && slot < wp_bypass.effect_cap && guard < wp_bypass.effect_cap; ++guard) {
            const u32 ep = wp_bypass.effect_base + slot * 0x22eu;
            if (!word((void*)(ep + 4u)) || word((void*)(ep + 8u)) != cx ||
                word((void*)(ep + 12u)) != cy || word((void*)(ep + 16u)) != cz) {
                ((void (__attribute__((thiscall)) *)(u32, u32))0x49bd20u)(ep, here);
            } else if (((u32 (__attribute__((thiscall)) *)(u32, u32))0x49a600u)(ep, here)) {
                break;
            }
            slot = half((const u8*)(ep + 0x1a0u));
        }
    }

    /* 3. Artifact picking (SM11: 30px proximity for first, RLE 0x57dcf0 for chained). */
    if (admitted && art_head != 0xffffu && wp_bypass.art_base && wp_bypass.art_cap) {
        u32 guard = 0u;
        int is_first = 1;
        for (u32 aslot = art_head; aslot != 0xffffu && aslot < wp_bypass.art_cap && guard < wp_bypass.art_cap; ++guard) {
            const u32 ap = wp_bypass.art_base + aslot * 0x7eu;
            const u32 desc = word((void*)(ap + 0x32u));
            const u32 aasset = word((void*)(ap + 0x4au));
            if (desc && aasset && readable(desc, 16u) && readable(aasset, 0x114u)) {
                const u32 abag = word((void*)(aasset + 0x110u));
                u32 aspr = 0u;
                if (wp_resolve_bag_sprite(abag, word((void*)(desc + 4u)), &aspr)) {
                    const int sx = ax + (int)word((void*)(desc + 8u));
                    const int sy = ay + (int)word((void*)(desc + 12u));
                    const int adepth = wp_depth(
                        wp_bypass.view,
                        (word((void*)(ap + 8u)) << 5) + 16u,
                        (word((void*)(ap + 12u)) << 5) + 16u,
                        word((void*)(ap + 16u)) << 4,
                        base_prio + 2);
                    int ahit = 0;
                    mnm_pick_test_artifact(mem, &wp_bypass.pick, ap, aspr, sx, sy,
                                           adepth, is_first, &ahit);
                }
            }
            is_first = 0;
            u32 next_id = half((const u8*)(ap + 0x28u));
            if (next_id != 0xffffu && next_id < wp_bypass.art_cap) {
                if (!word((void*)(wp_bypass.art_base + next_id * 0x7eu + 4u)))
                    next_id = 0xffffu;
            }
            aslot = next_id;
        }
    }

    /* 4. Creature gameplay state (SM03-SM08), picking/box-select (SM11) & jitter RNG. */
    if (actor_id != 0xffffu && wp_bypass.actor_base && actor_id < wp_bypass.actor_cap) {
        const u32 a = wp_bypass.actor_base + actor_id * 0xe4bu;
        if (word((void*)(a + 4u))) {
            const u32 ax0 = word((void*)(a + 8u));
            const u32 ay0 = word((void*)(a + 12u));
            const u32 az0 = word((void*)(a + 16u));
            const u32 behavior = word((void*)(a + 0x5ecu));
            u32 occ_cell = here;
            if (ax0 < g->width && ay0 < g->height && az0 < g->layers) {
                occ_cell = g->cells + ((az0 * g->height + ay0) * g->width + ax0) * 12u;
                if (behavior == 1u && !(half((const u8*)(occ_cell + 10u)) & 1u)) {
                    *(u16*)(occ_cell + 10u) |= 1u;
                }
            }

            /* Local first-discovery sight propagation (SM03/SM04). */
            int sighted = 0;
            if (wp_bypass.local_player < 8u) {
                const u32 sight_addr = a + 0x24u + wp_bypass.local_player * 4u;
                if (!word((void*)sight_addr) && ((Call0)0x506220u)((void*)a)) {
                    const u32 src = ((Call1)0x466870u)((void*)0x643a80u, wp_bypass.local_player);
                    ((void (__attribute__((thiscall)) *)(u32, u32, u32, u32))0x508ca0u)(
                        a, 1u, wp_bypass.local_player, src);
                }
                sighted = word((void*)sight_addr) != 0u;
            }

            const u32 refreshed_f10 = half((const u8*)(here + 10u));
            const int is_body = (occ_cell == here) || ((refreshed_f10 & 1u) != 0u);
            if (admitted && is_body && sighted) {
                const u32 desc = word((void*)(a + 0xb4u));
                const u32 def = word((void*)(a + 0xacu));
                const u32 aasset = word((void*)(a + 0xccu));
                if (desc && def && aasset &&
                    readable(desc, 16u) && readable(def, 16u) && readable(aasset, 0x114u)) {
                    const u32 abag = word((void*)(aasset + 0x110u));
                    u32 body_spr = 0u;
                    if (wp_resolve_bag_sprite(abag, word((void*)(desc + 4u)), &body_spr)) {
                        int body_x = ax + (int)word((void*)(desc + 8u));
                        int body_y = ay + (int)word((void*)(desc + 12u));
                        const int fdx = (int)word((void*)(a + 20u)) - (int)(ax0 << 5);
                        const int fdy = (int)word((void*)(a + 24u)) - (int)(ay0 << 5);
                        const int fdz = (int)word((void*)(a + 28u)) - (int)(az0 << 4);
                        int pdx = 0, pdy = 0;
                        wp_project_delta(wp_bypass.view, fdx, fdy, &pdx, &pdy);
                        body_x += pdx;
                        body_y += pdy - fdz;
                        if (word((void*)(def + 8u)) == 2u) {
                            if (wp_bypass.art_view == 1u) { body_x += 32; body_y -= 16; }
                            else if (wp_bypass.art_view == 2u) { body_y -= 32; }
                            else if (wp_bypass.art_view == 3u) { body_x -= 32; body_y -= 16; }
                        }
                        int eligible = 0;
                        if (wp_bypass.local_player < 8u &&
                            mnm_pick_actor_eligible(mem, a, (int)wp_bypass.local_player,
                                                    MNM_PICK_ADDR_PLAYER_TABLE,
                                                    MNM_PICK_ADDR_ACTOR_POOL_BASE,
                                                    MNM_PICK_ADDR_ACTOR_POOL_COUNT,
                                                    &eligible)) {
                            const int body_depth = wp_depth(
                                wp_bypass.view,
                                (ax0 << 5) + 16u, (ay0 << 5) + 16u, az0 << 4,
                                base_prio + 6);
                            int picked = 0, box_sel = 0;
                            if (mnm_pick_test_actor(mem, &wp_bypass.pick, a, body_spr,
                                                    body_x, body_y, body_depth, eligible,
                                                    &picked, &box_sel) && box_sel) {
                                put((u8*)(a + 0x74u), 1u);
                            }
                        }
                    }
                }
                /* Conditional particle R250 jitter draw (SM03/SM09). */
                if (word((void*)(a + 0x798u)) && word((void*)(a + 0xa0u)) != 1u &&
                    word((void*)(a + 0x7cdu)) != 3u) {
                    ((Call0)0x54e200u)((void*)0x6574c8u);
                }
            }
        }
    }
    (void)flags10;
}

/* SM12 exact 3-vtable sighted particle-RNG parity scan when skipping 0x545990:
 * - 0x5c74e4 (Flies,   0x5492b0): owner at obj+0x1c, bank 0x6f2150, 1 draw
 * - 0x5c74fc (Cure,    0x549730): owner at obj+0x10, bank 0x6f2268, 1 draw + 2nd if ((r&0x7fffffff)%100)>50
 * - 0x5c7514 (Subvert, 0x549ba0): owner at obj+0x10, bank 0x6f21e8, 1 draw + 2nd if ((r&0x7fffffff)%100)>50 */
static void wp_particle_rng_parity(void) {
    const u32 pool = 0x6cbb8au;
    if (!readable(pool + MNM_LSW_PT_MAX * 4u, 4u)) return;
    const u32 count = word((void*)(pool + MNM_LSW_PT_MAX * 4u));
    if (!count || count > MNM_LSW_PT_MAX || !readable(pool, count * 4u)) return;
    const u32 lp = wp_bypass.local_player;
    if (lp >= 8u) return;
    for (u32 i = 0u; i < count; ++i) {
        const u32 obj = word((void*)(pool + i * 4u));
        if (!obj || !readable(obj, 0x20u)) continue;
        const u32 vtbl = word((void*)obj);
        u32 bank_global = 0u, owner_off = 0u;
        int gated_two_draw = 0;
        if (vtbl == 0x5c74e4u) { bank_global = 0x6f2150u; owner_off = 0x1cu; }
        else if (vtbl == 0x5c74fcu) { bank_global = 0x6f2268u; owner_off = 0x10u; gated_two_draw = 1; }
        else if (vtbl == 0x5c7514u) { bank_global = 0x6f21e8u; owner_off = 0x10u; gated_two_draw = 1; }
        else continue;
        if (!readable(bank_global, 4u)) continue;
        const u32 bank_hdr = word((void*)bank_global);
        if (!bank_hdr || !readable(bank_hdr, 16u) || !word((void*)(bank_hdr + 12u))) continue;
        const u32 own = word((void*)(obj + owner_off));
        if (!own || !readable(own + 0x24u + lp * 4u, 4u) ||
            !word((void*)(own + 0x24u + lp * 4u)))
            continue;
        const u32 r = ((Call0)0x54e200u)((void*)0x6574c8u);
        if (gated_two_draw && ((r & 0x7fffffffu) % 100u) > 50u)
            ((Call0)0x54e200u)((void*)0x6574c8u);
    }
}

static u32 __attribute__((thiscall)) world_producer_guarded_visit(void* receiver) {
    const u32 incoming = GetLastError();
    if (wp_bypass.active && wp_bypass.receiver == (u32)receiver &&
        GetCurrentThreadId() == owner) {
        wp_visit_cell((u32)receiver);
        SetLastError(incoming);
        return 0u;
    }
    SetLastError(incoming);
    return world_layout_visit(receiver);
}

static u32 __attribute__((thiscall)) world_producer_particles(void* self) {
    const u32 incoming = GetLastError();
    if (wp_bypass.active && GetCurrentThreadId() == owner) {
        wp_particle_rng_parity();
        SetLastError(incoming);
        return 0u;
    }
    SetLastError(incoming);
    return ((Call0)0x545990u)(self);
}

static u32 __attribute__((thiscall)) world_producer_trails(void* self, u32 scratch) {
    const u32 incoming = GetLastError();
    if (wp_bypass.active && GetCurrentThreadId() == owner) {
        SetLastError(incoming);
        return 0u;
    }
    SetLastError(incoming);
    return ((Call1)0x4e0f50u)(self, scratch);
}

static u32 __attribute__((thiscall)) world_producer_visibility(void* queue) {
    const u32 incoming = GetLastError();
    if (wp_bypass.active && wp_bypass.queue == (u32)queue &&
        GetCurrentThreadId() == owner && word((void*)((u32)queue + 8u)) == 0u) {
        SetLastError(incoming);
        return 0u;
    }
    SetLastError(incoming);
    return assembly_visibility(queue);
}

/* Exported for MnmScene.dll to confirm zero-queue PE32 producer bypass on this World. */
__attribute__((used)) u32 __attribute__((stdcall)) TerrainHandoffProducerBypassV1(u32 queue) {
    if (!wp_bypass.active || !queue || wp_bypass.queue != queue ||
        GetCurrentThreadId() != owner)
        return 0u;
    const int empty = readable(queue, 16u) && word((void*)(queue + 8u)) == 0u;
    wp_bypass.active = 0;
    wp_bypass.queue = 0;
    return empty ? 1u : 0u;
}

static int world_producer_bypass_install(void) {
    if (!live_scene_producer_bypass_enabled) return 1;
    static Site sites[] = {
        {0x4f8741u, 0x4f8960u, (u32)world_producer_guarded_visit, 0},
        {0x4f87ceu, 0x4f8960u, (u32)world_producer_guarded_visit, 0},
        {0x4fc17fu, 0x4f8960u, (u32)world_producer_guarded_visit, 0},
        {0x4fc222u, 0x4f8960u, (u32)world_producer_guarded_visit, 0},
        {0x4fc70bu, 0x4f8960u, (u32)world_producer_guarded_visit, 0},
        {0x4fc792u, 0x4f8960u, (u32)world_producer_guarded_visit, 0},
        {0x4fccc8u, 0x4f8960u, (u32)world_producer_guarded_visit, 0},
        {0x4fcd6bu, 0x4f8960u, (u32)world_producer_guarded_visit, 0},
        {0x4fd146u, 0x545990u, (u32)world_producer_particles, 0},
        {0x4fd15bu, 0x4e0f50u, (u32)world_producer_trails, 0},
        {0x4fd413u, 0x5015f0u, (u32)world_producer_visibility, 0},
    };
    const u32 count = sizeof(sites) / sizeof(sites[0]);
    for (u32 i = 0u; i < count; ++i) {
        const Site* s = sites + i;
        if (!readable(s->address, 5u) || *(u8*)s->address != 0xe8u) return 0;
        const u32 cur = word((void*)(s->address + 1u)) + s->address + 5u;
        /* Allow patching either original target or already-installed layout/visibility hook. */
        if (cur != s->original &&
            !(s->original == 0x4f8960u && cur == (u32)world_layout_visit) &&
            !(s->original == 0x5015f0u && cur == (u32)assembly_visibility))
            return 0;
    }
    u32 prepared = 0u;
    for (; prepared < count; ++prepared) {
        if (!VirtualProtect((void*)sites[prepared].address, 5u, 0x40u, &sites[prepared].protection))
            break;
    }
    const int ok = (prepared == count);
    if (ok) {
        for (u32 i = 0u; i < count; ++i) {
            const Site* s = sites + i;
            put((void*)(s->address + 1u), s->hook - s->address - 5u);
            FlushInstructionCache(GetCurrentProcess(), (void*)s->address, 5u);
        }
        live_scene_producer_bypass_installed = 1;
    }
    u32 unused = 0u;
    for (u32 i = prepared; i > 0u; --i) {
        VirtualProtect((void*)sites[i - 1u].address, 5u, sites[i - 1u].protection, &unused);
    }
    return ok;
}
