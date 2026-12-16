# Static PE32 Recovery: Melee Combat Modifiers, Poison/MR Recovery Timers, AlignDrift & Speech Box Physics (`Chaos.exe`)

- **Binary under inspection:** `working/game-nocd/Chaos.exe` (SHA-256 `40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`)
- **Encrypted config verified:** `working/game-nocd/CFG/Encrypted/chaos.cfg` (`[COMBAT_MODIFIERS]`, `[POISON_POINTS]`, `[MR_RECOVERY]`, `[GLOBAL_OPTIONS]`, `[SPEECH_BOX]`)
- **Verification tool:** `tools/verify-pe32-combat-modifiers-speech.py`
- **Automated tests:** `tests/test-pe32-combat-modifiers-speech.py`
- **Scope & evidence status:** **Static PE32 disassembly, `.data` constant verification, and encrypted `chaos.cfg` cross-check only.** This document does **not** claim live Wine/Win32 runtime observation (`live_equivalence`) or `live_replacement`.

---

## 1. Melee Combat Modifiers (`[COMBAT_MODIFIERS]`, `0x004e576a..0x004e5990`, `0x0050c4bb..0x0050c5ba`)

| Config Key | Global VA | `.data` Default | Loader Clamp / Scale | Retail `chaos.cfg` → Runtime Value |
| --- | --- | --- | --- | --- |
| `RelativeFacing` | `0x005e1758` (`8 × i32`) | `[0, 0, 25, 50, 75, 50, 25, 0]` | Each clamped `[0, 500]`, then **`(5 * v) / 2`** (`0x004e596b`) | `[0, 0, 10, 25, 50, 25, 10, 0]` → **`[0, 0, 25, 62, 125, 62, 25, 0]`** |
| `RelativeHeight` | `0x005e1778` (`i32`) | `25` | Clamped `[0, 500]`, then **`(5 * v) / 2`** (`0x004e5846`) | `25` → **`62`** |
| `Impetus` | `0x005e177c` (`i32`) | `62` | Clamped `[0, 500]`, then **`(5 * v) / 2`** (`0x004e57c7`) | `50` → **`125`** |

### Exact Melee Modifier Formula (`0x0050c4bb..0x0050c5ba`)
1. **Height advantage (`0x0050c4bb..0x0050c4db`):**
   - `dz = attacker.z - defender.z`: `+RelativeHeight` if `dz > 0`, `-RelativeHeight` if `dz < 0`, `0` if `dz == 0`.
2. **Relative facing flank/backstab (`0x0050c4db..0x0050c4f2`):**
   - Adds `g_relativeFacing[relativeOctant]` (`0..7` from `0x0050c930`).
3. **Piece-wise charge impetus (`0x0050c4fa..0x0050c5b6`):**
   - Active when `attacker->hasImpetus (+0x16c) != 0` (immediately cleared to `0` on strike). Let `M = attacker->momentum (+0x170)` and `I = g_impetus (0x005e177c)`:
     - `M > 1000`: **`4 * I`**
     - `750 < M <= 1000`: **`3 * I + ((M - 750) * I) / 250`** (exact magic multiply `0x10624dd3`, `sar 4`)
     - `500 < M <= 750`: **`2 * I + ((M - 500) * I) / 250`**
     - `200 < M <= 500`: **`1 * I + ((M - 200) * I) / 300`** (exact magic multiply `0x1b4e81b5`, `sar 5`)
     - `M <= 200`: `0`

---

## 2. Poison Delay, MR Recovery Clamp Quirk & Alignment Drift (`0x004e7c14..0x004e7d13`, `0x004e49af`, `0x0050a7b4..0x0050a80e`)

- **`[POISON_POINTS] PoisonDelay` (`0x006de830`):**
  - Loader (`0x004e7c42`): clamped to **`[0, 25]` (`0x19`)**; fallback **`5`** when key absent. Retail `chaos.cfg` = **`4`**.
  - Runtime (`0x0050a7b4`): after poison damage tick, schedules `creature->nextPoisonTick (+0x8d9) = g_gameTick + g_poisonDelay`.
- **`[MR_RECOVERY] MRDelay` (`0x006a49dc`) — Original Clamp Quirk:**
  - Loader (`0x004e7ccd`): clamped to **`[0, 25]` (`0x19`)**; fallback **`30` (`0x1e`)** when key absent.
  - **Retail binary quirk:** `chaos.cfg` specifies `MRDelay = 60`, which `0x004e7ccd` (`cmp eax, 0x19`) **clamps down to `25`**!
  - Runtime (`0x0050a7d3..0x0050a80e`): whenever `creature.mr (+0x84) < baseMr (type+0x28)` AND `g_gameTick > creature->nextMrTick (+0x8e1)`, increments `mr += 1` and schedules `nextMrTick = g_gameTick + g_mrDelay`.
- **`[GLOBAL_OPTIONS] AlignDrift` (`0x005e1750`):**
  - `.data` default **`256`**, loader (`0x004e49dd`) clamps to **`[0, 10000]` (`0x2710`)**; retail `chaos.cfg` = **`128`**.

---

## 3. Speech Box 3-Tier Scroll Physics (`[SPEECH_BOX]`, `0x004e7d2f..0x004e7f4d`, `0x005745b0..0x00574617`)

Three speed tiers (`tier = box->speedTier (+0xbf) ∈ {0, 1, 2}`):

| Array | Global VA | `.data` Default | Retail `chaos.cfg` |
| --- | --- | --- | --- |
| `Maxspeed[0..2]` | `0x005f08d0` | `[32, 64, 128]` | `[64, 128, 256]` |
| `Startspeed[0..2]` | `0x005f08dc` | `[2, 4, 8]` | `[8, 16, 24]` |
| `Accelspeed[0..2]` | `0x005f08e8` | `[2, 4, 8]` | `[6, 8, 12]` |

Per-frame velocity update (`0x005745b0..0x00574617`) with `remaining = abs(target (+0x34) - current (+0xad))`:
- If `remaining < brakingDistance`: `speed = max(Startspeed[tier], speed - Accelspeed[tier])`.
- Else (`remaining >= brakingDistance`): `speed = min(Maxspeed[tier], speed + Accelspeed[tier])`.
