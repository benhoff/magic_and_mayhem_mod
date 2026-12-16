# Static PE32 Recovery: VFX Particle Pool, Spell-Cast Splitting, Blood/Gore & Pest-Fly Physics (`Chaos.exe`)

- **Binary under inspection:** `working/game-nocd/Chaos.exe` (SHA-256 `40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`)
- **Encrypted config verified:** `working/game-nocd/CFG/Encrypted/chaos.cfg` (`[BLOOD_N_GORE]`, `[SPELL_CAST_EFFECT]`, `[PEST_FLY]`, `[EARTH_BIND_EFFECT]`, `[LEVITATE_EFFECT]`, `[SUBVERT_EFFECT]`)
- **Verification tool:** `tools/verify-pe32-vfx-particles-blood.py`
- **Automated tests:** `tests/test-pe32-vfx-particles-blood.py`
- **Scope & evidence status:** **Static PE32 disassembly, `.data` constant verification, and encrypted `chaos.cfg` cross-check only.** This document does **not** claim live Wine/Win32 runtime observation (`live_equivalence`) or `live_replacement`.

---

## 1. World Object Pool (`0x00544d10`) vs. Polymorphic VFX Particle Manager (`0x00545910`)

- **World Objects (`0x00544d10`, `0x006b1248`, `World::Update` Phase 18):** Walks `0..[this+0x18]` with object stride **`0x7e` (`126` bytes)**, advancing each active object's animation controller at `[obj+0x2e]` via `0x00464ec0` and calling `0x00543c60` on completion (`eax == 1`).
- **VFX Particle Manager (`0x00545910`, `world+0x12`, `World::Update` Phase 19a):**
  - Fixed capacity **`1,792` (`0x700` = `0x1c00 / 4`)** polymorphic particle pointers (`count` at `[this+0x1c00]`).
  - Steps **backwards** (`i = count - 1` down to `0`), calling virtual `vtable+0x10` (`Update()`). When `Update()` returns `0`, invokes deleting destructor `vtable+0x0(1)` and performs O(1) **swap-and-pop** with slot `[count - 1]`.
  - `ParticleManager::Render` (`0x00545990`) converts sub-tile coordinates using **`(x >> 5, y >> 5, z >> 4)`** (**32 × 32 × 16** sub-units per map tile), tests map tile visibility, projects via `0x004f80f0`, frustum-culls, and dispatches `vtable+0x08`.

---

## 2. Base Particle Physics (`0x005456c0..0x00545769`)

- Integrates position `(x, y, z)` (`+0x4/+0x8/+0xc`) by velocity `(vx, vy, vz)` (`+0x10/+0x14/+0x18`).
- Wraps `x` toroidally modulo `g_worldSubW (0x005eb480)` and `y` modulo `g_worldSubH (0x005eb484)`.
- Clamps `z = max(0, z)`.
- **Termination check (`0x00545746..0x00545769`):** Returns `0` (despawn) iff:
  - `(z > 2 * g_worldSubD (0x005eb488) && vz >= 0)` (flew above double world ceiling), **OR**
  - `(z == 0 && vz < 0)` (struck floor moving downward).

---

## 3. Spell-Cast Splitting Particle (`0x005468b0..0x005469c0`)

1. Calls `BaseParticle::Update` (`0x005456c0`), applies gravity **`vz -= 1`**, despawns if base returned `0` or `z <= 0`.
2. Decays brightness: **`intensity -= Decay`** (`0x005e1470`, default `6`, clamp `[-100, 100]`).
3. **Split trigger (`0x005468f5..0x00546909`):** Triggers whenever **`vz <= -Delay`** (`0x005e146c`, default `5`, clamp `[1, 12]`) **OR** **`intensity <= 10` (`0xa`)**:
   - Decrements remaining split `lives (+0x2c)`; despawns if `lives <= 0` (`Lives` `0x005e1464`, default `4`, clamp `[0, 10]`).
   - Boosts brightness: **`intensity += Boost`** (`0x005e1474`, default `24`, clamp `[-100, 100]`).
   - Resets `vz = 0`, assigns random planar split velocity using `Speed` (`0x005e1468`, default `5`, clamp `[1, 32]`):
     - `vx = (PRNG() & 0x7fffffff) % Speed` (randomly negated with 50% probability),
     - `vy = (PRNG() & 0x7fffffff) % (Speed - |vx|)` (randomly negated with 50% probability).
   - If spawn-child flag `[+0x44] == 1`, clears it and allocates a child particle (`0x45` bytes).

---

## 4. Blood & Gore Physics (`0x00548e61`, `0x00548750`, `0x00547b70`) & Pest Fly (`0x005495ef`)

- **Blood vs. Gore selection (`0x00548e61..0x00548e84`):** Rolls `(PRNG() & 0x7fffffff) % 100`; if `<= PercentAsGore (0x005e1424)` (`.data` default `50`, retail `100`, clamp `[1, 100]`), spawns a `0x5a`-byte Gore chunk; otherwise spawns a `0x32`-byte Blood droplet.
- **Gore chunk (`0x00548750..0x00548896`):** Initializes floor timer from `GoreTimeOnFloor (0x005e1428)` (`.data` default `40`, retail `300`, clamp `[1, 1200]`), clamps `Size (0x005e142c)` to **`[1, 16]`** (`chaos.cfg` clamp `[1, 10]`), and falls with gravity `vz -= 1`.
- **Textured Gore diagonal shading (`0x00547b70..0x00547c60`):** When `TexturedGore (0x005e1430) != 0`, shades each pixel `(x, y)` of a `W × H` gore quad along the diagonal `[0 .. sqrt((W-1)² + (H-1)²)]` from `TexturedGoreUpper (0x005e1434, default 1.3f, retail 1.25f)` down to `TexturedGoreLower (0x005e1438, default 0.7f, retail 0.75f)`:
  ```text
  scale(x, y) = Upper - (sqrt(x*x + y*y) / sqrt((W-1)*(W-1) + (H-1)*(H-1))) * (Upper - Lower)
  ```
- **Pest Fly velocity clamp (`0x005495ef..0x0054967b`):** Clamps each velocity component `(vx, vy, vz)` symmetrically to **`[-TopSpeed, +TopSpeed]`** (`0x005e14bc`, default `8`), orbiting at `MinDist (0x005e14b8 = 18)` with wobble `Random (0x005e14c0 = 4)`.

---

## 5. Verified `.data` Defaults & Retail `chaos.cfg` VFX Parameters (`0x005e1420..0x005e14c0`)

| Section / Key | Global VA | `.data` Default | Loader Clamp | Retail `chaos.cfg` |
| --- | --- | ---: | --- | ---: |
| `[BLOOD_N_GORE] BloodLevel` | `0x005e1420` | `100` | `[0, 200]` | `50` |
| `[BLOOD_N_GORE] PercentAsGore` | `0x005e1424` | `50` | `[1, 100]` | `100` |
| `[BLOOD_N_GORE] GoreTimeOnFloor` | `0x005e1428` | `40` | `[1, 1200]` (`0x4b0`) | `300` |
| `[BLOOD_N_GORE] Size` | `0x005e142c` | `2` | `[1, 10]` (runtime `[1, 16]`) | `2` |
| `[BLOOD_N_GORE] TexturedGore` | `0x005e1430` | `1` | `"FALSE"` → `0` | commented (`1`) |
| `[BLOOD_N_GORE] TexturedGoreUpper` | `0x005e1434` (`f32`) | `1.3f` | `% / 100.0` | `125` (`1.25f`) |
| `[BLOOD_N_GORE] TexturedGoreLower` | `0x005e1438` (`f32`) | `0.7f` | `% / 100.0` | `75` (`0.75f`) |
| `[SPELL_CAST_EFFECT] ParticlesPerFrame` | `0x005e1460` | `4` | `[0, 10]` | `4` |
| `[SPELL_CAST_EFFECT] Lives` | `0x005e1464` | `4` | `[0, 10]` | `4` |
| `[SPELL_CAST_EFFECT] Speed` | `0x005e1468` | `5` | `[1, 32]` | `5` |
| `[SPELL_CAST_EFFECT] Delay` | `0x005e146c` | `5` | `[1, 12]` | `5` |
| `[SPELL_CAST_EFFECT] Decay` | `0x005e1470` | `6` | `[-100, 100]` | `6` |
| `[SPELL_CAST_EFFECT] Boost` | `0x005e1474` | `24` | `[-100, 100]` | `24` |
| `[SPELL_CAST_EFFECT] IndirectSpellParticleLevel` | `0x005e1478` | `100` | `[0, 200]` | `100` |
| `[SPELL_CAST_EFFECT] IndirectSpellParticlePeriod` | `0x005e147c` | `20` | `[1, 100]` | `3` |
| `[EARTH_BIND_EFFECT] DensityMod` | `0x005e1490` | `50` | `[0, 200]` | `25` |
| `[LEVITATE_EFFECT] DensityMod` | `0x005e14ac` | `50` | `[0, 200]` | `25` |
| `[PEST_FLY] MinDist` / `TopSpeed` / `Random` | `0x005e14b8` / `bc` / `c0` | `18` / `8` / `4` | `[1, 128]` / `[1, 32]` / `[0, TopSpeed/2]` | `18` / `8` / `4` |
