# Static PE32 Recovery: 3D Line-of-Sight Raymarching, Voxel/Hitbox Collision, Ballistic Projectiles & AoE Splash (`Chaos.exe`)

- **Binary under inspection:** `working/game-nocd/Chaos.exe` (SHA-256 `40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`)
- **Encrypted config verified:** `working/game-nocd/CFG/Encrypted/spells.cfg` (`[SPELL_77]` Magic Mist `Data1 = 100`)
- **Verification tool:** `tools/verify-pe32-los-projectile-physics.py`
- **Automated tests:** `tests/test-pe32-los-projectile-physics.py`
- **Scope & evidence status:** **Static PE32 disassembly, `.data`/`.rdata` constant inspection, 27-neighbor offset table check, and encrypted `spells.cfg` cross-check only.** This document does **not** claim live Wine/Win32 runtime observation (`live_equivalence`) or `live_replacement`.

---

## 1. 3D Toroidal Bresenham / DDA Ray Stepper (`0x004df260`, `0x004df3a0`, `0x004df500`)

`Chaos.exe` drives both 3D Line-of-Sight raymarching (`0x004e14a0`) and 3D linear/ballistic projectile traversal (`0x004883f0`, `0x00489080`) with a coupled integer Bresenham stepper:

1. **Toroidal shortest-path unwrap (`0x004df3a0..0x004df453`):**
   - Given `wrapW = mapW * scale`, `wrapH = mapH * scale` (`scale = 8` for quarter-sub-tile LOS, `scale = 32` for full sub-tile projectiles):
     - If `|x1 - x2| > |x1 + wrapW - x2|`: `x2 -= wrapW`.
     - If `|x1 - x2| > |x1 - wrapW - x2|`: `x2 += wrapW`.
     - Identical adjustment for `y2` modulo `wrapH`.
2. **2D XY Bresenham setup (`0x004df260..0x004df2f9`):**
   - `sx = (x2 >= x1) ? +1 : -1`, `dx = |x2 - x1|`; `sy = (y2 >= y1) ? +1 : -1`, `dy = |y2 - y1|`.
   - `major = max(dx, dy)`, `minor = min(dx, dy)`, `err = major`, `errAdd = 2 * major`, `errSub = 2 * minor`.
3. **3D Z coupling (`0x004df47d..0x004df4fc`) & step cost (`0x004df500..0x004df5c5`):**
   - Couples `xyMajor = max(|x1 - x2|, |y1 - y2|)` against `dz = |z2 - z1|`.
   - Each `Ray3D::Step(&x, &y, &z, &dist)` decrements `zErr -= zErrSub`:
     - Adds **`+1`** to `dist` whenever `z` steps by `±1`.
     - Whenever XY steps, decrements `xyErr -= xyErrSub`:
       - Cardinal XY step (`xyErr > 0`): adds **`+2`** to `dist`.
       - Diagonal XY step (`xyErr <= 0`): adds **`+3`** to `dist` (integer `3/2 ≈ √2` octagonal metric).

---

## 2. 3D Toroidal Range Checks (`0x004e1380`, `0x004e1400`)

| Function VA | Coordinate Space | Exact Distance & Return Condition |
| --- | --- | --- |
| `0x004e1380` | Tile coords `(x, y, z)` | `dxS = torusDeltaX << 5`, `dyS = torusDeltaY << 5`, `dzS = (z1 - z2) << 4`; `distSqTiles = (dxS² + dyS² + dzS²) >> 10`; optional `*outDist = trunc(sqrt(distSqTiles))`; returns **`distSqTiles <= rangeTiles²`** (`setle`). |
| `0x004e1400` | Sub-tile coords `(sx, sy, sz)` | `dx = torusDeltaSubX`, `dy = torusDeltaSubY`, `dz = sz1 - sz2`; returns **`trunc(sqrt(dx² + dy² + dz²)) < maxSubRange`** (`setl`, strict `<`). |

---

## 3. 8×8×4 Terrain Voxel Collision Mask (`0x004e10e0`) & 3D LOS Raymarcher (`0x004e14a0`)

- **32-Byte Voxel Solid Bitmask (`0x004e10e0..0x004e1102`):**
  - Every `TerrainBlock` entry in `g_terrainCatalog (0x0065660c, stride 356 bytes)` starts with a **32-byte (`4 × 8 × 8 = 256`-bit)** solid-voxel mask.
  - For local sub-tile voxel `vx = (subX >> 2) & 7`, `vy = (subY >> 2) & 7`, `vz = (subZ >> 2) & 3`:
    - Solid iff **`(blockMask[vz * 8 + vy] & (0x80 >> vx)) != 0`**.
- **3D Quarter-Sub-Tile LOS Raymarcher (`0x004e14a0..0x004e1735`):**
  - Wraps endpoints modulo `(mapW << 5, mapH << 5)`, downshifts `(x, y, z) >> 2` (8×8×4 voxels/tile), and halves `maxRange >>= 1` (`0x004e1528`, converting sub-tile range to quarter-sub-tile cost budget).
  - Steps via `Ray3D::Step` (`0x004df500`), wrapping XY modulo `(mapW << 3, mapH << 3)` each step.
  - **Magic Mist blinding penalty (`0x004e1698..0x004e16bd`):** Whenever `ignoreMist == 0` and the ray enters a new tile `(tx, ty, tz)` where `MagicMist::HasMist(tx, ty, tz)` (`0x00534490`) is non-zero, adds **`g_spells[77].Data1` (`0x006becc6`, retail `spells.cfg` = `100`)** to `*dist`.
  - Returns **`1`** when `(x, y, z)` reaches `(x2, y2, z2)`, or **`0`** immediately if a solid voxel bit is hit (`0x004e1717`) or `*dist >= maxRange` (`0x004e1723`).

---

## 4. Creature 3D Hitbox (`0x004e1200`, `0x004e1260`)

- Stored inline at `[creature + 0xb97]` (`16 × u16` horizontal footprint rows + `int32 heightTiles` at `+0x20`).
- **`Hitbox::Init(heightTiles, isBig)` (`0x004e1260..0x004e1352`):**
  - `isBig != 0`: rows `0..1 = 0x0000`, rows `2..13 = 0x3ffc` (centered 12×12 footprint in 16×16 quarter-sub-tiles = 64×64 sub-units), rows `14..15 = 0x0000`.
  - `isBig == 0`: rows `0..7 = [0x1800, 0x3c00, 0x7e00, 0xff00, 0xff00, 0x7e00, 0x3c00, 0x1800]` (8×8 octagonal diamond in upper half), rows `8..15 = 0x0000`.
- **`Hitbox::Contains(dx, dy, dz)` (`0x004e1200..0x004e1253`):**
  - Rejects unless `0 <= dx < 64`, `0 <= dy < 64`, and `0 <= dz < (heightTiles << 4)`.
  - Tests **`(rows[dy >> 2] & (0x8000 >> (dx >> 2))) != 0`**.

---

## 5. Linear, Vertical-Drop & Parabolic Ballistic Projectiles (`0x004883f0`, `0x00488bd0`, `0x00489080`)

- **27-Neighbor 3D Search Offset Table (`0x005e1780`, `27 × {dx, dy, dz}`):**
  - Used by both `Spell::StepLinearProjectile (0x004883f0)` and `Spell::StepVerticalDrop (0x00488bd0)` to collect candidate creatures around `(tileX, tileY, tileZ)` across `z ∈ {0, +1, -1}` (slot `0` always probes the center tile directly; slots `1..26` cover all 26 surrounding tiles).
  - Self-collision with `spell->casterId (+0x44)` is skipped unless `spellId == 0x22` (`SPELL_34`); `SPELL_68` (`0x44`) skips creature collision completely.
- **Return Codes (`0x00488b58..0x00488bc4`):**
  - `0` — Hit creature (`0x004e1200` hitbox match; skips creature type `0x1b` at `0x00488a14`).
  - `1` — Hit solid terrain voxel (`0x004e10e0`) or solid tile flag `tile[+0xb] & 0x40` (`0x00488839`).
  - `2` — Out of vertical map bounds (`z < 0 || z >= mapDepth << 4`).
  - `3` — Still in flight (or reached target coordinate).
  - `4` — Maximum range exceeded (`trunc_div2(dist) > spellRange + 32`, except `SPELL_3`, `SPELL_23`, `SPELL_71` which continue).
- **Exact Parabolic Ballistic Arc (`0x00489080..0x004891f4`):**
  - Constants verified in `Chaos.exe`:
    - `g_gravity (0x005e15f0, .data f32)` = **`0.969f`** (`0x3f781062`).
    - `0x005c5a88 (.rdata f64)` = **`0.5`**.
    - `0x005c6264 (.rdata f32)` = **`2.546479f` (`8 / π`, `0x4022f983`)**.
  - On each tick `t = ++spell->flightTick (+0x78)`:
    - `nextX = trunc(originX + vx * t)`
    - `nextY = trunc(originY + vy * t)`
    - `nextZ = trunc(originZ + vz * t - 0.5 * g_gravity * t * t)`
  - Pitch sprite frame (`0..4`, `0x004890fe..0x004891b3`):
    - `pitchAngle = atan2(vz - g_gravity * t, hypot(vx, vy))`
    - `pitchFrame = clamp(2 - trunc(floor(pitchAngle * (8 / π) + 0.5)), 0, 4)`.
  - Segments `(curX, curY, curZ) → (nextX, nextY, nextZ)` are then swept via `Ray3D::Init` (`0x004df3a0`) + `Spell::StepLinearProjectile` (`0x004883f0`).
- **Vertical Drop Projectile (`0x00488bd0..0x00489070`):**
  - Advances downward by `flightTick` sub-units (`z -= 1` per sub-step) testing `0x004e10e0` voxel solidity, `tile[+0xb] & 0x40`, and the 27-neighbor `0x004e1200` hitboxes.

---

## 6. AoE Splash Blast Radius & Toroidal Knockback (`0x0048e6a0..0x0048e860`)

- For each candidate target creature:
  1. Checks spell resistance via `CheckSpellResist` (`0x0048ec30`).
  2. Checks 3D tile blast radius via **`0x004e1380`** against `spell.Radius` (`g_spells[id] + 0x169`, `0x006b13c9`).
  3. Computes shortest toroidal signed displacement `(dx, dy)` wrapped into `[-(mapW/2), +(mapW/2)]`, `[-(mapH/2), +(mapH/2)]` (`0x0048e755..0x0048e7e5`), then shifts target by `sign(dx) * spell.Data1` and `sign(dy) * spell.Data1` (`0x006b13e9`).
