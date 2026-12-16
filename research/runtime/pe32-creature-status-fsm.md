# Static PE32 Recovery: Creature Status-Effect Decay, DOTs, Stat Regen & 16-State AI Behavioral FSM

- **Target binary:** `working/game-nocd/Chaos.exe` (No-CD build `40209ca7`)
- **SHA-256:** `40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168` (`2,076,755` bytes)
- **Installed data cross-checked:** `CFG/Encrypted/chaos.cfg`, `CFG/Encrypted/spells.cfg`, `CFG/Encrypted/creature.cfg`
- **Reproducible verifier:** [`tools/verify-pe32-creature-status-fsm.py`](../../tools/verify-pe32-creature-status-fsm.py) and [`tests/test-pe32-creature-status-fsm.py`](../../tests/test-pe32-creature-status-fsm.py)

> **Scope and proof boundary:** This document records **static PE32 disassembly and installed encrypted CFG inspection** only. It recovers the exact per-tick status-effect/timer/DOT/regen update in `Creature::UpdateStatusAndTimers` (`0x00509e50..0x0050a8cf`), Pestilence cure/damage/contagion tick (`0x00507cd0..0x00507ee5`), `chaos.cfg` delay clamps (`0x004e7c00..0x004e7d16`), ranged firing readiness (`0x0050a8d0..0x0050a92b`), and the 16-state creature AI behavioral FSM (`0x0050a930..0x0050ab2f`). Static recovery does **not** establish live runtime observation, `live_equivalence`, or `live_replacement` proof.

---

## 1. Per-Tick Status-Effect Decay, DOTs & Stat Regen (`0x00509e50..0x0050a8cf`)

`Creature::UpdateStatusAndTimers` (`0x00509e50`, `__thiscall` on a `0xe4b`-byte creature instance `esi`, using `g_gameTick` at `0x006c4830` and `species` pointer at `+0xac` / `species_id` at `+0xa8`) executes the following exact sequence every simulation tick:

### 1.1 Buff & Spell Status Timers

| Offset | Status / Field | VA | Per-Tick Rule & Expiry Side Effects |
| --- | --- | --- | --- |
| `+0x8c` | **Invisibility** | `0x00509ee5..0x00509f48` | If `timer == 20` (`0x14`): removes PRINTFX `3` (`0x0054dba0`), adds PRINTFX `6` (`0x0054dad0`, 20-tick fade-out warning), and decrements to `19`. Else if `timer > 1`: decrements by `1` **except for Wraith (`species_id == 13 / 0x0d`)**, whose innate invisibility never decays (`0x00509f19`: `cmpl $0xd, 0xa8(%esi)`). When `timer == 1`: zeroes `+0x8c`, removes PRINTFX `6`, and sets dirty flag `+0x92e = 1`. |
| `+0x90` | **Iron Skin** | `0x00509f48..0x00509f76` | Decrements by `1` while `> 1`; on `1 -> 0` removes PRINTFX `5` (`0x0054dba0`) and sets `+0x92e = 1`. |
| `+0x94` | **Blood Lust** | `0x00509f76..0x00509fa4` | Decrements by `1` while `> 1`; on `1 -> 0` removes PRINTFX `6` (`0x0054dba0`) and sets `+0x92e = 1`. |
| `+0xfc` / `+0x100` | **Place of Power Mana Pulse** | `0x00509fa4..0x0050a0da` | While `+0xfc != 0` and `g_gameTick > +0x100`: reloads `+0x100 = g_gameTick + g_manaGenDelay (0x005e1904, default 5)` and grants `g_manaPerPulse (0x005e1908, default 5) << 8` fp8 mana to owner wizard (`+0x174`) when valid (`!= -1`). |
| `+0x114` / `+0x118` | **Pestilence / Plague DOT** | `0x0050a0e1..0x0050a152` | While `+0x114 != 0` and `g_gameTick > +0x118`: calls `Creature::TickDiseaseOrPoison` (`0x00507cd0`, see §2) and plays/updates looping sound `0x2c9` (`713`, matching `SPELL_65.SpellBoxSound = 713`). |
| `+0xcff` / `+0x750` | **Illusion Lifespan** | `0x0050a198..0x0050a21e` | While `lifespan > 0`: decrements by **`-5` per tick** (`addl $-5, %eax`), clamped `>= 0`. When `lifespan <= 30` (`0x1e`) and `+0x750 == 0`: triggers fade-out warning (`0x0049d070`) and sets `+0x750 = 1`. When `lifespan == 0`: dispels illusion (`0x0051f5e0(0)` + `0x00506d30`) and **returns early** from `UpdateStatusAndTimers`. |
| `+0x744` / `+0x748` / `+0x74c` / `+0xddf` | **On-Fire / Burning DOT** | `0x0050a1d5..0x0050a27f` | While `+0x744 != 0`: decrements `+0x744` and `+0xddf` by `1`. If sub-timer `+0x748 > 0`, decrements `+0x748`; when `+0x748 == 0`: applies **`-species.BurnDamage`** (indexed from `0x006a652d + species_id * 0x5c9`, where `0x5c9 == 1481` bytes) via `ApplyHealthChange (0x005076f0)` credited to `+0x74c`, returns early if dead (`+0x04 == 0`), reloads `+0x748 = SPELL_58.Data1 (0x006bb743, value 10)`, and if `+0xa0 == 2`, forces `+0x9c = 1`. When `+0x744 == 0` and `+0xddf < 0`, recovers `+0xddf` by `+1`/tick toward `0`. |
| `+0x110` | **Earthbind** | `0x0050a27f..0x0050a2bb` | Decrements by `1`; on `1 -> 0`, if `species.CanFly (+0x3c) != 0` **or** creature is an Ornithopter (`+0x7cd == 3`), restores flight (`+0x104 = 1`, `+0x71c = 0`, `+0x92e = 1`). |
| `+0x778` | **Haste / Seven League Boots** | `0x0050a2bb..0x0050a2d6` | Decrements by `1`; on `1 -> 0` sets `+0x92e = 1`. |
| `+0x77c` | **Sloth / Slow** | `0x0050a2d6..0x0050a2fd` | Decrements by `1`; on `1 -> 0` removes PRINTFX `1` (`0x0054dba0`) and sets `+0x92e = 1`. |
| `+0x780` | **Fear / Terror** | `0x0050a2fd..0x0050a351` | Decrements by `1`; while `> 0` calls `0x00514040`. On `1 -> 0` scans **all** live creatures (`0x006def58`, stride `0xe4b`, count `0x006df180`) and calls `0x00508b00(this->handle)` on every other active creature to clear fear references. |
| `+0x798` | **Levitate** | `0x0050a351..0x0050a3af` | Decrements by `1`; on `1 -> 0` calls `0x00520e70` (drop/land). While active (`> 0`) on a non-flyer (`species.CanFly == 0`), non-Ornithopter (`+0x7cd != 3`) with `+0x723 == 0` and idle behavior state (`+0x5ec == 1`), calls `0x005142b0(SPELL_80.SpellStrength @ 0x006bf3c4, value 60)`. |
| `+0x821` | **Hex Pendant** | `0x0050a3d6..0x0050a3f6` | Decrements by `1`; on `1 -> 0` removes PRINTFX `4`. |
| `+0x8c5` | **Amulet of Protection** | `0x0050a3f6..0x0050a419` | Decrements by `1`; on `1 -> 0` removes PRINTFX `0x10` (`16`). |
| `+0x8c9` | **Salamander Skin** | `0x0050a419..0x0050a43c` | Decrements by `1`; on `1 -> 0` removes PRINTFX `0x0f` (`15`). |
| `+0x8cd` | **Gorgon Stare / Petrify** | `0x0050a43c..0x0050a468` | While `> 0`, decrements by `1`; on `1 -> 0` adds PRINTFX `8` and sets **`+0x8cd = -1`** (permanent petrification sentinel; `<= 0` skips further decrement). |
| `+0x78c` / `+0x790` | **Lucifer's Farewell DOT** | `0x0050a468..0x0050a52d` | While `+0x78c != 0` and `g_gameTick > +0x790`: deals **`-1` HP** via `0x005076f0`, reloads `+0x790 = g_gameTick + SPELL_79.Duration (0x006bf248, value 1)` (strict `>` means 1 HP every 2 ticks when `Duration == 1`), and plays looping sound `0x2cf` (`719`). |
| `+0x81d`, `+0x819`, `+0x660` | **Gauntlet / Glasses / Melee CD** | `0x0050a52d..0x0050a56f` | `+0x81d` (Gauntlet of Might), `+0x819` (Glasses of Vision), and `+0x660` (melee attack cooldown) each decrement by `1` while `> 0`. |
| `+0x7cd == 3` / `+0x809` | **Ornithopter Flight Fuel** | `0x0050a56f..0x0050a780` | While airborne (`+0x108 != 0`): plays looping sound `0x2ee` (`750`) and decrements fuel `+0x809`. When `+0x809 <= 0`: forces landing (`0x0051ef60`), cancels Ornithopter effect (`0x0049d400`), stops loop, and plays shutdown sound `0x2f1` (`753`). |
| `+0x8d5` / `+0x8d9` / `+0x8dd` | **Poison Points / Venom Pool DOT** | `0x0050a780..0x0050a7d3` | While `+0x8d5 != 0` and `g_gameTick > +0x8d9`: decrements `+0x8d5` by `1`, deals **`-1` HP** credited to `+0x8dd` via `0x005076f0`, and reloads `+0x8d9 = g_gameTick + g_poisonDelay (0x006de830)`. |
| `+0x84` / `+0x8e1` | **Magic Resist Recovery** | `0x0050a7d3..0x0050a80e` | While `+0x84 < species.MagicResist (+0x28)` and `g_gameTick > +0x8e1`: increments `+0x84` by `+1` and reloads `+0x8e1 = g_gameTick + g_mrRecoveryDelay (0x006a49dc)`. |
| `+0xe0b` (8 DWORDs) | **Per-Owner Visibility Age** | `0x0050a898..0x0050a8cf` | Increments all 8 owner visibility-age counters by `+1`, then dispatches current AI behavior handler (`calll *0x600(%esi)`) and updates PRINTFX (`0x0054dd60`). |

---

## 2. Pestilence / Disease Tick & Contagion (`0x00507cd0..0x00507ee5`)

Called from `UpdateStatusAndTimers` (`0x0050a0f9`) whenever `+0x114 != 0` and `g_gameTick > +0x118`:

1. **Alive check (`0x00507cdb`):** only executes cure roll and damage if `+0xe4 != 0` (alive).
2. **Hyperbolic cure roll (`0x00507ced..0x00507d68`):**
   - Draws `r = (prng() & 0x7fffffff) % 100` (`0..99`).
   - Computes `stay_infected_chance = floor((SPELL_65.SpellStrength * 100) / (SPELL_65.SpellStrength + self.species.ImmuneSystem))` using `SPELL_65.SpellStrength` (`0x006bc985`, value `15`) and `self.species.ImmuneSystem` (`+0x2c`, e.g., `2` for Wizard/Wraith/Dragon -> `floor(1500 / 17) = 88%`).
   - If `r > stay_infected_chance` (strict `ja`, `0x00507d41`): clears `+0x114 = 0`, ends plague effect `+0x120` via `0x004de090(0, 1)`, and zeroes `+0x120`.
3. **Damage tick (`0x00507d69..0x00507d89`):**
   - **PE32 quirk:** runs **even on the tick the creature is cured** (control falls through from `0x00507d63` to `0x00507d69`).
   - If `+0xf8 == 0`: applies **`-SPELL_65.Damage`** (`0x006bcad6`, value `10`) via `ApplyHealthChange (0x005076f0)` credited to `+0x11c`.
4. **Adjacent contagion (`0x00507d8a..0x00507ee5`):**
   - Selects **12** neighbor tile offsets (`0x005e4eb0`) when `self.species.TileSizeXY (+0x08) == 2`, else **8** neighbor tile offsets (`0x005e4e70`).
   - For each neighbor tile occupied by an uninfected creature (`neighbor.+0x114 == 0`), draws `r2 = (prng() & 0x7fffffff) % 100` and tests **`r2 < spread_chance`** (`jb 0x00507ed7`), where:
     ```
     spread_chance = floor((SPELL_65.SpellStrength * 100) / (SPELL_65.SpellStrength + self.species.Intelligence))
     ```
   - **Two authentic PE32 quirks (`0x00507e85..0x00507ea4`):** contagion divides by **`self.species.Intelligence` (`+0x14`)** rather than `ImmuneSystem` (`+0x2c`), AND reads **`self.species` (`0xac(%esi)`)** rather than `neighbor.species` (`0xac(%ebx)`). On hit, calls `0x00515f70(self.+0x11c)` on `neighbor`.
5. **Next tick reload (`0x00507ec0..0x00507ed6`):** reloads **`+0x118 = g_gameTick + 50`** (`0x32`).

---

## 3. `chaos.cfg` Delay Clamps (`0x004e7c00..0x004e7d16`)

Loaded during startup configuration parsing:

| Global VA | `chaos.cfg` Section / Key | Missing Default | Loaded Clamp | Installed `chaos.cfg` Value & Effective Runtime Value |
| --- | --- | --- | --- | --- |
| `0x006de830` (`g_poisonDelay`) | `[POISON_POINTS] PoisonDelay` | **`5`** (`0x05`) | **`[0, 25]`** (`0x19`) | Raw `4` -> effective **`4`** ticks. |
| `0x006a49dc` (`g_mrRecoveryDelay`) | `[MR_RECOVERY] MRDelay` | **`30`** (`0x1e`) | **`[0, 25]`** (`0x19`) | **PE32 clamp quirk:** installed `chaos.cfg` sets `MRDelay = 60;`, which **`0x004e7ccd..0x004e7d05` clamps down to `25`** (`0x19`) — even lower than the missing-key default of `30`! |

---

## 4. Ranged Firing Readiness (`Creature::CanFireRanged`, `0x0050a8d0..0x0050a92b`)

`CanFireRanged` returns `1` iff **all** of the following hold:
1. **Dragon airborne block (`0x0050a8d1..0x0050a8e2`):** if `species_id == 18` (`0x12`, Dragon) and airborne (`+0x108 != 0`), immediately returns `0`.
2. **Species has ranged attack (`0x0050a8e4..0x0050a8f7`):** `species.FireRange (+0x34) > 0`.
3. **Cooldown elapsed (`0x0050a8fd..0x0050a90c`):** `g_gameTick (0x006c4830) >= nextRangedTick (+0x160)`.
4. **Clear flags (`0x0050a90e..0x0050a924`):** `+0x164 == 0` and `!actionLocked (+0x618 == 0)`.

---

## 5. 16-State Creature AI Behavioral FSM (`+0x5ec`, `0x0050a930..0x0050ab2f`)

### 5.1 Handler Lookup Table (`0x0050a930`, jump table `0x0050a9e4`)

`GetBehaviorHandler(state_id)` maps `state_id` (`1..16`, switch on `state_id - 1 <= 15`) to member-function handler pointers (`eax = func_ptr, edx = 0`), while `ResetBehaviorToDefault` (`0x0050ab10`) installs the state-`0` fallback handler `0x0050aca0`:

| State ID | Handler VA | Observed Role (Static Disassembly) |
| --- | --- | --- |
| `0` (reset) | `0x0050aca0` | Default / reset handler installed by `0x0050ab10` (`+0x5f0 = 0`, `+0x5f4 = 0x0050aca0`). |
| `1` | `0x0050acb0` | **Idle / Alert Scan** (skips threat scan for species `0x16` / `0x1b`, else calls `0x00516220` / `0x00516800`). |
| `2` | `0x00510010` | **Move / Path / Cast-Target** (leaving state `2` releases effect pointer `+0x6e8` and queued list `+0x8f9` type-`2` nodes via `0x004943f0`). |
| `3` | `0x0050afa0` | **Melee / Chase Target** (resolves target handle `+0x64c` in `g_creatures` pool `0x006def58`). |
| `4` | `0x0050ccd0` | **Ranged Attack** (computes pixel range `species.FireRange << 5` against target coords `+0x62c/+0x630/+0x634`). |
| `5` | `0x0050d580` | **Death / Corpse** (checks alive `+0xe4` and death-complete `+0xf4`). |
| `6` | `0x0050d840` | **Animation Action `0x0d`** (`push $0x0d; call 0x0050db60`). |
| `7` | `0x0050d860` | **Animation Action `0x06`** (`push $0x06; call 0x0050db60`). |
| `8` | `0x0050d850` | **Stun / Hit-React Action `0x0e`** (`push $0x0e; call 0x0050db60`; preserves `pendingState`). |
| `9` | `0x0050d870` | **Guard / Engage Target** (checks `+0x668`, calls `0x00516220`, resolves target `+0x64c`). |
| `10` | `0x0050d8f0` | **Wander / Patrol / Auto-Acquire** (checks `+0x668`, calls `0x00517750`). |
| `11` | `0x0051c510` | **Sub-State Dispatcher** (9-entry sub-switch on `+0x684` `1..9` via `0x0051c5d4`). |
| `12` | `0x00000000` (`NULL`) | **Null / Inert Handler** (explicit `xor eax, eax` slot in `GetBehaviorHandler`). |
| `13` | `0x0051c230` | **Move To Waypoint** (compares `(x, y, z)` at `+0x08/+0x0c/+0x10` against destination `+0x96b/+0x96f/+0x973`). |
| `14` | `0x00521750` | **Interrupt / Forced Transition** (sets `+0x722 = 1`, clears `+0x6a4 = 0`, tail-jumps `0x00510e80`; preserves `pendingState`). |
| `15` | `0x00521770` | **Animation Action `0x17`** (`push $0x17; call 0x0050db60`). |
| `16` | `0x00521780` | **Animation Action `0x18` (Post-Death Allowed)** (`push $0x18; call 0x0050db60`; permitted when `+0xe4 == 0`). |

### 5.2 Transition Guards (`Creature::SetBehaviorState`, `0x0050aa30..0x0050ab02`)

1. **Dead-creature guard (`0x0050aa3a..0x0050aa60`):** if `+0xe4 == 0` (dead), **only** transitions to state `5` (unless current state `+0x5ec` is already `5`) or state `16` (`0x10`) are accepted; all other requests immediately return.
2. **Action-lock deferral (`0x0050aa62..0x0050aa74`):** if `+0x618 != 0` (action locked), writes `pendingState (+0x5f0) = requestedState` and returns without changing `+0x5ec` or invoking the handler.
3. **Leaving state `2` cleanup (`0x0050aa76..0x0050aac9`):** if current state `+0x5ec == 2`, releases `+0x6e8` via `0x004943f0` (if non-null) and walks the `+0x8f9` queued effect list releasing any entry whose `+0x08 == 2`.
4. **`pendingState` preservation (`0x0050aaca..0x0050aae0`):** stores `+0x5ec = requestedState`, then zeroes `pendingState (+0x5f0)` **unless** `requestedState` is **`8`** or **`14` (`0x0e`)** (interrupt/stun states keep the deferred state intact so it can resume afterward).
5. **Immediate entry dispatch (`0x0050aae1..0x0050ab02`):** resolves `GetBehaviorHandler(requestedState)` into `+0x5f4/+0x5f8` and immediately invokes `*0x5f4(this)`.
