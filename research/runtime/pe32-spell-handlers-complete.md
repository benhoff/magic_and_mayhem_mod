# Static PE32 Recovery: Remaining Special, Hazard, Totem & Debuff Spell Handlers (`Chaos.exe`)

- **Binary under inspection:** `working/game-nocd/Chaos.exe` (SHA-256 `40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`)
- **Encrypted config source:** `working/game-nocd/CFG/Encrypted/spells.cfg`
- **Verification tool:** `tools/verify-pe32-spell-handlers.py`
- **Automated tests:** `tests/test-pe32-spell-handlers.py`
- **Companion core-family doc:** `research/runtime/pe32-spell-effect-families.md`
- **Scope & evidence status:** **Static PE32 disassembly and binary-anchored CFG verification only.** This document does **not** claim live Wine/Win32 runtime observation (`live_equivalence`) or `live_replacement`.

## 1. Completion of the `0x0048b0f0` 41-Handler Spell Dispatch Table

In `Chaos.exe` (`40209ca7`), the master spell effect dispatcher at `0x0048b0f0` indexes all `103` spell IDs (`0..102`) through the byte table `0x0048ead0` and 32-bit handler table `0x0048ea2c`, mapping to **41 unique handler VAs**. Together with the 17 core/default handler VAs already recovered in `research/runtime/pe32-spell-effect-families.md` (summons `0..26`, `Fireball`, `Fire Attack`, `Super Fireball`, `Arrow` projectiles `93..96`, `Magic Arrow`, `Cure`, `Invisibility`, `Disenchant`, `Blood Lust`, `Unsummon`, `Haste`, `Iron Skin`, `Lightning`, `Chain Lightning`, `Storm Lightning`, and the no-op exit `0x0048ea10` for 28 unused IDs), this document recovers the **remaining 24 unique handler VAs** to reach **41 / 41 (100%) static handler coverage**.

### `SpellDef` Offsets Referenced (`base = 0x006b1260`, stride `0x2d1 = 721` bytes)

| Field | Relative Offset | Indexed Base VA | Notes |
| --- | --- | --- | --- |
| `ManaCost` | `+0x010` | `0x006b1270` | Refunded as `ManaCost << 8` (24.8 fixed-point mana) on failed casts via `AddMana (0x00507f00)` |
| `SpellStrength` | `+0x014` | `0x006b1274` | Used by `Meteor Shower (34)`, `Terror (76)`, `Subversion (54)`, etc. |
| `Damage` | `+0x165` | `0x006b13c5` | Used as damage for `Bury (38)` / `Magic Mist (77)` / `SPELL_102`, and uniquely as hyperbolic resist numerator `S = 75` for `Judgement (81)` |
| `Duration` | `+0x169` | `0x006b13c9` | Used by `Earthbind (44)`, `Lure (50)`, `Magic Mist (77)`, `Lucifer's Farewell (79)`, `Terror (76)`, `Bury (38)` |
| `DoMRCheck` | `+0x175` | `0x006b13d5` | Checked by `0x0048ec30` and inline resist blocks |
| `DoITCheck` | `+0x179` | `0x006b13d9` | Intelligence resist flag checked by `0x0048ec30` and inline resist blocks |
| `DoBRCheck` | `+0x17d` | `0x006b13dd` | Bravery resist flag checked by `0x0048ec30` (used by `Terror 76`, `Totem of Fear 91`) |
| `Radius` | `+0x181` | `0x006b13e1` | Radius enum (`SMALL`, `MEDIUM`, etc.) used by `Meteor Shower (34)` landing selection |

---

## 2. Shared Helper: `Spell::CheckResist(int strength, int resist)` (`0x0048ec30`)

Called directly by `Terror (76)` (`0x0048e6c4`) and inlined with identical arithmetic in `Subversion (54)`, `Bury (38)`, and `Judgement (81)`:

1. At `0x0048ec30..0x0048ec61`, reads `DoMRCheck (+0x175)`, `DoITCheck (+0x179)`, and `DoBRCheck (+0x17d)` for `this->spellId` (`0x4c(%ecx)`). If **all three flags are 0**, returns `1` immediately (no resist roll, spell always succeeds).
2. At `0x0048ec65..0x0048ec7a`, rolls `roll = (prng() & 0x7fffffff) % 100` (`0..99`).
3. At `0x0048ec9b..0x0048ecba`, computes integer percentage:
   $$\text{chance\_pct} = \left\lfloor \frac{100 \cdot S}{S + R} \right\rfloor$$
   using `(S * 5) * 5 << 2` divided unsigned (`div`) by `S + R`, and returns `1` iff `roll < chance_pct` (`cmp %eax, %esi; sbb %eax, %eax; neg %eax`).

---

## 3. Debuffs, Control & Target-Status Handlers

### 3.1 `Earthbind` (`SPELL_44`, `0x0048b722..0x0048b8c6`)
- **`spells.cfg`:** `ManaCost=10`, `Damage=50`, `Duration=12000`, `SpellStrength=60`, `DoMRCheck=TRUE`.
- **Exact duration formula (`0x0048b869..0x0048b87d`):**
  ```text
  duration_frames = SPELL[44].Duration / target->magicResist   // 12000 / target->0x84
  ```
  Unsigned 32-bit division (`xor edx, edx; divl 0x84(%ecx)`) passed directly to `Creature::ApplyEarthbind(duration)` at `0x00520fe0` (which cancels active flight via `0x00520e70` and sets grounded flag `0x92e(%esi) = 1`). Example: against a creature with `MR = 30`, `12000 // 30 = 400` frames (`20 s` at 20 Hz).
- Plays sound `0x2de`; if spell expires/fails, transitions to state `0x4a` (`0x0048b8ae`).

### 3.2 `Levitate` (`SPELL_80`, `0x0048bcd6..0x0048be83`)
- **`spells.cfg`:** `ManaCost=12`, `Duration=700`, `SpellStrength=60`, `Data1=3`.
- **Target guards (`0x0048bd56..0x0048bd7a`):** Rejects the target (playing fail sound `0x3f3` and refunding `ManaCost << 8` via `0x0048cbb0` → `0x0048d14f`) if any of:
  - `target->0x110 != 0` (already levitating/airborne state),
  - `target->0xa0 != 0` (immobile/status-locked),
  - `target->0xe4 == 0` (0 HP / dead).
- **Success path (`0x0048bd80..0x0048bdac`):** Calls `0x0050ab30` and `0x00522880` to activate levitation on the target creature, plays sound `0x2cc`, and spawns the attached levitation visual object (`0x54` bytes via `0x00597850` / `0x00547210`) when `target->0x798 == 0`.

### 3.3 `Subversion` (`SPELL_54`, `0x0048be83..0x0048c225`)
- **`spells.cfg`:** `ManaCost=30`, `SpellStrength=8`, `Data1=10`, `DoMRCheck=TRUE`.
- **Resist & wizard guard (`0x0048bf7d..0x0048c02a`):**
  - Performs inline hyperbolic MR check using `SpellStrength = 8` against `target->magicResist (0x84)`.
  - Explicitly rejects wizard species **`0`, `24` (`0x18`), `25` (`0x19`), `26` (`0x1a`)** (`0x0048bff3..0x0048c023`), jumping to failure (`0x0048c21d`).
- **Ownership transfer:** Transfers creature allegiance (`0x174`) to caster via `0x0051ec80` and updates hostility (`0x004656c0(100, casterTeam)`).

### 3.4 `Gorgon Stare` (`SPELL_46`, `0x0048c49a..0x0048c4b1`)
- **`spells.cfg`:** `ManaCost=15`, `Damage=80`, `Duration=5000`, `SpellStrength=50`, `Data1=30`, `DoMRCheck=TRUE`.
- Requires a valid target ID (`0x48(%ebp) != -1`), then transitions the spell actor to active stare state **`0x43`** via `SetSpellState (0x00494ab0)` (`0x0048c4a0..0x0048c4a7`).

### 3.5 `Lure` (`SPELL_50`, `0x0048d033..0x0048d198`)
- **`spells.cfg`:** `ManaCost=25`, `Duration=200`, `SpellStrength=8`, `DoMRCheck=FALSE`.
- **Effect (`0x0048d0b9..0x0048d145`):** Loads `SPELL[50].Duration` (`0x006ba09b = 200`), clears `target->0x788 = -1`, stores `target->0x780 = 200` (lure timer), raises hostility to caster team via `0x004656c0(100, casterTeam)`, plays sound `0x2da`, and completes spell (`0x004943f0`).
- **Missing/dead target refund (`0x0048d03a..0x0048d088`, `0x0048d14f..0x0048d193`):** Plays fail sound `0x3f3` and refunds `ManaCost << 8` (`25 << 8 = 6400`) to wizard casters (when `0x5c(%ebp) != 4`).

### 3.6 `Hypnotic Gaze` (`SPELL_97` & unused `SPELL_101`, `0x0048e5ca..0x0048e5ff`)
- **`spells.cfg`:** `SPELL_97`: `ManaCost=1`, `Duration=30`, `SpellStrength=20`; `SPELL_101`: `TextName=Unused`, `Damage=20`, `Duration=2400`, `Data1=60`.
- Requires both `targetId (0x48)` and `casterId (0x44)` to be valid (`!= -1`), resolves the caster creature via `0x004970b0`, and invokes `Creature::ApplyHypnoticGaze(targetId)` at `0x005159c0`.

### 3.7 `Terror` (`SPELL_76`, `0x0048e5ff..0x0048e8f3`)
- **`spells.cfg`:** `ManaCost=15`, `Duration=12`, `SpellStrength=25`, `Data1=10`, `DoBRCheck=True`.
- **Bravery resist check (`0x0048e696..0x0048e6cb`):**
  1. Reads target's species index via `0x00440030` and fetches `CreatureDef.Bravery` from `0x006a6545 + species * 1481` (`eax + 8 * 185 * eax`).
  2. Calls `Spell::CheckResist(SPELL[76].SpellStrength, bravery)` (`0x0048ec30`), which uses `DoBRCheck = TRUE` → `chance_pct = (100 * 25) // (25 + bravery)`.
  3. On success, evaluates line/distance with `SPELL[76].Duration (12)` via `0x004e1380` and drives the creature away from the spell origin.

### 3.8 `Sloth` (`SPELL_68`, `0x0048e986..0x0048ea10`)
- **`spells.cfg`:** `ManaCost=15`, `Duration=500`, `SpellStrength=300`.
- On initial impact state `6` (`0x0048e986`), allocates a persistent slow-field spell instance (`spellId = 0x44 = 68`) via `0x0049cdb0` + `0x00493f20(0x54, params)` and transitions to state **`0x4b`** (`0x0048e9fe`); on subsequent ticks updates the slow aura via `0x004930c0`.

---

## 4. Necromancy, Illusion & Sky/Ground Hazard Handlers

### 4.1 `Raise Dead` (`SPELL_52`, `0x0048c67f..0x0048ca26`)
- **`spells.cfg`:** `ManaCost=25`, `SpellStrength=15`, `Data1=75`.
- **Uniform 1-in-3 undead species roll (`0x0048c774..0x0048c8dc`):**
  Computes `roll = (prng() & 0x7fffffff) % 3` (`idiv` by `3`):
  - `roll == 0` → **Skeleton** (species `0x0b = 11`) at `0x0048c8dc`
  - `roll == 1` → **Zombie** (species `0x0e = 14`) at `0x0048c85a`
  - `roll == 2` → **Wraith** (species `0x0d = 13`) at `0x0048c7be`
- Each branch reserves/spawns with `0x0048f490(species)` and `0x0048f690(species, 0)` (`isIllusion = 0`).
- **Spawn-failure refund:** If `0x0048f690` returns `0` (blocked tile or cap reached), plays fail sound `0x3f3` and refunds `SPELL[52].ManaCost << 8` (`25 << 8 = 6400` fp8 mana) via `AddMana (0x00507f00)` when the caster is a wizard (`0x00411e50`).

### 4.2 `Illusion` (`SPELL_86`, `0x0048cba9..0x0048cd60`)
- **`spells.cfg`:** `ManaCost=12`, `SpellStrength=70`.
- Validates target creature (`0x48(%ebp) != -1`, alive `0xe4(%edi) != 0`), reads `target->species (0xa8(%edx))`, calls `0x0048f490(species)`, and spawns an illusion duplicate via `0x0048f690(species, 1)` (`push %ebx` with `ebx = 1` at `0x0048cd34` — the exact `isIllusion = 1` flag later queried by `Unsummon`!).
- If target is missing/dead or placement check `0x0048f490` fails, plays fail sound `0x3f3` and refunds `SPELL[86].ManaCost << 8` (`12 << 8 = 3072`).

### 4.3 `Bury` (`SPELL_38`, `0x0048d198..0x0048d49e`)
- **`spells.cfg`:** `ManaCost=22`, `Damage=35`, `Duration=3`, `SpellStrength=0`, `DoMRCheck=TRUE`.
- On initial impact states (`6`/`7`), spawns the ground fissure/explosion visual via `0x004a07e0` + `0x0049f5c0` using `Damage (35)` and `Duration (3)` (`0x0048d417..0x0048d46d`).
- On creature hit (`0x0048d35c..0x0048d3ea`), excludes wizard species (`0, 24, 25, 26`), runs inline hyperbolic MR check using runtime spell strength `0x60(%ebp)` against `target->magicResist (0x84)`, and on success calls `Creature::Bury (0x00515f30)` + plays sound `0x2db`.

### 4.4 `Judgement` (`SPELL_81`, `0x0048d49e..0x0048d679`)
- **`spells.cfg`:** `ManaCost=100`, `Damage=75`, `Duration=10`, `SpellStrength=0`, `DoMRCheck=TRUE`.
- **Critical static quirk (`0x0048d4ec..0x0048d56c`):** Unlike other MR-checked spells that read `SpellStrength (+0x14)` (which is `0` for `Judgement`), `Judgement` explicitly loads **`SPELL[81].Damage` (`0x006b13c5 = 75`)** into `%esi` as the hyperbolic numerator:
  $$\text{chance\_pct} = \left\lfloor \frac{100 \cdot 75}{75 + \text{MR}} \right\rfloor$$
- Excludes wizard species `0, 24, 25, 26` (`0x0048d578..0x0048d59d`), and if the roll passes calls `0x00520100(0, 20)` (`push 0x14; push 0`) to banish/destroy the creature. On area states (`6`/`7`), steps upward and transitions to state `0x45` (`0x0048d66b`).

### 4.5 `Magic Mist` (`SPELL_77`, `0x0048d679..0x0048d767`)
- **`spells.cfg`:** `ManaCost=10`, `Damage=40`, `Duration=600`, `SpellStrength=3`, `Data1=100`.
- On active tile placement (`0x0048d6b1..0x0048d6d4`), checks tile flag `0x40`, loads `SPELL[77].Duration` (`0x006beca6 = 600`), registers the mist cell via `0x005340b0(x, y, z, 600)`, and marks mist dirty flag `0x006a49cc = 1`.
- On states `6`/`7` (`0x0048d6e6..0x0048d75d`), spawns the mist burst effect (`0x004a07e0` + `0x0049f5c0`) with `Damage (40)` and burst count `5`.

### 4.6 `Gooey Blob` (`SPELL_33`, `0x0048d92f..0x0048db4c`)
- **`spells.cfg`:** `ManaCost=22`, `Damage=4`, `Duration=440`, `SpellStrength=60`, `Data1=18`.
- Checks terrain cell passability/occupancy below (`0x00490ea0`, `0x00491250` rejecting block type `0x10`, `0x0048eba0`), propagates down empty vertical tiles, and applies periodic contact damage (`SPELL[33].Damage = 4`) via `ApplyDamage (0x00514860)` over `Duration (440)`.

### 4.7 `Fire` (`SPELL_58`, `0x0048db4c..0x0048dc89`)
- **`spells.cfg`:** `ManaCost=20`, `Damage=10`, `Duration=0`, `SpellStrength=25`, `Radius=MEDIUM`, `Data1=10`.
- **Critical static quirk (`0x0048dbd5..0x0048dc05`):** When a creature occupies the cell above the flame (`z + 1`, non-immune per `0x004938c0`), `Fire` does **not** use `SPELL[58].Damage (10)` directly — instead it reads the creature's species index (`0x00440030`) and looks up **`CreatureDef.FireDamage` at `0x006a652d + species * 1481`**, passing that species-specific fire vulnerability straight into `ApplyDamage (0x00514860)`! Meanwhile `SPELL[58].Damage` (`0x006bb71f = 10`) is stored in `0x1da(%ebp)` (`0x0048db64`). On states `6`/`7` (`0x0048dc0f`), spawns the fire visual (`0x004a07e0`) reading `SPELL[58].Radius` (`0x006bb73b`).

### 4.8 `Meteor Shower` (`SPELL_34`, `0x0048e014..0x0048e25f`)
- **`spells.cfg`:** `ManaCost=40`, `Damage=80`, `Duration=250`, `SpellStrength=15`, `Radius=SMALL`.
- **Per-tick meteor spawn roll (`0x0048e014..0x0048e05a`):** Identical structure to `Storm Lightning`:
  $$\text{spawns\_meteor} \iff \text{prng}(0..99) < \text{SPELL}[34].\text{SpellStrength} \quad (15\% \text{ per tick})$$
- When triggered, allocates a meteor entity via `0x0049cdb0` (`0x00689498`) and chooses a random offset within `SPELL[34].Radius` (`0x006b13e1`).

### 4.9 `Tangle Vine` (`SPELL_35`, `0x0048e49b..0x0048e5ca`)
- **`spells.cfg`:** `ManaCost=10`, `Damage=5`, `Duration=1200`, `SpellStrength=5`, `Data1=5`.
- On initial impact states (`6`, `7`, `0x1e`), validates placement via `0x00489f90` (refunding via `0x0049a4a0` if invalid), copies `SPELL[35].Duration` (`0x006b767c`) into `0x50(%ebp)`, transitions to state **`0x38`**, plays sound `0x2c0`, and ticks vine growth/entangle via `0x00492450`.

### 4.10 `Tornado` (`SPELL_75`, `0x0048e8f3..0x0048e986`)
- **`spells.cfg`:** `ManaCost=30`, `Duration=200`, `SpellStrength=5`, `Data1=10`.
- On impact states (`6`/`7`), initializes `0x1d6(%ebp) = 0x24 (36)` (vortex phase threshold), rolls random direction `prng(0..1)` (`0x0048eb40(2, 0)`), and transitions to state **`0x09`**. On active ticks (`0x0048e900..0x0048e91e`), runs `0x00492b40` while `timer (0x58) < 36` and `0x00492de0` once `timer >= 36`.

---

## 5. Shared Totem/Aura Family, Wizard Equipment & Special Projectiles

### 5.1 Shared Totem & Aura Dispatcher (`0x0048d85b..0x0048d92f`)
Shared by **5 spells**: `Pestilence (65)`, `Totem of Life (69)`, `Guardian (70)`, `Totem of Fear (91)`, and `Lorelei (92)`.
- **Placement (`states 6, 7, 11` → `0x0048d8c9..0x0048d92a`):** Validates terrain/slot via `0x00489f90`, `0x004915d0`, and `0x004906f0` (refunding via `0x0048e462` on failure), snaps to tile center `(x*32+16, y*32+16, z*16)`, and enters state **`0x20`**.
- **Warmup (`state 0x20` → `0x0048d86d..0x0048d88f`):** Runs `0x0048fdd0`; refunds via `0x0049a4a0` if disrupted.
- **Active tick dispatch (`state 0x21` → `0x0048d894..0x0048d8c4`):**
  - `SPELL_70` (`0x46`, **Guardian**) → `0x00490ed0`
  - `SPELL_69` (`0x45`, **Totem of Life**) → `0x004912d0`
  - `SPELL_65` (**Pestilence**), `SPELL_91` (**Totem of Fear**), `SPELL_92` (**Lorelei**) → `0x004908a0`

### 5.2 Wizard Equipment Transformations (`Creature::EquipWizardMode` at `0x0051ff00`)
All three equipment spells validate target via `0x004970b0` + `0x00412aa0` (must be alive wizard/eligible target) and call `0x0051ff00(mode, spell_arg)`:

| Spell | ID | Handler VA | `mode` | `spell_arg` | Key `spells.cfg` Values | Extra Behavior |
| --- | --- | --- | --- | --- | --- | --- |
| **Excalibur** | `83` | `0x0048e25f` | `1` (`%ebx`) | `0` | `Mana=35`, `Dmg=15`, `Dur=200` | Plays sound `0x2ec`; refunds (`0x0049a4a0`) if `0x0051ff00` returns `0` |
| **Scythian Bow** | `78` | `0x0048e3e9` | `2` | `this` (`%ebp`) | `Mana=35`, `Dmg=9`, `Dur=0` | Transitions spell to state `0x34` before equipping; plays sound `0x2ef` |
| **Ornithopter** | `84` | `0x0048e37d` | `3` | `0` | `Mana=30`, `Dur=900`, `Data1=400` | Refunds (`0x0049a4a0`) if `0x0051ff00` returns `0` |

**Guards inside `0x0051ff00` (`0x0051ff06..0x0051ff34`):**
1. If `mode == 3` (**Ornithopter**) and `target->speciesDef->0x3c != 0` (already a flying species), returns `0` (rejected).
2. If `target->0x7cd == mode` (already wearing the exact same equipment mode), returns `0` (rejected).

### 5.3 `Lucifer's Farewell` (`SPELL_79`, `0x0048e2f3..0x0048e37d` + `0x00520690`)
- **`spells.cfg`:** `ManaCost=10`, `Damage=50`, `Duration=1`, `SpellStrength=8`, `Data1=2`.
- Rejects missing/dead/ineligible targets (or already-armed targets where `0x00492860` returns non-zero), enters state `0x49` on states `6, 7, 11, 30`, and arms the target via `0x00520690`:
  - `target->0x78c = target->hp (0xe4)` (stores creature's current HP as armed payload/flag),
  - `target->0x790 = g_gameTick (0x006c4830) + SPELL[79].Duration (0x006bf248 = 1)`,
  - plays arming sound `0x2cf` if `target->0x794 == 0`.

### 5.4 Unused Projectile/Debuff Slot (`SPELL_102`, `0x0048b3ee..0x0048b449`)
- **`spells.cfg`:** `TextName=Unused`, `ManaCost=1`, `Damage=20`, `Duration=0`.
- If `targetId == -1`, pushes `SPELL[102].Damage` (`0x006c330b = 20`) and jumps into `0x0048b457` (the shared area-damage tail of `Magic Arrow 98`). If a valid creature target exists, invokes `0x00515f70(spell->0x212)` on the target and completes (`0x004943f0`).

---

## 6. Effect State-Machine Sub-Handlers (`0x00494ab0` / `0x004970e0`, 500–999 B Group A)

Recovered from static disassembly of the 8 effect sub-handlers in the `500–999 B` band of `Chaos.exe` (`40209ca7`) and anchored in `tools/verify-pe32-spell-handlers.py`:

### 6.1 `Effect::TickFireSpread()` (`0x0048a540`, `TickEffect` case `14` / `0x0e`, `SPELL_58` Fire)
- Invoked at `0x00497ef1..0x00497f12` every `SPELL[58].SpellStrength` (`25`) ticks (`effect+0x1d6` reloads from `0x006b1274`).
- If the current cell `(x, y, z)` has `tileId == 0` or `(cell.flags & 0x10) != 0`, selects a random 4-way cardinal neighbor `(R250() & 3)` from the table at `0x005dda08` (`[(0,-1), (1,0), (0,1), (-1,0)]`), wraps toroidally in X/Y, and scans `z+1, z, z-1` (`z < mapZ && z+1 < mapZ`) for the first non-air cell with `(flags & 0x10) == 0`.
- Rolls `((R250() & 0x7fffffff) % 99 + 1) < TileDef[tileId].flammability (+0xa0)` (`0x0048a608`) and spawns a child fire effect `0x0e` via `0x00493f20`.

### 6.2 `Effect::Wrap2x2GooeyBlob()` (`0x0048ad20`, `InitEffect` case `25` / `0x19`, `SPELL_33` Gooey Blob)
- Invoked at `0x00495514..0x00495527` when Gooey Blob (`0x0048db2b`) lands on a `2×2` footprint creature (`speciesDef+0x8 == 2`) and `childCount (+0x11c) != 3`.
- Re-anchors the effect to the creature's root tile and spawns `3` linked sibling `0x19` effects at relative offsets `(+1, 0)`, `(0, +1)`, `(+1, +1)` with strength decremented by `SPELL[33].SpellStrength`.

### 6.2b `Effect::SpreadGooeyBlob()` (`0x0048aa50`, `TickEffect` `0x0048d99d`, `SPELL_33` Gooey Blob)
- Invoked at `0x0048d99d` every `SPELL[33].Data1` (`18`) ticks immediately after contact damage (`0x00514860`).
- Unsigned gate (`0x0048aa8a`): returns early if `remainingTicks (+0x1d2) < SPELL[33].SpellStrength` (`0x006b1274`, `60`).
- Scans the 8-way clockwise neighbor table at `0x005dda28` (`[(0,-1), (1,-1), (1,0), (1,1), (0,1), (-1,1), (-1,0), (-1,-1)]`) with toroidal X/Y wrap (`0x0040e650`, `0x004132e0`), probing `z+1, z, z-1` (`1 <= z < mapZ`, first match per `(nx, ny)`): accepts either `(here.tileId == 0 && below.tileId != 0 && below.classification_94 == 0x10 && (below.flags_b0 & 8) != 0)` or `(here.tileId != 0 && here.classification_94 != 0x10 && (here.flags_b0 & 8) != 0)`.
- Selects `idx = (R250() & 0x7fffffff) % candidateCount` (`0x0054e200`), allocates from pool `0x00689498`, clones `0x3f` dwords from `this+0x2c`, sets `childDuration (+0x50) = parentInitialDuration - SPELL[33].SpellStrength`, and initializes a `0x19` effect via `0x00493f20` (where `0x004954b0` flag `0x20` prevents stacking onto an existing blob cell).
- Implemented in `game/simulation/pe32_spell_handlers.hpp/.cpp` (`pe32EvaluateGooeyBlobSpread`) and wired into `apps/native-encounter/spell_catalog_effects.cpp` (`pulseStickyHazardZone`).

### 6.3 `Effect::SinkGraveyardColumn()` (`0x00492090`, `InitEffect` + `TickEffect` case `24` / `0x18`, `SPELL_52` Raise Dead)
- Invoked at `0x0048c9b0` when `SPELL_52` Raise Dead succeeds on a graveyard tile (`TileDef.flags_b0 & 4 != 0`).
- Walks downward through consecutive `flags_b0 & 4` layers (`depth`), computes `baseZ = startZ + 1 - depth`, triggers `0x004eb040(cellAboveBase, 0xff)`, then steps `3→2→1→0` every `3` ticks (`0x00498efc`): shifts `baseZ+2 → baseZ+1 → baseZ` downward via `0x004eb710`, and finally replaces `baseZ` with `TileDef[466].replacementTile (+0xa4)` (`0x0049231f`, offset `0x288ac = 466 * 0x164 + 0xa4`) and clears bit `0x04` (`flags_b0 &= ~4`) so the grave is permanently depleted.

### 6.4 `Effect::SnapToNearestValidGroundCell25()` (`0x00493530`)
- Invoked by `SPELL_81` Judgement (`0x0048d5e7`), `SPELL_76` Terror ground-cast (`0x0048e8d9` → `InitEffect(0x12)`), and `0x0049a0b0`/`0x0049a240` (`0x3d`).
- Walks the deterministic 25-entry clockwise 5×5 spiral at `0x005dffbc..0x005e0088` (`(0,0), (0,-1), (1,-1), …, (-1,-2)`) across `z+1, z, z-1` (`1 <= z < mapZ`) with toroidal X/Y wrap, selecting the first unoccupied cell (`creature == 0xffff && item == 0xffff`) with `(TileDef.flags_b0 & 8) != 0` and either `(tileId == 0 && below.tileId != 0 && below.classification_94 == 0x10)` or `(tileId != 0 && classification_94 == 1)`.

### 6.5 `Effect::TickJudgementAreaZap()` (`0x00493a20`, `TickEffect` case `69` / `0x45`, `SPELL_81` Judgement)
- If `ownerArmy (+0x212) == -1 && field54 == 4` (`0x00493a44`), resolves and caches the `"Wandering"` army index (`0x005e0180`) via `0x00466900`.
- Iterates all living non-wizard (`species ∉ {0, 24, 25, 26}`) creatures hostile to `ownerArmy` within `0x004e1380` 3D tile range `SPELL[81].Duration` (`10`), sets cooldown `effect+0x1d2 = 3` ticks (`0x00493b6b`), and spawns a `0x22` Judgement bolt effect from sky origin `(ex*32+16, ey*32+16, min((ez+4)*16, mapZ*16))`.

### 6.6 Presentation & Legacy Sub-Handlers Audited (No Native Simulation Gap)
- `0x00487d60` (`InitEffect` case `0`): 16-way toroidal sprite facing quantizer (`effect+0x1a6`, thresholds `12°/38°/52°/78°/90°`).
- `0x00488010` (`InitEffect` case `51`): 8-way toroidal sprite facing quantizer (`effect+0x1da`, thresholds `23°/68°/90°`).
- `0x0048f930` (`InitEffect` case `64` / `0x40`, EVT `0x00568ba4`): legacy `.wzd` INI file scanner (`wizards/<region><level><1..9>.wzd`, `[GENERAL] Name`) for scripted wizard spawns; replaced by native `CampaignMissionSession`/`ScenarioRunner` in pure-native builds.

---

## 7. Group 2 Spell & Hazard Mechanics (`250–499 B` Band)

Recovered from static disassembly of `Chaos.exe` (`40209ca7`) and anchored in `tools/verify-pe32-spell-handlers.py` (+10 `.text` anchors), implemented in `game/simulation/pe32_spell_handlers.{hpp,cpp}`, and wired into `apps/native-encounter/{spell_catalog_internal.hpp,spell_catalog_effects.cpp,spell_catalog_delivery.cpp,spell_catalog_advance.cpp,combat_ranged.cpp}`:

### 7.1 `Creature::ApplySlothCone()` (`0x0052a150`, via `0x004930c0..0x00493233` → `0x0052b230`, `SPELL_68` Sloth)
- Computes 8-way facing `dir` (`0x004eacc0`) from caster/start to effect tile, shifts cone origin 1 tile backward along `0x005dff1c[dir]` when `effectTile != casterTile`, and aims along `0x005dff5c[dir]`.
- Iterates **every** living creature regardless of team or magic resistance (`0x0052b230`): skips creatures on the exact origin tile, verifies `0x004e1400` 3D toroidal fine distance `< SPELL[68].SpellStrength` (`300` fine units), verifies `dot >= 0` and 60° half-angle cone `(dot * dot) * 4 >= |v|^2 * |d|^2`, then writes `creature+0x77c (status77c) = SPELL[68].Duration` (`0x006bd34d = 500`), clears `creature+0x778 (status778) = 0`, and sets `dirtyValue (+0x92e) = 1`.
- Fixed the pre-existing `status778` (Haste) / `status77c` (Sloth) swap across `spell_catalog_effects.cpp`, `strategic_ai_wizard_{tactics,offense}.cpp`, `wizards_ai.cpp`, `combat_{world_artifacts,movement_status}.cpp`, and `campaign_parity_auditor.cpp` so all callers agree with `0x0051fb10` / `0x0051fb30` / `0x0052a150`.

### 7.2 `Effect::ValidateAndDropFirePlacement()` (`0x0048a770`, `InitEffect` case `0x0e`, `SPELL_58` Fire)
- Rejects `z + 1 >= mapZ`, drops vertically through air (`tileId == 0 && z > 0`) onto the landed solid tile (rejecting empty air columns down to `z = 0`), then enforces `(cell.flags & 0x30) == 0`, `TileDef.burnTime (+0xc4) > 0` (`TerrainValidityRecord::unknown_b1[0x13..0x16]`), `z >= g_waterLevel (0x006c5c80)`, and top-face occlusion (`(flags_b0 & 0x20)` on both `z` and non-air `z + 1` rejects).

### 7.3 `Effect::SpreadTangleVineDir()` (`0x00492890`, called by `0x00492360` & `0x00492450`, `SPELL_35` Tangle Vine)
- `0x00492360` splits the initial Tangle Vine along perpendicular wall branches `(facing - 2) & 7` and `(facing + 2) & 7`; `0x00492890` steps along the 8-way clockwise table `0x005dfdf8` with toroidal XY wrap and scans `z+1, z, z-1` (`1 <= z < mapZ`) for the first walkable ground (`tileId == 0 && below.class94 == 0x10 && below.flags_b0 & 8`) or slope (`tileId != 0 && class94 != 0x10 && flags_b0 & 8`) layer up to `SPELL[35].Data1` (`5`) tiles per branch.

### 7.4 `Effect::FireScythianBowArrow()` (`0x004919d0`) & Target Scanner (`0x00491b30`, `SPELL_78` Scythian Bow)
- Hovering Scythian Bow (`0x004970e0` states `0x34`/`0x33`) operates autonomously while its owner moves or casts: scans every `30` ticks (`0x1e`), prefers wizard-forced target when `behavior == 3 || block784 != 0`, filters targets within `SPELL[78].Damage << 5` (`9 * 32 = 288` fine units, ballistic arc toggle `< 144`), scores candidates via `max(0, (35 - tileDist) * 20 - hp) + (isWizard ? 100 : 0) + ((R250 & 0x7fffffff) % 50)`, and launches `SPELL_98` (`0x62` Magic Arrow) at `SPELL[98].Speed` (`28`) without hijacking the creature ranged FSM (`Combat::effectiveRangedSpell`).

### 7.5 `Creature::EnterEntangledBehavior6()` (`0x0050cf30`, called by `0x00494ab0` / `0x004970e0`)
- Species `27` (Hermes) resets via `0x0050ab30`; rejects `prevBehavior (+0x5f0) == 8`, `mode (+0xa0) != 0`, `species == 22`, and unwinged levitating non-Ornithopter targets (`+0x798 != 0 && !canFly && equipMode != 3`).
- Does **not** exclude wizards (`0, 24, 25, 26`); clears `marker`, `blockDE3`, `block962`, `block963`, and `readiness`; decrements melee opponent `incoming (+0x668)` clamped `>= 0` when `engaged` (`action 10/20`); and enters `behavior = 6` when alive.

### 7.6 `Effect::DropToGroundSurface()` (`0x0048a0c0`, called by `0x00493530` / `0x00494ab0` / `0x0048b0f0`)
- Drops vertically while `tileId == 0 && z > 0`, lifts `z` by `+1` when landed `classification_94 == 0x10`, cancels/releases (`0x004943f0`) if resulting `z >= mapZ`, and snaps `fineZ = z * 16 + (class94 != 0x10 ? class94 : 0)`. Wired into `snapGroundSpellAnchor25` prior to `pe32SnapToNearestValidGroundCell25`.

---

## 8. Group 1 Spells & World Effects Mechanics (`100–249 B` Band)

Recovered from static disassembly of `Chaos.exe` (`40209ca7`) and anchored in `tools/verify-pe32-spell-handlers.py` (+10 `.text` anchors), implemented in `game/simulation/pe32_spell_handlers.{hpp,cpp}`, and wired into `apps/native-encounter/{spell_catalog_internal.hpp,spell_catalog.cpp,spell_catalog_effects.cpp,spell_catalog_terrain_lightning.cpp,spell_catalog_delivery.cpp,spell_catalog_advance.cpp,campaign_mission_traps.cpp}`:

### 8.1 `Creature::EnterTornadoAirborneState()` (`0x00521580`, 238 B, called by `0x00492de0` Tornado full vortex)
- Invoked at `0x00492eb7` when Tornado is in full-vortex phase (`elapsedTicks >= 36`) and octagonal horizontal distance `max(|dx|, |dy|) + |(|dx| - |dy|)| / 2 < 2`.
- Species `27` (Hermes) tail-jumps to `0x0050ab30` (vanish/reset); skips dead/dying (`+0x5f0 == 8`).
- Clears movement, combat, and ground-snare flags (`+0xb8b`, `+0xde3`, `+0x962`, `+0x963`, `+0x723`, `+0x722`, `+0x164`).
- When engaged (`+0x664 != 0`), clears `+0x664` and decrements target incoming attacker count (`+0x668`, clamped `>= 0`) on melee (`action == 0x0a`, target `+0x64c`) or ranged/alt (`action == 0x14`, target `+0x6a8`).
- Enters airborne vortex state `0x0f` (`15`) via `0x0050aa30(0xf)`.

### 8.2 `Effect::CounterEffectType1A()` (`0x00493e20`, 249 B, called by `0x00494ab0` at `0x004954a8`)
- Invoked on ground-targeted Lightning (`InitEffect` case `0x15` when `targetId == -1`).
- Refreshes `TileDef` (`+0x190`); if the struck cell is a non-air full solid block (`tileId != 0 && classification_94 == 0x10`), advances the query to `z + 1` (bounds-checked against `[0, mapDims)`).
- Walks the `cell+0x2` / `effect+0x1a0` linked list (rejecting `head == 0` or `>= poolCount`) for the first `EffectType == 0x1a` (26, active Gooey Blob), subtracts `[0x006bde8d]` (`SPELL[72].Damage = 90`) from remaining lifetime `+0x1d2`, and resets animation via `0x00464cb0`.

### 8.3 `WorldObject::ConvertToFallingEffect3D()` (`0x00543f30`, 231 B, called by `0x004ec8b0` at `0x004ec975`)
- Invoked on collapsing terrain cells for each static `WorldObject` in the `cell+0x6` list.
- Allocates an `Effect` slot (`0x0049cdb0`), builds `EffectInitParams` with `startSubcell = endSubcell = (x*32+16, y*32+16, z*16)`, `param+0x28 = 1`, `param+0x30 = 4`, copying `objectTypeId (+0x2a)` and payload dwords `+0x6a/+0x6e/+0x72/+0x76`, spawns **`EffectType 0x3d` (61)** via `0x00493f20`, and destroys the static `WorldObject` (`0x00543c60`, skipped if pool allocation fails). On landing (`0x0049a195`), snaps via `0x00493530` and restores the `WorldObject` (`0x00469170`).

### 8.4 `Effect::StepVerticalSway()` (`0x00493010`, 170 B, called by `0x00492de0` & `0x004970e0` at `0x00497a87`)
- Advances 8-phase counter `+0x1ea` (`(phase + 1) > 7 ? 0 : phase + 1`) and applies `table_5dfed4[child.z - parent.z] * table_5dfefc[phase]` where `0x005dfed4 = {-1, 3, 4, 5, 6, 7, 8, 9, 10, 12}` and `0x005dfefc = {-1, -1, 1, 1, 1, 1, -1, -1}` (zero net drift over 8 ticks) to each sub-effect's `subX (+0x14)` when `axis (+0x1ee) == 0` or `subY (+0x18)` otherwise.

### 8.5 `Effect::StepUpOneZCell()` (`0x004937c0`, 240 B, called by `0x0048b0f0` at `0x0048e8e0`)
- Invoked on `SPELL_76` Terror ground-cast immediately after `0x0048a0c0` + `0x00493530`.
- Guards unsigned `(z + 1) < mapZ`, unlinks from old cell (`0x00488330`), increments `z`, sets `subZ = z * 16`, refreshes cell/`TileDef` pointers (`+0x194`/`+0x190`), and links into `(x, y, z + 1)` with the inlined `0x004882b0` tail-append & `cell+0x8 &= ~0x80` logic.

### 8.6 `Effect::LinkToMapCell()` (`0x004882b0`, 118 B, called by `0x0048b0f0` & `0x00494ab0`)
- Rejects cells with `cell+0xb` bit `0x40` (`cell+0xa` flags bit `0x4000`) set without mutating state.
- Otherwise appends the effect index to the `cell+0x2` / `effect+0x1a0` singly-linked list (terminating `effect+0x1a0 = 0xffff` on non-empty tail append) and clears `cell+0x8` bit `0x80`.

- **Scope boundary:** Static PE32 disassembly + pure-native unit/encounter tests only. `live_equivalence` and `live_replacement` remain unpromoted for Group 2 and Group 1 behaviors until verified in a dedicated live Wine micro-diff run.
