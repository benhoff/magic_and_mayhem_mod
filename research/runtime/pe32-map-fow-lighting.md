# Static PE32 Recovery: Map Animated Tiles, Dynamic Lighting, Fog-of-War, Magic Mist & Periodic Spawns (`Chaos.exe`)

- **Binary under inspection:** `working/game-nocd/Chaos.exe` (SHA-256 `40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`)
- **Encrypted config verified:** `working/game-nocd/CFG/Encrypted/chaos.cfg` (`[GLOBAL_OPTIONS]`)
- **Verification tool:** `tools/verify-pe32-map-fow-lighting.py`
- **Automated tests:** `tests/test-pe32-map-fow-lighting.py`
- **Scope & evidence status:** **Static PE32 disassembly, `.data` constant verification, and encrypted `chaos.cfg` cross-check only.** This document does **not** claim live Wine/Win32 runtime observation (`live_equivalence`) or `live_replacement`.

---

## 1. Signed 8-Bit Light / FOW Value Scale & `chaos.cfg` `[GLOBAL_OPTIONS]`

`Chaos.exe` stores both Fog-of-War visibility and dynamic lightmap intensity on a **signed 8-bit (`int8_t`) scale in `[-127, 0]` (`[0x81, 0x00]`)**:
- **`0` (`0x00`)** = maximum brightness (`127 / 127` = 100%).
- **`-127` (`0x81`)** = pitch black / unexplored (`0 / 127` = 0%).

`chaos.cfg` `[GLOBAL_OPTIONS]` loader (`0x004e470d..0x004e491b`):

| Config Key | Global VA | `.data` Default | Loader Clamp / Transform | Retail `chaos.cfg` Value → Effective Runtime Value |
| --- | --- | ---: | --- | --- |
| `AmbientLight` | `0x005e18e8` | `-108` (`0xffffff94`) | `clamp(atoi(v), -127, 127)`, then **`neg eax`** (`0x004e476e`) | `50` → **`-50`** (explored FOW shroud cap: `77/127 ≈ 60.6%`) |
| `LightRamp` | `0x005e18ec` | `-16` (`0xfffffff0`) | `clamp(atoi(v), -127, 127)` (`0x004e47de`) | `7` → **`+7`** (attenuation slope per tile) |
| `IndicatorLightLevel` | `0x005e18f4` | `-64` | `clamp(atoi(v), -127, 0)` (`0x004e4857`) | `-68` → **`-68`** |
| `ObjectLightLevel` | `0x005e18f8` | `-50` | `clamp(atoi(v), -127, 0)` (`0x004e48cd`) | `-90` → **`-90`** |
| `NoLightSources` | `0x005e1404` | `1` | If `"TRUE"` (`stricmp == 0`), sets `g_fowAndLightsEnabled = 0` (`0x004e4915`) | commented out → **`1`** (enabled) |

---

## 2. Precomputed 3D Octant-Symmetric Attenuation Kernels (`0x004f1890..0x004f1bd9`)

`Map::BuildLightKernels` (`0x004f1890`) enables `[map+0x808] = 1` (FOW) and `[map+0x80c] = 1` (dynamic lighting), populates 33 index-to-radius slots `[map+0x6404 + idx]` and pointer slots `[map+0x637d + idx*4]` for `idx = 1..33`, and builds 16 packed 3D octant tables (`R = 17` down to `R = 2`, starting at `[map+0x810]` with stride `R³` bytes each):

- **Radius mapping (`idx ∈ 1..33`):** `R(idx) = (idx >> 1) + 1` (so `idx = 1` → `R = 1`; `idx = 2, 3` → `R = 2`; …; **`idx = 32, 33 (0x21)` → `R = 17`**).
- **Exact octant voxel formula (`0x004f1af7..0x004f1b8b`)** for `(dz, dy, dx) ∈ [0..R-1]³`, with `step = g_lightRamp (0x005e18ec)`:
  ```text
  d_xy = int(hypot(double(dx * step), double(dy * step)))       // CRT _hypot 0x0059d60c + _ftol 0x0059bee0
  d_3d = int(hypot(double(d_xy),      double(dz * step)))
  att  = clamp(d_3d + (127 - R * step), 0, 127)
  kernel[dz * R * R + dy * R + dx] = int8_t(-att)
  ```
- Under retail `LightRamp = 7` and FOW `idx = 33` (`R = 17`): `127 - 17 * 7 = 8`, so the center `(0,0,0)` evaluates to `-8` (`119/127` brightness) and falls off linearly at `7` units per tile to `-127` (`0` brightness) at distance `17`.
- At exit (`0x004f1bc9`), sets `g_fowForceRefresh (0x005e41a8) = 1`.

---

## 3. Fog-of-War & Dynamic Lighting Compositor (`0x004f27a0`, `World::Update` Phase 23)

Called from `World::Update` (`0x0046b8f7`) whenever `g_fowAndLightsEnabled (0x005e1404) != 0`.
`0x004f27a0` executes `Map::UpdateFOW (0x004f27d0)` → `Map::UpdateDynamicLights (0x004f2ad0)` → clears `g_fowForceRefresh (0x005e41a8) = 0`.

### 3.1 Map Buffer Layout (byte size `[map+0x7e0]`, half-Z resolution `z >> 1`)

| Map Offset | Buffer Role |
| --- | --- |
| `+0x7cc` | Live display light/FOW grid consumed by renderer |
| `+0x7d0` | Dynamic lighting scratch grid (composited over FOW) |
| `+0x7d4` | Committed FOW snapshot (used as base when dynamic lights are active) |
| `+0x7d8` | FOW working scratch grid (rebuilt over 8-tick cycle) |
| `+0x7dc` | Persistent explored shroud grid (never darkens below explored level) |

### 3.2 8-Tick Amortised FOW Update (`0x004f27d0` → `0x004f2140`)
- Gated on `[map+0x808] != 0`. Uses subtick counter `g_fowSubTick (0x006e8d90) ∈ [0..7]`.
- On `subTick == 0` OR `g_fowForceRefresh != 0`: copies shroud `[map+0x7dc] → [map+0x7d8]`, counts living creatures owned by `g_localPlayer (0x00644520)` OR allied with shared vision (`Player[owner].allied[local] != 0 && Player[owner].shareVision[local] != 0` at `+0x18` & `+0x20` of `0x00643a80` stride `0x154`), stores remaining count in `0x006e8d94`, resets creature cursor `0x006e8d9c = 0`.
- **Per-tick batch budget (`0x004f28f8..0x004f2932`):**
  - If `g_fowForceRefresh == 1`: `batch = remaining`, `cursor = 0`, `g_fowSubTick = 7` (completes full pass in 1 tick).
  - Otherwise: **`batch = (remaining + 7) // (8 - g_fowSubTick)`**.
- Each creature calls **`0x004f2140(x, y, z, 0x21)`** (half-Z `z >> 1`, toroidal X/Y wraparound, 8-octant mirror):
  - Working FOW `[map+0x7d8]`: `live = max_s8(live, kernelByte)` (`0x004f2468..0x004f2470`).
  - Persistent shroud `[map+0x7dc]`: `shroud = max_s8(shroud, min_s8(kernelByte, g_ambientLight))` (`0x004f2471..0x004f248e`).
- Subtick advances as `(g_fowSubTick + 1) % 8` (`0x004f2a11..0x004f2a2b`). On wrap to `0`:
  - If `[map+0x642a] == 0 && [map+0x6426] == 0` (no dynamic lights): copies `[map+0x7d8] → [map+0x7cc]` and sets `[map+0x642e] = 1`.
  - Else: copies `[map+0x7d8] → [map+0x7d4]` and sets `[map+0x642e] = 0`.
- Spectator fallback (`g_localPlayer == -1`, `0x004f2a9f..0x004f2ac7`): stamps `0x004f2140(camX 0x00689969, camY 0x0068996d, mapZ >> 1, 0x21)`.

### 3.3 2-Tick Amortised Dynamic Lighting (`0x004f2ad0` → `0x004f1c60`)
- Gated on `[map+0x80c] != 0`. Uses subtick counter `g_lightSubTick (0x006e8da0) ∈ [0, 1]`.
- Scans active spell/missile pool (`0..g_missileCount 0x006898dc`, stride `0x22e`): eligible iff `SpellLightRadius(spellType) != 0` (`0x0049cf60`: `this[spellType*3 + 3]`) AND viewport visibility test `0x004ff700(x, y, radius) == 1`. Sets `[map+0x6426] = (count != 0)`.
- On `subTick == 0` OR `g_fowForceRefresh != 0`: copies base FOW (`[map+0x7cc]` if `[map+0x642e] != 0` else `[map+0x7d4]`) → `[map+0x7d0]` and sets `[map+0x642a] = 1`.
- **Per-tick batch budget (`0x004f2c80..0x004f2cb0`):**
  - If `g_fowForceRefresh == 1`: `batch = remaining`, `cursor = 0`, `g_lightSubTick = 1`.
  - Otherwise: **`batch = (remaining + 1) // (2 - g_lightSubTick)`**.
- Each emitting missile calls **`0x004f1c60(x, y, z, radius)`** using **saturating additive blend (`0x004f1e84..0x004f1ea9`)**:
  ```text
  sum = int32(int8(dst)) + int32(int8(kernelByte)) + 127
  dst = 0 if sum >= 0 else (-127 if sum <= -127 else int8(sum))
  ```
  (Equivalently, in `[0..127]` brightness space `B = v + 127`: `B_out = min(127, B_dst + B_kernel)`.)
- Subtick advances as `(g_lightSubTick + 1) % 2` (`0x004f2d80..0x004f2d97`). On wrap to `0`: copies `[map+0x7d0] → [map+0x7cc]` and clears `[map+0x642a] = 0`.

---

## 4. Magic Mist 2-Tick Half-Grid Decay (`0x00534380`, Phase 16)

Singleton `g_magicMist (0x006a49c0)`:
- `[+0x0]` cell array (`stride = 6` bytes: `uint16_t ttl` at `+0x0`, `int8_t zMax` at `+0x2`, `int8_t zMin` at `+0x3`, `int8_t animFrame` at `+0x4`, `int8_t animDelay` at `+0x5`), `[+0x4]` cell count (`W * H`), `[+0x8]` parity phase (`0` or `1`), `[+0xc]` active flag, `[+0x10]` active cell count, `[+0x14]` frame count, `[+0x18]` frame delay reload.
- Returns immediately when `[+0xc] == 0`.
- Phase `0` processes `[0 .. count/2 - 1]` (resetting `[+0x10] = 0`); Phase `1` processes `[count/2 .. count - 1]` and clears `[+0xc] = 0` if `[+0x10] == 0` afterward.
- For every cell with `ttl != 0` (`0x005343b8..0x005343ea`, compensated by `-2` for 2-tick half-grid cadence):
  - `animDelay -= 2`; if `animDelay <= 0`, advances `animFrame = (animFrame + 1) % frameCount` and reloads `animDelay = frameDelayReload`.
  - `ttl = (ttl > 2) ? (ttl - 2) : 0`; increments `[+0x10]`.
- Queries: `0x00534490(x, y, z)` returns `ttl != 0 && zMin <= z <= zMax`; `0x005344e0(x, y, z)` returns `ttl != 0 && (z == zMin || z == zMax)`.

---

## 5. Animated Map Tiles (`0x004f2e20`), Places-of-Power Timers (`0x004f3900`), and Periodic Mana Sprite Spawner (`0x004f7540`)

1. **Animated Map Tiles (`0x004f2e20`, Phase 17a):** Walks circular doubly-linked list `[map+0x7e8]` (`count` at `[map+0x7ec]`). Steps `[node+0xc]` via `0x00464ec0`; when it returns `1`, clears bit `0x0008` (`and word [tile+0xa], 0xfff7`), applies final frame (`0x004650d0` → `0x004eb820`), unlinks/frees the node (`0x00597870`), and decrements `[map+0x7ec]`. Otherwise applies `[node+0x10]->frame (+0x4)` via `0x004eb820`.
2. **Places-of-Power `15 × 8` Timer Matrix (`0x004f3900`, Phase 17b):** Increments all `15 × 8 = 120` DWORD occupancy/recharge timers starting at `[map+0x390]` by `+1` every tick (15 power points × 8 wizard slots).
3. **Periodic Mana Sprite Spawner (`0x004f7540`, Phase 22):**
   - Loaded from map config (`0x0052dac7..0x0052db66`): `MaxRegionofPower` (`0x006c5c84`), `MaxManaSprites` (`0x006a2890`), `ManaSpriteRegenRate` (`0x00657cdc`, **default `4000` (`0x0fa0`) ticks = `200 s` at 20 Hz** when zero).
   - `World::Update` (`0x0046b8ce`) invokes `0x004f7540` iff `g_gameTick > world->0xfdea`, then schedules `world->0xfdea = g_gameTick + g_manaSpriteRegenRate`.
   - Returns early if `[map+0x7f8] >= MaxManaSprites` or anchor count `[map+0x80] == 0`.
   - Picks random anchor `idx = (PRNG() & 0x7fffffff) % [map+0x80]` from `[map+0x7c]` (`stride = 40` bytes); verifies tile `objectHead (+0x6) == 0xffff` and `TerrainCatalog[tile.kind].prop94 (+0x94) != 0x10`; spawns **Object ID `19` (`0x13`, Mana Sprite / Crystal)** via `0x00544cf0` + `0x00502aa0` + `0x00543970(0x13)` and increments `[map+0x7f8]`.
