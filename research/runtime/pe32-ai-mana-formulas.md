# Static PE32 Recovery: Mana Economy, Alignment Balance & AI Decision Matrix Formulas

- **Target binary:** `working/game-nocd/Chaos.exe` (No-CD build `40209ca7`)
- **SHA-256:** `40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168` (`2,076,755` bytes)
- **Installed data cross-checked:** `CFG/Encrypted/chaos.cfg`, `CFG/Encrypted/HTH.cfg`, `CFG/Encrypted/spells.cfg`
- **Reproducible verifier:** [`tools/verify-pe32-ai-mana-formulas.py`](../../tools/verify-pe32-ai-mana-formulas.py) and [`tests/test-pe32-ai-mana-formulas.py`](../../tests/test-pe32-ai-mana-formulas.py)

> **Scope and proof boundary:** This document records **static PE32 disassembly and installed encrypted-CFG inspection** only. It completes the static PE32 gameplay-formula reference alongside [`pe32-difficulty-research-upgrade-formulas.md`](pe32-difficulty-research-upgrade-formulas.md) and [`pe32-combat-spell-rank-formulas.md`](pe32-combat-spell-rank-formulas.md). Static recovery does **not** establish live runtime observation, `live_equivalence`, or `live_replacement` proof.

---

## 1. Mana Economy & Places of Power (`0x00507f00`, `0x005080e9`, `0x00509fb0`, `0x0051e5c0`)

Wizard mana is stored in **24.8 unsigned/signed fixed-point units (`whole << 8`)** at `wizard->mana (+0xe8)` with cap `wizard->maxMana (+0xec) << 8`. All mana parameters come from `[MANA_SYSTEM]` in `CFG/Encrypted/chaos.cfg` (`ManaRecovery = 1` at `0x005e1908`, `ManaRecoveryDelay = 30` at `0x005e1904`).

### 1.1 `AddMana` Clamping (`0x00507f00..0x00507f3a`)

```c
// Exact instruction semantics at 0x00507f00..0x00507f3a
int32_t next = wizard->mana_fp8 + delta_fp8;
if (next < 0) next = 0;
uint32_t cap = ((uint32_t)wizard->maxMana) << 8;
wizard->mana_fp8 = ((uint32_t)next >= cap) ? cap : (uint32_t)next;
```

### 1.2 Per-Frame AI Perceived-Enemy-Mana Estimate (`0x00508040..0x0050824a`, `0x005080e9..0x0050812d`)

```c
// Exact instruction semantics at 0x00508040..0x0050812d:
// Loops k = 0..MaxRegionofPower-1 (0x006c5c84) and wizard slot ebx = 0..7.
// Only runs when 0x006c5640[k][ebx] == this->ownerId (+0x174) AND ebx != this->ownerId
// (0x005080e5: cmpl %edi, %ebx; je 0x0050812f copies real +0xe8 + Mana Sprites instead).
int32_t per_frame_fp8 = (ManaRecovery << 8) / ManaRecoveryDelay; // (1 << 8) / 30 = 8 fp8/frame
this->perceivedMana_fp8[ebx] = clamp(this->perceivedMana_fp8[ebx] + per_frame_fp8, 0, this->maxMana << 8);
```

- **Important scope correction:** `0x005080e9..0x0050812d` **never writes to `wizard->mana (+0xe8)`** and **does not passively regenerate a wizard's actual mana**. It writes only to `wizard->0xe2b[ebx]` (the AI's 8-slot perceived-mana table used for threat scoring at `0x00416d80`), explicitly skipping self (`ebx == ownerId`), and only when a Place of Power observation entry in `0x006c5640` matches.
- In `Chaos.exe`, actual wizard mana (`+0xe8` via `AddMana` at `0x00507f00`) has **no unconditional passive regeneration**—it only increases from occupied Places of Power (`0x00509fb0`), Mana Sprites (`0x00468bfa`), creature death/unsummon/failed-cast refunds (`0x0050799f`), and script/init events.

### 1.3 Place of Power Periodic Mana Pulse (`0x00509fb0..0x0050a035`)

Every unit occupying a Place of Power (`unit->onPowerPoint (+0xfc) != 0`) tracks `nextTick (+0x100)`:
- When `g_tick (0x006c4830) > unit->nextTick`:
  - Advances `unit->nextTick = g_tick + ManaRecoveryDelay` (`+30` frames).
  - Calls `AddMana(ownerWizard, ManaRecovery << 8)` (`+256` fp8 = **`+1.0` full mana per `30` frames per occupied Place of Power**).

### 1.4 Mana Sprite Inventory Contribution (`0x0050812f..0x0050815a`)

Effective available mana scans the wizard's `42` (`0x2a`) inventory slots (`+0x17c`, stride `0x18`):
- For every active slot (`slot->active (+0x14) != 0`) with `slot->objectId (+0x00) == 19` (`0x13`, **Mana Sprite**):
  - Adds `slot->amount (+0x04) << 8` directly to effective mana.

### 1.5 AI Mana Time-to-Afford Estimator (`0x0051e5c0..0x0051e6bd`)

To estimate how many frames until an AI wizard can afford a spell requiring `deficit_fp8` additional mana:
- Iterates all active units belonging to that wizard with `onPowerPoint (+0xfc) != 0`, summing `rate_fp8 += (ManaRecovery << 8)` per occupied Place of Power.
- Computes ceiling recovery periods:

```c
// Exact instruction semantics at 0x0051e69d..0x0051e6bd
if (rate_fp8 <= 0) return INT32_MAX; // 0x7fffffff
int32_t periods = (deficit_fp8 + rate_fp8 - 1) / rate_fp8;
return periods * ManaRecoveryDelay;  // frames
```

---

## 2. Law / Chaos World Balance (`g_worldBalance` at `0x00657d44`)

On spell cast (`0x0057bd11..0x0057bd48`):
- Reads `alignment = SPELL[id].Alignment` (`0x006b13cd`: `0 = LAW`, `1 = NEUTRAL`, `2 = CHAOS`) and `balanceAmount = SPELL[id].BalanceAmount` (`0x006b13d1`, clamped `[0, 100]` at `0x0057ada5..0x0057adfc`).
- Updates `g_worldBalance` (`0x00657d44`):
  - If `alignment == 0` (`LAW`): `g_worldBalance -= balanceAmount`
  - If `alignment == 2` (`CHAOS`): `g_worldBalance += balanceAmount`
  - If `alignment == 1` (`NEUTRAL`): unchanged

### Key Negative Finding: `g_worldBalance` Is Write-Only at Runtime

Exhaustive `.text` xref inspection of `0x00657d44` finds **exactly 4 references**, all inside `0x0057bd23..0x0057bd44` (two read-modify-write pairs). **Nothing in `Chaos.exe` reads `0x00657d44` to alter casting chance, mana cost, or spell strength.** (Campaign-level alignment queries in `.evt` scripts such as `IsWizardAligned` are independent of this battle global.)

---

## 3. AI Personality Weights & `[OUTCOME_FRACTIONS]` (`0x004e7f36..0x004e836c`, `0x005923b8..0x005925ab`)

### 3.1 `[PERSONALITY]` Default Weights (Active)

Loaded from `CFG/Encrypted/chaos.cfg` `[PERSONALITY]` into 9 contiguous `int32_t` globals (`0x005e18c4..0x005e18e4`), then copied into each wizard's personality struct at `+0x60..+0x80` (`0x005923b8..0x00592408` and `0x00592561..0x005925ab`) before per-`.wzd` overrides:

| Global VA | Wizard Offset | CFG Key | Installed Default |
| --- | --- | --- | --- |
| `0x005e18c4` | `+0x60` | `AggressiveAttack` | `100` |
| `0x005e18c8` | `+0x64` | `CautiousAttack` | `0` |
| `0x005e18cc` | `+0x68` | `OccupyPowerPoint` | `120` |
| `0x005e18d0` | `+0x6c` | `CollectMana` | `120` |
| `0x005e18d4` | `+0x70` | `EvadeDetection` | `0` |
| `0x005e18d8` | `+0x74` | `Scout` | `90` |
| `0x005e18dc` | `+0x78` | `Retreat` | `100` |
| `0x005e18e0` | `+0x7c` | `CollectFood` | `90` |
| `0x005e18e4` | `+0x80` | `ProtectWizard` | `90` |

### 3.2 `[OUTCOME_FRACTIONS]` (Write-Only)

All 27 floats (`9` actions × `3` fractions) are parsed via `sscanf` into `0x006c4944..0x006c49ac` (`0x004e812e..0x004e836c`) with **zero runtime readers** in `.text` (1 xref per float, strictly inside the loader).

---

## 4. Creature AI Behavioral Matrices (`CFG/Encrypted/HTH.cfg`)

In addition to `HTH_Matrix` (`+0x1a0`), `Stun_Matrix` (`+0x210`), and `LRC_Matrix` (`+0x280`), five behavioral `28 × 28` matrices are loaded per creature species and actively consumed at runtime:

| Species Struct Offset | `HTH.cfg` Section | Exact Formula & Consumer VA |
| --- | --- | --- |
| `+0x2f0` | `Taunt_Matrix` | **`0x00516a10..0x00516a45`:** Distance gate `dist <= 2 * Taunt[defender][attacker]`; probability check `(prng() % 50)` vs `4 * Taunt[defender][attacker]`. |
| `+0x360` & `+0x3d0` | `Assist_Matrix` & `FearHate_Matrix` | **`0x00518914..0x0051895f`:** `fh = berserk ? 10 : FearHate[self][enemy]`; `score = ((2 * Assist[self][ally] + (fh / 2)) * currentHP) / maxHP` (signed trunc toward 0); assists iff `dist <= score`. |
| `+0x440` | `ResponsetoLRC_Matrix` | **`0x005194e6..0x0051953e`:** `hpDecile = (currentHP * 10u) / maxHP`; reacts iff `hpDecile <= abs(resp)`. If `resp < 0`, flees (`mode = 2`); if `resp >= 0`, engages (`mode = 1`) when reachable via `0x00524910` else flees (`mode = 2`). |
| `+0x4b0` | `Evasion_Matrix` | **`0x0051750f..0x00517546`:** Evades iff `roll <= Evasion[self][enemy]`, clearing pursuit state (`+0x6a4 = 0`, `+0x6a8 = -1`). |
