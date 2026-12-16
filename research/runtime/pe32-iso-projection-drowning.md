# Static PE32 Recovery: 4-Rotation Isometric Projection, Selection Tolerance & Water/Drowning (`Chaos.exe`)

- **Binary under inspection:** `working/game-nocd/Chaos.exe` (SHA-256 `40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`)
- **Encrypted config verified:** `working/game-nocd/CFG/Encrypted/chaos.cfg` (`[GLOBAL_OPTIONS]`)
- **Verification tool:** `tools/verify-pe32-iso-projection-drowning.py`
- **Automated tests:** `tests/test-pe32-iso-projection-drowning.py`
- **Scope & evidence status:** **Static PE32 disassembly, jump-table verification, `.data` default check, and encrypted `chaos.cfg` cross-check only.** This document does **not** claim live Wine/Win32 runtime observation (`live_equivalence`) or `live_replacement`.

---

## 1. Exact 4-Orientation Isometric World-to-Screen Projection (`0x004f80f0`, Jump Table `0x004f8214`)

`Camera::ProjectSubTile(worldSubX, worldSubY, worldSubZ, outXY)` (`0x004f80f0`) operates on `32 × 32 × 16` sub-tile world coordinates:

1. **Camera anchor & viewport center (`0x004f80f1..0x004f8140`):**
   - `cx = viewLeft ([cam+0x11]) + trunc_div2(viewWidth ([cam+0x51]))`
   - `cy = viewTop ([cam+0x15]) + trunc_div2(viewHeight ([cam+0x55]))`
   - `camSubX = (camTileX ([cam+0x39]) << 5) + camOffX ([cam+0x45]) + 16`
   - `camSubY = (camTileY ([cam+0x3d]) << 5) + camOffY ([cam+0x49]) + 16`
   - `camSubZ = (camTileZ ([cam+0x41]) << 4) + camOffZ ([cam+0x4d])`
2. **Toroidal signed sub-tile deltas (`0x004f8144..0x004f819c`):**
   - `mapSubW = mapW << 5`, `mapSubH = mapH << 5`.
   - `dx = camSubX - worldSubX`; wrapped into `[-(mapSubW >> 1), +(mapSubW >> 1))` by subtracting `mapSubW` if `dx >= mapSubW >> 1` and adding `mapSubW` if `dx < -(mapSubW >> 1)`.
   - `dy = camSubY - worldSubY`; wrapped identically modulo `mapSubH`.
   - `dz = camSubZ - worldSubZ`; vertical elevation adds `cy += dz` (`+1` screen pixel per Z sub-unit, i.e., `16 px` per tile height).
3. **4-Orientation Switch (`[cam+0x31] ∈ {0, 1, 2, 3}`, Jump Table `0x004f8214`):**
   Using signed **truncation-toward-zero** division by 2 (`cdq; sub eax, edx; sar eax, 1`, written `tdiv2(v)`):

   | Rotation (`[cam+0x31]`) | Jump Target | `screenX` | `screenY` |
   | ---: | --- | --- | --- |
   | `0` | `0x004f81aa` | `cx + (dy - dx)` | `cy + dz - tdiv2(dx + dy)` |
   | `1` | `0x004f81b4` | `cx - (dx + dy)` | `cy + dz + tdiv2(dx - dy)` |
   | `2` | `0x004f81d3` | `cx + (dx - dy)` | `cy + dz + tdiv2(dx + dy)` |
   | `3` | `0x004f81f3` | `cx + (dx + dy)` | `cy + dz - tdiv2(dx - dy)` |

---

## 2. Selection Tolerance (`0x004e599a..0x004e59b6`)

- `chaos.cfg` `[GLOBAL_OPTIONS] SelectTolerence` (spelled `SelectTolerence` in the binary at `0x005e39e0`) is parsed via `atoi` (`0x0059c5a4`) and stored directly into **`g_camera + 0xc1` (`0x006899f1`)** without additional clamping (retail `chaos.cfg` = **`45` pixels**).

---

## 3. Water Level & Creature Drowning Rules (`0x0052d9b5`, `0x004e54d3`, `0x0052aa96..0x0052ab28`)

- **Map `WaterLevel`** (`0x0052d9b5`): loaded into `g_waterLevel (0x006e2020)` (retail `chaos.cfg` fallback default = **`6`** tiles).
- **`RateOfDrowning`** (`0x004e54d3..0x004e5508`): loaded into `g_rateOfDrowning (0x005e1748)`, clamped to **`>= 0`** (`.data` default **`5`**, retail `chaos.cfg` **`5`** HP/tick).
- **Per-tick drowning switch (`0x0052aa96..0x0052ab0e`, Jump Table `0x0052ab18`):**
  Computes creature top tile `topZ = creature.z + creature.height - 1` (`lea edx, [edx+ecx-1]`) and switches on `creature.swimmingAbility ∈ {0, 1, 2, 3}`:

  | `SwimmingAbility` | Jump Target | Drowning Condition |
  | ---: | --- | --- |
  | `0` or `1` | `0x0052aaa6` | Drowns iff **`topZ < waterLevel`** |
  | `2` | `0x0052aad0` | Drowns iff **`topZ < waterLevel - 1`** OR (`topZ == waterLevel - 1` AND surface/support check `0x00414940 == 0`) |
  | `3` | `0x0052ab04` | **Never drowns** (`bl = 0`, amphibious / aquatic) |

- When drowning triggers (`0x0052aab5..0x0052aacb`), applies **`-g_rateOfDrowning`** health via `Creature::ModifyHealth(0x005076f0, -rate, owner=-1, 0, notify=1)`.
