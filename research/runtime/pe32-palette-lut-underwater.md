# Static PE32 Recovery: Palette Colour-LUT, Twilight Desaturation, Underwater Shading & RGB555/RGB565 Packing (`Chaos.exe`)

- **Binary under inspection:** `working/game-nocd/Chaos.exe` (SHA-256 `40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`)
- **Encrypted config verified:** `working/game-nocd/CFG/Encrypted/chaos.cfg` (`[GLOBAL_OPTIONS]` and `[DEBUG]`)
- **Verification tool:** `tools/verify-pe32-palette-lut-underwater.py`
- **Automated tests:** `tests/test-pe32-palette-lut-underwater.py`
- **Scope & evidence status:** **Static PE32 disassembly, `.data`/`.rdata` constant verification, and encrypted `chaos.cfg` cross-check only.** This document does **not** claim live Wine/Win32 runtime observation (`live_equivalence`) or `live_replacement`.

---

## 1. `chaos.cfg` Parameters, Setters & Binary Defaults (`0x004e4f84..0x004e547a`, `0x00582210..0x005822c5`)

| Config Key | Setter VA | Global VA | `.data` Default | Loader Clamp | Retail `chaos.cfg` |
| --- | --- | --- | ---: | --- | ---: |
| `LightCurve` | `0x00582210` | `0x005f18d0` (`i32`) | `1` | `[0, 1000]` | `50` |
| `ColourFactor` | `0x00582220` | `0x005f18d4` (`i32`) | `1` | `[0, 1000]` | `50` |
| `LightPower` | `0x00582230` | `0x005f18d8` (`f64`) | `2.0` | `[0.0, 1000.0]` (`0x5c5380`, `0x5c6fd0`) | `2.2` |
| `ColourPower` | `0x00582250` | `0x005f18e0` (`f64`) | `2.0` | `[0.0, 1000.0]` | `2.2` |
| `UWLightCurve` | `0x00582270` | `0x005f18f8` (`i32`) | `1` | `[0, 1000]` | `40` |
| `UWColourFactor` | `0x00582280` | `0x005f18fc` (`i32`) | `1` | `[0, 1000]` | `60` |
| `UWLightPower` | `0x00582290` | `0x005f1900` (`f64`) | `2.0` | `[0.0, 1000.0]` | `2.2` |
| `UWColourPower` | `0x005822b0` | `0x005f1908` (`f64`) | `2.0` | `[0.0, 1000.0]` | `2.2` |
| `UWLightGradient` | inline | `0x00657fe4` (`i32`) | `0` (`.bss`) | `[0, 20]` (`0x14`) | `9` |
| `RedFactor` | map cfg `0x0052d9e4` | `0x005e15d8` (`f64`) | `-0.3` | double | `-0.3` |
| `GreenFactor` | map cfg `0x0052da23` | `0x005e15e0` (`f64`) | `+0.1` | double | `-0.1` |
| `BlueFactor` | map cfg `0x0052da62` | `0x005e15e8` (`f64`) | `+0.7` | double | `+0.6` |

---

## 2. Shade-Level Right-Shift Helper (`0x005822d0..0x00582315`)

Maps power-of-two shade table depth `N ∈ {2, 4, 8, 16, 32, 64, 128, 256}` to `7 - log2(N)` (`2→7`, `4→6`, `8→5`, `16→4`, `32→3`, `64→2`, `128→1`, `256→0`; any other input returns `0`), converting 7-bit lightmap brightness into a row index in `[0..N-1]`.

---

## 3. Exact Hill-Function Twilight Desaturation & Darkness Curve (`0x005824dc..0x00582710`)

Before filling the `N × 256` 16-bit palette LUT, `Chaos.exe` precomputes:
```text
lightCurvePow   (0x005f18e8) = pow(double(LightCurve),   LightPower)
colourFactorPow (0x005f18f0) = pow(double(ColourFactor), ColourPower)
```

For each shade row `s = 1 .. N` (with running numerator `esi` initialized to `127 * N` and decremented by `127` each row):
1. `darkness = (127 * (N + 1 - s)) // N` (row `1` = `127` darkest; row `N` = `127 // N` brightest).
2. `dPow = pow(double(darkness), LightPower)`.
3. For each 8-bit palette entry `(R, G, B) ∈ [0..255]³`:
   - **Exact `.rdata` luminance weights (`0x0058259c..0x005825bc`):**
     `luma = 0.30 * R + 0.59 * G + 0.11 * B` (`0x5c7870 = 0.30`, `0x5c7878 = 0.59`, `0x5c7868 = 0.11`).
   - For each channel `C ∈ {R, G, B}` independently (when `C == 0`, output stays `0`):
     ```text
     desatWeight = dPow / (dPow + colourFactorPow)
     C_desat     = C + (luma - C) * desatWeight
     brightScale = lightCurvePow / (lightCurvePow + dPow)
     C_out       = clamp(int(C_desat * brightScale), 0, 255)
     ```
   - **Row 1 hard black override (`0x005826a1..0x005826ad`):** For `s == 1`, `(R_out, G_out, B_out)` is unconditionally forced to `(0, 0, 0)`.
4. **Exact RGB555 vs. RGB565 packing (`0x005826d1..0x00582710`):**
   - Gated on `g_isRgb555 (0x006e1f88)`:
     - `g_isRgb555 != 0` (**RGB555**): `((((R & 0xf8) << 5) | (G & 0xf8)) << 2) | ((B >> 3) & 0x1f)`
     - `g_isRgb555 == 0` (**RGB565**): `((((R & 0xf8) << 5) | (G & 0xfc)) << 3) | ((B >> 3) & 0x1f)`

---

## 4. Exact Underwater Palette LUT & Binary Quirk (`0x005844e5..0x00584760`)

Invoked from `0x0046a310` → `0x0057daa0` → `0x00584430` with `(RedFactor, GreenFactor, BlueFactor)`:

1. **Precomputation quirk (`0x005844e5..0x0058455c`):**
   - Computes `uwLightCurvePow (0x005f1910) = pow(double(UWLightCurve), LightPower)` — **reads `g_lightPower (0x005f18d8)` instead of `g_uwLightPower (0x005f1900)`** (and likewise uses `g_lightPower` for `dPow = pow(darkness, LightPower)` at `0x00584552`)! Since retail `chaos.cfg` sets both `LightPower` and `UWLightPower` to `2.2`, the two coincide on retail media, but diverging them exposes the original bug.
   - Computes `uwColourFactorPow (0x005f1918) = pow(double(UWColourFactor), UWColourPower)` using `0x005f18fc` and `0x005f1908`.
2. **Post-curve RGB factor tint (`0x00584672..0x00584737`):**
   - Given post-Hill `(R, G, B)` with `sum = R + G + B`:
     - If `R > 0`: `R' = int(R + (R / sum) * (sum * RedFactor))`, sets flag `anyRG = true`.
     - If `G > 0`: `G' = int(G + (G / sum) * (sum * GreenFactor))`.
     - **Original quirk (`0x005846cf`):** Blue tint `B' = int(B + (B / sum) * (sum * BlueFactor))` executes iff `G > 0 || R > 0` (`anyRG` or fallthrough from `G > 0`); a pure-blue entry `(0, 0, B)` skips `BlueFactor`!
   - Clamps `(R', G', B')` to `[0, 255]` and packs to RGB555/RGB565 identically.
