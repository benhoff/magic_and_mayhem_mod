# Static PE32 Recovery: Difficulty, Spell Research, Rating & Upgrade Formulas

- **Target binary:** `working/game-nocd/Chaos.exe` (No-CD build `40209ca7`)
- **SHA-256:** `40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168` (`2,076,755` bytes)
- **PE32 sections:** `.text` VA `0x00401000` (raw `0x1000`, size `0x1c305e`), `.rdata` VA `0x005c5000` (raw `0x1c5000`, size `0x121b0`), `.data` VA `0x005d8000` (raw `0x1d8000`, size `0x123b39`)
- **Installed data cross-checked:** `CFG/Encrypted/chaos.cfg`, `CFG/interface screens text.cfg`, `Interface/CharacterScreen/screen (Character Screen).cfg`, `Interface/SpellBox/Spellboxtutorial.cfg`, `Wizards/*.wzd`
- **Reproducible verifier:** [`tools/verify-pe32-progression-formulas.py`](../../tools/verify-pe32-progression-formulas.py) and [`tests/test-pe32-progression-formulas.py`](../../tests/test-pe32-progression-formulas.py)

> **Scope and proof boundary:** This document records **static PE32 disassembly and installed data inspection** only. It establishes exact binary constants, virtual addresses, and instruction-level formulas in `Chaos.exe` (`40209ca7`), and distinguishes confirmed binary behavior from current native-policy approximations in `game/simulation/`. Static recovery does **not** constitute live runtime observation, `live_equivalence`, or `live_replacement` proof (except where previously validated runtime work such as [`research/runtime/character-pricing.md`](character-pricing.md) is explicitly cited).

---

## 1. Difficulty System (`g_difficulty` at `0x00689924`)

### 1.1 Difficulty Index and `[DIFFICULTY]` Global Arrays

`g_difficulty` (`0x00689924`) is a signed 32-bit integer in `{0, 1, 2, 3}` corresponding to:

| Index | Label (`CFG/interface screens text.cfg`) |
| --- | --- |
| `0` | `Initiate` (`STR_79`) |
| `1` | `Apprentice` (`STR_80`) |
| `2` | `Adept` (`STR_81`) |
| `3` | `Wizard` (`STR_82`) |

At startup (`0x004e7622..0x004e7c50`), `Chaos.exe` parses `[DIFFICULTY]` from `CFG/Encrypted/chaos.cfg` into **7 contiguous `int32_t[4]` arrays** (stride `0x10` bytes per array, `4` bytes per difficulty index):

| Global VA | CFG Key Prefix (`0..3`) | Installed Values (`[0, 1, 2, 3]`) | Runtime Consumers (`.text`) |
| --- | --- | --- | --- |
| `0x006e1fac` | `HealthModify` | `[-5, 0, 25, 55]` | `0x005929cf` (wizard stat scaling) |
| `0x006e1fbc` | `ManaModify` | `[-25, 0, 25, 50]` | `0x00592a14` (wizard stat scaling) |
| `0x006e1fcc` | `ControlModify` | `[-25, 0, 10, 20]` | `0x00592a51` (wizard stat scaling) |
| `0x006e1fdc` | `MagicResistModify` | `[-20, 0, 25, 50]` | `0x00592a8e` (wizard stat scaling) |
| `0x006e1fec` | `IntelligenceModify` | `[-20, 0, 25, 50]` | `0x00592acb` (wizard stat scaling) |
| `0x006e1ffc` | `CombatModify` | `[-50, 0, 50, 100]` | `0x00592b08` (wizard stat scaling) |
| `0x006e200c` | `AIRandomness` | `[60, 15, 0, 0]` | `0x00423a45` (AI random-decision roll) |

### 1.2 Exact Wizard Stat-Scaling Formula (`0x005929ae..0x00592b33`)

This function is the **only** consumer of the six stat-modifier arrays (`0x006e1fac..0x006e1ffc`):

1. Loads `ecx = wizard->difficultyModifier` (`0x54(%ebp)`), parsed from the `.wzd` key `DifficultyModifier` at `0x00590f04..0x00590f20` (default `0` when absent).
2. If `ecx == 0` **or** `*(int32_t*)0x006e1f0c != 0` (non-campaign / multiplayer session mode; `0x006e1f0c` is set to `2` for host / `3` for join at `0x004e8991..0x004e89b4` and `0x004e8ada..0x004e8afd`), skips all six modifications (`je/jne 0x00592b33`).
3. Otherwise, for each of the six wizard stat fields (`0x40` Health, `0x3c` Mana, `0x44` ControlLimit, `0x48` MagicResist, `0x4c` Intelligence, `0x50` CombatRating), executes MSVC's signed divide-by-100 reciprocal sequence (`imul 0x51eb851f; sar $5; add signbit`, exact C signed integer division truncating toward zero):

```c
// Exact instruction semantics at 0x005929ae..0x00592b33 (No-CD 40209ca7)
int32_t apply_difficulty_stat(int32_t base_stat,
                              int32_t table_pct,
                              int32_t wizard_difficulty_modifier) {
    // Both divisions are signed 32-bit C truncation toward zero.
    int32_t eff_pct = (table_pct * wizard_difficulty_modifier) / 100;
    int32_t delta   = (base_stat * eff_pct) / 100;
    return base_stat + delta;
}
```

#### Installed `Wizards/*.wzd` `DifficultyModifier` Census

Inspecting all installed `working/game-nocd/Wizards/*.wzd` files reveals four distinct classes:

- **Player starter/default profiles (`DifficultyModifier` absent → `0`):** `_start.wzd`, `_startGREEK.wzd`, `_startMEDIEVAL.wzd`, `_default.wzd` — never modified by difficulty.
- **Enemy AI wizards (`DifficultyModifier = 100`):** receive `+100%` of the `[DIFFICULTY]` table (`eff_pct = table_pct`).
- **Allied AI wizards (`DifficultyModifier = -50`, 24 files):** receive **`-50%`** of the `[DIFFICULTY]` table (`eff_pct = trunc(table_pct * -50 / 100)`), making allies **stronger on Initiate** and **weaker on Adept/Wizard**:
  - `Celtic52`, `Celtic62`, `Celtic72`, `Celtic82`, `Celtic83`
  - `Greek12`, `Greek22`, `Greek42`, `Greek63`, `Greek74`, `Greek83`, `Greek105`, `Greek112`, `Greek113`, `Greek122`, `Greek123`
  - `Medieval12`, `Medieval13`, `Medieval21`, `Medieval23`, `Medieval32`, `Medieval44`, `Medieval52`, `Medieval63`
- **Fixed-stat / special wizards (`DifficultyModifier = 0`):** `Medieval22`, `Medieval73`, `Medieval81`, `Medieval82`, `Medieval93`, `Medieval101`, `Medieval142`, `Medieval151`, `Medieval164`, `Medieval165`, `Medieval166`.

Effective percentage deltas (`eff_pct`) produced by `0x005929ae..0x00592b33`:

| Stat | Enemy (`+100`): Init / App / Adp / Wiz | Ally (`-50`): Init / App / Adp / Wiz |
| --- | --- | --- |
| Health (`0x40`) | `-5% / 0% / +25% / +55%` | `+2% / 0% / -12% / -27%` |
| Mana (`0x3c`) | `-25% / 0% / +25% / +50%` | `+12% / 0% / -12% / -25%` |
| Control Limit (`0x44`) | `-25% / 0% / +10% / +20%` | `+12% / 0% / -5% / -10%` |
| Magic Resistance (`0x48`) | `-20% / 0% / +25% / +50%` | `+10% / 0% / -12% / -25%` |
| Intelligence (`0x4c`) | `-20% / 0% / +25% / +50%` | `+10% / 0% / -12% / -25%` |
| Combat Rating (`0x50`) | `-50% / 0% / +50% / +100%` | `+25% / 0% / -25% / -50%` |

*(Note how C truncation toward zero turns `(-5 * -50) / 100 = +2`, `(25 * -50) / 100 = -12`, and `(55 * -50) / 100 = -27`.)*

### 1.3 Exact `AIRandomness` Formula (`0x00423a21..0x00423a5c`)

This site is the **only** consumer of `AIRandomness[0..3]` (`0x006e200c`):

```c
// Exact instruction semantics at 0x00423a21..0x00423a5c
int32_t roll = (prng_next(&g_rng_006a29d8) & 0x7fffffff) % 100;
ai_state->useRandomDecision /* +0x11ddc */ = (roll < AIRandomness[g_difficulty]) ? 1 : 0;
```

With installed `AIRandomness = [60, 15, 0, 0]`, the AI selects a randomized/suboptimal branch `60%` of the time on Initiate, `15%` on Apprentice, and `0%` on Adept and Wizard.

### 1.4 Scenario Script Difficulty Gates (`0x0046bd10..0x0046bd8f`, `0x00565606..0x00565623`, `0x0056c741..0x0056c781`)

Scenario event/objective difficulty filters check inclusive bounds with `-1` as unbounded:
- If `minDifficulty != -1 && g_difficulty < minDifficulty`: event/entry skipped.
- If `maxDifficulty != -1 && g_difficulty > maxDifficulty`: event/entry skipped.

### 1.5 Complete Accounting of All 24 `.text` Xrefs to `g_difficulty` (`0x00689924`)

Every direct reference to `0x00689924` in `.text` is accounted for:

| VA(s) | Count | Role |
| --- | --- | --- |
| `0x00423a3a` | 1 | `AIRandomness[g_difficulty]` threshold comparison |
| `0x0046bd12`, `0x0046bd26`, `0x0046bd77`, `0x0046bd8b` | 4 | Scenario event `minDifficulty` / `maxDifficulty` gating |
| `0x0047457d` | 1 | Campaign Rating victory accumulator `(g_difficulty + 1) * earned_xp` |
| `0x004b31fc`, `0x004b3459`, `0x004b34fc`, `0x004b3537`, `0x004b3593` | 5 | UI difficulty selector clamp (`0..3`) and selection writes |
| `0x004bf7bc` | 1 | Global zero-initialization (`0x004bf7a0`) |
| `0x004e8736`, `0x004e8920`, `0x004e8aa8`, `0x004e8b2f` | 4 | Startup/CLI/network-mode initialization (`0`, `atoi(...)`, or `3` for AI network battle) |
| `0x00565608`, `0x0056c743` | 2 | Event/objective list difficulty filtering |
| `0x005929c7`, `0x00592a0c`, `0x00592a49`, `0x00592a86`, `0x00592ac3`, `0x00592b00` | 6 | Six wizard stat-scaling reads (`Health`, `Mana`, `ControlLimit`, `MagicResist`, `Intelligence`, `CombatRating`) |

**Key negative finding:** `g_difficulty` is **never** used to scale spendable player XP, mana regeneration rate, or direct spell/combat damage formulas outside wizard stat scaling.

---

## 2. Campaign Rating & Experience Processing (`0x00474571..0x0047459f`, `0x00474b60..0x00474c56`)

Two 32-bit globals track the player's cumulative Campaign Rating:
- `0x006e2034` (`g_rating_max`): cumulative maximum possible rating points across won regions (7 `.text` xrefs: `0x474583`, `0x47458f`, `0x474b67`, `0x474bb8`, `0x4a76b1`, `0x4ea471`, `0x4ea7a0`).
- `0x006e2038` (`g_rating_earned`): cumulative difficulty-weighted rating points earned across won regions (6 `.text` xrefs: `0x474594`, `0x47459b`, `0x474bc1`, `0x4a76ab`, `0x4ea487`, `0x4ea7ba`).

Both globals are reset to `0` on New Campaign (`0x004a76a9..0x004a76af`) and serialized directly as two consecutive `int32_t` fields in campaign save files (`0x004ea470..0x004ea490` load, `0x004ea79f..0x004ea7c3` save).

### 2.1 Victory Update (`0x00474571..0x0047459a`)

On the Experience Processing screen, when the player wins (`0x53(%ebx) != 0`):
- `0x0056c700(&0x6f3a70)` sums `event->xpValue (+0x2cc)` across all active scenario events with `event->type (+0x4) == 8` to obtain `max_region_xp` (also displayed as `/<max_region_xp>`).
- `%ebp` holds `earned_mission_xp` (the sum of earned objective/experience entries accumulated at `0x00474477`).
- Rating accumulators update as:

```c
// Exact instruction semantics at 0x00474571..0x0047459a
g_rating_max    += 4 * max_region_xp;
g_rating_earned += (g_difficulty + 1) * earned_mission_xp;
```

Spendable player XP receives `earned_mission_xp` unscaled; only `g_rating_earned` is multiplied by `(g_difficulty + 1)` (`1x` Initiate, `2x` Apprentice, `3x` Adept, `4x` Wizard).

### 2.2 Four-Tier Rating Formatter (`0x00474b60..0x00474c56`)

`0x00474b60` loads `STR_93` (`"Rating:"`) and tier strings `STR_79..STR_82` (`Initiate`, `Apprentice`, `Adept`, `Wizard`) from `cfg\interface screens text.cfg`, formatting `'%s %s (%i%%)'` (`0x005da4e0`):

```c
// Exact instruction semantics at 0x00474b60..0x00474c56
int32_t quarter = g_rating_max / 4; // C signed trunc toward 0
int32_t tier_str_id = 0x4f;         // STR_79 ("Initiate")
int32_t pct = 0;

if (g_rating_max != 0) {
    int32_t score = g_rating_earned;
    if (score <= quarter) {
        tier_str_id = 0x4f; // STR_79 Initiate
        pct = (score * 100) / quarter;
    } else if (score <= 2 * quarter) {
        tier_str_id = 0x50; // STR_80 Apprentice
        pct = (score * 100) / (2 * quarter);
    } else if (score <= 3 * quarter) {
        tier_str_id = 0x51; // STR_81 Adept
        pct = (score * 100) / (3 * quarter);
    } else {
        tier_str_id = 0x52; // STR_82 Wizard
        pct = (score * 100) / g_rating_max;
    }
}
sprintf(out, "%s %s (%i%%)", str(0x5d), str(tier_str_id), pct);
```

Because `quarter = sum(max_region_xp)`, earning `100%` of objective XP on difficulty `d` yields exactly `100%` of tier `d` (`Initiate (100%)`, `Apprentice (100%)`, `Adept (100%)`, `Wizard (100%)`).

---

## 3. Portmanteau / Spell Research (`SpellBox.CPP`, `0x00574d00..0x0057b600`)

Static disassembly of `SpellBox.CPP` (`0x005f1184`: `c:\Projects\Chaos\SpellBox.CPP`, xref `0x005778df`) and `cfg/mitems.cfg` loading (`0x00574f9b..0x00575009`) confirms:

1. **Zero XP cost to discover or research spells:** The entire `SpellBox.CPP` code range (`0x00574d00..0x0057b600`) has **zero** references to `g_difficulty` (`0x00689924`), `g_rating_max` (`0x006e2034`), `g_rating_earned` (`0x006e2038`), or the Character Screen pricing table (`0x00659958`).
2. **Ingredient-in-Talisman discovery model:** Each of the 21 magic ingredients (`0..20`) in `cfg/mitems.cfg` defines `LawSpell` (`0x00574db1`), `NeutralSpell` (`0x00574df4`), `ChaosSpell`, and `SelectionWeight` (clamped `[0, 100]` at `0x00574ff6..0x00575009`). As described in `Interface/SpellBox/Spellboxtutorial.cfg`, spells are generated freely whenever an owned ingredient is placed into an owned Law, Neutral, or Chaos talisman slot in the Portmanteau.
3. **Progression gating is indirect:** Expanding how many spells can be prepared per battle is gated by collecting ingredients in regions and purchasing additional **Law / Neutral / Chaos Talisman** slots on the Character Screen (up to `7` per alignment).

---

## 4. Character Screen Attribute Upgrade Pricing (`0x004b5d10`)

The Character Screen stat-step pricing function at `0x004b5d10` (previously validated live across 1,643 executions and 19,716 prices in [`research/runtime/character-pricing.md`](character-pricing.md) and reconstructed in `reconstruction/campaign/character_cost.*`) computes:

```c
// Exact instruction semantics at 0x004b5d10..0x004b5f50
int32_t index = current_value / increment; // signed C trunc toward 0
if (is_increase) {
    index += 1;
}
double raw = initial + pow((double)index * linear, exponential);
int32_t price = (int32_t)trunc(raw); // _ftol at 0x0059bee0
```

*(Note: The comment in `Interface/CharacterScreen/screen (Character Screen).cfg` mistakenly writes `[initialvalue] + n to the power of [exponent value] + n * [linear value]`; the actual x86 FPU instruction `fmul` at `0x004b5d2b` multiplies `linear * index` before calling `pow` at `0x0059bcc0`.)*

### Installed `[STEPS_COSTS]` Coefficients and Bar Caps

From `Interface/CharacterScreen/screen (Character Screen).cfg` (`[STATBAR_1..3]`, `[SPRITEBAR_1..3]`, and `[STEPS_COSTS]`):

| Attribute | Min | Max | Increment | `initial` | `linear` | `exponential` | First Purchase Price (from starting Cornelius) |
| --- | --- | --- | --- | --- | --- | --- | --- |
| **Mana** | `0` | `200` | `5` | `0.0` | `0.6` | `1.3` | `11` XP (`50 → 55`, `index = 11`) |
| **Health** | `0` | `800` | `20` | `0.0` | `0.6` | `1.3` | `11` XP (`200 → 220`, `index = 11`) |
| **Control Limit** | `0` | `40` | `1` | `0.0` | `0.5` | `1.4` | `18` XP (`15 → 16`, `index = 16`) |
| **Law Talisman** | `0` | `7` | `1` | `0.0` | `22.0` | `1.1` | `64` XP (`1 → 2`, `index = 2`) |
| **Neutral Talisman** | `0` | `7` | `1` | `0.0` | `22.0` | `1.1` | `64` XP (`1 → 2`, `index = 2`) |
| **Chaos Talisman** | `0` | `7` | `1` | `0.0` | `22.0` | `1.1` | `64` XP (`1 → 2`, `index = 2`) |

**Key negative finding:** **Magic Resistance** and **Intelligence** have no `[STEPS_COSTS]` entries and are **not purchasable** on the original Character Screen.

---

## 5. `[MANA_SYSTEM]`, `[WIZARD_LEVEL]`, and Creature Rank Boosters

Parsed from `CFG/Encrypted/chaos.cfg` at `0x004e59c0..0x004e5fe5` (scalar parameters clamped to `[1, 100]`):

| Global VA | CFG Section / Key | Default (`.data`) | Installed Value | Runtime Status & Formula |
| --- | --- | --- | --- | --- |
| `0x005e1900` | `[MANA_SYSTEM] ManaGeneration` | `5` | `20` | **Active (`0x0050799f..0x005079b7`):** on creature death, refunds `((casting_cost * ManaGeneration) / 100) << 8` (24.8 fixed-point mana; `20%` of initial casting cost). |
| `0x005e1904` | `[MANA_SYSTEM] ManaRecoveryDelay` | `5` | `30` | **Active (15 xrefs):** frame delay between mana recovery ticks. |
| `0x005e1908` | `[MANA_SYSTEM] ManaRecovery` | `5` | `1` | **Active (16 xrefs):** base mana recovery increment per tick. |
| `0x005e190c` | `[MANA_SYSTEM] HealthReduction` | `5` | `0` (clamped `1`) | **Write-only (`0x004e5b9f`):** zero runtime readers in `Chaos.exe`. |
| `0x005e1910` | `[MANA_SYSTEM] LordBooster` | `5` | `50` | **Active (`0x00507661..0x00507687`, 13 xrefs):** rank `1` (Lord) stat bonus `stat + (stat * LordBooster) / 100` (`+50%`, unsigned reciprocal `0x51eb851f`, `shr 5`). |
| `0x005e1914` | `[MANA_SYSTEM] KingBooster` | `5` | `100` | **Active (`0x00507688..0x005076a8`, 13 xrefs):** rank `2` (King) stat bonus `stat + (stat * KingBooster) / 100` (`+100%`). |
| `0x005e1918` | `[MANA_SYSTEM] DamagePoints` | `5` | `1` | **Write-only (`0x004e5d0d`, `0x004e5f6b`, `0x004e5fe5`):** parsed three times, zero runtime readers in `Chaos.exe`. |
| `0x006c4764..0x006c4774` | `[WIZARD_LEVEL] SPUpgradeLevel` | `[0; 5]` | `[4, 8, 14, 20, 28]` | **Active (`0x00593a90..0x00593aff`):** when `wizard->regionsConquered (+0x100)` equals `SPUpgradeLevel[i]`, sets `wizard->wizardLevel (+0xfc) = 2 + i` (Levels `2..6` at `4, 8, 14, 20, 28` conquered regions). |
| `0x006e000c..0x006e001c` | `[WIZARD_LEVEL] MPUpgradeLevel` | `[0; 5]` | `[1, 2, 3, 4, 5]` | **Write-only (`0x004e5e85`):** zero runtime readers in `Chaos.exe`. |

Creature rank thresholds (`LordExperienceLevel` / `KingExperienceLevel`) are loaded per creature from `Creatures/*.cfg` at `0x00504560..0x00504620`.

---

## 6. Delta Summary vs. Current Native `game/simulation/` Policies

This table documents the exact gaps between recovered `Chaos.exe` (`40209ca7`) formulas and the current explicit native policies in `game/simulation/`, to guide future opt-in parity work without conflating static recovery with live replacement:

| System | Recovered `Chaos.exe` (`40209ca7`) | Current Native `game/simulation/` |
| --- | --- | --- |
| **Difficulty scaling** | 6 wizard stats scaled via `trunc(table[d] * DifficultyModifier / 100)` (`+100` enemies, **`-50` allies**, `0` player), plus `AIRandomness = [60, 15, 0, 0]`, scenario gates, and `(d + 1)` Campaign Rating multiplier. Spendable XP is **unscaled**. | `game/simulation/difficulty_artifacts.cpp` uses an explicit native policy (`enemyManaRegenPct`, `enemyDamagePct`, `enemyAiCadencePct`, `enemyStartingManaPct`, `playerXpMultiplierPct = 100/100/115/130`, `aiAggressionOffset`). |
| **Campaign Rating** | Tracks `g_rating_max += 4 * max_region_xp` and `g_rating_earned += (d + 1) * earned_xp`, formatted into 4 tiers (`Initiate / Apprentice / Adept / Wizard`) with `(pct%)`. | Not yet modeled in `CampaignProgression`. |
| **Spell Research / Portmanteau** | Free ingredient-in-talisman discovery (`SpellBox.CPP` charges `0` XP). | `game/simulation/spell_research.*` models an explicit native XP-cost research policy alongside Portmanteau slotting. |
| **Character Screen Upgrades** | Non-linear `trunc(initial + (linear * index)^exponential)` across Mana (`200`), Health (`800`), Control Limit (`40`), and 3 Talismans (`7` each). Magic Resistance & Intelligence are not purchasable. | `game/simulation/campaign_progression.cpp` uses flat native XP costs and allows Magic Resistance / Intelligence purchases (`reconstruction/campaign/character_cost.*` already implements the exact `0x004b5d10` formula). |
| **Wizard Levels & Creature Ranks** | `SPUpgradeLevel = [4, 8, 14, 20, 28]` regions conquered; creature Lord (`+50%`) / King (`+100%`) boosters; `20%` death mana refund. | Ready to wire directly from decoded `CFG/Encrypted/chaos.cfg`. |
