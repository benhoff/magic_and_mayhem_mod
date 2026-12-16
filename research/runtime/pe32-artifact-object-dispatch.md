# Static PE32 Recovery: `objects.cfg` Loader & Runtime Artifact/Object Dispatch (`0..122`)

- **Target binary:** `working/game-nocd/Chaos.exe` (No-CD build `40209ca7`)
- **SHA-256:** `40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168` (`2,076,755` bytes)
- **Installed data cross-checked:** `CFG/Encrypted/objects.cfg` (`123` entries `OBJECT_0..OBJECT_122`) and `CFG/battletooltip.cfg` (`STR_98..STR_181`)
- **Reproducible verifier:** [`tools/verify-pe32-artifact-objects.py`](../../tools/verify-pe32-artifact-objects.py) and [`tests/test-pe32-artifact-objects.py`](../../tests/test-pe32-artifact-objects.py)

> **Scope and proof boundary:** This document records **static PE32 disassembly and installed `objects.cfg` / `battletooltip.cfg` inspection** only. It recovers the exact `objects.cfg` loader (`0x005446a0`), 32-byte `ObjectSpec` layout and clamps, all four runtime artifact/object dispatch jump tables (`0x00468582`, `0x00468778`, `0x00468b35`, `0x00469329`), individual artifact handlers, and concrete combat/magic buff consumers. Static recovery does **not** establish live runtime observation, `live_equivalence`, or `live_replacement` proof.

---

## 1. `g_objects` Manager (`0x006b1248`) & `objects.cfg` Loader (`0x005446a0`)

`Chaos.exe` initializes `g_objects` at `0x006b1248` via `0x005446a0` (called from `0x004e99a3`):

- `0x006b1248` (`+0x00`): live world object instance array, stride `0x7e` (`126` bytes).
- `0x006b124c` (`+0x04`): live world object instance count.
- `0x006b1250` (`+0x08`): `ObjectSpec*` array parsed from `CFG/Encrypted/objects.cfg`, stride **`0x20` (`32` bytes)**, max `500` (`0x1f4`).
- `0x006b1254` (`+0x0c`): `NumberOfObjects` (`123` for installed `objects.cfg`).

Every numeric field is stripped at `;` (`strchr(..., ';')`), parsed via `atoi` (`0x0059c5a4`), and clamped on load:

| Offset | `objects.cfg` Key | Loader VA | Clamp / Encoding | Important Installed-Data Consequence |
| --- | --- | --- | --- | --- |
| `+0x00` | `Data1` | `0x005448b5` | `[0, 1000]` (`0x3e8`) | Six buff artifacts (`7, 8, 17, 21, 24, 26`) specify `Data1=1200` in `objects.cfg`, which **clamps to `1000` ticks** (`50s` at 20 Hz)! `OBJECT_50` (`-1`) clamps to `0`. Floating-point effigy `Data1` values (e.g. `OBJECT_62 = 15.6666666666667`) truncate toward zero via `atoi` (`15`). |
| `+0x04` | `Data2` | `0x0054493f` | `[0, 1000]` (`0x3e8`) | Radius / duration / chance parameter (e.g. Bell `200`, Syrinx Pipes `80`, Thor's Hammer `20`). |
| `+0x08` | `Data3` | `0x005449ca` | `[0, 100]` (`0x64`) | Thor's Hammer `Data3=10` (secondary effect parameter). |
| `+0x0c` | `Data4` | `0x00544a42` | `[1, 6]` | Initial inventory charges. Even `Data4=0` on `OBJECT_85..OBJECT_122` clamps to `1`. |
| `+0x10` | `Occurance` | `0x00544ae2` | `[1, 100]` (`0x64`) | World spawn occurrence budget. |
| `+0x14` | `UsedBy` | `0x00544b67` | `NONE=0`, `WIZARD=1`, `CREATURE=2` | String-compared against `"NONE"`, `"CREATURE"`, `"WIZARD"` (`0x0059db40`). |
| `+0x18` | `AnimNum` | `0x00544bfd` | `[1, 999]` (`0x3e7`) | `AnimNum=0` on unused entries clamps to `1`. |
| `+0x1c` | `Weighting` | `0x00544c7b` | `[0, 999]` (`0x3e7`) | Random loot table weight (`0` disables random drops). |

---

## 2. All Four Runtime Object Dispatch Switch Tables

### 2.1 Switch 1 — Wizard World Pickup (`0x00468571..0x00468588`, IDs `0..122`)

Uses a 123-byte index table at `0x00468a08` and 32-bit handler table at `0x004689f0`:

| Handler VA | Object IDs | Behavior |
| --- | --- | --- |
| `0x004686d2` | `0, 1, 2, 3, 4, 6` | **Food:** heals wizard by **`Data1 * 4` HP** (`shll $2`, clamped to max HP via `0x005075f0`). Object `5` (`Unused`) is **excluded**. |
| `0x00468597` | `19` | **Mana Sprite:** inserts into inventory (`0x005097b0(..., flag=1)`) and calls `0x00507fa0(wizard, slot, Data1 << 8)` (`30 << 8` fp8). |
| `0x00468589` | `50` | **Chest:** calls `OpenChest (0x004681f0)`. |
| `0x00468680` | `53..56` | **4 Scrolls:** calls `0x004db080(Data1 - 1)` (scroll reader UI) and destroys world object (`0x00543c60`). |
| `0x0046869b` | `97..122` | **26 Campaign Relics / Special Pickups** (including `120` Grail, `121` Golden Fleece, `122` Emerald Tablet): inserts with `flag=0`, spawns pickup effect `0x58` via `0x004680f0`, destroys world object. |
| `0x0046873d` | `5, 7..18, 20..49, 51..52, 57..96` | Standard inventory pickup. |

### 2.2 Switch 2 — Creature World Pickup (`0x0046875d..0x0046877e`, IDs `0..50`)

Gated at `0x0046875d` by `spec.UsedBy == 2` (`CREATURE`). Uses a 51-byte index table at `0x00468a90` and 32-bit handler table at `0x00468a84`:

| Handler VA | Object IDs | Behavior |
| --- | --- | --- |
| `0x0046877f` | `0, 1, 2, 3, 4, 6` | **Food:** if creature `ArtifactUse` bit `0x2` (Eat) is set, heals **`Data1 * 4` HP** (`shll $2`) and spawns effect `0x26`; otherwise falls back to `0x004688d5` checking bit `0x4` (Pickup). |
| `0x0046897b` | `50` | **Chest:** if creature `ArtifactUse` bit `0x8` (Open Chest) is set, calls `OpenChest (0x004681f0)`. |
| `0x004689a6` | `5, 7..49` (and `>50`) | If creature `ArtifactUse` bit `0x4` (Pickup) is set, calls `0x00467fe0` (creature inventory pickup). |

Both pickup paths emit **Scenario Script Event Type `6` (`Object Picked Up`)** at `0x004689de`.

### 2.3 Switch 3 — Main Inventory Activation `UseItem` (`0x00468b10`, IDs `0..84`)

Takes `(ecx = actor, edx = InventorySlot*)`, where `InventorySlot` stores `+0x00 objectId`, `+0x04 Data1`, `+0x08 Data2`, `+0x0c Data3`, `+0x10 charges`. Dispatches `objectId <= 0x54` (`84`) via an 85-byte index table at `0x00468fa8` and 32-bit handler table at `0x00468f48`. Successful uses jump to `0x00468bb9`, which decrements `charges = max(0, charges - 1)` and emits **Scenario Script Event Type `7` (`Object Used`)** via `0x00564e90`.

| Object ID(s) | Canonical Name (`battletooltip.cfg`) | Handler VA | Exact Static PE32 Behavior |
| --- | --- | --- | --- |
| `0..4, 6` | Meat, Bread, Fruit, Fish, Wine, Pie | `0x00468b3c` | Spawns food consumption effect `0x26` with `slot->Data1` (world pickup heals `Data1 * 4` HP: Meat `100`, Bread `60`, Fruit `40`, Fish `80`, Wine `120`, Pie `200`). |
| `7` | Gauntlet of Might | `0x00468df7` | Plays sound `0x2eb` and calls `0x00522200(actor, Data1)` (`1000` clamped ticks), setting `actor+0x81d`. Grants **`4x` outgoing melee damage** (`0x0050c67e`: `leal (,%edx,4)`) and **`/4` incoming damage** (`0x005148c7`: signed `/ 4` in `ApplyDamage`). |
| `8` | Cloak of Invisibility | `0x00468d0e` | Calls `SetInvisibility (0x00518080, Data1)` (`1000` clamped ticks), setting `actor+0x8c`. |
| `9` | Shifting Sands | `0x00468d1e` | Calls `0x00466d70(actor, Data1)` (`20` tiles): random teleport within `[x-20, x+20] x [y-20, y+20]`, clamped to map bounds. |
| `10` | Thor's Hammer | `0x00468f0e` | Calls `0x00466f40(actor, slot->Data2)` (`20` tiles): finds **nearest** living hostile within `Data2` tiles + LOS (`Data2 << 5`), spawns effect `0x39` with `OBJECT[10].Data3` (`10`) and `0x14` (`20`). Fails (plays buzzer `0x3f3`, no charge spent) if no target in range/LOS. |
| `11` | Campaniform Bell | `0x00468d4a` | Calls `0x004671c0(actor, Data1=20, Data2=200)`: plays sound `0x2e9` and calls `0x0050d060(creature, 200, 0, 0)` (sets stun/sleep timer `+0x9c = 200` ticks) on every living creature within `20` tiles. |
| `12` | Dragon's Teeth | `0x00468c33` | Calls `0x004672c0(actor)`: checks wizard creature cap (`+0x8f5 < +0x8f1`) and summons a **Skeleton** (`species = 11 / 0xb`) via summon effect `0x29`. |
| `13` | Drum of Convocation | `0x00468c4d` | Plays sound `0x2ea` and recalls every living friendly non-wizard creature to caster's `(x, y, z)` via `0x0051e850`. |
| `14, 20` | Skull of Baaal, Golden Wishbone | `0x00468f21` | Plays error buzzer sound `0x3f3` (`0x0056f000`) and returns without consuming charges. |
| `15` | Glasses of Vision | `0x00468d2d` | Writes `actor+0x819 = slot->Data1` (`20`; decremented 1/tick at `0x0050a53e`). `Data2` (`200`) is unused by `UseItem`. |
| `16, 51, 52` | Hand of Glory, Door Key, Chest Key | `0x00468d5d` | Calls `0x00466bb0(actor, objectId)`: spawns unlock effect `0x1c`/`0x1d` with subtype `0x19` (`51`), `0x18` (`52`), or `0x1a` (`16`). In addition, `OpenChest (0x004681f0)` automatically consumes **`52` (Chest Key)** or **`16` (Hand of Glory)** to unlock locked chests (`chest+0x6e != -1`). |
| `17` | Hex Pendant | `0x00468de7` | Calls `0x00522210(actor, Data1)` (`1000` clamped ticks), setting `actor+0x821` + FX `0x4`. Read by `IsMagicImmune (0x004937b0)`: grants **complete spell immunity**. |
| `18` | Holy Water | `0x00468e48` | Spawns effect `0x0b` (`11`) with param `0x26` (`38`) at caster tile `(x<<5+16, y<<5+16, (z+1)<<4)`. Does not read `slot->Data1` in `UseItem`. |
| `19` | Mana Sprite | `0x00468bfa` | Calls `AddMana (0x00507f00, OBJECT[19].Data1 << 8)` (`30 << 8 = +30.0` mana in 24.8 fp). |
| `21` | Amulet of Protection | `0x00468e28` | Calls `0x00522a50(actor, Data1)` (`1000` clamped ticks), setting `actor+0x8c5` + FX `0x10`. Checked at `0x00514884` in `ApplyDamage`: returns immediately (**100% damage invulnerability**). |
| `22` | Talisman of Spite | `0x00468f02` | Calls `0x00467610(actor, slot->Data1)` (`8` tiles): scans living hostiles within `Data1` tiles + LOS (`Data1 << 5`), collects up to **8 targets** (`0x005fbf2c..0x005fbf4c`), and casts **`SPELL_71` (`0x47`, Fireball)** at every collected target via `0x0057b710`. |
| `24` | Salamander Skin | `0x00468e38` | Calls `0x00522a90(actor, Data1)` (`1000` clamped ticks), setting `actor+0x8c9` + FX `0xf`. Read by `IsFireImmune (0x004938c0)`. |
| `26` | Seven League Boots | `0x00468cfe` | Calls `SetHaste (0x0051fb10, Data1)` (`1000` clamped ticks), setting haste timer `actor+0x778`. |
| `27` | Syrinx Pipes | `0x00468ceb` | Calls `0x004677f0(actor, radius=Data1=5, strength=Data2=80)`: plays sound `0x2e8`, iterates living hostile creatures within `5` tiles, rolls `r = prng(0..99)` and charms target to caster's team (`0x0051ec80`) iff **`r <= floor((Data2 * 100) / (Data2 + actor_0x84))`** and caster is under creature cap (`maxCreatures > activeCreatures`). |
| `28..49, 58` | 23 Summoning Statues | `0x00468c3f` | Calls `0x00467b60(actor, objectId)`: checks wizard creature cap (`+0x8f5 < +0x8f1`), maps **`58 -> species 23 (0x17, Champion of Chaos)`** and **`28..49 -> objectId - 27` (`species 1..22`)**, and spawns summon effect `0x29`. |
| `53..56` | 4 Scrolls | `0x00468be9` | Calls `0x004db080(slot->Data1 - 1)` to display scroll text (`Text/scrolls.txt`). |
| `60` | Tangle Seed | `0x00468d3b` | Calls `0x00467ce0(actor, Data1=100)`: spawns Tangle Vine trap effect `0x38` (spell `0x23=35`, duration `100` at `+0x1d2`) + effect `0x28` (param `0x1f`) **1 tile behind** caster's facing direction `(dir - 4) mod 8`. |
| `62..84` | 23 Creature Effigies | `0x00468d6b` | Iterates all living actors with `speciesId == objectId - 61` (`1..23`) and applies `slot->Data1` (loaded `atoi` integer) damage via `ApplyDamage (0x00514860)`. |
| `5, 23, 25, 50, 57, 59, 61` (and `>84`) | Unused / Runes / Chest / NA | `0x00468f3c` | Immediate no-op return (no charge spent, no event emitted). |

### 2.4 Switch 4 — Direct / Scripted Artifact Trigger (`0x00469310`, IDs `8..60`)

At `0x00469314..0x0046932f`, `Chaos.exe` provides a non-inventory trigger switch over `id - 8 <= 0x34` (`8..60`, index table `0x004694a4`, jump table `0x00469484`) that reads `g_objects.specs[id].Data1/Data2` directly for 7 active artifacts:

- `8` (`0x004693b2`) → `Cloak of Invisibility` (`0x00518080`)
- `9` (`0x004693e2`) → `Shifting Sands` (`0x00466d70`)
- `11` (`0x0046943a`) → `Campaniform Bell` (`0x004671c0`)
- `12` (`0x00469378`) → `Dragon's Teeth` (`0x004672c0`)
- `26` (`0x00469382`) → `Seven League Boots` (`0x0051fb10`)
- `27` (`0x00469330`) → `Syrinx Pipes` (`0x004677f0`)
- `60` (`0x0046940e`) → `Tangle Seed` (`0x00467ce0`)
- All other IDs in `8..60` (`0x0046947e`) → no-op return.

---

## 3. Exact Delta Summary vs. Current Native `game/simulation/difficulty_artifacts.cpp`

The current native scaffold in `game/simulation/difficulty_artifacts.cpp` contains placeholder heuristics that diverge from `Chaos.exe` (`40209ca7`) in several material ways (tracked here for future simulation parity work):

1. **`objects.cfg` load-time clamps & `atoi` truncation:** `Chaos.exe` clamps `Data1`/`Data2` to `[0, 1000]` (reducing `1200`-tick buff artifacts to `1000` ticks and `OBJECT_50` `-1` to `0`), `Data4` to `[1, 6]`, and truncates fractional effigy `Data1` values via `atoi` rather than rounding with `std::llround`.
2. **Food IDs & healing multiplier:** Only `{0, 1, 2, 3, 4, 6}` (`Meat, Bread, Fruit, Fish, Wine, Pie`) are food (`5` is unused/no-op), and world pickup heals **`Data1 * 4` HP** (not `Data1`).
3. **Category ID boundaries:** Summoning Statues are **`28..49` plus `58`** (`23` statues, not `28..49`); Spell Scrolls are **`53..56`** (`4` scrolls, not `53..61`); Creature Effigies are **`62..84`** (`23` species `1..23`, not `62..119`); `60` is **Tangle Seed**, `16/51/52` are **Hand of Glory / Door Key / Chest Key**, and `97..122` (`26` items) are campaign/quest pickups.
4. **Major artifact mechanics:**
   - **Gauntlet of Might (`7`)** is `4x` melee damage + `/4` incoming damage (`+0x81d`, Giant Growth), not `+50%` melee.
   - **Dragon's Teeth (`12`)** summons a Skeleton (`species 11`), not area damage.
   - **Hex Pendant (`17`)** grants full spell immunity (`+0x821`), currently unmapped.
   - **Amulet of Protection (`21`)** grants `100%` damage invulnerability (`+0x8c5`), not `+30` MR.
   - **Talisman of Spite (`22`)** casts `SPELL_71` (Fireball) at up to `8` hostiles within `Data1 = 8` tiles + LOS, not damage reflection.
   - **Syrinx Pipes (`27`)** permanently charms hostile creatures via hyperbolic roll `floor((Data2 * 100) / (Data2 + stat_0x84))` within `Data1 = 5` tiles.
