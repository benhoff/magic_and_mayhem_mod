# Static PE32 Recovery: Sound-ID Dispatch, Spatial Attenuation & `Sounds.ini` Table (`Chaos.exe`)

- **Binary under inspection:** `working/game-nocd/Chaos.exe` (SHA-256 `40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`)
- **Sound index source:** `working/game-nocd/Sounds/Sounds.ini` (`MaxSimultaneousSounds=12`, `412` WAV IDs, `69` `[Randomised]` groups)
- **Verification tool:** `tools/verify-pe32-sound-dispatch.py`
- **Automated tests:** `tests/test-pe32-sound-dispatch.py`
- **Native comparison reference:** `audio/sound_catalog.{hpp,cpp}`
- **Scope & evidence status:** **Static PE32 disassembly and binary-anchored `Sounds.ini` parity verification only.** This document does **not** claim live Wine/Win32 runtime observation (`live_equivalence`) or `live_replacement`.

## 1. Three-Layer Audio Dispatch Architecture

1. **`PlaySpellCastSound(int spellId, x, y, z, isGlobal)` (`0x00571180..0x00571255`):**
   - Indexes spell IDs `1..102` (`dec %eax; cmp $0x65`) via byte table `0x00571298` and 16-entry jump table `0x00571258`, mapping **66 castable spells** to **15 cast sound IDs** (and storing the resolved ID in `0x006f3d90`).
   - If `isGlobal != 0` (`0x00571217`), bypasses 3D attenuation and calls **`SoundManager::PlaySoundId (0x0056f000)`** directly (`vol = 0`, `pan = 0`); otherwise delegates to **`PlaySound3D (0x00571310)`**.
2. **`PlaySound3D(soundId, x, y, z, dedupeFlag, ...)` (`0x00571310..0x005713c1`):**
   - **138 call sites** across `.text` (59 unique immediate sound IDs plus dynamic IDs).
   - If `dedupeFlag != 0`, queries `0x00572100` + `0x00571f80` to skip overlapping instances at the same location.
   - Calls **`Calc3DVolumeAndPan (0x005715b0)`** to compute DirectSound volume (`0x006f3da8`) and stereo pan (`0x006f432c`).
   - **Silence cutoff (`0x0057138e`):** If `vol_mb == -5000` (`0xffffec78`), drops the sound without calling DirectSound.
   - Otherwise calls **`SoundManager::PlaySoundId (0x0056f000)`** on singleton `0x006b0198`.
3. **`SoundManager::PlaySoundId(soundId, vol_mb, pan_mb, ...)` (`0x0056f000..0x0056f3ff`):**
   - **54 direct 2D/UI/global call sites** across `.text` (16 unique immediate sound IDs).
   - **Step 1 — `[Randomised]` group expansion (`0x0056f036..0x0056f0a9`):** Binary-searches (`bsearch` at `0x0059e593`, comparator `0x0056ffb0`) the sorted `[Randomised]` group table (`0x240(%ebp)`, count `0x244(%ebp)`). If matched, selects variant `members[(prng() & 0x7fffffff) % count]` (`0x0056f080..0x0056f0a6`).
   - **Step 2 — Loaded WAV lookup & fallback (`0x0056f0a9..0x0056f0f6`):** Binary-searches the sorted WAV ID table (`0x238(%ebp)`, count `0x23c(%ebp)`). **If not found, unconditionally substitutes fallback ID `410` (`0x19a` = `'Generic impact'` in `Sounds.ini`)** at `0x0056f0f1` (`mov $0x19a, %esi`).

---

## 2. Exact `PlaySpellCastSound` (`0x00571180`) Table (66 Spells → 15 Sound IDs)

| Cast Sound ID | Hex | `Sounds.ini` Entry | Spell IDs (`0x00571298` / `0x00571258`) |
| --- | --- | --- | --- |
| `6` | `0x006` | `Dog gaze` | `97` (Hypnotic Gaze) |
| `35` | `0x023` | `Dragon breath fire` | `99` (Fire Attack) |
| `71` | `0x047` | `Centaur spear swipe` | `95` (Spear projectile) |
| `95` | `0x05f` | `Manticore quill` | `96` (Quill projectile) |
| `394` | `0x18a` | `COC ranged combat` | `102` (Unused ranged/debuff) |
| `415` | `0x19f` | `[Randomised] -> 440, 441` (Elf bow) | `93` (Arrow) |
| `418` | `0x1a2` | `Generic whoosh` | `94` (Heavy projectile) |
| `701` | `0x2bd` | `Generic spell cast` | `1..23` (all creature summons), `33, 35, 38, 43, 44, 46, 50, 52, 54, 58, 65, 68, 69, 70, 75, 76, 82, 86, 91` (42 spells) |
| `708` | `0x2c4` | `Fireball` | `62, 71, 89` (Fireball & Super Fireball) |
| `715` | `0x2cb` | `Judgement` | `81` (Judgement) |
| `717` | `0x2cd` | `Lorelei` | `92` (Lorelei) |
| `738` | `0x2e2` | `Teleport` | `55` (Teleport) |
| `739` | `0x2e3` | `Magic mist` | `77` (Magic Mist) |
| `749` | `0x2ed` | `[Randomised] -> 740, 741, 742` (Particle) | `41, 42, 74, 78, 79, 80, 83, 84, 85` (Cure, Blood Lust, Iron Skin, Scythian Bow, Lucifer's, Levitate, Excalibur, Ornithopter, Invisibility) |
| `751` | `0x2ef` | `Magic bow` | `98` (Magic Arrow) |

### Key Parity Observations vs `audio/sound_catalog.cpp`
- `Chaos.exe` separates **cast sound** (`0x00571180` — e.g. `701` Generic spell cast for summons/debuffs/hazards, `749` Particle for targeted buffs/equipment, `708` for Fireball/Super Fireball, `751` for Magic Arrow, `6` for Hypnotic Gaze) from **impact/effect sound** (`0x00571310` inside `0x0048b0f0` — e.g. `726` Summon creature, `732` Cure, `705` Blood Lust, `712` Invisibility, `714` Iron Skin, `716` Levitate, `718` Haste, `734` Earthbind, `730` Lure, `731` Bury, `733` Disenchant/Disbelieve, `737` Subversion, `748` Excalibur, `751` Scythian Bow, `1011` Spell fail).
- `audio/sound_catalog.cpp` currently assigns some impact cues directly to `p.cast` (e.g. `726` instead of `701` for summons, `1026`/`1013` instead of `708` for `62`/`89`, `1031` instead of `751` for `98`, `713` instead of `6` for `97`). This table records the exact PE32 cast/effect split for future audio alignment.

---

## 3. Exact 3D Spatial Attenuation, FOW Muffling & Stereo Pan Math (`0x005715b0..0x00571918`)

### 3.1 Distance Attenuation (`0x00571773..0x005717ac`, `0x0057190e..0x00571918`)
Let `dist = distance_2d(dx, dy) // 2` (`call 0x004eac10; sar 1`) and `max_range = this->0x10`:
- If `dist > max_range`: **`vol_mb = -5000`** (`0xffffec78`, silence cutoff).
- Otherwise (signed truncating division toward zero):
  $$\text{vol\_mb} = \operatorname{trunc}\!\left(\frac{(\text{max\_range} - \text{dist}) \cdot 5000}{\text{max\_range}}\right) - 5000$$
  (`0 mB` at `dist = 0`; `-5000 mB` at `dist = max_range`).

### 3.2 Fog-of-War Sound Muffling (`0x005717ae..0x00571826`)
When FOW muffling is enabled (`0x005e1404 != 0`), reads signed tile visibility `fow = int8(fow_grid[x, y, z >> 1])`. If `fow < threshold` (`this->0x18`):
$$\text{vol\_mb} = \operatorname{trunc}\!\left(\left(1.0 - \frac{\text{fow} - \text{threshold}}{-127 - \text{threshold}}\right) \cdot (\text{vol\_mb} + 5000) - 5000.0\right)$$
Using `0x005c5388 = 1.0f`, `0x005c7708 = 5000.0f`, and `0xffffff81 = -127`. If the muffled volume drops to `<= -5000`, skips pan computation and returns silent (`-5000`).

### 3.3 Isometric Rotation-Aware Stereo Pan (`0x0057182c..0x0057190b`)
Switches on camera rotation `rot = 0..3` (`0x00689961`):
- `rot == 0`: `screen_dx = trunc((dx - dy) / 2)`
- `rot == 1`: `screen_dx = trunc((dx + dy) / 2)`
- `rot == 2`: `screen_dx = -trunc((dx - dy) / 2)`
- `rot == 3`: `screen_dx = -trunc((dx + dy) / 2)`

Let `pan_range = this->0x14`:
- If `abs(screen_dx) >= pan_range`: clamped to **`+3333 mB`** (if `screen_dx > 0`) or **`-3333 mB`** (if `screen_dx <= 0`).
- Otherwise:
  $$\text{pan\_mb} = \operatorname{trunc}\!\left(\frac{3333 \cdot \text{screen\_dx}}{\text{pan\_range}}\right)$$
  Note that `Chaos.exe` caps stereo pan at **`±3333` hundredths of a dB** (`±33.33 dB`), not DirectSound's `±10000` full scale!

---

## 4. Complete Corpus Audit (`87` Immediate PE32 Sound IDs vs `Sounds.ini`)

Scanning all immediate sound-ID pushes across `0x00571180`, `0x00571310` (138 sites), and `0x0056f000` (54 sites) yields **87 unique sound IDs**:
- **86 / 87** resolve directly in `working/game-nocd/Sounds/Sounds.ini` (75 direct WAV entries + 11 `[Randomised]` groups: `192, 198, 252, 279, 415, 509, 702, 749, 808, 903, 1026`).
- **1 authentic binary quirk (`1024 = 0x400` at `0x00513ece` → `call 0x00571310`):** Sound ID `1024` is absent from `Sounds.ini`, so `0x0056f0f1` deterministically falls back to **`410` (`'Generic impact'`)**.
