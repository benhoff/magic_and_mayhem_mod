# Static PE32 Recovery: Spell Effect Dispatch Table & Core Spell Family Formulas

- **Target binary:** `working/game-nocd/Chaos.exe` (No-CD build `40209ca7`)
- **SHA-256:** `40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168` (`2,076,755` bytes)
- **Installed data cross-checked:** `CFG/Encrypted/spells.cfg` (104 spell definitions `SPELL_0..SPELL_103`)
- **Reproducible verifier:** [`tools/verify-pe32-spell-effects.py`](../../tools/verify-pe32-spell-effects.py) and [`tests/test-pe32-spell-effects.py`](../../tests/test-pe32-spell-effects.py)

> **Scope and proof boundary:** This document records **static PE32 disassembly and installed `spells.cfg` inspection** only. It complements [`spell-dispatch-inventory.md`](spell-dispatch-inventory.md) and [`pe32-combat-spell-rank-formulas.md`](pe32-combat-spell-rank-formulas.md) by recovering the exact master dispatch table (`0x0048b0f0`), spell descriptor struct layout (`0x006b1268`), and concrete effect formulas across the major spell families. Static recovery does **not** establish live runtime observation, `live_equivalence`, or `live_replacement` proof.

---

## 1. Spell Descriptor Table Layout (`0x006b1268`, Stride `721` / `0x2d1` Bytes)

Every `SPELL_<id>` entry (`id` in `0..103`) is stored at `0x006b1268 + id * 721` (computed in `.text` as `(((id * 5) * 9) << 4) + id`):

| Field Offset | Base VA (`id = 0`) | `spells.cfg` Key | Notes |
| --- | --- | --- | --- |
| `+0x008` | `0x006b1270` | `ManaCost` | Used in cast admission, death mana refund (`20%`), and Unsummon refund (`0x0048c5ae`) |
| `+0x00c` | `0x006b1274` | `SpellStrength` | Hyperbolic resist numerator `S`, Cure heal (`+100`), Iron Skin absorb (`66%`), Storm Lightning tick chance (`7%`) |
| `+0x15d` | `0x006b13c5` | `Damage` | Direct/explosion damage (e.g., `SPELL_71` Fireball = `0x006bdbbc` = `20`) |
| `+0x161` | `0x006b13c9` | `Duration` | Buff/hazard duration in ticks (e.g., `SPELL_82` Haste = `0x006bfabb` = `700`) |
| `+0x165` | `0x006b13cd` | `Alignment` | `0 = LAW`, `1 = NEUTRAL`, `2 = CHAOS` |
| `+0x169` | `0x006b13d1` | `BalanceAmount` | Clamped `[0, 100]`; updates write-only `g_worldBalance` (`0x00657d44`) |
| `+0x16d` | `0x006b13d5` | `DoMRCheck` | Enables hyperbolic Magic Resistance check (`0x0048ba74`) |
| `+0x171` | `0x006b13d9` | `DoITCheck` | Enables Intelligence check gate |
| `+0x175` | `0x006b13dd` | `DoBRCheck` | Enables Bravery check gate |

---

## 2. Master Spell Effect Dispatch Table (`0x0048b0f0`, Jump Table `0x0048ea2c` / `0x0048ead0`)

At `0x0048b173..0x0048b190`, `Chaos.exe` dispatches spell IDs `0..102` via a 103-byte index table at `0x0048ead0` and a 32-bit handler table at `0x0048ea2c`:

| Family | Handler VA | Spell IDs (`spells.cfg`) |
| --- | --- | --- |
| **Creature Summons** | `0x0048b4ee` | `0..26` (27 slots: `0:Noname`, `1..23` playable creatures, `24..26` unused) |
| **Direct Fire / Projectiles** | `0x0048b191`, `0x0048b1f0`, `0x0048b38d`, `0x0048b449` | `71:Fireball`, `99:Fire Attack`, `93..96:Arrow/Stone/Spear/Quill`, `98:Magic Arrow` |
| **Explosion / Super Fireball** | `0x0048b306` | `62:Super Fireball`, `89:Super Fireball` |
| **Lightning Family** | `0x0048dc89`, `0x0048dd6f`, `0x0048dde1` | `72:Lightning`, `87:Chain Lightning`, `88:Storm Lightning` |
| **Sky / Ground Hazards** | `0x0048e014`, `0x0048d198`, `0x0048d49e`, `0x0048e2f3`, `0x0048d92f`, `0x0048db4c`, `0x0048e49b`, `0x0048e8f3`, `0x0048d679` | `34:Meteor Shower`, `38:Bury`, `81:Judgement`, `79:Lucifers Farewell`, `33:Gooey Blob`, `58:Fire`, `35:Tangle Vine`, `75:Tornado`, `77:Magic Mist` |
| **Healing, Cleansing & Necromancy** | `0x0048b532`, `0x0048b8c6`, `0x0048c4b1`, `0x0048c67f` | `41:Cure`, `43:Disenchant`, `60:Unsummon`, `52:Raise Dead` |
| **Timed Unit Buffs** | `0x0048b697`, `0x0048c3f3`, `0x0048c5ea`, `0x0048d767`, `0x0048bcd6`, `0x0048e25f`, `0x0048e37d`, `0x0048e3e9`, `0x0048cba9` | `85:Invisibility`, `42:Blood Lust`, `82:Haste`, `74:Iron Skin`, `80:Levitate`, `83:Excalibur`, `84:Ornithopter`, `78:Scythian Bow`, `86:Illusion` |
| **Timed Debuffs / Mind Control** | `0x0048b722`, `0x0048be83`, `0x0048c49a`, `0x0048d033`, `0x0048e5ca`, `0x0048e5ff`, `0x0048e986` | `44:Earthbind`, `54:Subversion`, `46:Gorgon Stare`, `50:Lure`, `97:Hypnotic Gaze`, `76:Terror`, `68:Sloth` |
| **Shared Totem / Aura Family** | `0x0048d85b` | `65:Pestilence`, `69:Totem of Life`, `70:Guardian`, `91:Totem of Fear`, `92:Lorelei` |

---

## 3. Exact Recovered Spell Family Formulas

### 3.1 Direct Damage & Splash (`Fireball`, `Super Fireball`, `Chain Lightning`, `Storm Lightning`)

- **`Fireball` (`SPELL_71`, `0x0048b191` → `ApplySpellDamage` at `0x0048ecf0`):**
  - Reads `SPELL[71].Damage` (`0x006bdbbc`, installed `20`) and passes it into `ApplySpellDamage (0x0048ecf0)`.
  - If a creature target is hit (`targetHandle != -1`), routes directly to `ApplyDamage (0x00514860)` — so **Iron Skin (`66%` absorb) and Giant Growth (`/4`) mitigate spell damage identically to melee**.
  - If terrain/structure is hit (`targetHandle == -1`), applies building/terrain damage (`0x004eb040`), with special tile-range handling for `Meteor Shower (0x22)` and `Lightning (0x48)` (`0x0048ed40..0x0048ed94`).
- **`Super Fireball` (`SPELL_62`, `SPELL_89`, `0x0048b306..0x0048b388`):**
  - Allocates an explosion entity (`0x004a07e0`) configured with `SPELL[id].Damage` (`+0x15d`: `100` / `75`) and `SPELL[id].Duration` (`+0x161`: `10` / `25`).
- **`Chain Lightning` (`SPELL_87`, `0x0048dd6f..0x0048dddc`):**
  - Checks target immunity (`0x004937b0`); if not immune, applies `spell->damage (+0x60)` (`70`) via `ApplyDamage (0x00514860)` and invokes chain-hop selector `0x0048f120`.
- **`Storm Lightning` (`SPELL_88`, `0x0048dde1..0x0048de28`):**
  - Each active tick (over `Duration = 560` frames), rolls `r = prng(0..99)` and spawns a bolt iff **`r < SPELL[88].SpellStrength`** (`7`, i.e., **`7%` chance per tick**; bolt `Damage = 90`, `Radius = MEDIUM`).

### 3.2 `Unsummon` (`SPELL_60`) Proportional Mana Refund (`0x0048c589..0x0048c5de`)

Unsummoning a friendly creature refunds mana proportional to its remaining health fraction in 24.8 fixed-point:

```c
// Exact instruction semantics at 0x0048c589..0x0048c5dd
uint32_t costSpellId = isIllusion ? 86u /* SPELL_86 Illusion (12 mana) */ : creature->speciesId;
uint32_t refund_fp8  = ((SPELL[costSpellId].ManaCost * creature->currentHP) << 8) / creature->maxHP;
AddMana(ownerWizard, refund_fp8);
```

- A full-HP summoned creature refunds **`100%`** of its summon `ManaCost` (versus only `20%` via `ManaGeneration` if killed in combat).
- An **Illusion** creature refunds based on `SPELL_86` (`Illusion`, `12` mana), preventing mana exploits from unsummoning illusory high-cost creatures like Dragons.

### 3.3 `Cure` (`SPELL_41`) Heal + Cleanse (`0x0048b5a3..0x0048b658`)

- Heals target by `+SPELL[41].SpellStrength` (`+100` HP via `0x005076f0`, clamped to max HP).
- Calls `ClearNegativeEffects (0x00516150)` and zeros pending delayed burn/poison damage (`target->0x8d5 = 0`).

### 3.4 `Disenchant` (`SPELL_43`) Hyperbolic Strip (`0x0048ba74..0x0048bb67`)

- Performs hyperbolic MR check (`DoMRCheck = TRUE`, `SpellStrength = 11`: `chancePct = floor((11 * 100) / (11 + targetMR))`).
- On success, strips active timed buffs by zeroing their timers:
  - Iron Skin (`+0x90`) → `SetIronSkin(0)` (`0x005180c0`)
  - Invisibility (`+0x8c`) → `SetInvisibility(0)` (`0x00518080`)
  - Blood Lust (`+0x94`) → `SetBloodLust(0)` (`0x00518100`)

### 3.5 Timed Unit Buff Setters (`Invisibility`, `Iron Skin`, `Blood Lust`, `Haste`)

| Spell | Handler VA | Setter VA | Target Field | Installed `Duration` (ticks) | Effect & Guard |
| --- | --- | --- | --- | --- | --- |
| `Invisibility (85)` | `0x0048b6d6` | `0x00518080` | `+0x8c` | `600` (`30s` at 20 Hz) | Refused on illusions (`+0xa0 != 0`) |
| `Iron Skin (74)` | `0x0048d808` | `0x005180c0` | `+0x90` | `800` (`40s` at 20 Hz) | Absorbs `66%` incoming damage (`SPELL_74.SpellStrength`) |
| `Blood Lust (42)` | `0x0048c44d` | `0x00518100` | `+0x94` | `600` (`30s` at 20 Hz) | `2x` melee damage + Berserk `FearHate = 10` |
| `Haste (82)` | `0x0048c640` | `0x0051fb10` | via `0x51fb10` | `700` (`35s` at 20 Hz) | Direct `SPELL[82].Duration` (`0x006bfabb`) |
