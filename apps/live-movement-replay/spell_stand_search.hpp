#pragma once

#include "mnm/pathfinding_v1.h"
#include "route_world.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <queue>
#include <stdexcept>
#include <vector>

namespace mnm::stand_search {

namespace r = mnm::reconstruction;

struct WindowOverflowException {};

/* Exact R250 PRNG matching 0x54e200 on 0x6a29d8 (period 250 via 0x5eb940). */
struct R250State {
    std::uint32_t idx1 = 0;
    std::uint32_t idx2 = 0;
    std::array<std::uint32_t, 250> words{};

    void load(const std::uint32_t* src) noexcept {
        idx1 = src[0];
        idx2 = src[1];
        std::memcpy(words.data(), src + 2, sizeof(words));
    }

    void store(std::uint32_t* dst) const noexcept {
        dst[0] = idx1;
        dst[1] = idx2;
        std::memcpy(dst + 2, words.data(), sizeof(words));
    }

    std::uint32_t next() noexcept {
        const std::uint32_t a = idx1;
        idx1 = (a + 1u < 250u) ? (a + 1u) : 0u;
        const std::uint32_t b = idx2;
        idx2 = (b + 1u < 250u) ? (b + 1u) : 0u;
        const std::uint32_t v = words[a] ^ words[b];
        words[a] = v;
        return v;
    }
};

/* Exact 0x4df3a0 / 0x4df500 3D Bresenham trajectory (for 0x4e1740 Mode 1). */
struct RayTrajectory {
    std::array<std::uint32_t, 14> words{};

    static std::int64_t signed_word(std::uint32_t n) noexcept {
        return n < 0x80000000u ? static_cast<std::int64_t>(n)
                               : static_cast<std::int64_t>(n) - 0x100000000ll;
    }
    static bool greater(std::uint32_t a, std::uint32_t b) noexcept {
        return signed_word(a) > signed_word(b);
    }
    static std::uint32_t magnitude(std::uint32_t n) noexcept {
        return n < 0x80000000u ? n : (0u - n);
    }
    static std::uint32_t distance(std::uint32_t from, std::uint32_t to,
                                  std::uint32_t& dir) noexcept {
        if (greater(from, to)) {
            dir = 0xffffffffu;
            return from - to;
        }
        dir = 1u;
        return to - from;
    }
    static bool positive(std::uint32_t n) noexcept {
        return n != 0u && n < 0x80000000u;
    }

    void init(std::uint32_t fx, std::uint32_t fy, std::uint32_t fz,
              std::uint32_t tx, std::uint32_t ty, std::uint32_t tz,
              std::uint32_t dim_x, std::uint32_t dim_y,
              std::uint32_t mult, std::uint32_t& changes) noexcept {
        const std::uint32_t from[3] = {fx, fy, fz};
        std::uint32_t to[3] = {tx, ty, tz};
        const std::uint32_t periods[2] = {dim_x, dim_y};
        for (unsigned axis = 0; axis < 2; ++axis) {
            const std::uint32_t period = periods[axis] * mult;
            const std::uint32_t direct = magnitude(from[axis] - to[axis]);
            if (greater(direct, magnitude(from[axis] + period - to[axis]))) to[axis] -= period;
            if (greater(direct, magnitude(from[axis] - period - to[axis]))) to[axis] += period;
        }
        words[4] = words[5] = words[6] = words[7] = 0u;
        const std::uint32_t dx = distance(from[0], to[0], words[4]);
        const std::uint32_t dy = distance(from[1], to[1], words[5]);
        if (!greater(dy, dx)) {
            words[9] = dy;
            words[8] = dx;
            words[6] = words[4];
        } else {
            words[8] = dy;
            words[9] = dx;
            words[7] = words[5];
        }
        words[10] = words[8];
        words[8] *= 2u;
        words[9] *= 2u;
        words[0] = words[1] = words[2] = 0u;
        const std::uint32_t span_x = magnitude(from[0] - to[0]);
        const std::uint32_t span_y = magnitude(from[1] - to[1]);
        const std::uint32_t span = greater(span_x, span_y) ? span_x : span_y;
        const std::uint32_t dz = distance(from[2], tz, words[1]);
        if (!greater(span, dz)) {
            words[13] = dz;
            words[12] = span;
            words[0] = words[1];
        } else {
            words[13] = span;
            words[12] = dz;
            words[2] = 1u;
        }
        words[11] = words[13];
        words[13] *= 2u;
        words[12] *= 2u;
        changes = 0u;
    }

    void step(std::int32_t& x, std::int32_t& y, std::int32_t& z,
              std::uint32_t& changes) noexcept {
        words[11] -= words[12];
        const bool primary = positive(words[11]);
        if (!primary) words[11] += words[13];
        const std::uint32_t delta = words[primary ? 0 : 1];
        z = static_cast<std::int32_t>(static_cast<std::uint32_t>(z) + delta);
        words[3] = primary ? 1u : 0u;
        if (delta != 0u) ++changes;
        if (primary && words[2] == 0u) return;
        words[10] -= words[9];
        if (positive(words[10])) {
            x = static_cast<std::int32_t>(static_cast<std::uint32_t>(x) + words[6]);
            y = static_cast<std::int32_t>(static_cast<std::uint32_t>(y) + words[7]);
            changes += 2u;
        } else {
            words[10] += words[8];
            x = static_cast<std::int32_t>(static_cast<std::uint32_t>(x) + words[4]);
            y = static_cast<std::int32_t>(static_cast<std::uint32_t>(y) + words[5]);
            changes += 3u;
        }
    }
};

/* Exact wrapped coordinate helpers matching Chaos.exe 0x40e4e0/0x40eb70/0x40f7a0/0x40fb00/0x40f7d0. */
inline std::int32_t wrap_mod_pos(std::int32_t v, std::int32_t period) noexcept {
    std::int32_t rem = v % period;
    if (rem < 0) rem += period;
    return rem;
}

inline std::int32_t wrap_single(std::int32_t v, std::int32_t period) noexcept {
    if (v < 0) return v + period;
    if (v >= period) return v - period;
    return v;
}

/* Matches 0x40e4e0 / 0x40eb70 (tile delta: a - b wrapped into (-period/2, +period/2]). */
inline std::int32_t wrap_tile_delta(std::int32_t a, std::int32_t b, std::int32_t period) noexcept {
    std::int32_t d = a - b;
    if (d < 0) {
        do { d += period; } while (d < 0);
    } else {
        while (static_cast<std::uint32_t>(d) >= static_cast<std::uint32_t>(period)) d -= period;
    }
    const std::uint32_t half = static_cast<std::uint32_t>(period) >> 1;
    if (static_cast<std::uint32_t>(d) > half) d -= period;
    return d;
}

/* Matches 0x40f7a0 / 0x40fb00 (fine delta: a - b wrapped into (-period/2, +period/2]). */
inline std::int32_t wrap_fine_delta(std::int32_t a, std::int32_t b, std::int32_t period) noexcept {
    std::int32_t d = (a - b) % period;
    if (d < 0) d += period;
    const std::uint32_t half = static_cast<std::uint32_t>(period) >> 1;
    if (static_cast<std::uint32_t>(d) > half) d -= period;
    return d;
}

/* Matches 0x4eacc0(float dx, float dy) -> 0..7 facing direction. */
inline std::int32_t facing_4eacc0(std::int32_t dx, std::int32_t dy) noexcept {
    const double x = static_cast<double>(static_cast<float>(dx));
    const double y = -static_cast<double>(static_cast<float>(dy));
    double angle = std::atan2(x, y);
    if (angle < 0.0) {
        angle += static_cast<double>(6.2831854820251465f);
    }
    angle = angle * static_cast<double>(1.2732394933700562f) + 0.5;
    const std::int32_t q = static_cast<std::int32_t>(std::floor(angle));
    return q % 8;
}

/* Matches 0x419920(radius, x1, y1, z1, x2, y2, z2) via 0x40a6b0. */
inline bool within_tile_radius_419920(std::int32_t radius,
                                      std::int32_t x1, std::int32_t y1, std::int32_t z1,
                                      std::int32_t x2, std::int32_t y2, std::int32_t z2,
                                      std::int32_t dim_x, std::int32_t dim_y) noexcept {
    const std::int32_t dx = wrap_tile_delta(x2, x1, dim_x) << 5;
    const std::int32_t dy = wrap_tile_delta(y2, y1, dim_y) << 5;
    const std::int32_t dz = (z2 - z1) << 4;
    const std::uint32_t dist_sq =
        (static_cast<std::uint32_t>(dx * dx) +
         static_cast<std::uint32_t>(dy * dy) +
         static_cast<std::uint32_t>(dz * dz)) >> 10;
    return static_cast<std::int32_t>(dist_sq) <= radius * radius;
}

/* Matches 0x4e1400(sx, sy, sz, tx, ty, tz, range). */
inline bool check_range_4e1400(std::int32_t sx, std::int32_t sy, std::int32_t sz,
                               std::int32_t tx, std::int32_t ty, std::int32_t tz,
                               std::int32_t range,
                               std::int32_t fine_w, std::int32_t fine_h) noexcept {
    const std::int32_t nsx = wrap_mod_pos(sx, fine_w);
    const std::int32_t ntx = wrap_mod_pos(tx, fine_w);
    const std::int32_t dx = wrap_fine_delta(ntx, nsx, fine_w);
    const std::int32_t nsy = wrap_mod_pos(sy, fine_h);
    const std::int32_t nty = wrap_mod_pos(ty, fine_h);
    const std::int32_t dy = wrap_fine_delta(nty, nsy, fine_h);
    const std::int32_t dz = tz - sz;
    const std::int32_t d2 = static_cast<std::int32_t>(
        static_cast<std::uint32_t>(dx * dx) +
        static_cast<std::uint32_t>(dy * dy) +
        static_cast<std::uint32_t>(dz * dz));
    const std::int32_t dist = static_cast<std::int32_t>(std::sqrt(static_cast<double>(d2)));
    return dist < range;
}

/* View over map cells + static/dynamic stand-search tables for 0x57c730 evaluation. */
struct StandEvalEnv {
    r::MapDimensions dims{};
    std::int32_t plane_stride = 0;
    const r::OccupancyCell* cells = nullptr;
    std::uint32_t cell_count = 0;
    r::RouteCellWindow window{0, 0, 0};
    const MnmPfStandTerrainV1* ext_terrain = nullptr;
    std::uint32_t terrain_count = 0;
    const MnmPfStandSpellV1* spells = nullptr;
    std::uint32_t spell_count = 0;
    const MnmPfStandSpeciesV1* species = nullptr;
    std::uint32_t species_count = 0;
    const MnmPfStandCreatureV1* creatures = nullptr;
    std::uint32_t creature_count = 0;
    const MnmPfStandEffectV1* effects = nullptr;
    std::uint32_t effect_count = 0;
    const MnmPfStandReqV1* req = nullptr;
    std::int32_t caster_id = -1;
    std::int32_t caster_owner = -1;
    std::int32_t caster_species = 0;
    float gravity = 0.969f;
    std::vector<std::uint8_t>* arc_blocked = nullptr;

    const r::OccupancyCell& cell_at(std::int32_t x, std::int32_t y, std::int32_t z) const {
        if (x < 0 || x >= dims.x || y < 0 || y >= dims.y || z < 0 || z >= dims.z) {
            throw std::out_of_range("cell_at out of map bounds");
        }
        if (window.side > 0) {
            const int lx = (x - window.left + dims.x) % dims.x;
            const int ly = (y - window.top + dims.y) % dims.y;
            if (lx >= window.side || ly >= window.side) {
                throw WindowOverflowException{};
            }
            const std::uint32_t idx = static_cast<std::uint32_t>(
                z * window.side * window.side + ly * window.side + lx);
            return cells[idx];
        }
        const std::uint32_t idx = static_cast<std::uint32_t>(
            z * plane_stride + y * dims.x + x);
        return cells[idx];
    }

    const MnmPfStandTerrainV1& terrain_of(std::uint16_t tid) const {
        if (tid >= terrain_count) throw std::out_of_range("terrain id out of range");
        return ext_terrain[tid];
    }

    const MnmPfStandCreatureV1* creature_of(std::uint32_t slot) const noexcept {
        return slot < creature_count ? &creatures[slot] : nullptr;
    }

    /* Matches 0x51e4a0(self_slot, other_creature): returns 1 if hostile, 0 if same/allied. */
    bool is_hostile_51e4a0(std::uint32_t self_slot, const MnmPfStandCreatureV1* other) const noexcept {
        const MnmPfStandCreatureV1* self = creature_of(self_slot);
        if (!self || !other) return false;
        if (self->id == other->id) return false;
        const std::int32_t oa = self->owner;
        const std::int32_t ob = other->owner;
        if (oa < 0 || oa >= 8 || ob < 0 || ob >= 8) return false;
        return req->diplomacy[oa][ob] == 0u;
    }

    /* Exact 0x4e1740 straight-cast raycast (Mode 1). */
    std::int32_t straight_ray_4e1740(std::int32_t sx, std::int32_t sy, std::int32_t sz,
                                     std::int32_t tx, std::int32_t ty, std::int32_t tz,
                                     std::int32_t range,
                                     std::int32_t ignore_id_1, std::int32_t ignore_id_2) const {
        const std::int32_t fine_w = dims.x << 5;
        const std::int32_t fine_h = dims.y << 5;
        if (sx == tx && sy == ty && sz == tz) return 0;

        sx = wrap_single(sx, fine_w);
        sy = wrap_single(sy, fine_h);
        tx = wrap_single(tx, fine_w);
        ty = wrap_single(ty, fine_h);

        const std::int32_t end_cx = static_cast<std::int32_t>(static_cast<std::uint32_t>(tx) >> 5);
        const std::int32_t end_cy = static_cast<std::int32_t>(static_cast<std::uint32_t>(ty) >> 5);
        const std::int32_t end_cz = static_cast<std::int32_t>(static_cast<std::uint32_t>(tz) >> 4);

        std::int32_t cur_cx = static_cast<std::int32_t>(static_cast<std::uint32_t>(sx) >> 5);
        std::int32_t cur_cy = static_cast<std::int32_t>(static_cast<std::uint32_t>(sy) >> 5);
        std::int32_t cur_cz = static_cast<std::int32_t>(static_cast<std::uint32_t>(sz) >> 4);

        const r::OccupancyCell* cur_cell = &cell_at(cur_cx, cur_cy, cur_cz);
        std::uint16_t cur_tid = 0;
        std::memcpy(&cur_tid, cur_cell, 2);
        const MnmPfStandTerrainV1* cur_tdef = &terrain_of(cur_tid);

        RayTrajectory traj;
        std::uint32_t dist_steps = 0u;
        traj.init(static_cast<std::uint32_t>(sx), static_cast<std::uint32_t>(sy),
                  static_cast<std::uint32_t>(sz),
                  static_cast<std::uint32_t>(tx), static_cast<std::uint32_t>(ty),
                  static_cast<std::uint32_t>(tz),
                  static_cast<std::uint32_t>(dims.x), static_cast<std::uint32_t>(dims.y),
                  32u, dist_steps);
        dist_steps = 0u;

        std::int32_t grace_steps = 32;
        std::int32_t last_vx = -1, last_vy = -1, last_vz = -1;
        if (range <= 0) return 1;

        for (;;) {
            traj.step(sx, sy, sz, dist_steps);
            sx = wrap_single(sx, fine_w);
            sy = wrap_single(sy, fine_h);

            const std::int32_t ncx = static_cast<std::int32_t>(static_cast<std::uint32_t>(sx) >> 5);
            const std::int32_t ncy = static_cast<std::int32_t>(static_cast<std::uint32_t>(sy) >> 5);
            const std::int32_t ncz = static_cast<std::int32_t>(static_cast<std::uint32_t>(sz) >> 4);

            if (ncx != cur_cx || ncy != cur_cy || ncz != cur_cz) {
                if (ncz < 0 || ncz >= dims.z) return 2;
                cur_cx = ncx;
                cur_cy = ncy;
                cur_cz = ncz;
                cur_cell = &cell_at(cur_cx, cur_cy, cur_cz);
                std::memcpy(&cur_tid, cur_cell, 2);
                cur_tdef = &terrain_of(cur_tid);

                std::uint16_t eid = 0;
                std::memcpy(&eid, reinterpret_cast<const std::uint8_t*>(cur_cell) + 2, 2);
                std::uint32_t guard = 0u;
                while (eid != 0xffffu) {
                    if (eid >= effect_count || ++guard > MNM_PF_MAX_EFFECTS) {
                        throw std::out_of_range("effect chain invalid");
                    }
                    const MnmPfStandEffectV1& eff = effects[eid];
                    if (eff.is_cloud) {
                        dist_steps = static_cast<std::uint32_t>(
                            static_cast<std::int32_t>(dist_steps) + req->fog_atten_6becc6);
                    }
                    eid = eff.next;
                }
            }

            if (cur_cx == end_cx && cur_cy == end_cy && cur_cz == end_cz) {
                return 0;
            }

            std::uint16_t cid = 0;
            std::memcpy(&cid, reinterpret_cast<const std::uint8_t*>(cur_cell) + 4, 2);
            if (cid != 0xffffu || cur_tid != 0u) {
                const std::int32_t vx = static_cast<std::int32_t>((static_cast<std::uint32_t>(sx) >> 2) & 7u);
                const std::int32_t vy = static_cast<std::int32_t>((static_cast<std::uint32_t>(sy) >> 2) & 7u);
                const std::int32_t vz = static_cast<std::int32_t>((static_cast<std::uint32_t>(sz) >> 2) & 3u);
                if (vx != last_vx || vy != last_vy || vz != last_vz) {
                    const std::uint8_t mask = static_cast<std::uint8_t>(0x80u >> vx);
                    if ((cur_tdef->voxels[vy + vz * 8] & mask) != 0u) {
                        return 3;
                    }
                    last_vx = vx;
                    last_vy = vy;
                    last_vz = vz;
                }

                --grace_steps;
                if (cid != 0xffffu && grace_steps <= 0) {
                    const MnmPfStandCreatureV1* cr = creature_of(cid);
                    if (cr && cr->alive != 0 &&
                        cr->id != ignore_id_1 && cr->id != ignore_id_2) {
                        const std::int32_t rx = sx - cr->fine_x;
                        const std::int32_t ry = sy - cr->fine_y;
                        const std::int32_t rz = sz - cr->fine_z;
                        if (rx >= 0 && static_cast<std::uint32_t>(rx) < 0x40u &&
                            ry >= 0 && static_cast<std::uint32_t>(ry) < 0x40u &&
                            rz >= 0 &&
                            static_cast<std::uint32_t>(rz) <
                                (static_cast<std::uint32_t>(cr->voxel_height_bb7) << 4)) {
                            const std::uint16_t cbit = static_cast<std::uint16_t>(
                                0x8000u >> (static_cast<std::uint32_t>(rx) >> 2));
                            if ((cr->voxel_mask[static_cast<std::uint32_t>(ry) >> 2] & cbit) != 0u) {
                                const bool hostile =
                                    is_hostile_51e4a0(static_cast<std::uint32_t>(ignore_id_1), cr);
                                return hostile ? 5 : 4;
                            }
                        }
                    }
                }
            }

            if (static_cast<std::int32_t>(dist_steps) / 2 >= range) {
                return 1;
            }
        }
    }

    /* Exact 0x4e35a0 parabola midpoint height from obstacle (d, z_obs). */
    std::int32_t parabola_mid_4e35a0(std::int32_t z0, std::int32_t d, std::int32_t z_obs,
                                     std::int32_t D, std::int32_t z1) const noexcept {
        if (d <= 0) {
            return (z_obs > z0 + req->pad_6e267c) ? 0x7ffffffe : -0x7fffffff;
        }
        if (d >= D) {
            return (z_obs > z1 + req->pad_6e267c) ? 0x7ffffffe : -0x7fffffff;
        }
        const std::int32_t m = D / 2;
        const std::int32_t t1 = static_cast<std::int32_t>(
            static_cast<std::uint32_t>((m - D) * m * z_obs)) /
            static_cast<std::int32_t>(static_cast<std::uint32_t>((d - D) * d));
        const std::int32_t t2 = static_cast<std::int32_t>(
            static_cast<std::uint32_t>((m - d) * m * z1)) /
            static_cast<std::int32_t>(static_cast<std::uint32_t>((D - d) * D));
        const std::int32_t t3 = static_cast<std::int32_t>(
            static_cast<std::uint32_t>((m - d) * (m - D) * z0)) /
            static_cast<std::int32_t>(static_cast<std::uint32_t>(d * D));
        return static_cast<std::int32_t>(
            static_cast<std::uint32_t>(t1) + static_cast<std::uint32_t>(t2) +
            static_cast<std::uint32_t>(t3));
    }

    /* Exact 0x4e33a0: marks blocked apex heights for obstacle [z, z + h + pad] over [d0, d1]. */
    void mark_arc_blocked_4e33a0(std::int32_t z, std::int32_t h,
                                 std::int32_t z0, std::int32_t z1,
                                 std::int32_t d0, std::int32_t d1,
                                 std::int32_t D_int) const noexcept {
        const std::int32_t z_hi = z + h + req->pad_6e267c;
        const std::int32_t p0 = parabola_mid_4e35a0(z0, d0, z, D_int, z1);
        const std::int32_t p1 = parabola_mid_4e35a0(z0, d1, z, D_int, z1);
        const std::int32_t p2 = parabola_mid_4e35a0(z0, d0, z_hi, D_int, z1);
        const std::int32_t p3 = parabola_mid_4e35a0(z0, d1, z_hi, D_int, z1);

        std::int32_t lo = std::min(std::min(p0, p1), std::min(p2, p3));
        if (lo < 0) lo = 0;
        std::int32_t hi = std::max(std::max(p0, p1), std::max(p2, p3)) + 1;
        if (hi > req->max_z_px) hi = req->max_z_px;
        if (hi > lo) {
            std::memset(arc_blocked->data() + lo, 1, static_cast<std::size_t>(hi - lo));
        }
    }

    /* Exact 0x4e2e70: vertical-only throw check when sx == tx && sy == ty. */
    bool throw_vertical_4e2e70(std::int32_t sx, std::int32_t sy, std::int32_t sz,
                               std::int32_t tz, std::int32_t speed,
                               std::int32_t caster_slot, bool fine_check) const {
        const std::int32_t fine_w = dims.x << 5;
        const std::int32_t fine_h = dims.y << 5;
        const std::int32_t z_min = std::min(sz, tz);
        const std::int32_t z_max = std::max(sz, tz);
        std::int32_t z_cell = static_cast<std::int32_t>(static_cast<std::uint32_t>(z_min) >> 4);
        std::int32_t z_px = z_cell << 4;
        const std::int32_t cx = static_cast<std::int32_t>(static_cast<std::uint32_t>(sx) >> 5);
        const std::int32_t cy = static_cast<std::int32_t>(static_cast<std::uint32_t>(sy) >> 5);

        bool blocked = false;
        while (z_px <= z_max) {
            const r::OccupancyCell& cell = cell_at(cx, cy, z_cell);
            const std::uint8_t f0a = cell.flags_0a;
            if ((f0a & 0x30u) != 0u && (f0a & 0x10u) == 0u) {
                blocked = true;
                break;
            }
            bool checked_creature_hit = false;
            if ((f0a & 0x03u) != 0u) {
                std::uint16_t cid = 0;
                std::memcpy(&cid, reinterpret_cast<const std::uint8_t*>(&cell) + 4, 2);
                if (cid != 0xffffu && static_cast<std::int32_t>(cid) != caster_slot) {
                    const MnmPfStandCreatureV1* cr = creature_of(cid);
                    if (cr) {
                        const std::int32_t sp = cr->species;
                        const std::int32_t off198 = (sp >= 0 && static_cast<std::uint32_t>(sp) < species_count)
                            ? species[sp].off_198 : 0;
                        const std::int32_t off19c = (sp >= 0 && static_cast<std::uint32_t>(sp) < species_count)
                            ? species[sp].off_19c : 0;
                        const bool same_target_cell =
                            (((cr->fine_x + off198) ^ sx) & ~31) == 0 &&
                            (((cr->fine_y + off198) ^ sy) & ~31) == 0 &&
                            (((cr->fine_z + off19c) ^ tz) & ~15) == 0;
                        if (!same_target_cell) {
                            if (!fine_check) {
                                blocked = true;
                                break;
                            }
                            const std::int32_t cr_x_end = wrap_mod_pos(cr->fine_x + (cr->width_08 << 5), fine_w);
                            const std::int32_t cr_y_end = wrap_mod_pos(cr->fine_y + (cr->width_08 << 5), fine_h);
                            if (sx >= cr->fine_x && wrap_fine_delta(sx, cr_x_end, fine_w) < 0 &&
                                sy >= cr->fine_y && wrap_fine_delta(sy, cr_y_end, fine_h) < 0) {
                                std::int32_t zi = std::max(z_px, cr->fine_z);
                                const std::uint32_t z_hi = std::min(
                                    static_cast<std::uint32_t>(z_px + 16),
                                    static_cast<std::uint32_t>(cr->fine_z + (cr->height_0c << 4)));
                                while (static_cast<std::uint32_t>(zi) < z_hi) {
                                    const std::int32_t rx = sx - cr->fine_x;
                                    const std::int32_t ry = sy - cr->fine_y;
                                    const std::int32_t rz = zi - cr->fine_z;
                                    if (rx >= 0 && static_cast<std::uint32_t>(rx) < 0x40u &&
                                        ry >= 0 && static_cast<std::uint32_t>(ry) < 0x40u &&
                                        rz >= 0 &&
                                        static_cast<std::uint32_t>(rz) <
                                            (static_cast<std::uint32_t>(cr->voxel_height_bb7) << 4)) {
                                        const std::uint16_t cbit = static_cast<std::uint16_t>(
                                            0x8000u >> (static_cast<std::uint32_t>(rx) >> 2));
                                        if ((cr->voxel_mask[static_cast<std::uint32_t>(ry) >> 2] & cbit) != 0u) {
                                            blocked = true;
                                            checked_creature_hit = true;
                                            break;
                                        }
                                    }
                                    zi += 4;
                                }
                                if (checked_creature_hit) break;
                            }
                        }
                        goto next_z_slice;
                    }
                }
            }
            {
                std::uint16_t tid = 0;
                std::memcpy(&tid, &cell, 2);
                if (tid != 0u && (f0a & 0x80u) == 0u) {
                    if (!fine_check) {
                        blocked = true;
                        break;
                    }
                    const MnmPfStandTerrainV1& tdef = terrain_of(tid);
                    const std::int32_t vx = static_cast<std::int32_t>((static_cast<std::uint32_t>(sx) >> 2) & 7u);
                    const std::int32_t vy = static_cast<std::int32_t>((static_cast<std::uint32_t>(sy) >> 2) & 7u);
                    const std::uint8_t mask = static_cast<std::uint8_t>(0x80u >> vx);
                    for (std::int32_t zi = z_px; zi < z_px + 16; zi += 4) {
                        const std::int32_t vz = static_cast<std::int32_t>((static_cast<std::uint32_t>(zi) >> 2) & 3u);
                        if ((tdef.voxels[vy + vz * 8] & mask) != 0u) {
                            blocked = true;
                            break;
                        }
                    }
                    if (blocked) break;
                }
            }
        next_z_slice:
            z_px += 16;
            ++z_cell;
        }

        if (blocked) return false;
        const std::int32_t req_v2 = static_cast<std::int32_t>(
            static_cast<double>(tz - sz) * static_cast<double>(gravity) * 2.0);
        return req_v2 < speed * speed;
    }

    /* Exact 0x4e1db0: parabolic ballistic throw-arc collision solver (Mode 2). */
    bool throw_arc_4e1db0(std::int32_t sx, std::int32_t sy, std::int32_t sz,
                          std::int32_t tx, std::int32_t ty, std::int32_t tz,
                          std::int32_t speed, std::int32_t caster_slot,
                          bool fine_check) const {
        if (sx == tx && sy == ty) {
            return throw_vertical_4e2e70(sx, sy, sz, tz, speed, caster_slot, fine_check);
        }

        const std::int32_t fine_w = dims.x << 5;
        const std::int32_t fine_h = dims.y << 5;
        const std::int32_t step = fine_check ? 4 : 32;

        const std::int32_t dx = wrap_fine_delta(tx, sx, fine_w);
        const std::int32_t dy = wrap_fine_delta(ty, sy, fine_h);
        const std::int32_t sign_x = (dx < 0) ? -1 : 1;
        const std::int32_t sign_y = (dy < 0) ? -1 : 1;
        const std::int32_t step_x = sign_x * step;
        const std::int32_t step_y = sign_y * step;

        const std::int32_t d2_xy = dx * dx + dy * dy;
        const float dist_xy_f = static_cast<float>(std::sqrt(static_cast<double>(d2_xy)));
        const std::int32_t speed_sq = speed * speed;

        std::int32_t x_cross_x = 0, x_cross_y = 0;
        std::int32_t y_cross_x = 0, y_cross_y = 0;

        if (dx != 0) {
            const std::int32_t q = (dx > 0) ? (sx / step) : (sx / step + 1);
            x_cross_x = wrap_mod_pos(q * step, fine_w);
            x_cross_y = wrap_mod_pos(
                (wrap_fine_delta(x_cross_x, sx, fine_w) * dy) / dx + sy, fine_h);
        }
        if (dy != 0) {
            const std::int32_t q = (dy > 0) ? (sy / step) : (sy / step + 1);
            y_cross_y = wrap_mod_pos(q * step, fine_h);
            y_cross_x = wrap_mod_pos(
                (wrap_fine_delta(y_cross_y, sy, fine_h) * dx) / dy + sx, fine_w);
        }

        std::int32_t cur_pt_x = 0, cur_pt_y = 0;
        if (dy != 0) {
            if (dx != 0) {
                const std::int32_t m_y =
                    wrap_fine_delta(y_cross_x, sx, fine_w) * sign_x +
                    wrap_fine_delta(y_cross_y, sy, fine_h) * sign_y;
                const std::int32_t m_x =
                    wrap_fine_delta(x_cross_x, sx, fine_w) * sign_x +
                    wrap_fine_delta(x_cross_y, sy, fine_h) * sign_y;
                if (m_x > m_y) {
                    cur_pt_x = x_cross_x;
                    cur_pt_y = x_cross_y;
                } else {
                    cur_pt_x = y_cross_x;
                    cur_pt_y = y_cross_y;
                }
            } else {
                cur_pt_x = y_cross_x;
                cur_pt_y = y_cross_y;
            }
        } else {
            cur_pt_x = x_cross_x;
            cur_pt_y = x_cross_y;
        }

        if (dx != 0) {
            x_cross_x = wrap_mod_pos(x_cross_x + step_x, fine_w);
            x_cross_y = wrap_mod_pos(
                (wrap_fine_delta(x_cross_x, sx, fine_w) * dy) / dx + sy, fine_h);
        }
        if (dy != 0) {
            y_cross_y = wrap_mod_pos(y_cross_y + step_y, fine_h);
            y_cross_x = wrap_mod_pos(
                (wrap_fine_delta(y_cross_y, sy, fine_h) * dx) / dy + sx, fine_w);
        }

        std::int32_t next_gx = wrap_mod_pos((sx / step) * step, fine_w);
        std::int32_t next_gy = wrap_mod_pos((sy / step) * step, fine_h);
        const std::int32_t end_gx = (tx / step) * step;
        const std::int32_t end_gy = (ty / step) * step;

        const std::int32_t max_z_px = req->max_z_px;
        if (max_z_px <= 0 || max_z_px > 1024) return false;
        arc_blocked->assign(static_cast<std::size_t>(max_z_px), 0u);

        const std::int32_t abs_dx = dx < 0 ? -dx : dx;
        const std::int32_t abs_dy = dy < 0 ? -dy : dy;
        const std::int32_t D_int = static_cast<std::int32_t>(dist_xy_f);

        for (;;) {
            const std::int32_t prev_pt_x = cur_pt_x;
            const std::int32_t prev_pt_y = cur_pt_y;
            const std::int32_t cell_gx = next_gx;
            const std::int32_t cell_gy = next_gy;

            bool step_along_x = false;
            if (dy == 0) {
                step_along_x = true;
            } else if (dx == 0) {
                step_along_x = false;
            } else if (cell_gy == end_gy) {
                step_along_x = true;
            } else if (cell_gx == end_gx) {
                step_along_x = false;
            } else {
                const std::int32_t m_x =
                    wrap_fine_delta(x_cross_x, sx, fine_w) * sign_x +
                    wrap_fine_delta(x_cross_y, sy, fine_h) * sign_y;
                const std::int32_t m_y =
                    wrap_fine_delta(y_cross_x, sx, fine_w) * sign_x +
                    wrap_fine_delta(y_cross_y, sy, fine_h) * sign_y;
                step_along_x = (m_x < m_y);
            }

            if (step_along_x) {
                cur_pt_x = x_cross_x;
                cur_pt_y = x_cross_y;
                x_cross_x = wrap_mod_pos(x_cross_x + step_x, fine_w);
                x_cross_y = wrap_mod_pos(
                    (wrap_fine_delta(x_cross_x, sx, fine_w) * dy) / dx + sy, fine_h);
                next_gx = wrap_mod_pos(cell_gx + step_x, fine_w);
            } else {
                cur_pt_x = y_cross_x;
                cur_pt_y = y_cross_y;
                y_cross_y = wrap_mod_pos(y_cross_y + step_y, fine_h);
                y_cross_x = wrap_mod_pos(
                    (wrap_fine_delta(y_cross_y, sy, fine_h) * dx) / dy + sx, fine_w);
                next_gy = wrap_mod_pos(cell_gy + step_y, fine_h);
            }

            std::int32_t d0 = 0, d1 = 0;
            if (abs_dx >= abs_dy) {
                const float f_dx = static_cast<float>(dx);
                d0 = static_cast<std::int32_t>(
                    (static_cast<double>(wrap_fine_delta(prev_pt_x, sx, fine_w)) *
                     static_cast<double>(dist_xy_f)) / static_cast<double>(f_dx));
                d1 = static_cast<std::int32_t>(
                    (static_cast<double>(wrap_fine_delta(cur_pt_x, sx, fine_w)) *
                     static_cast<double>(dist_xy_f)) / static_cast<double>(f_dx));
            } else {
                const float f_dy = static_cast<float>(dy);
                d0 = static_cast<std::int32_t>(
                    (static_cast<double>(wrap_fine_delta(prev_pt_y, sy, fine_h)) *
                     static_cast<double>(dist_xy_f)) / static_cast<double>(f_dy));
                d1 = static_cast<std::int32_t>(
                    (static_cast<double>(wrap_fine_delta(cur_pt_y, sy, fine_h)) *
                     static_cast<double>(dist_xy_f)) / static_cast<double>(f_dy));
            }

            const std::int32_t cx = static_cast<std::int32_t>(static_cast<std::uint32_t>(cell_gx) >> 5);
            const std::int32_t cy = static_cast<std::int32_t>(static_cast<std::uint32_t>(cell_gy) >> 5);

            for (std::int32_t z_px = 0, z_cell = 0; z_px < max_z_px; z_px += 16, ++z_cell) {
                const r::OccupancyCell& cell = cell_at(cx, cy, z_cell);
                const std::uint8_t f0a = cell.flags_0a;

                if ((f0a & 0x03u) != 0u) {
                    std::uint16_t cid = 0;
                    std::memcpy(&cid, reinterpret_cast<const std::uint8_t*>(&cell) + 4, 2);
                    if (cid != 0xffffu && static_cast<std::int32_t>(cid) != caster_slot) {
                        const MnmPfStandCreatureV1* cr = creature_of(cid);
                        if (cr) {
                            const std::int32_t sp = cr->species;
                            const std::int32_t off198 = (sp >= 0 && static_cast<std::uint32_t>(sp) < species_count)
                                ? species[sp].off_198 : 0;
                            const std::int32_t off19c = (sp >= 0 && static_cast<std::uint32_t>(sp) < species_count)
                                ? species[sp].off_19c : 0;
                            const bool same_target_cell =
                                (((cr->fine_x + off198) ^ tx) & ~31) == 0 &&
                                (((cr->fine_y + off198) ^ ty) & ~31) == 0 &&
                                (((cr->fine_z + off19c) ^ tz) & ~15) == 0;
                            if (!same_target_cell) {
                                if (!fine_check) {
                                    mark_arc_blocked_4e33a0(z_px, 16, sz, tz, d0, d1, D_int);
                                } else {
                                    const std::int32_t cr_x_end = wrap_mod_pos(
                                        cr->fine_x + (cr->width_08 << 5), fine_w);
                                    const std::int32_t cr_y_end = wrap_mod_pos(
                                        cr->fine_y + (cr->width_08 << 5), fine_h);
                                    if (cell_gx >= cr->fine_x &&
                                        wrap_fine_delta(cell_gx, cr_x_end, fine_w) < 0 &&
                                        cell_gy >= cr->fine_y &&
                                        wrap_fine_delta(cell_gy, cr_y_end, fine_h) < 0) {
                                        std::int32_t zi = std::max(z_px, cr->fine_z);
                                        std::int32_t z_hi = cr->fine_z + (cr->height_0c << 4);
                                        if (static_cast<std::uint32_t>(z_px) <=
                                            static_cast<std::uint32_t>(z_hi - 0x1f)) {
                                            z_hi = z_px + 16;
                                        }
                                        if (z_hi > max_z_px) z_hi = max_z_px;
                                        while (zi < z_hi) {
                                            const std::int32_t rx = cell_gx - cr->fine_x;
                                            const std::int32_t ry = cell_gy - cr->fine_y;
                                            const std::int32_t rz = zi - cr->fine_z;
                                            if (rx >= 0 && static_cast<std::uint32_t>(rx) < 0x40u &&
                                                ry >= 0 && static_cast<std::uint32_t>(ry) < 0x40u &&
                                                rz >= 0 &&
                                                static_cast<std::uint32_t>(rz) <
                                                    (static_cast<std::uint32_t>(cr->voxel_height_bb7) << 4)) {
                                                const std::uint16_t cbit = static_cast<std::uint16_t>(
                                                    0x8000u >> (static_cast<std::uint32_t>(rx) >> 2));
                                                if ((cr->voxel_mask[static_cast<std::uint32_t>(ry) >> 2] & cbit) != 0u) {
                                                    mark_arc_blocked_4e33a0(zi, 4, sz, tz, d0, d1, D_int);
                                                }
                                            }
                                            zi += 4;
                                        }
                                    }
                                }
                            }
                        }
                    }
                }

                std::uint16_t tid = 0;
                std::memcpy(&tid, &cell, 2);
                if (tid != 0u && (f0a & 0x80u) == 0u) {
                    const bool same_target_cell =
                        ((cell_gx ^ tx) & ~31) == 0 &&
                        ((cell_gy ^ ty) & ~31) == 0 &&
                        ((z_px ^ tz) & ~15) == 0;
                    if (!same_target_cell) {
                        const MnmPfStandTerrainV1& tdef = terrain_of(tid);
                        if (fine_check) {
                            const std::int32_t vx =
                                static_cast<std::int32_t>((static_cast<std::uint32_t>(cell_gx) >> 2) & 7u);
                            const std::int32_t vy =
                                static_cast<std::int32_t>((static_cast<std::uint32_t>(cell_gy) >> 2) & 7u);
                            const std::uint8_t mask = static_cast<std::uint8_t>(0x80u >> vx);
                            for (std::int32_t zi = z_px; zi < z_px + 16; zi += 4) {
                                const std::int32_t vz =
                                    static_cast<std::int32_t>((static_cast<std::uint32_t>(zi) >> 2) & 3u);
                                if ((tdef.voxels[vy + vz * 8] & mask) != 0u) {
                                    mark_arc_blocked_4e33a0(zi, 4, sz, tz, d0, d1, D_int);
                                }
                            }
                        } else {
                            mark_arc_blocked_4e33a0(z_px, tdef.classification_94, sz, tz, d0, d1, D_int);
                        }
                    }
                }
            }

            if (cell_gx == end_gx && cell_gy == end_gy) break;
        }

        /* Exact ballistic launch velocity sweep (0x4e29f4..0x4e2b91). */
        const double f_sz = static_cast<double>(sz);
        const double f_tz = static_cast<double>(tz);
        const float f_tz_sp = static_cast<float>(f_tz);
        const double f_D = static_cast<double>(dist_xy_f);
        const double f_hD = f_D * static_cast<double>(0.5f);
        const double f_diff = f_D - f_hD;
        const float sp_9c = static_cast<float>(f_hD * f_diff);
        const float sp_98 = static_cast<float>(f_D / static_cast<double>(sp_9c));
        const float sp_64_init = static_cast<float>(f_D * f_hD);
        const float sp_54 = static_cast<float>(f_D * f_diff);
        const float sp_a8 = static_cast<float>(
            -((f_D + f_hD) * f_sz / static_cast<double>(sp_64_init)) -
            (static_cast<double>(f_tz_sp) * f_hD / static_cast<double>(sp_54)));
        const double g = static_cast<double>(gravity);
        const float sp_4c = static_cast<float>(
            g * static_cast<double>(sp_98) * static_cast<double>(sp_98) * 0.5);
        const float sp_48 = static_cast<float>(
            static_cast<double>(sp_a8) * static_cast<double>(sp_98) * g);
        const float sp_44 = static_cast<float>(
            (static_cast<double>(sp_a8) * static_cast<double>(sp_a8) + 1.0) * g * 0.5);
        const float sp_50 = static_cast<float>(1.0 / static_cast<double>(sp_9c));
        const float sp_64 = static_cast<float>(
            -(f_sz / static_cast<double>(sp_64_init)) -
            (static_cast<double>(f_tz_sp) / static_cast<double>(sp_54)));

        for (std::int32_t h = 0; h < max_z_px; ++h) {
            const double dh = static_cast<double>(h);
            const double curv = static_cast<double>(sp_50) * dh + static_cast<double>(sp_64);
            if (curv <= 0.0) continue;
            const double num =
                (static_cast<double>(sp_4c) * dh + static_cast<double>(sp_48)) * dh +
                static_cast<double>(sp_44);
            const std::int32_t v_sq = static_cast<std::int32_t>(num / curv);
            if (v_sq >= 0 && v_sq < speed_sq) {
                if ((*arc_blocked)[static_cast<std::size_t>(h)] == 0u) {
                    return true;
                }
            }
        }
        return false;
    }

    /* Exact 0x57c730 cast admission check. Returns 0 iff ready/admissible. */
    std::int32_t check_cast_57c730(std::int32_t sx, std::int32_t sy, std::int32_t sz,
                                   std::int32_t tx, std::int32_t ty, std::int32_t tz,
                                   std::uint32_t spell_id, bool has_target,
                                   bool fine_check) const {
        if (spell_id >= spell_count) throw std::out_of_range("spell_id out of range");
        const MnmPfStandSpellV1& sp = spells[spell_id];
        const std::int32_t fine_w = dims.x << 5;
        const std::int32_t fine_h = dims.y << 5;
        std::uint8_t mask = static_cast<std::uint8_t>(sp.target_mask & 0xffu);

        if (spell_id == 0x34u) {
            const std::uint32_t max_z = static_cast<std::uint32_t>((dims.z << 4) - 1);
            if (has_target && req->target_alive_e4 == 0) {
                tx = wrap_single((req->aim_x << 5) + 16, fine_w);
                ty = wrap_single((req->aim_y << 5) + 16, fine_h);
                tz = (req->aim_z << 4) + 8;
                if (static_cast<std::uint32_t>(tz) >= max_z) tz = static_cast<std::int32_t>(max_z);
            } else {
                tx = wrap_single(tx, fine_w);
                ty = wrap_single(ty, fine_h);
                if (static_cast<std::uint32_t>(tz) >= max_z) tz = static_cast<std::int32_t>(max_z);
                sx = wrap_single(sx, fine_w);
                sy = wrap_single(sy, fine_h);
                if (static_cast<std::uint32_t>(sz) >= max_z) sz = static_cast<std::int32_t>(max_z);
            }
        }

        if (sp.lof_type == 0) {
            if (spell_id != 0x3cu) {
                if (!check_range_4e1400(sx, sy, sz, tx, ty, tz, sp.range, fine_w, fine_h)) {
                    return 5;
                }
            }
        } else if (sp.lof_type == 1) {
            std::int32_t tid_ignore = -1;
            if (has_target) {
                if (caster_owner < 0 || caster_owner >= 8 ||
                    req->target_vis[caster_owner] == 0u) {
                    return 5;
                }
                tid_ignore = req->target_id;
            } else {
                if (caster_owner < 0 || caster_owner >= 8 ||
                    req->owner_commander_id[caster_owner] < 0) {
                    throw std::invalid_argument("missing owner commander");
                }
                tid_ignore = req->owner_commander_id[caster_owner];
            }
            if (caster_owner < 0 || caster_owner >= 8 ||
                req->owner_commander_id[caster_owner] < 0) {
                throw std::invalid_argument("missing owner commander");
            }
            const std::int32_t cid_ignore = req->owner_commander_id[caster_owner];
            const std::int32_t ray_rc = straight_ray_4e1740(
                sx, sy, sz, tx, ty, tz, sp.range, cid_ignore, tid_ignore);
            switch (ray_rc) {
                case 1: return 5;
                case 2: break;
                case 3: return 6;
                case 4: return 2;
                case 5: return 3;
                default: break;
            }
        } else if (sp.lof_type == 2) {
            const std::int32_t tid = has_target ? req->target_id : -1;
            if (tid != caster_id) {
                if (!check_range_4e1400(sx, sy, sz, tx, ty, tz, sp.range, fine_w, fine_h)) {
                    return 5;
                }
                const std::int32_t nsx = wrap_mod_pos(sx, fine_w);
                const std::int32_t nsy = wrap_mod_pos(sy, fine_h);
                const std::int32_t ntx = wrap_mod_pos(tx, fine_w);
                const std::int32_t nty = wrap_mod_pos(ty, fine_h);
                if (!throw_arc_4e1db0(nsx, nsy, sz, ntx, nty, tz,
                                      sp.speed, caster_id, fine_check)) {
                    return 7;
                }
            }
        }

        if (spell_id == 0x34u) {
            const std::uint32_t max_z = static_cast<std::uint32_t>((dims.z << 4) - 1);
            tx = wrap_single(tx, fine_w);
            ty = wrap_single(ty, fine_h);
            if (static_cast<std::uint32_t>(tz) >= max_z) tz = static_cast<std::int32_t>(max_z);
            if (has_target && req->target_alive_e4 == 0 && req->target_flag_04 != 0) {
                return 0;
            }
            const r::OccupancyCell& c = cell_at(
                static_cast<std::int32_t>(static_cast<std::uint32_t>(tx) >> 5),
                static_cast<std::int32_t>(static_cast<std::uint32_t>(ty) >> 5),
                static_cast<std::int32_t>(static_cast<std::uint32_t>(tz) >> 4));
            std::uint16_t tid = 0;
            std::memcpy(&tid, &c, 2);
            return static_cast<std::int32_t>((~terrain_of(tid).flags_b0) & 4u);
        }

        if (has_target) {
            bool allied = false;
            if (spell_id == 0x4fu || spell_id == 0x3cu || spell_id == 0x36u) {
                allied = (req->target_owner_174 == caster_owner);
            } else {
                if (caster_owner >= 0 && caster_owner < 8 &&
                    req->target_owner_174 >= 0 && req->target_owner_174 < 8) {
                    allied = (req->diplomacy[caster_owner][req->target_owner_174] != 0u);
                }
            }
            if (allied) {
                mask |= 0x40u;
                const std::int32_t ts = req->target_species_00;
                if (ts == 0 || ts == 0x18 || ts == 0x19 || ts == 0x1a) {
                    if (req->target_status_7c == 0) mask |= 0x80u;
                }
                if (req->target_status_7c != 0) {
                    switch (spell_id) {
                        case 0x29u: case 0x2au: case 0x4au: case 0x4fu: case 0x52u:
                        case 0x4eu: case 0x53u: case 0x54u: case 0x55u:
                            return 4;
                        default: break;
                    }
                }
            }
            switch (mask) {
                case 0xc2u: case 0x04u: case 0x48u: case 0x4cu: case 0x0cu:
                case 0xceu: case 0x4eu: case 0x0eu: case 0x4du: case 0x0du:
                case 0x4au: case 0xcau: case 0x05u: case 0x49u: case 0xcbu:
                case 0x4bu: case 0xcfu: case 0x4fu: case 0x0fu: case 0x6cu:
                case 0x2cu:
                    return 0;
                case 0x01u: case 0x41u: case 0xc1u: case 0x20u: case 0x60u:
                case 0xe0u: case 0xecu:
                    return 1;
                default:
                    return 4;
            }
        } else {
            switch (mask) {
                case 0x02u: case 0x08u: case 0x04u: case 0x0cu: case 0x0eu: case 0x0au:
                    return 4;
                case 0x20u:
                case 0x2cu: {
                    const r::OccupancyCell& c = cell_at(
                        static_cast<std::int32_t>(static_cast<std::uint32_t>(tx) >> 5),
                        static_cast<std::int32_t>(static_cast<std::uint32_t>(ty) >> 5),
                        static_cast<std::int32_t>(static_cast<std::uint32_t>(tz) >> 4));
                    std::uint16_t tid = 0;
                    std::memcpy(&tid, &c, 2);
                    return (terrain_of(tid).flags_b0 & 8u) != 0u ? 0 : 4;
                }
                default:
                    return 0;
            }
        }
    }

    /* Exact 0x40ad00 (actor target) / 0x40af00 (position target) entry. */
    std::int32_t evaluate_stand_cell(std::int32_t stand_x, std::int32_t stand_y,
                                     std::int32_t stand_z) const {
        if (caster_species < 0 || static_cast<std::uint32_t>(caster_species) >= species_count) {
            throw std::out_of_range("caster_species out of range");
        }
        const MnmPfStandSpeciesV1& gen = species[caster_species];
        const std::int32_t fine_w = dims.x << 5;
        const std::int32_t fine_h = dims.y << 5;
        const bool is_actor = (req->flags & MNM_PF_SF_IS_ACTOR_TARGET) != 0u;

        const std::int32_t dir = facing_4eacc0(
            wrap_tile_delta(req->aim_x, stand_x, dims.x),
            wrap_tile_delta(req->aim_y, stand_y, dims.y));
        const std::int32_t d_idx = dir & 7;

        const std::int32_t sx = wrap_mod_pos(
            (stand_x << 5) + gen.off_198 + gen.dir_off[d_idx][0], fine_w);
        const std::int32_t sy = wrap_mod_pos(
            (stand_y << 5) + gen.off_198 + gen.dir_off[d_idx][1], fine_h);
        const std::int32_t sz = (stand_z << 4) + gen.off_19c + gen.dir_off[d_idx][2];

        std::int32_t tx = 0, ty = 0, tz = 0;
        if (is_actor) {
            tx = wrap_mod_pos(req->target_fine_x + req->target_prof_198, fine_w);
            ty = wrap_mod_pos(req->target_fine_y + req->target_prof_198, fine_h);
            tz = req->target_fine_z + req->target_prof_19c;
        } else {
            const r::OccupancyCell& aim_cell = cell_at(req->aim_x, req->aim_y, req->aim_z);
            std::uint16_t tid = 0;
            std::memcpy(&tid, &aim_cell, 2);
            const MnmPfStandTerrainV1& tdef = terrain_of(tid);
            tx = wrap_mod_pos((req->aim_x << 5) + tdef.aim_ox, fine_w);
            ty = wrap_mod_pos((req->aim_y << 5) + tdef.aim_oy, fine_h);
            tz = (req->aim_z << 4) + tdef.aim_oz;
        }

        if (req->spell_id >= spell_count) throw std::out_of_range("spell_id out of range");
        bool fine_check = true;
        if (spells[req->spell_id].lof_type == 2) {
            if (!within_tile_radius_419920(6, stand_x, stand_y, stand_z,
                                           req->aim_x, req->aim_y, req->aim_z,
                                           dims.x, dims.y)) {
                fine_check = false;
            }
        }
        return check_cast_57c730(sx, sy, sz, tx, ty, tz, req->spell_id, is_actor, fine_check);
    }
};

struct StandOpenNode {
    std::int32_t cost;
    std::uint64_t seq;
    std::uint32_t ord;
    bool operator>(const StandOpenNode& o) const noexcept {
        return cost != o.cost ? cost > o.cost : seq > o.seq;
    }
};

struct StandNodeRecord {
    std::int32_t cost = std::numeric_limits<std::int32_t>::max();
    std::uint32_t predecessor = 0u; /* cell ordinal */
    bool has_predecessor = false;
    r::MovementPayload payload{};
};

/* Resumable 0x42ed60 stand-search context (one per slot in worker). */
struct FastStandContext {
    std::vector<std::int32_t> rows;
    std::vector<std::int32_t> layers;
    r::ObjectPrefix object{};
    std::array<std::byte, 0x198> scalar_type{};
    std::array<std::byte, 0x5c9> generator_type{};
    std::vector<StandNodeRecord> records;
    std::vector<std::uint32_t> stamp;
    std::uint32_t current_stamp = 0;
    std::priority_queue<StandOpenNode, std::vector<StandOpenNode>, std::greater<StandOpenNode>> open;
    std::uint64_t next_seq = 0;
    std::uint32_t start_ord = 0;
    std::int32_t best_cost = std::numeric_limits<std::int32_t>::max();
    std::uint32_t best_ord = 0;
    bool has_best = false;
    bool initialized = false;
    std::uint32_t cell_count = 0;
    std::uint32_t cell_base = 0;
    r::MapDimensions dims{};
    std::uint32_t stand_ctx_token = 0;
    std::uint32_t object_token = 0;
    std::uint32_t spell_id = 0;
    std::uint32_t flags = 0;
    std::int32_t aim_x = 0, aim_y = 0, aim_z = 0;
    std::int32_t target_id = -1;

    void ensure_capacity(std::uint32_t count) {
        if (records.size() < count) {
            records.resize(count);
            stamp.resize(count, 0u);
        }
    }

    void clear_state(std::uint32_t count) {
        ensure_capacity(count);
        if (++current_stamp == 0u) {
            std::fill(stamp.begin(), stamp.end(), 0u);
            current_stamp = 1u;
        }
        while (!open.empty()) open.pop();
        next_seq = 0;
        best_cost = std::numeric_limits<std::int32_t>::max();
        best_ord = 0;
        has_best = false;
        initialized = false;
    }

    StandNodeRecord& record_of(std::uint32_t ord) {
        if (stamp[ord] != current_stamp) {
            stamp[ord] = current_stamp;
            records[ord] = StandNodeRecord{};
        }
        return records[ord];
    }

    bool has_record(std::uint32_t ord) const noexcept {
        return ord < stamp.size() && stamp[ord] == current_stamp;
    }
};

} // namespace mnm::stand_search
