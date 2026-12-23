# Static PE32 Recovery: Quick-Battle Setup (`QuickBattleSetup.cfg`) & Magic-Item Weighted Selection (`mitems.cfg`) (`Chaos.exe`)

- **Binary under inspection:** `working/game-nocd/Chaos.exe` (SHA-256 `40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`)
- **Config sources:**
  - `working/game-nocd/CFG/QuickBattleSetup.cfg` (`[DEFAULTS-SINGLE]`, `[DEFAULTS-MULTIPLAYER]`)
  - `working/game-nocd/Interface/SinglePlayerBattle/screen (Single Player Battle).cfg` (`[SLIDERBAR_1..17]`)
  - `working/game-nocd/Interface/MultiplayerBattleSetup/screen (MultiPlayer Battle Create).cfg` (`[SLIDERBAR_1..13]`)
  - `working/game-nocd/CFG/Encrypted/mitems.cfg` (`[Item_0]..[Item_20]`) & `working/game-nocd/CFG/mitt.cfg` (`STR_00..STR_20`)
- **Verification tool:** `tools/verify-pe32-quickbattle-mitems.py` (`19` `.text` anchors + `.data` key strings + installed `QuickBattleSetup.cfg`, slider bounds, decrypted `mitems.cfg`, and `mitt.cfg` cross-verification)
- **Automated tests:** `tests/test-pe32-quickbattle-mitems.py`
- **Scope & evidence status:** **Static PE32 disassembly and binary-anchored config/formula verification only.** This document does **not** claim live Wine/Win32 runtime observation (`live_equivalence`) or `live_replacement`.

---

## 1. Magic-Item 3-Alignment Spell Table & Weighted Selection (`CFG/Encrypted/mitems.cfg`, `0x00574d40..0x005753d6`)

### 1.1 3-Alignment Spell Mapping Table (`0x00574d40..0x00574e7a`, global table `0x006f4c08`)
- Loops over **`25` slots (`0..24`, `cmp $0x19, %eax`, stride `0x0c` = 12 bytes = `{LawSpell, NeutralSpell, ChaosSpell}`)**, reading `[Item_<i>]` keys `LawSpell` (`0x005f10b4`), `NeutralSpell` (`0x005f10a4`), and `ChaosSpell` (`0x005f1098`) from decrypted `cfg/mitems.cfg` (`0x005f10d0` via `0x004e3d10`).
- **Spell-ID sentinel clamp (`0x00574dcd..0x00574ddc`, repeated for Neutral and Chaos):**
  - If `spell_id <= -1` or `spell_id >= 92` (`0x5c`), replaces with **`92` (`0x5c` = `NO_SPELL` sentinel)**.
  - In installed `mitems.cfg`, `[Item_15]` (`Calundronius`) explicitly sets `LawSpell = 92` (the exact `NO_SPELL` sentinel).

### 1.2 `SelectionWeight` Loader & `[0, 100]` Clamp Quirk (`0x00574f50..0x005751ad`)
- Loops **`0..20` (`cmp $0x15, %ebx` = `21` ingredients**, matching `CFG/mitt.cfg` `STR_00..STR_20`: Alectorius through Diamond).
- Reads `[Item_<i>]` key `SelectionWeight` (`0x005f10c0`) and clamps strictly to **`[0, 100]` (`0x64` at `0x00574ff6..0x00575010`)**:
  - Negative/zero values map to `0` (`test %eax, %eax; setle %cl; dec %ecx; and %ecx, %eax`).
  - Values `>= 100` clamp to **`100`** (`cmp $0x64, %eax; jl; movl $0x64`).
- **Confirmed 1998 binary quirk:** Installed `mitems.cfg` sets `[Item_1]` (`Brimstone`) = `150`, `[Item_3]` (`Mandrake`) = `200`, and `[Item_4]` (`Holly`) = `150`, but `0x00575000..0x00575010` clamps all three down to **`100`** (reducing total 21-item weight from `1,690` raw to **`1,490`** effective).

### 1.3 Mana-Filtered Weighted Without-Replacement Sampler (`0x005751b0..0x005753d6`)
Called with a `manaLimit` (`0xf0(%esp)`) and requested draw count (`*outCount`):
1. Calls `0x00574f50` to load the 21 clamped weights and lazily loads the 25-slot 3-alignment spell table at `0x006f4c08` via `0x00574c70`.
2. **Candidate eligibility filter (`0x00575284..0x005752fe`):**
   - For each ingredient `i` in `0..20`:
     - Skips if `weight[i] == 0`.
     - Looks up `LawSpell`, `NeutralSpell`, and `ChaosSpell` in the global spell descriptor table `0x006b1270` (**stride `721` = `0x2d1` bytes**, computed as `(((c * 5) * 9) << 4) + c`).
     - Rejects the ingredient if **any** of its three alignment spells has `castingCost > manaLimit` (unsigned `ja 0x575398`).
     - Otherwise records `(itemId = i, weight = weight[i])` and adds `weight[i]` to `totalWeight`.
3. **Weighted sampling without replacement (`0x00575313..0x00575394`):**
   - Repeats up to `*outCount` times (stopping early and writing the actual drawn count back to `*outCount` at `0x005753ac` if the eligible pool empties):
     - Draws `r = (R250(0x006574c8) & 0x7fffffff) % totalWeight` (`0x0054e200`).
     - Scans remaining entries (skipping consumed slots marked `-1`), accumulating `cum += weight`, selecting the first entry with **`r < cum`**.
     - Marks slot consumed (`-1`), writes `itemId` byte to output buffer, and subtracts `weight` from `totalWeight`.

---

## 2. Quick-Battle Setup (`CFG/QuickBattleSetup.cfg`, `0x004adaf4..0x004ae6a8` SP & `0x004ba584..0x004bb1c2` MP)

Both Single-Player (`[DEFAULTS-SINGLE]` `0x005e093c`) and Multiplayer (`[DEFAULTS-MULTIPLAYER]` `0x005e10fc`) persist and reload the **exact same 14 global settings** at **`0x006c3758..0x006c378c`**. Each of the 13 slider-backed keys is clamped strictly into `[slider->0x65 (minValue), slider->0x69 (maxValue)]` loaded from `screen (Single Player Battle).cfg` / `screen (MultiPlayer Battle Create).cfg`, while `regionIndex` (`0x006c3758`) is stored unclamped:

| Global VA | Key (`QuickBattleSetup.cfg`) | Slider | Min | Max | Step | SP Default | MP Default |
| --- | --- | --- | ---: | ---: | ---: | ---: | ---: |
| `0x006c375c` | `mana` | `SLIDERBAR_1` | `50` | `200` | `10` | `120` | `120` |
| `0x006c3760` | `health` | `SLIDERBAR_2` | `100` | `800` | `20` | `400` | `400` |
| `0x006c3764` | `magicItems` | `SLIDERBAR_3` | `0` | `21` | `1` | `15` | `10` |
| `0x006c3768` | `selectionTime` | `SLIDERBAR_4` | `30` | `3000` | `10` | `200` | `100` |
| `0x006c376c` | `lawTalisman` | `SLIDERBAR_5` | `0` | `7` | `1` | `3` | `2` |
| `0x006c3770` | `neutralTalisman` | `SLIDERBAR_7` | `0` | `7` | `1` | `3` | `2` |
| `0x006c3774` | `chaosTalisman` | `SLIDERBAR_6` | `0` | `7` | `1` | `3` | `2` |
| `0x006c3778` | `gameTime` | `SLIDERBAR_8` | `0` | `240` | `5` | `45` | `45` |
| `0x006c377c` | `lives` | `SLIDERBAR_9` | `1` | `20` | `1` | `1` | `1` |
| `0x006c3780` | `placesOfPower` | `SLIDERBAR_10` | `0` | `15` | `1` | `4` | `4` |
| `0x006c3784` | `manaSprites` | `SLIDERBAR_11` | `0` | `50` | `1` | `5` | `5` |
| `0x006c3788` | `Artefacts` | `SLIDERBAR_12` | `0` | `50` | `5` | `5` | `5` |
| `0x006c378c` | `ControlLimit` | `SLIDERBAR_13` | `0` | `30` | `1` | `20` | `15` |
| `0x006c3758` | `regionIndex` | *(unclamped)* | — | — | — | `1` | `1` |

- **Single-Player Handicap Sliders (`SLIDERBAR_14..17`):** `minValue = 0`, `maxValue = 50`, `step = 5` (4 wizard slots).
- **Quick-Battle Spellbox Skip Gate (`0x004ae670..0x004ae6a8`):**
  - Before entering the pre-battle Spellbox selection screen, checks `magicItems (0x006c3764) == 0` OR (`lawTalisman == 0 && neutralTalisman == 0 && chaosTalisman == 0`); if either holds, bypasses the Spellbox phase directly (`je 0x004ae823`).

---

## 3. Quick-Battle / Multiplayer World-Object Placement (`Map::DeployQuickBattleArtefacts`, `0x004eff00..0x004f0312`)

Invoked from map setup (`0x004eda90`) whenever `gameMode == 1 || 2` (Single-Player Quick Battle / Multiplayer), whereas Campaign (`gameMode == 0`) invokes `0x004efc80`:

1. **Object weight table (`0x004eff4c..0x004eff72`):** Sums `ObjectSpec::Weighting (+0x1c)` across object IDs **`0..96`** (`< 0x61`, `0x006b1250`, stride `0x20`).
2. **Marker scan (`0x004eff74..0x004f019a`):**
   - `marker.kind == 6`: collects random-artifact candidate cells, skipping non-zero tiles whose `TileDef + 0x94 == 0x10`.
   - `marker.objectId == 0x32`: probes the 4 cardinal neighbors `(0,-1), (-1,0), (0,1), (1,0)` (`0x005e4380`) for `TileDef + 0xb0 & 0x10` on both `z` and `z + 1`, attaching `doors.ani` (`0x006c4518`) to the upper cell when `!(cell + 0xa & 0x08)` (adding `+8` to direction index when upper tile ID is in `0xc9..0xcc`).
3. **Weighted R250 placement (`0x004f019f..0x004f02aa`):** Clamps `QuickBattle.Artefacts (0x006c3788)` to `<= candidateCount`, picks each object ID `0..96` by weighted R250 roll (`0x0054e200`), retries up to `2 * candidateCount` times for an unoccupied candidate cell (`cell + 6 == -1`), and increments `map->popCount (+0x7f8)` whenever Mana Sprite (`0x13 = 19`) is placed.
4. **Mana Sprite backfill (`0x004f02b0..0x004f02e9`):** While `map->popCount < MaxManaSprites (0x006a2890)` (bounded by retry budget `map + 0x80`), invokes `0x004f7540` to populate remaining Mana Sprites.
