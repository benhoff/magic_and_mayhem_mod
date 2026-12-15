/* Native ARM64 pathfinding bridge for 0x54b800 (cached 0x6c4bd0 & fixed 0x690148)
 * and 0x53e5e0 (regional A* at 0x512f5c, 0x521bfd, 0x523825).
 * Fail-closed: any validation, transport or deadline failure retires cleanly to
 * the original PE32 implementation without mutating gameplay state. */
#include "../../protocols/include/mnm/pathfinding_v1.h"

typedef void (THIS *PfTileOriginal)(u8*, u8*, u32, i32, i32, i32, i32*);
typedef int (THIS *PfRegionDangerFn)(const u8*, const u8*, u32);

struct PfRegionalQueryRaw {
    u32 w[21]; /* exact 0x54-byte RegionalQuery passed by value to 0x53e5e0 */
};
typedef u32 (THIS *PfRegionalOriginal)(u8*, i32, i32, struct PfRegionalQueryRaw, i32*, i32, u32);
typedef void* (THIS *PfRegVecEraseFn)(void*, void*, void*);
typedef void* (THIS *PfRegVecInsertFn)(void*, void*, const void*);

typedef struct {
    u32 owner_ebp;
    u32 pending;
} PfEvalSlot;

static MnmPfChannelV1* pf_channel;
static HANDLE pf_wake_handle;
static u32 pf_deadline_ticks, pf_freq_lo;
static u32 pf_sequence, pf_retired, pf_hooks_installed, pf_eval_hooks_installed;
static u32 pf_cached_native_pending, pf_reg_native_pending;
static u32 pf_cached_next_left, pf_cached_next_top, pf_cached_next_side;
static u32 pf_terrain_ptr, pf_terrain_count, pf_terrain_gen;
static u32 pf_graph_ptr, pf_graph_count, pf_graph_gen;
static u32 pf_dyn_epoch, pf_dyn_cached_valid;
static u32 pf_dyn_tick, pf_dyn_cached_epoch, pf_dyn_owner, pf_dyn_flying, pf_dyn_undead;
static u32 pf_dyn_mr, pf_dyn_g5, pf_dyn_g6, pf_dyn_need_danger, pf_dyn_need_traffic;
static u32 pf_dyn_reg_base, pf_dyn_reg_count;
static PfEvalSlot pf_eval_slots[MNM_PF_CTX_EVAL_COUNT];

static u32 pf_eval_shadow_pending __asm__("mnm_pf_eval_shadow_pending") __attribute__((used));
static u32 pf_eval_shadow_kind, pf_eval_shadow_ebp, pf_eval_shadow_slot;
static i32 pf_eval_shadow_rem, pf_eval_shadow_heur, pf_eval_shadow_prio;
static i32 pf_eval_shadow_cost, pf_eval_shadow_danger;
static u32 pf_eval_shadow_init, pf_eval_shadow_best_ptr, pf_eval_shadow_len;

static void pf_copy32(void* dst, const void* src, u32 dwords) {
    u32* d = (u32*)dst;
    const u32* s = (const u32*)src;
    u32 c = dwords;
    __asm__ volatile("cld; rep movsl" : "+D"(d), "+S"(s), "+c"(c) :: "memory");
}

static u32 pf_qpc_lo(void) {
    u32 q[2] = {0, 0};
    QueryPerformanceCounter(q);
    return q[0];
}

static int pf_wake_open(char* path, u32 len, u32 cap) {
    static const char suffix[] = MNM_PF_WAKE_SUFFIX;
    if (len + sizeof(suffix) > cap) return 0;
    for (u32 i = 0; i < sizeof(suffix); ++i) path[len + i] = suffix[i];
    HANDLE h = CreateFileA(path, 0x40000000u, 3u, 0, 3u, 0x80u, 0);
    if (h == (HANDLE)-1) return 0;
    pf_wake_handle = h;
    return 1;
}

static void pf_wake_notify(u32 req) {
    if (!pf_wake_handle) return;
    u32 wrote = 0;
    if (SetFilePointer(pf_wake_handle, MNM_PF_WAKE_HINT_OFFSET, 0, 0) == MNM_PF_WAKE_HINT_OFFSET) {
        WriteFile(pf_wake_handle, &req, sizeof(req), &wrote, 0);
    }
}

static void pf_open(void) {
    char path[2048];
    const u32 len = GetEnvironmentVariableA("MNM_PATHFINDING_CHANNEL", path, sizeof(path));
    if (!len || len >= sizeof(path)) return;
    u32 freq[2] = {0, 0};
    if (!QueryPerformanceFrequency(freq) || freq[1] || freq[0] < 2000u) return;
    pf_freq_lo = freq[0];
    pf_deadline_ticks = (u32)(((unsigned long long)freq[0] * MNM_PF_DEADLINE_US) / 1000000ull);
    if (!pf_deadline_ticks) pf_deadline_ticks = 1u;

    HANDLE file = CreateFileA(path, 0xc0000000u, 3u, 0, 3u, 0x80u, 0);
    if (file == (HANDLE)-1) return;
    HANDLE mapping = CreateFileMappingA(file, 0, 4u, 0, 0, 0);
    CloseHandle(file);
    if (!mapping) return;
    MnmPfChannelV1* ch = (MnmPfChannelV1*)MapViewOfFile(mapping, 2u, 0, 0, MNM_PF_CHANNEL_BYTES);
    CloseHandle(mapping);
    if (!ch) return;
    if (ch->header.magic != MNM_PF_MAGIC || ch->header.version != MNM_PF_VERSION ||
        ch->header.size != MNM_PF_CHANNEL_BYTES ||
        (ch->header.mode != MNM_PF_MODE_SHADOW && ch->header.mode != MNM_PF_MODE_APPLY) ||
        __atomic_load_n(&ch->header.ready, __ATOMIC_ACQUIRE) != 1u ||
        ch->header.request || ch->header.reply) {
        UnmapViewOfFile(ch);
        return;
    }
    char wake_flag[2];
    if (GetEnvironmentVariableA("MNM_PATHFINDING_WAKE_ACTIVE", wake_flag, sizeof(wake_flag)) == 1u &&
        wake_flag[0] == '1') {
        if (!pf_wake_open(path, len, sizeof(path))) {
            UnmapViewOfFile(ch);
            return;
        }
    }
    ch->header.guest_freq = pf_freq_lo;
    pf_channel = ch;
}

static void pf_reset_session(void) {
    pf_cached_native_pending = 0u;
    pf_cached_next_left = pf_cached_next_top = pf_cached_next_side = 0u;
    pf_reg_native_pending = 0u;
    pf_terrain_ptr = 0u;
    pf_terrain_count = 0u;
    pf_graph_ptr = 0u;
    pf_graph_count = 0u;
    pf_dyn_cached_valid = 0u;
    ++pf_dyn_epoch;
    pf_eval_shadow_pending = 0u;
    for (u32 i = 0; i < MNM_PF_CTX_EVAL_COUNT; ++i) {
        pf_eval_slots[i].owner_ebp = 0u;
        pf_eval_slots[i].pending = 0u;
    }
}

static void pf_close(void) {
    pf_retired = 1u;
    if (pf_wake_handle) {
        CloseHandle(pf_wake_handle);
        pf_wake_handle = 0;
    }
    if (pf_channel) {
        UnmapViewOfFile(pf_channel);
        pf_channel = 0;
    }
}

static int pf_exchange(void) {
    MnmPfHeaderV1* h = &pf_channel->header;
    if (pf_retired || __atomic_load_n(&h->ready, __ATOMIC_ACQUIRE) != 1u) return 0;
    const u32 next = ++pf_sequence;
    if (!next) { pf_retired = 1u; h->fault = 1u; return 0; }
    const u32 t0 = pf_qpc_lo();
    __atomic_store_n(&h->request, next, __ATOMIC_RELEASE);
    pf_wake_notify(next);
    u32 spins = 0;
    while (__atomic_load_n(&h->reply, __ATOMIC_ACQUIRE) != next) {
        if ((++spins & 63u) == 0u) {
            if (pf_qpc_lo() - t0 >= pf_deadline_ticks) {
                ++h->tile_timeouts;
                h->fault = 2u;
                pf_retired = 1u;
                return 0;
            }
        }
    }
    h->guest_wait_ticks += pf_qpc_lo() - t0;
    return 1;
}

static int pf_validate_canonical_tables(u32 dim_x, u32 dim_y, u32 dim_z, u32 plane) {
    const u32* rows = (const u32*)0x6cb942;
    const u32* layers = (const u32*)0x6cb8c2;
    for (u32 y = 0; y < dim_y; ++y)
        if (rows[y] != y * dim_x) return 0;
    for (u32 z = 0; z < dim_z; ++z)
        if (layers[z] != z * plane) return 0;
    return 1;
}

static u32 pf_detect_terrain_count(u32 terrain_base, const u8* cells, u32 cell_count) {
    if (readable((const void*)0x656608, 4u)) {
        const u32 hdr = get((const void*)0x656608);
        if (hdr && readable((const void*)hdr, 16u) && get((const void*)(hdr + 8u)) == 4u) {
            const u32 total = get((const void*)(hdr + 12u));
            if (total > 0u && total <= MNM_PF_MAX_TERRAIN_DEFS &&
                readable((const void*)terrain_base, total * 0x164u)) {
                return total;
            }
        }
    }
    u32 max_id = 0u;
    for (u32 i = 0; i < cell_count; ++i) {
        const u32 id = *(const u16*)(cells + i * 12u);
        if (id > max_id) max_id = id;
    }
    const u32 count = max_id + 1u;
    if (count > MNM_PF_MAX_TERRAIN_DEFS || !readable((const void*)terrain_base, count * 0x164u))
        return 0u;
    return count;
}

static int pf_tile_try_once(u32 context_id, u8* context, u8* object, u32 unknown_arg,
                            i32 tx, i32 ty, i32 tz, i32 budget, u32 init, int force_full) {
    MnmPfChannelV1* ch = pf_channel;
    MnmPfHeaderV1* h = &ch->header;
    const u32 t0 = pf_qpc_lo();

    const u32 dim_x = get((const void*)0x6c5494);
    const u32 dim_y = get((const void*)0x6c5498);
    const u32 dim_z = get((const void*)0x6c549c);
    const u32 plane = get((const void*)0x6c54a0);
    const u32 cell_base = get((const void*)0x6c54dc);
    const u32 boundary = get((const void*)0x6c5c80);
    const u32 terrain_base = get((const void*)0x65660c);
    const u32 default_scalar = get((const void*)0x6c007d);
    const u32 slope_bits = get((const void*)0x5e15f0);

    if (!dim_x || dim_x > 256u || !dim_y || dim_y > 256u || !dim_z || dim_z > 32u ||
        plane != dim_x * dim_y || boundary > dim_z || !cell_base || !terrain_base ||
        budget <= 0 || budget > 4096 ||
        tx < 0 || (u32)tx >= dim_x || ty < 0 || (u32)ty >= dim_y || tz < 0 || (u32)tz >= dim_z) {
        return 0;
    }
    if (!pf_validate_canonical_tables(dim_x, dim_y, dim_z, plane)) return 0;

    const u32 sx = get(object + 8u);
    const u32 sy = get(object + 12u);
    const u32 sz = get(object + 16u);
    if (sx >= dim_x || sy >= dim_y || sz >= dim_z) return 0;

    const u32 type = get(object + 0xa8u);
    const u32 profile = get(object + 0xacu);
    if (type > 1024u || !profile) return 0;

    u32 win_left = 0u, win_top = 0u, win_side = 0u;
    if (!force_full && dim_x == dim_y) {
        if (init == 1u) {
            i32 dx = tx - (i32)sx;
            if (dx > (i32)(dim_x / 2u)) dx -= (i32)dim_x;
            else if (dx < -(i32)(dim_x / 2u)) dx += (i32)dim_x;
            i32 dy = ty - (i32)sy;
            if (dy > (i32)(dim_y / 2u)) dy -= (i32)dim_y;
            else if (dy < -(i32)(dim_y / 2u)) dy += (i32)dim_y;
            const u32 adx = (u32)(dx < 0 ? -dx : dx);
            const u32 ady = (u32)(dy < 0 ? -dy : dy);
            const u32 dist = adx > ady ? adx : ady;
            u32 rad = dist / 2u + 5u;
            if (rad < 7u) rad = 7u;
            if (rad > 20u) rad = 20u;
            const u32 side = rad * 2u + 1u;
            if (side < dim_x) {
                const u32 mx = (u32)(((i32)sx + dx / 2 + (i32)dim_x) % (i32)dim_x);
                const u32 my = (u32)(((i32)sy + dy / 2 + (i32)dim_y) % (i32)dim_y);
                win_side = side;
                win_left = (mx + dim_x - rad) % dim_x;
                win_top = (my + dim_y - rad) % dim_y;
            }
        } else if (context_id == MNM_PF_CTX_CACHED_TILE && pf_cached_next_side > 0u &&
                   pf_cached_next_side < dim_x) {
            win_left = pf_cached_next_left;
            win_top = pf_cached_next_top;
            win_side = pf_cached_next_side;
        }
    }

    const u32 cell_area = win_side ? win_side * win_side : plane;
    const u32 cell_count = cell_area * dim_z;
    const u32 cell_bytes = cell_count * MNM_PF_CELL_BYTES;

    /* Copy actor prefix + scalar_type + generator_type using fast rep movsl. */
    u8* dst = ch->payload;
    pf_copy32(dst, object, MNM_PF_ACTOR_BYTES / 4u);
    for (u32 i = (MNM_PF_ACTOR_BYTES & ~3u); i < MNM_PF_ACTOR_BYTES; ++i) dst[i] = object[i];
    pf_copy32(dst + MNM_PF_ACTOR_PADDED, (const void*)profile, MNM_PF_SCALAR_BYTES / 4u);
    const u8* gen_src = (const u8*)(0x6a5f80u + type * 0x5c9u);
    pf_copy32(dst + MNM_PF_ACTOR_PADDED + MNM_PF_SCALAR_BYTES, gen_src, MNM_PF_GENERATOR_BYTES / 4u);
    dst[MNM_PF_ACTOR_PADDED + MNM_PF_SCALAR_BYTES + MNM_PF_GENERATOR_BYTES - 1u] =
        gen_src[MNM_PF_GENERATOR_BYTES - 1u];

    /* Copy cells (tight wrapped window or full map) using fast rep movsl. */
    u8* cell_dst = dst + MNM_PF_ACTOR_BLOCK;
    if (MNM_PF_ACTOR_BLOCK + cell_bytes > MNM_PF_PAYLOAD_CAP) return 0;
    if (!win_side) {
        pf_copy32(cell_dst, (const void*)cell_base, cell_bytes / 4u);
    } else {
        const u32 first_run = (win_left + win_side <= dim_x) ? win_side : (dim_x - win_left);
        const u32 second_run = win_side - first_run;
        u8* out_p = cell_dst;
        for (u32 z = 0; z < dim_z; ++z) {
            const u32 z_base = cell_base + z * plane * 12u;
            u32 y = win_top;
            for (u32 ly = 0; ly < win_side; ++ly) {
                const u32 row_base = z_base + y * dim_x * 12u;
                pf_copy32(out_p, (const void*)(row_base + win_left * 12u), first_run * 3u);
                out_p += first_run * 12u;
                if (second_run) {
                    pf_copy32(out_p, (const void*)row_base, second_run * 3u);
                    out_p += second_run * 12u;
                }
                if (++y == dim_y) y = 0u;
            }
        }
    }

    /* Send compact 8-byte terrain definitions once per map load (cached by generation). */
    u32 terrain_included = 0u;
    u32 terrain_count = pf_terrain_count;
    if (terrain_base != pf_terrain_ptr || !pf_terrain_gen || !terrain_count) {
        terrain_count = pf_detect_terrain_count(terrain_base, (const u8*)cell_base, plane * dim_z);
        if (!terrain_count) return 0;
        const u32 tbytes = terrain_count * (u32)sizeof(MnmPfTerrainDefV1);
        if (MNM_PF_ACTOR_BLOCK + cell_bytes + tbytes > MNM_PF_PAYLOAD_CAP) return 0;
        MnmPfTerrainDefV1* tdst = (MnmPfTerrainDefV1*)(cell_dst + cell_bytes);
        const u8* tsrc = (const u8*)terrain_base;
        for (u32 i = 0; i < terrain_count; ++i) {
            const u8* rec = tsrc + i * 0x164u;
            tdst[i].classification_94 = (i32)get(rec + 0x94u);
            tdst[i].flags_b0 = (u32)rec[0xb0u];
        }
        pf_terrain_ptr = terrain_base;
        pf_terrain_count = terrain_count;
        if (!++pf_terrain_gen) pf_terrain_gen = 1u;
        terrain_included = 1u;
    }
    const u32 terrain_bytes = terrain_included ? terrain_count * (u32)sizeof(MnmPfTerrainDefV1) : 0u;

    h->op = MNM_PF_OP_TILE_SEARCH;
    h->context_id = context_id;
    h->init = init;
    h->budget = budget;
    h->unknown_arg = unknown_arg;
    h->object_token = (u32)object;
    h->cell_base = cell_base;
    h->payload_bytes = MNM_PF_ACTOR_BLOCK + cell_bytes + terrain_bytes;
    h->dim_x = (i32)dim_x;
    h->dim_y = (i32)dim_y;
    h->dim_z = (i32)dim_z;
    h->plane_stride = (i32)plane;
    h->boundary = (i32)boundary;
    h->default_scalar = default_scalar;
    h->slope_bits = slope_bits;
    h->target_x = tx;
    h->target_y = ty;
    h->target_z = tz;
    h->win_left = win_left;
    h->win_top = win_top;
    h->win_side = win_side;
    h->terrain_generation = pf_terrain_gen;
    h->terrain_count = terrain_count;
    h->terrain_included = terrain_included;
    h->guest_capture_ticks += pf_qpc_lo() - t0;

    (void)context;
    return pf_exchange();
}

static void pf_tile_common(u32 context_id, u8* context, u8* object, u32 unknown_arg,
                           i32 tx, i32 ty, i32 tz, i32* budget_ptr) {
    const PfTileOriginal orig = (PfTileOriginal)0x54b800;
    if (!pf_channel || pf_retired || !budget_ptr || !object || !owned_thread()) {
        if (context_id == MNM_PF_CTX_CACHED_TILE && pf_cached_native_pending) {
            context[0x20cu] = 1u;
            pf_cached_native_pending = 0u;
            if (pf_channel) ++pf_channel->header.fallback_resets;
        }
        orig(context, object, unknown_arg, tx, ty, tz, budget_ptr);
        return;
    }

    MnmPfChannelV1* ch = pf_channel;
    MnmPfHeaderV1* h = &ch->header;
    const u32 init = context[0x20cu] ? 1u : 0u;
    const i32 budget = *budget_ptr;

    /* Never try to resume a search whose state belongs to legacy PE32. */
    if (!init && (context_id != MNM_PF_CTX_CACHED_TILE || !pf_cached_native_pending)) {
        orig(context, object, unknown_arg, tx, ty, tz, budget_ptr);
        return;
    }

    int ok = pf_tile_try_once(context_id, context, object, unknown_arg, tx, ty, tz, budget, init, 0);
    if (ok && h->result == MNM_PF_NEED_FULL_MAP) {
        ++h->tile_full_retries;
        ok = pf_tile_try_once(context_id, context, object, unknown_arg, tx, ty, tz, budget, init, 1);
    }

    const u32 total_cells = (u32)h->plane_stride * (u32)h->dim_z;
    const int valid_reply = ok &&
        (h->result == MNM_PF_COMPLETE || h->result == MNM_PF_PENDING) &&
        h->remaining_budget >= 0 && h->remaining_budget <= budget &&
        h->best_cell_ordinal < total_cells &&
        h->init_out <= 1u &&
        get(ch->route_snapshot + 16u) <= 16u &&
        ((h->result == MNM_PF_PENDING) ? (h->init_out == 0u && h->remaining_budget == 0)
                                       : (h->init_out == 1u));

    if (!valid_reply) {
        ++h->tile_declined;
        if (context_id == MNM_PF_CTX_CACHED_TILE && pf_cached_native_pending) {
            context[0x20cu] = 1u;
            pf_cached_native_pending = 0u;
            ++h->fallback_resets;
        }
        orig(context, object, unknown_arg, tx, ty, tz, budget_ptr);
        return;
    }

    if (h->mode == MNM_PF_MODE_SHADOW) {
        const i32 w_rem = h->remaining_budget;
        const u32 w_init = h->init_out;
        const i32 w_heur = h->best_heuristic;
        const u32 w_node = h->cell_base + h->best_cell_ordinal * 12u;
        const i32 w_prio = h->best_priority;
        orig(context, object, unknown_arg, tx, ty, tz, budget_ptr);
        int match = (*budget_ptr == w_rem) &&
                    ((u32)context[0x20cu] == w_init) &&
                    ((i32)get(context + 0x211u) == w_heur) &&
                    (get(context + 0x215u) == w_node) &&
                    ((i32)get(context + 0x265u) == w_prio);
        for (u32 i = 0; match && i < MNM_PF_ROUTE_BYTES; ++i) {
            if (context[i] != ch->route_snapshot[i]) match = 0;
        }
        if (match) {
            ++h->shadow_matched;
            if (context_id == MNM_PF_CTX_CACHED_TILE) {
                pf_cached_native_pending = (w_init == 0u);
                pf_cached_next_left = h->next_win_left;
                pf_cached_next_top = h->next_win_top;
                pf_cached_next_side = (w_init == 0u) ? h->next_win_side : 0u;
            }
        } else {
            ++h->shadow_mismatched;
            pf_cached_native_pending = 0u;
            pf_cached_next_side = 0u;
            pf_retired = 1u;
        }
        return;
    }

    /* APPLY mode: write exact 524-byte RouteSnapshot + search metadata, skip PE32 0x54b800! */
    pf_copy32(context, ch->route_snapshot, MNM_PF_ROUTE_BYTES / 4u);
    context[0x20cu] = (u8)h->init_out;
    put(context + 0x211u, (u32)h->best_heuristic);
    put(context + 0x215u, h->cell_base + h->best_cell_ordinal * 12u);
    put(context + 0x265u, (u32)h->best_priority);
    *budget_ptr = h->remaining_budget;

    ++h->tile_applied;
    if (!init) ++h->tile_resumed;
    if (h->result == MNM_PF_PENDING) ++h->tile_pending;
    if (context_id == MNM_PF_CTX_CACHED_TILE) {
        pf_cached_native_pending = (h->init_out == 0u);
        pf_cached_next_left = h->next_win_left;
        pf_cached_next_top = h->next_win_top;
        pf_cached_next_side = (h->init_out == 0u) ? h->next_win_side : 0u;
    }
}

static void THIS pf_tile_hook_cached(u8* context, u8* object, u32 unknown_arg,
                                     i32 tx, i32 ty, i32 tz, i32* budget_ptr) {
    pf_tile_common(MNM_PF_CTX_CACHED_TILE, context, object, unknown_arg, tx, ty, tz, budget_ptr);
}

static void THIS pf_tile_hook_fixed(u8* context, u8* object, u32 unknown_arg,
                                    i32 tx, i32 ty, i32 tz, i32* budget_ptr) {
    pf_tile_common(MNM_PF_CTX_FIXED_TILE, context, object, unknown_arg, tx, ty, tz, budget_ptr);
}

/* Exact integer match of 0x523070(actor, region, 0) with hoisted divisions.
 * Returns 1 on success, 0 if actor owner or denominator is out of safe bounds. */
static int pf_fill_region_dynamic(MnmPfRegionDynamicV1* dst, u32 reg_base, u32 reg_count,
                                  const u8* actor, int need_danger, int need_traffic) {
    if (!need_danger) {
        if (!need_traffic) {
            for (u32 i = 0; i < reg_count; ++i) {
                dst[i].danger = 0;
                dst[i].traffic = 0;
            }
        } else {
            for (u32 i = 0; i < reg_count; ++i) {
                const u8* r = (const u8*)(reg_base + i * 660u);
                dst[i].danger = 0;
                dst[i].traffic = (i32)get(r + 0x210u);
            }
        }
        return 1;
    }
    const u32 owner = get(actor + 0x174u);
    if (owner > 15u) return 0;
    const u32 flying = get(actor + 0x104u);
    const u32 undead = get(actor + 0xf8u);
    const u32 mr = get(actor + 0x88u);
    const u32 g5 = get((const void*)0x6c12bf);
    const u32 g6 = get((const void*)0x6c1590);
    const u32 den5 = mr + g5;
    const u32 den6 = mr + g6;
    const u32 scale5 = den5 ? ((g5 * 100u) / den5) : 0u;
    const u32 scale6 = den6 ? ((g6 * 100u) / den6) : 0u;
    const u32 off = (owner + 0x4cu) * 7u;
    for (u32 i = 0; i < reg_count; ++i) {
        const u8* r = (const u8*)(reg_base + i * 660u);
        const u8* e = r + off;
        u32 d = (flying && get(r + 0x20cu)) ? (u32)e[1] : (u32)e[0];
        if (!undead) d += (u32)e[2];
        d += (u32)e[3] + (u32)e[4] + (u32)r[0x284u];
        if (e[5]) {
            if (!den5) return 0;
            d += (u32)(((i32)(scale5 * (u32)e[5])) / 100);
        }
        if (e[6]) {
            if (!den6) return 0;
            d += (u32)(((i32)(scale6 * (u32)e[6])) / 100);
        }
        dst[i].danger = (i32)d;
        dst[i].traffic = need_traffic ? (i32)get(r + 0x210u) : 0;
    }
    return 1;
}

static int pf_prepare_regional(MnmPfChannelV1* ch, u32 op, u32 ctx_id, u32 init,
                               i32 start_region, i32 end_region, i32 budget,
                               const u8* qbytes, int record_metrics,
                               u32* out_reg_base, u32* out_traffic_pen) {
    MnmPfHeaderV1* h = &ch->header;
    const u32 t0 = pf_qpc_lo();
    const u32 reg_base = get((const void*)0x6eaf08);
    const u32 reg_count = get((const void*)0x6eaf0c);
    const u32 dim_x = get((const void*)0x6c5494);
    const u32 dim_y = get((const void*)0x6c5498);
    const u32 dim_z = get((const void*)0x6c549c);

    if (!reg_base || !reg_count || reg_count > MNM_PF_MAX_REGIONS ||
        start_region < 0 || (u32)start_region >= reg_count ||
        end_region < 0 || (u32)end_region >= reg_count ||
        !dim_x || dim_x > 256u || !dim_y || dim_y > 256u || !dim_z || dim_z > 32u ||
        budget <= 0 || budget > 4096) {
        return 0;
    }

    const u32 no_creature = get(qbytes + 0x00u);
    const u8* actor = no_creature ? 0 : (const u8*)get(qbytes + 0x04u);
    const u32 danger_pen = get(qbytes + 0x4au);
    const u32 traffic_pen = get(qbytes + 0x4eu);

    i32 move_0c, move_08, move_44;
    u32 move_104;
    if (no_creature) {
        move_0c = (i32)get(qbytes + 0x18u);
        move_08 = (i32)get(qbytes + 0x1cu);
        move_104 = get(qbytes + 0x20u);
        move_44 = (i32)get(qbytes + 0x24u);
    } else {
        if (!actor) return 0;
        const u8* profile = (const u8*)get(actor + 0xacu);
        if (!profile) return 0;
        move_0c = (i32)get(profile + 0x0cu);
        move_08 = (i32)get(profile + 0x08u);
        move_44 = (i32)get(profile + 0x44u);
        move_104 = get(actor + 0x104u);
    }

    u32 reg_flags = 0u;
    if (!no_creature) reg_flags |= MNM_PF_RF_HAS_CREATURE;
    if (danger_pen) reg_flags |= MNM_PF_RF_DANGER_PENALTY;
    if (traffic_pen) reg_flags |= MNM_PF_RF_TRAFFIC_PENALTY;
    if (record_metrics) reg_flags |= MNM_PF_RF_RECORD_METRICS;

    u32 static_bytes = 0u;
    if (reg_base == pf_graph_ptr && reg_count == pf_graph_count && pf_graph_gen) {
        reg_flags |= MNM_PF_RF_GRAPH_CACHED;
    } else {
        static_bytes = reg_count * (u32)sizeof(MnmPfRegionStaticV1);
        if (static_bytes + reg_count * (u32)sizeof(MnmPfRegionDynamicV1) > MNM_PF_PAYLOAD_CAP) {
            return 0;
        }
        MnmPfRegionStaticV1* sdst = (MnmPfRegionStaticV1*)ch->payload;
        for (u32 i = 0; i < reg_count; ++i) {
            const u8* r = (const u8*)(reg_base + i * 660u);
            sdst[i].x = (i32)get(r + 4u);
            sdst[i].y = (i32)get(r + 8u);
            sdst[i].z = (i32)get(r + 12u);
            sdst[i].parameter = get(r + 524u);
            for (u32 e = 0; e < MNM_PF_REG_EDGES; ++e) {
                const u8* er = r + 16u + e * 28u;
                sdst[i].edges[e].cost = (i32)get(er + 0u);
                sdst[i].edges[e].destination = (i32)get(er + 4u);
                for (u32 c = 0; c < 17u; ++c) sdst[i].edges[e].clearance[c] = (int8_t)er[8u + c];
                sdst[i].edges[e].pad[0] = sdst[i].edges[e].pad[1] = sdst[i].edges[e].pad[2] = 0u;
            }
        }
        pf_graph_ptr = reg_base;
        pf_graph_count = reg_count;
        if (!++pf_graph_gen) pf_graph_gen = 1u;
    }

    const int need_danger = (!no_creature && (danger_pen || record_metrics));
    const int need_traffic = (traffic_pen != 0u);
    u32 dyn_bytes = 0u;
    if (!need_danger && !need_traffic) {
        reg_flags |= MNM_PF_RF_DYN_ZERO;
    } else {
        const u32 cur_tick = get((const void*)0x6c4830);
        const u32 owner = need_danger ? get(actor + 0x174u) : 0u;
        const u32 flying = need_danger ? get(actor + 0x104u) : 0u;
        const u32 undead = need_danger ? get(actor + 0xf8u) : 0u;
        const u32 mr = need_danger ? get(actor + 0x88u) : 0u;
        const u32 g5 = need_danger ? get((const void*)0x6c12bf) : 0u;
        const u32 g6 = need_danger ? get((const void*)0x6c1590) : 0u;
        const int dyn_hit = pf_dyn_cached_valid &&
            pf_dyn_tick == cur_tick && pf_dyn_cached_epoch == pf_dyn_epoch &&
            pf_dyn_reg_base == reg_base && pf_dyn_reg_count == reg_count &&
            pf_dyn_need_danger == (u32)need_danger && pf_dyn_need_traffic == (u32)need_traffic &&
            (!need_danger || (pf_dyn_owner == owner && pf_dyn_flying == flying &&
                              pf_dyn_undead == undead && pf_dyn_mr == mr &&
                              pf_dyn_g5 == g5 && pf_dyn_g6 == g6));
        if (dyn_hit) {
            reg_flags |= MNM_PF_RF_DYN_CACHED;
        } else {
            dyn_bytes = reg_count * (u32)sizeof(MnmPfRegionDynamicV1);
            if (static_bytes + dyn_bytes > MNM_PF_PAYLOAD_CAP) return 0;
            MnmPfRegionDynamicV1* ddst = (MnmPfRegionDynamicV1*)(ch->payload + static_bytes);
            if (!pf_fill_region_dynamic(ddst, reg_base, reg_count, actor, need_danger, need_traffic)) {
                return 0;
            }
            pf_dyn_tick = cur_tick;
            pf_dyn_cached_epoch = pf_dyn_epoch;
            pf_dyn_reg_base = reg_base;
            pf_dyn_reg_count = reg_count;
            pf_dyn_need_danger = (u32)need_danger;
            pf_dyn_need_traffic = (u32)need_traffic;
            pf_dyn_owner = owner;
            pf_dyn_flying = flying;
            pf_dyn_undead = undead;
            pf_dyn_mr = mr;
            pf_dyn_g5 = g5;
            pf_dyn_g6 = g6;
            pf_dyn_cached_valid = 1u;
        }
    }

    h->op = op;
    h->context_id = ctx_id;
    h->init = init;
    h->budget = budget;
    h->payload_bytes = static_bytes + dyn_bytes;
    h->dim_x = (i32)dim_x;
    h->dim_y = (i32)dim_y;
    h->dim_z = (i32)dim_z;
    h->start_region = start_region;
    h->end_region = end_region;
    h->region_count = reg_count;
    h->graph_generation = pf_graph_gen;
    h->reg_flags = reg_flags;
    h->move_type_08 = move_08;
    h->move_type_0c = move_0c;
    h->move_type_44 = move_44;
    h->move_object_104 = move_104;
    h->guest_capture_ticks += pf_qpc_lo() - t0;
    if (out_reg_base) *out_reg_base = reg_base;
    if (out_traffic_pen) *out_traffic_pen = traffic_pen;
    return 1;
}

static u32 THIS pf_regional_hook(u8* mgr, i32 start_region, i32 end_region,
                                 struct PfRegionalQueryRaw query, i32* path_out,
                                 i32 budget, u32 reset) {
    const PfRegionalOriginal orig = (PfRegionalOriginal)0x53e5e0;
    if (!pf_channel || pf_retired || !mgr || !path_out || !owned_thread()) {
        if (pf_reg_native_pending) {
            reset = 1u;
            pf_reg_native_pending = 0u;
            if (pf_channel) ++pf_channel->header.fallback_resets;
        }
        return orig(mgr, start_region, end_region, query, path_out, budget, reset);
    }

    MnmPfChannelV1* ch = pf_channel;
    MnmPfHeaderV1* h = &ch->header;
    const u32 init = (reset || mgr[0x154u]) ? 1u : 0u;
    if (!init && !pf_reg_native_pending) {
        return orig(mgr, start_region, end_region, query, path_out, budget, reset);
    }

    u32 reg_base = 0u, traffic_pen = 0u;
    if (!pf_prepare_regional(ch, MNM_PF_OP_REGIONAL_SEARCH, MNM_PF_CTX_REGIONAL, init,
                             start_region, end_region, budget, (const u8*)&query, 0,
                             &reg_base, &traffic_pen)) {
        ++h->reg_declined;
        if (pf_reg_native_pending) { reset = 1u; pf_reg_native_pending = 0u; ++h->fallback_resets; }
        return orig(mgr, start_region, end_region, query, path_out, budget, reset);
    }

    const int ok = pf_exchange();
    const int valid = ok &&
        (h->result == MNM_PF_COMPLETE || h->result == MNM_PF_PENDING) &&
        h->remaining_budget >= 0 && h->remaining_budget <= budget &&
        h->reg_path_len <= MNM_PF_REG_PATH_MAX && h->init_out <= 1u;
    if (!valid) {
        ++h->reg_declined;
        if (pf_reg_native_pending) { reset = 1u; pf_reg_native_pending = 0u; ++h->fallback_resets; }
        return orig(mgr, start_region, end_region, query, path_out, budget, reset);
    }

    if (h->mode == MNM_PF_MODE_SHADOW) {
        const u32 w_reached = h->reg_reached;
        const u32 w_init = h->init_out;
        const u32 w_len = h->reg_path_len;
        const u32 orig_ret = orig(mgr, start_region, end_region, query, path_out, budget, reset);
        int match = (orig_ret == w_reached) && ((u32)mgr[0x154u] == w_init);
        for (u32 i = 0; match && i < w_len; ++i) {
            if (path_out[i] != ch->reg_path[i]) match = 0;
        }
        if (match && w_len < MNM_PF_REG_PATH_MAX && path_out[w_len] != -1) match = 0;
        if (match) {
            ++h->shadow_matched;
            pf_reg_native_pending = (w_init == 0u);
        } else {
            ++h->shadow_mismatched;
            pf_reg_native_pending = 0u;
            pf_retired = 1u;
        }
        return orig_ret;
    }

    /* APPLY mode */
    for (u32 i = 0; i < h->reg_path_len; ++i) path_out[i] = ch->reg_path[i];
    if (h->reg_path_len < MNM_PF_REG_PATH_MAX) path_out[h->reg_path_len] = -1;
    if (h->reg_reached && traffic_pen) {
        for (u32 i = 0; i < h->reg_path_len; ++i) {
            u8* r = (u8*)(reg_base + (u32)path_out[i] * 660u);
            put(r + 0x210u, get(r + 0x210u) + 1u);
        }
        ++pf_dyn_epoch;
    }
    mgr[0x154u] = (u8)h->init_out;
    ++h->reg_applied;
    pf_reg_native_pending = (h->init_out == 0u);
    return h->reg_reached;
}

/* Strategic AI evaluator regional A* takeover (k6, k8, k9, k13). */
typedef struct {
    u32 budget_off;
    u32 query_off;
} PfEvalLayout;

static const PfEvalLayout pf_eval_layouts[4] = {
    {0x18u, 0x84u}, /* 0: k6  (0x431ce0) */
    {0x28u, 0xa0u}, /* 1: k8  (0x434500) */
    {0x18u, 0x90u}, /* 2: k9  (0x4369d0) */
    {0x18u, 0x98u}, /* 3: k13 (0x43b4c0) */
};

static u32 pf_eval_find_slot(u32 owner_ebp, u32 init, int* found_pending) {
    for (u32 i = 0; i < MNM_PF_CTX_EVAL_COUNT; ++i) {
        if (pf_eval_slots[i].owner_ebp == owner_ebp) {
            *found_pending = (int)pf_eval_slots[i].pending;
            return i;
        }
    }
    *found_pending = 0;
    if (!init) return MNM_PF_CTX_EVAL_COUNT;
    for (u32 i = 0; i < MNM_PF_CTX_EVAL_COUNT; ++i) {
        if (!pf_eval_slots[i].pending) {
            pf_eval_slots[i].owner_ebp = owner_ebp;
            return i;
        }
    }
    /* Never evict an active native-pending slot; decline cleanly to PE32 on init==1. */
    return MNM_PF_CTX_EVAL_COUNT;
}

static int pf_eval_attempt(u32 kind, u32* saved) __asm__("mnm_pf_eval_attempt") __attribute__((used));
static int pf_eval_attempt(u32 kind, u32* saved) {
    if (kind >= 4u) return 0;
    u8* ebp = (u8*)saved[2];
    if (!ebp) return 0;
    const u32 init = ebp[0xecu] ? 1u : 0u;
    int slot_pending = 0;
    const u32 slot = pf_eval_find_slot((u32)ebp, init, &slot_pending);

    /* Never hand a native-pending search back to legacy PE32 with init == 0
     * because legacy closed_map [ebp+0x111] was not populated! */
    if (!pf_channel || pf_retired || !owned_thread()) {
        if (slot_pending && slot < MNM_PF_CTX_EVAL_COUNT) {
            ebp[0xecu] = 1u;
            pf_eval_slots[slot].pending = 0u;
            if (pf_channel) ++pf_channel->header.fallback_resets;
        }
        return 0;
    }

    const u32 error = GetLastError();
    const u32 orig_esp = saved[3] + 4u;
    const i32 budget = (i32)saved[7];
    const PfEvalLayout* lay = pf_eval_layouts + kind;

    if (slot >= MNM_PF_CTX_EVAL_COUNT || (!init && !slot_pending)) {
        SetLastError(error);
        return 0;
    }

    if (budget <= 0) {
        if (!init && slot_pending) {
            if (pf_channel->header.mode == MNM_PF_MODE_SHADOW) {
                /* In shadow mode legacy PE32 has the matching closed_map; let it run. */
                SetLastError(error);
                return 0;
            }
            /* In APPLY mode, budget <= 0 performs 0 expansions and yields with bl = 0,
             * preserving [ebp+0xec] == 0 so native resumes on the next tick! */
            put((void*)(orig_esp + lay->budget_off), (u32)budget);
            saved[7] = (u32)budget;
            saved[4] &= ~0xffu;
            SetLastError(error);
            return 1;
        }
        SetLastError(error);
        return 0;
    }

    const u8* qbytes = (const u8*)(orig_esp + lay->query_off);
    const u8* actor = (const u8*)get(qbytes + 4u);
    if (!actor) {
        if (slot_pending) { ebp[0xecu] = 1u; pf_eval_slots[slot].pending = 0u; ++pf_channel->header.fallback_resets; }
        SetLastError(error);
        return 0;
    }
    const i32 start_region = (i32)get(actor + 0xde7u);
    i32 end_region = -1;
    if (kind == 0u) {
        const u32 tgt = get(ebp + 0x18cu);
        if (!tgt) {
            if (slot_pending) { ebp[0xecu] = 1u; pf_eval_slots[slot].pending = 0u; ++pf_channel->header.fallback_resets; }
            SetLastError(error);
            return 0;
        }
        end_region = (i32)get((const void*)(tgt + 0x19u));
    } else if (kind == 1u) {
        end_region = (i32)get(ebp + 0x1ecu);
    } else if (kind == 2u) {
        end_region = (i32)get(ebp + 0x19bu);
    } else {
        end_region = (i32)get(ebp + 0x19cu);
    }

    MnmPfChannelV1* ch = pf_channel;
    MnmPfHeaderV1* h = &ch->header;
    u32 reg_base = 0u;
    if (!pf_prepare_regional(ch, MNM_PF_OP_EVAL_REGIONAL, MNM_PF_CTX_EVAL_BASE + slot, init,
                             start_region, end_region, budget, qbytes, 1, &reg_base, 0)) {
        ++h->reg_declined;
        if (slot_pending) { ebp[0xecu] = 1u; pf_eval_slots[slot].pending = 0u; ++h->fallback_resets; }
        SetLastError(error);
        return 0;
    }

    const int ok = pf_exchange();
    const int valid = ok &&
        (h->result == MNM_PF_COMPLETE || h->result == MNM_PF_PENDING) &&
        h->remaining_budget >= 0 && h->remaining_budget <= budget &&
        h->reg_path_len >= 1u && h->reg_path_len <= h->region_count &&
        h->reg_best_node >= 0 && (u32)h->reg_best_node < h->region_count &&
        h->init_out <= 1u;
    if (!valid) {
        ++h->reg_declined;
        if (slot_pending) { ebp[0xecu] = 1u; pf_eval_slots[slot].pending = 0u; ++h->fallback_resets; }
        SetLastError(error);
        return 0;
    }

    if (h->mode == MNM_PF_MODE_SHADOW) {
        pf_eval_shadow_kind = kind;
        pf_eval_shadow_ebp = (u32)ebp;
        pf_eval_shadow_slot = slot;
        pf_eval_shadow_rem = h->remaining_budget;
        pf_eval_shadow_init = h->init_out;
        pf_eval_shadow_best_ptr = reg_base + (u32)h->reg_best_node * 660u;
        pf_eval_shadow_heur = h->best_heuristic;
        pf_eval_shadow_prio = h->best_priority;
        pf_eval_shadow_cost = h->reg_best_cost;
        pf_eval_shadow_danger = h->reg_best_danger;
        pf_eval_shadow_len = h->reg_path_len;
        pf_eval_shadow_pending = 1u;
        SetLastError(error);
        return 0;
    }

    /* APPLY mode: write outputs + populate [ebp+0x131] vector when reached. */
    const i32 rem = h->remaining_budget;
    const u32 reached = (h->reg_reached && rem > 0) ? 1u : 0u;
    put((void*)(orig_esp + lay->budget_off), (u32)rem);
    saved[7] = (u32)rem;
    saved[4] = (saved[4] & ~0xffu) | reached;
    ebp[0xecu] = (u8)h->init_out;
    put(ebp + 0xf1u, (u32)h->best_heuristic);
    put(ebp + 0xf5u, reg_base + (u32)h->reg_best_node * 660u);
    put(ebp + 0x145u, (u32)h->best_priority);

    if (reached) {
        u8* vec = ebp + 0x131u;
        const PfRegVecEraseFn vec_erase = (PfRegVecEraseFn)0x43e1b0;
        const PfRegVecInsertFn vec_insert = (PfRegVecInsertFn)0x43e370;
        vec_erase(vec, (void*)get(vec + 4u), (void*)get(vec + 8u));
        const i32* chain = (const i32*)ch->payload;
        const u32 n = h->reg_path_len;
        for (u32 i = 0; i < n; ++i) {
            u32 step[8] = {0, 0, 0, 0, 0, 0, 0, 0};
            step[0] = reg_base + (u32)chain[i] * 660u;
            if (i == 0u) {
                step[6] = (u32)h->reg_best_cost;
                step[7] = (u32)h->reg_best_danger;
            }
            vec_insert(vec, (void*)get(vec + 8u), step);
        }
        put(ebp + 0x141u, get(vec + 8u));
    }

    pf_eval_slots[slot].pending = (h->init_out == 0u);
    ++h->eval_reg_applied;
    SetLastError(error);
    return 1;
}

static void pf_eval_shadow_check(u32 kind, const u32* saved) __asm__("mnm_pf_eval_shadow_check") __attribute__((used));
static void pf_eval_shadow_check(u32 kind, const u32* saved) {
    if (!pf_eval_shadow_pending || !pf_channel) return;
    const u32 orig_esp = saved[3] + 4u;
    const u8* ebp = (const u8*)saved[2];
    if (kind != pf_eval_shadow_kind || (u32)ebp != pf_eval_shadow_ebp) return;
    pf_eval_shadow_pending = 0u;
    const PfEvalLayout* lay = pf_eval_layouts + kind;
    const i32 orig_rem = (i32)get((const void*)(orig_esp + lay->budget_off));
    const u32 orig_init = ebp[0xecu];
    const i32 orig_heur = (i32)get(ebp + 0xf1u);
    const u32 orig_best = get(ebp + 0xf5u);
    const i32 orig_prio = (i32)get(ebp + 0x145u);
    const u32 v_beg = get(ebp + 0x135u);
    const u32 v_end = get(ebp + 0x139u);
    const u32 orig_len = (v_beg && v_end >= v_beg) ? ((v_end - v_beg) / 32u) : 0u;
    int match = (orig_rem == pf_eval_shadow_rem) &&
                (orig_init == pf_eval_shadow_init) &&
                (orig_heur == pf_eval_shadow_heur) &&
                (orig_best == pf_eval_shadow_best_ptr) &&
                (orig_prio == pf_eval_shadow_prio) &&
                (orig_len == pf_eval_shadow_len);
    if (match && orig_len > 0u) {
        const u8* first = (const u8*)v_beg;
        if (get(first + 0x00u) != pf_eval_shadow_best_ptr ||
            (i32)get(first + 0x18u) != pf_eval_shadow_cost ||
            (i32)get(first + 0x1cu) != pf_eval_shadow_danger) {
            match = 0;
        }
    }
    if (match) {
        ++pf_channel->header.shadow_matched;
        pf_eval_slots[pf_eval_shadow_slot].pending = (pf_eval_shadow_init == 0u);
    } else {
        ++pf_channel->header.shadow_mismatched;
        pf_eval_slots[pf_eval_shadow_slot].pending = 0u;
        pf_retired = 1u;
    }
}

#define PF_EVAL_THUNKS(name, kind_id, entry_resume, apply_exit, replay_asm, shadow_resume) \
static const u32 pf_eval_##name##_resume __asm__("mnm_pf_eval_" #name "_resume") __attribute__((used)) = entry_resume; \
static const u32 pf_eval_##name##_apply  __asm__("mnm_pf_eval_" #name "_apply")  __attribute__((used)) = apply_exit; \
static const u32 pf_eval_##name##_sres   __asm__("mnm_pf_eval_" #name "_sres")   __attribute__((used)) = shadow_resume; \
static void __attribute__((naked)) pf_eval_##name##_entry(void) { \
    __asm__ volatile( \
        "pushfl\n pushal\n movl %esp, %eax\n pushl %eax\n pushl $" #kind_id "\n" \
        "call mnm_pf_eval_attempt\n addl $8, %esp\n testl %eax, %eax\n jnz 1f\n" \
        "popal\n popfl\n" replay_asm "jmp *mnm_pf_eval_" #name "_resume\n" \
        "1: popal\n popfl\n jmp *mnm_pf_eval_" #name "_apply\n"); \
} \
static void __attribute__((naked)) pf_eval_##name##_shadow(void) { \
    __asm__ volatile( \
        "movl %eax, 0x145(%ebp)\n pushfl\n cmpl $0, mnm_pf_eval_shadow_pending\n je 1f\n" \
        "pushal\n movl %esp, %eax\n pushl %eax\n pushl $" #kind_id "\n" \
        "call mnm_pf_eval_shadow_check\n addl $8, %esp\n popal\n" \
        "1: popfl\n jmp *mnm_pf_eval_" #name "_sres\n"); \
}

PF_EVAL_THUNKS(k6,  0, 0x431f6fu, 0x432355u, "movl 0x6eaf0c, %edx\n", 0x43233fu)
PF_EVAL_THUNKS(k8,  1, 0x434b69u, 0x434f42u, "movl 0x1ec(%ebp), %ecx\n", 0x434f2cu)
PF_EVAL_THUNKS(k9,  2, 0x436ba5u, 0x436f75u, "movl 0x19b(%ebp), %ecx\n", 0x436f5fu)
PF_EVAL_THUNKS(k13, 3, 0x43b6b0u, 0x43ba83u, "movl 0x19c(%ebp), %ecx\n", 0x43ba6du)
#undef PF_EVAL_THUNKS

static void pf_install_eval_hooks(int allow_k6, int allow_k8, int allow_k9, int allow_k13) {
    if (!pf_channel || pf_retired || pf_eval_hooks_installed) return;
    char opt[16];
    const u32 n = GetEnvironmentVariableA("MNM_NATIVE_STRATEGIC_AI", opt, sizeof(opt));
    if (n == 1u && opt[0] == '0') return;

    const int shadow = (pf_channel->header.mode == MNM_PF_MODE_SHADOW);
    struct {
        int allow;
        u32 entry_site;
        u32 entry_target;
        u8 entry_bytes[6];
        u32 shadow_site;
        u32 shadow_target;
        u8 shadow_bytes[6];
    } specs[4] = {
        {allow_k6,  0x431f69u, (u32)pf_eval_k6_entry,  {0x8b, 0x15, 0x0c, 0xaf, 0x6e, 0x00},
                    0x432339u, (u32)pf_eval_k6_shadow, {0x89, 0x85, 0x45, 0x01, 0x00, 0x00}},
        {allow_k8,  0x434b63u, (u32)pf_eval_k8_entry,  {0x8b, 0x8d, 0xec, 0x01, 0x00, 0x00},
                    0x434f26u, (u32)pf_eval_k8_shadow, {0x89, 0x85, 0x45, 0x01, 0x00, 0x00}},
        {allow_k9,  0x436b9fu, (u32)pf_eval_k9_entry,  {0x8b, 0x8d, 0x9b, 0x01, 0x00, 0x00},
                    0x436f59u, (u32)pf_eval_k9_shadow, {0x89, 0x85, 0x45, 0x01, 0x00, 0x00}},
        {allow_k13, 0x43b6aau, (u32)pf_eval_k13_entry, {0x8b, 0x8d, 0x9c, 0x01, 0x00, 0x00},
                    0x43ba67u, (u32)pf_eval_k13_shadow,{0x89, 0x85, 0x45, 0x01, 0x00, 0x00}},
    };

    for (u32 i = 0; i < 4u; ++i) {
        if (!specs[i].allow) continue;
        if (!same(specs[i].entry_site, specs[i].entry_bytes, 6u)) continue;
        if (shadow && !same(specs[i].shadow_site, specs[i].shadow_bytes, 6u)) continue;
        u32 old1 = 0, old2 = 0, restore = 0;
        if (!VirtualProtect((void*)specs[i].entry_site, 6u, 0x40u, &old1)) continue;
        if (shadow && !VirtualProtect((void*)specs[i].shadow_site, 6u, 0x40u, &old2)) {
            VirtualProtect((void*)specs[i].entry_site, 6u, old1, &restore);
            continue;
        }
        u8 buf[6] = {0xe9, 0, 0, 0, 0, 0x90};
        put(buf + 1, specs[i].entry_target - specs[i].entry_site - 5u);
        copy((void*)specs[i].entry_site, buf, 6u);
        FlushInstructionCache(GetCurrentProcess(), (void*)specs[i].entry_site, 6u);
        if (shadow) {
            put(buf + 1, specs[i].shadow_target - specs[i].shadow_site - 5u);
            copy((void*)specs[i].shadow_site, buf, 6u);
            FlushInstructionCache(GetCurrentProcess(), (void*)specs[i].shadow_site, 6u);
            VirtualProtect((void*)specs[i].shadow_site, 6u, old2, &restore);
        }
        VirtualProtect((void*)specs[i].entry_site, 6u, old1, &restore);
    }
    pf_eval_hooks_installed = 1u;
}

static void pf_install_hooks(void) {
    if (!pf_channel || pf_hooks_installed) return;
    struct {
        u32 site;
        u32 target;
        u8 bytes[5];
    } sites[] = {
        {0x5131b3u, (u32)pf_tile_hook_cached, {0xe8, 0x48, 0x86, 0x03, 0x00}},
        {0x51284du, (u32)pf_tile_hook_fixed,  {0xe8, 0xae, 0x8f, 0x03, 0x00}},
        {0x512f5cu, (u32)pf_regional_hook,    {0xe8, 0x7f, 0xb6, 0x02, 0x00}},
        {0x521bfdu, (u32)pf_regional_hook,    {0xe8, 0xde, 0xc9, 0x01, 0x00}},
        {0x523825u, (u32)pf_regional_hook,    {0xe8, 0xb6, 0xad, 0x01, 0x00}},
    };
    const u32 count = (u32)(sizeof(sites) / sizeof(*sites));
    for (u32 i = 0; i < count; ++i) {
        if (!same(sites[i].site, sites[i].bytes, 5u)) {
            pf_retired = 1u;
            pf_channel->header.fault = 3u + i;
            return;
        }
    }
    u32 old[5] = {0};
    u32 patched = 0;
    for (u32 i = 0; i < count; ++i) {
        if (!VirtualProtect((void*)sites[i].site, 5u, 0x40u, old + i)) break;
        u8 buf[5] = {0xe8, 0, 0, 0, 0};
        put(buf + 1, sites[i].target - sites[i].site - 5u);
        copy((void*)sites[i].site, buf, 5u);
        if (!FlushInstructionCache(GetCurrentProcess(), (void*)sites[i].site, 5u)) break;
        ++patched;
    }
    if (patched != count) {
        for (u32 i = patched; i--;) {
            copy((void*)sites[i].site, sites[i].bytes, 5u);
            FlushInstructionCache(GetCurrentProcess(), (void*)sites[i].site, 5u);
        }
        pf_retired = 1u;
        pf_channel->header.fault = 10u;
    } else {
        pf_hooks_installed = 1u;
    }
    for (u32 i = patched; i--;) {
        u32 restore = 0;
        VirtualProtect((void*)sites[i].site, 5u, old[i], &restore);
    }
}
