# Static PE32 Recovery: Combat Damage, Spell Resistance, Armour & Creature Rank Formulas

- **Target binary:** `working/game-nocd/Chaos.exe` (No-CD build `40209ca7`)
- **SHA-256:** `40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168` (`2,076,755` bytes)
- **Installed data cross-checked:** `CFG/Encrypted/chaos.cfg`, `CFG/Encrypted/HTH.cfg`, `CFG/Encrypted/spells.cfg`, `CFG/Encrypted/creature.cfg`
- **Reproducible verifier:** [`tools/verify-pe32-combat-formulas.py`](../../tools/verify-pe32-combat-formulas.py) and [`tests/test-pe32-combat-formulas.py`](../../tests/test-pe32-combat-formulas.py)

> **Scope and proof boundary:** This document records **static PE32 disassembly and installed encrypted-CFG inspection** only. It establishes exact binary constants, virtual addresses, and instruction-level formulas in `Chaos.exe` (`40209ca7`) for melee combat, ranged (LRC) combat, damage mitigation, spell resistance, stun rolls, and creature XP/Lord/King promotion. Static recovery does **not** establish live runtime observation, `live_equivalence`, or `live_replacement` proof.

---

## 1. `[COMBAT_MODIFIERS]` Fixed-Point Loader (`0x004e576e..0x004e5979`)

At startup, `Chaos.exe` parses `[COMBAT_MODIFIERS]` from `CFG/Encrypted/chaos.cfg`, clamps each value to `[0, 500]` (`0x1f4`), and converts every percentage to **1/256th fixed-point units** using exact integer scaling `(val * 5) / 2` (`leal (%eax,%eax,4); cltd; sub %edx,%eax; sar $1,%eax`):

| Global VA | CFG Key | Installed CFG Value | Stored Fixed-Point Value (`(v * 5) / 2`) | Runtime Consumers (`.text`) |
| --- | --- | --- | --- | --- |
| `0x005e1758..0x005e1774` | `RelativeFacing` (`[0..7]`) | `[0, 0, 10, 25, 50, 25, 10, 0]` | `[0, 0, 25, 62, 125, 62, 25, 0]` | `0x0050c4e6` |
| `0x005e1778` | `RelativeHeight` | `25` | `62` (`≈ 24.2%`) | `0x0050c4cb`, `0x0050c4d5` |
| `0x005e177c` | `Impetus` | `50` | `125` (`≈ 48.8%` per tier) | `0x0050c513`, `0x0050c530`, `0x0050c55e`, `0x0050c58e` |

---

## 2. Exact Melee Combat Formula (`0x0050c439..0x0050c832`)

### 2.1 Base HTH Damage, Ground-vs-Flying Penalty & Buffs (`0x0050c439..0x0050c4bb`)

1. Looks up `base = HTH_Matrix[attacker.species][defender.species]` (`0x1a0(%ecx,%eax,4)` from `CFG/Encrypted/HTH.cfg`).
2. **Ground-vs-Flying penalty (`0x0050c439..0x0050c46e`):** If `defender.isFlying (+0xf8) != 0` and `attacker.isFlying (+0xf8) == 0`, divides `base` by `3` (signed C truncation toward zero via `imul 0x55555556`).
3. **Percentage melee buff (`0x0050c47d..0x0050c4ab`):** If `attacker.meleeBonusPct (+0x8ed) != 0`, adds `trunc((base * meleeBonusPct) / 100)`.
4. **Double-damage / Berserk flag (`0x0050c4ab..0x0050c4bb`):** If `attacker.berserk (+0x94) != 0`, multiplies `dmg *= 2`.

### 2.2 Positional, Charge Impetus & Vulnerability Modifiers (`0x0050c4bb..0x0050c5f0`)

All situational modifiers accumulate into a single signed 1/256th modifier `mod` (`%ebp`):

- **Height (`0x0050c4bb..0x0050c4db`):** Compare `attacker.z (+0x10)` vs `defender.z (+0x10)`: `+RelativeHeight_fp` (`+62`) if higher, `-RelativeHeight_fp` (`-62`) if lower, `0` if equal.
- **Relative Facing (`0x0050c4db..0x0050c4f0`):** Calls `0x0050c930` to classify attacker-to-defender bearing into sector `0..7` and adds `RelativeFacing_fp[sector]` (`0` front, `+25` flank, `+62` rear-flank, `+125` direct rear).
- **Charge Impetus (`0x0050c4f2..0x0050c5b6`):** If `attacker.isCharging (+0x16c) != 0`, clears the flag and adds a piecewise-linear bonus from `speed = attacker.chargeMomentum (+0x170)` using `I = Impetus_fp` (`125`):
  - `speed > 1000`: `4 * I` (`500`)
  - `750 < speed <= 1000`: `3 * I + trunc(((speed - 750) * I) / 250)` (`imul 0x10624dd3; sar 4`)
  - `500 < speed <= 750`: `2 * I + trunc(((speed - 500) * I) / 250)`
  - `200 < speed <= 500`: `1 * I + trunc(((speed - 200) * I) / 300)` (`imul 0x1b4e81b5; sar 5`)
  - `speed <= 200`: `0`
- **Target Vulnerability Bonus (`0x0050c5ba..0x0050c5d1`):** If `defender->0x6ac != 0 || defender->0x6b0 != 0`, adds `+50` (`0x32`, `≈ +19.5%`) to `mod`.
- **Fixed-Point Application (`0x0050c5d1..0x0050c5f0`):**
  ```c
  if (mod != 0) {
      dmg += (dmg * mod) / 256; // C signed trunc toward 0 (sar 8 with 0xff bias)
  }
  if (dmg < 0) dmg = 0;
  ```

### 2.3 Combat RNG Roll, Rank Bonus & Giant Multiplier (`0x0050c5f2..0x0050c693`)

```c
// Exact instruction semantics at 0x0050c5f2..0x0050c693
int32_t roll = (prng_next(&g_combat_rng_006e1ac8) & 0x7fffffff) % 257; // 0..256
int32_t hit  = (dmg * roll) / 128; // uniform 0.0x .. 2.0x (mean 1.0x), trunc toward 0
if (hit <= 0) return;              // miss

if (attacker.rank == 1)      hit += (hit * LordBooster) / 100; // +50% (0x005e1910)
else if (attacker.rank == 2) hit += (hit * KingBooster) / 100; // +100% (0x005e1914)

if (attacker.giantGrowth /* +0x81d */ != 0) {
    hit *= 4; // Giant Growth / Colossus 4x melee damage
}
```

### 2.4 Species Special Hooks & Melee Stun Roll (`0x0050c6d5..0x0050c832`)

- **Species `16` (`0x10`) special (`0x0050c6d5..0x0050c6fa`):** Accumulates `hit` into `defender->0x8d5` instead of direct `ApplyDamage(0x00514860)`.
- **Species `12` (`0xc`, Vampire) life-drain (`0x0050c75c..0x0050c77e`):** Against non-flying targets, heals attacker by `+2` HP (`0x005076f0(2, -1, 0, 1)`).
- **Melee Stun (`0x0050c77e..0x0050c832`):** Rolls `r = (prng() & 0x7fffffff) % 100`; if `r <= Stun_Matrix[attacker][defender]` (`0x210(%eax,%edx,4)`) and target is not in state `14` (`0xe`), invokes resist/break check `0x521160(r - stunChance, attacker.id)`, and on stun applies duration `20 + ((prng() & 0x7fffffff) % 20)` (`20..39` frames).

---

## 3. Exact Ranged / LRC Combat Formula (`0x00515d05..0x00515dc0`)

Ranged attacks use `LRC_Matrix[attacker.species][defender.species]` (`0x280(%ecx,%eax,4)` from `CFG/Encrypted/HTH.cfg`):

```c
// Exact instruction semantics at 0x00515d05..0x00515dc0
int32_t base = LRC_Matrix[attacker.species][defender.species];
if (defender.isFlying && !attacker.isFlying) {
    base = base / 3; // signed C trunc toward 0 (0x55555556)
}
uint32_t roll = (prng_next(&g_combat_rng_006e1ac8) & 0x7fffffffu) % 257u;
uint32_t hit  = (static_cast<uint32_t>(base) * roll) >> 7; // 0.0x .. 2.0x
if (attacker.rank == 1)      hit += (hit * LordBooster) / 100u; // +50%
else if (attacker.rank == 2) hit += (hit * KingBooster) / 100u; // +100%
```

- **Species `8` special (`0x00515e2a..0x00515e45`):** Computes stun/petrify duration `hit / defender.magicResist (+0x84)`.
- **XP on hit (`0x00515ef6`):** Awards `AddCreatureExperience(attacker, hit)`.

---

## 4. Exact Damage Mitigation in `ApplyDamage` (`0x00514860..0x00514950`)

1. Ignores `damage <= 0`, dying/dead state (`state == 8`), or invulnerable flag (`0x8c5(%edi) != 0`).
2. **Iron Skin (`[SPELL_74]` at `0x006be2de`, `SpellStrength = 66`):** If `defender.ironSkin (+0x90) != 0`:
   ```c
   uint32_t remaining = (damage * (100u - SPELL[74].SpellStrength)) / 100u; // (damage * 34) / 100
   uint32_t absorbed  = damage - remaining; // drains Iron Skin / shield pool via 0x51fd60
   damage = remaining; // if <= 0, returns without HP loss
   ```
3. **Giant Growth / Colossus mitigation (`0x005148c7..0x005148de`):** If `defender.giantGrowth (+0x81d) != 0`:
   ```c
   damage = damage / 4; // signed C trunc toward 0 (paired with 4x melee output!)
   ```
4. **Illusion / special dispel (`0x005148de..0x0051491b`):** If `defender->0xa0` is `1` or `2` (non-wizard species) and `0x513e40(damage)` returns non-zero, sets `damage = currentHP` to destroy the unit immediately.

---

## 5. Exact Hyperbolic Spell Resistance Formula (`0x0048ba74..0x0048bada`, `0x0048bf7d..0x0048bfed`, `0x0048d373..0x0048d3df`)

Spell descriptors reside at `0x006b1268` with exact stride `721` (`0x2d1`) bytes (`5 * 9 * 16 + 1`):
- `+0x008` (`0x006b1270`): `ManaCost`
- `+0x00c` (`0x006b1274`): `SpellStrength`
- `+0x169` (`0x006b13d1`): `BalanceAmount` (clamped `[0, 100]` at `0x0057ada5..0x0057adfc`)
- `+0x16d` (`0x006b13d5`): `DoMRCheck` (`5` `.text` consumers: `0x48ba76`, `0x48bf7f`, `0x48d375`, `0x48d502`, `0x48ec40`)
- `+0x171` (`0x006b13d9`): `DoITCheck` (`5` `.text` consumers)
- `+0x175` (`0x006b13dd`): `DoBRCheck` (`5` `.text` consumers)

When a spell is evaluated against a target with resistance stat `R` (`target->0x84`, Magic Resistance):
- If `DoMRCheck == 0 && DoITCheck == 0 && DoBRCheck == 0`: **no resist roll** (spell succeeds unconditionally).
- Otherwise, with `S = spell.SpellStrength`:
  ```c
  // Exact instruction semantics at 0x0048ba92..0x0048bada & 0x0048bfa1..0x0048bfed
  uint32_t roll      = (prng_next(&g_combat_rng_006e1ac8) & 0x7fffffffu) % 100u; // 0..99
  uint32_t chancePct = (S * 100u) / (S + R);                                     // unsigned divl
  bool spellLands    = (roll < chancePct);                                       // jae -> resisted
  ```

Examples:
- `S == R` → `chancePct = 50%` (`roll` in `0..49` lands).
- `S = 60, R = 20` → `chancePct = 75%`.
- `S = 30, R = 50` → `chancePct = 37%` (`floor(3000 / 80) = 37`).

---

## 6. Exact Creature XP & Lord / King Promotion (`0x00514e40..0x00515087`)

`AddCreatureExperience(creature, xpDelta)` (`0x00514e40`, `7` `.text` call sites: `0x50c757` melee, `0x515ef6` ranged, `0x52aebc`, `0x568cc9`, `0x568ce8`, `0x56a833`, `0x56a85a`):

1. **Eligibility (`0x00514e45..0x00514e7d`):** Ignores wizards (`species == 0, 24, 25, 26`) and dead creatures (`hp (+0xe4) == 0`).
2. **Accumulation (`0x00514e7e..0x00514e98`):** `creature.xp (+0x128) += xpDelta` (in melee/ranged combat, `xpDelta == hitDamage` against non-allied targets).
3. **Rank `0 → 1` (Lord, `0x00514e9a..0x00514f73`):**
   - Triggers when `rank == 0` and **`creature.xp > species[id].LordExperienceLevel`** (strict `>`, `atoi`-truncated integer from `CFG/Encrypted/creature.cfg`, e.g., `176.5 → 176`).
   - Sets `rank (+0x124) = 1`.
   - Boosts current HP by `+LordBooster%` (`+50%`), clamped to new Lord max HP (`0x005075f0`).
   - Boosts creature stats `+0x84` (MagicResist from species `+0x28`) and `+0x88` (from species `+0x14`) by `+LordBooster%` (`+50%`).
4. **Rank `1 → 2` (King, `0x00514f78..0x00515087`):**
   - Triggers when `rank == 1`, **`creature.xp > species[id].KingExperienceLevel`** (strict `>`, `atoi`-truncated from `creature.cfg`), **AND `g_kingExistsForSpecies[speciesId] (0x006def78[id]) == 0`** (at most **one King per species** exists simultaneously).
   - Sets `rank (+0x124) = 2`, boosts current HP by `+KingBooster%` (`+100%`, clamped to new King max HP), boosts stats `+0x84` and `+0x88` by `+KingBooster%` (`+100%`), and registers the species King via `0x0052ae60`.

---

## 7. Delta Summary vs. Current Native `game/simulation/` Combat Policies

| Mechanic | Recovered `Chaos.exe` (`40209ca7`) | Current Native `game/simulation/` |
| --- | --- | --- |
| **Melee damage** | `HTH_Matrix[a][d]` (`/3` ground-vs-flying), `+meleeBonus%`, `x2` berserk, fixed-point `1/256` height (`±62`) + facing (`0..125`) + 4-tier impetus (`0..500`) + vulnerability (`+50`), `(roll % 257) / 128`, `+50%/+100%` Lord/King, `x4` Giant. | `game/simulation/combat.*` / `melee_exchange.*` use simplified native melee damage without fixed-point facing/height/impetus tiers or `x4`/`/4` Giant scaling. |
| **Ranged (LRC) damage** | `LRC_Matrix[a][d]` (`/3` ground-vs-flying), `(roll % 257) / 128`, `+50%/+100%` Lord/King. | Ready to wire directly from decoded `HTH.cfg` `[LRC_Matrix]`. |
| **Armour & Giant mitigation** | Iron Skin (`SPELL_74`, `SpellStrength = 66`) passes `(dmg * 34) / 100`; Giant Growth takes `dmg / 4`. | Ready to wire directly into `battle_systems.*`. |
| **Spell resistance** | Hyperbolic `floor((S * 100) / (S + R))` gated by `DoMRCheck || DoITCheck || DoBRCheck`. | Ready to wire directly from `spells.cfg` + creature MR. |
| **Creature XP & Lord/King** | `1 XP` per hit damage dealt to non-allies; strict `>` `atoi(Lord/KingExperienceLevel)`; unique King per species (`0x006def78`). | `pe32ApplyCreatureRankBooster` already landed in `pe32_progression_rules.*`; XP accumulation & unique-King guard ready for combat wiring. |
