# PE32 Stage-1 Switch-Arm Audit — Slice 1A: `EffectType 0..88` (`nocd-40209ca7`)

This document records the exhaustive 89-case (`EffectType 0..88`) static
switch-arm audit of the `Effect` state machine in No-CD `Chaos.exe`
(`40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`) and the
pure-native PE32 parity rules implemented in
`game/simulation/pe32_spell_handlers.{hpp,cpp}` (Section 10) and
`apps/native-encounter/spell_catalog_effects.cpp`.

## 1. Audited Jump Tables

| Function | Entry VA | Jump Table VA | Byte-Index VA | Cases | Unique Arms | Scope |
| --- | --- | --- | --- | ---: | ---: | --- |
| `Effect::Init` | `0x00493f20` | `0x004943bc` | `0x004943cc` | 24 | 4 | Effect init subtype setup (`type - 9`) |
| `Effect::Setup / Delivery` | `0x00494ab0` | `0x00496f04` | — | 89 | 71 | Primary `EffectType 0..88` setup/delivery (`effect-type-setup`) |
| `Effect::Setup` sub-switch | `0x00494ab0` | `0x00497068` | `0x00497084` | 35 | 7 | `ET 19` projectile trail sprite selection |
| `Effect::Tick / Lifecycle` | `0x004970e0` | `0x00499e24` | — | 89 | 60 | Primary `EffectType 0..88` per-tick update (`CAST.secondary-type3`) |
| `Effect::Tick` sub-switch 1 | `0x004970e0` | `0x00499f88` | `0x00499f98` | 45 | 4 | `ET 55` attached effect tracking/cleanup (`type - 14`) |
| `Effect::Tick` sub-switch 2 | `0x004970e0` | `0x00499fc8` | `0x00499fd8` | 45 | 4 | `ET 62 / 65` campaign portal / timer cleanup (`type - 14`) |
| `Effect::Tick` sub-switch 3 | `0x004970e0` | `0x0049a008` | — | 8 | 8 | `ET 81` 8-way directional Sloth wave pulse (`dir 0..7`) |
| `Effect::Tick` sub-switch 4 | `0x004970e0` | `0x0049a028` | — | 5 | 4 | Shared falling/waterline landing dispatch (`0x00499d75`) |

All **89** `EffectType` IDs (`0..88`) are active in at least one of Setup
(`0x00494ab0`) or Tick (`0x004970e0`): **64** have both active, **11**
Setup-only, **14** Tick-only, and **0** are both no-op.

## 2. Complete 89-`EffectType` Family Classification (`0..88`)

| Family | EffectType IDs | Verified Behavior |
| --- | --- | --- |
| **Spell Projectiles, Rays & Trails** | `0–7`, `12–13`, `19`, `21`, `30–31`, `34`, `48` | Direct/homing bolts (`0–1`), arcing throws (`2`), instant ray (`3` -> `0x4973f7`), arrow/dart (`4–5`), tracking orb (`6`), ballistic throw (`7`), explosion/flash (`12–13`), trail sprites (`19`), Lightning (`21` -> `0x493e20` Blob counter), Bolt Lightning (`48`) |
| **Summons, Hazards, Totems & Buffs** | `8–9`, `11 -> 14`, `18`, `24`, `25 -> 26 -> 27`, `32 -> 33`, `35 -> 36/37`, `42`, `46`, `49`, `51–52`, `56`, `66–69`, `72–77`, `79–81`, `84` | Summon portal (`8`), Tornado (`9`), Fire (`11->14`), Terror (`18`), Raise Dead sink (`24`), Gooey Blob (`25->26->27`), Totems (`32->33`, Guardian beam `46`, Totem of Life beam `42`), Meteor (`35->36/37`), Scythian Bow turret (`51/52`), Tangle Vine (`56`), Gorgon Stare (`67->68`), Judgement (`69`), Sloth wave chain (`75`, `84->81->79`), Buff expiry tickers (`66, 72–74, 76–77, 80`) |
| **3D Explosion / Ignite / Blast** | `44 -> 45 -> 14` | Spawned by `0x004a02e0`; 3-mode `ET 45` tick (`0x0049871a`, 259 insns) walking origin + 26 3D offsets (`0x005e178c..0x005e18c4`) for ignite+fire (`mode 1`), terrain burn + midpoint blast damage + Gooey Blob drain (`mode 0`), or `SpellDispatch` (`mode 2`) |
| **Artifacts & Falling WorldObjects** | `15–16`, `23`, `28–29`, `38`, `39 -> 55`, `41`, `50`, `53`, `57`, `60–61`, `64`, `83`, `86` | Shared gravity/waterline landing tick (`0x00499d75`), thrown/bouncing artifact projectile (`57`, `0x00499082` -> `0x004694e0`/`0x00468ad0`), creature-tracked artifact triggers (`28–29`, `38`, `39->55`), EVT/artifact cast failure mana refund (`64`, `0x00495aac`) |
| **Campaign Portal & Countdown Timer** | `62`, `65 -> 78 / 27` | Spawned by EVT (`0x005695c0`), updates timer HUD (`0x004dde90..0x004de610`), beacon (`0x004f3010`), `[0x006dbc26] = 1`, cleans up via `0x00556a00` (45-case sub-switch `0x00499fc8`) |
| **Ground Markers, VFX & Floating Text** | `10`, `17`, `20`, `22`, `40`, `43`, `47`, `54`, `58–59`, `63`, `70`, `71`, `82`, `85`, `87–88` | Floating numbers (`82`), ground markers (`43/70 -> 87`), particle/audio VFX; **`ET 10` (`0x00494fd9`) & `ET 71` (`0x004969ee`) draw SIM PRNG `0x006e1ac8` during Setup** |

## 3. Slice 1A Gameplay Parity Rules Implemented (Section 10 of `pe32_spell_handlers.{hpp,cpp}`)

1. **`ET 42 (0x2a)` Totem of Life Poison-Cure Roll (`0x00498b73..0x00498be7`):**
   - Added `pe32EvaluateTotemOfLifePoisonCure` and wired it into `pulseTotemOfLife` (`apps/native-encounter/spell_catalog_effects.cpp`) under `originalRules`.
   - Checks `target->poisoned (+0x114) != 0`, draws from simulation PRNG `0x006e1ac8`, computes `threshold = floor(100 * SPELL[65].SpellStrength [0x006bc985] / (Strength + target.MR))`, and cures via `0x00516150` strictly when `roll > threshold` (never clearing non-poison `status8d5`).
2. **`ET 45 (0x2d)` 3-Mode Explosion / 27-Cell Ignite / Blast-Damage / Gooey-Blob Drain (`0x0049871a..0x00498a97`):**
   - Added `kPe32Blast3DNeighborOffsets` (`0x005e178c..0x005e18c4`), `pe32Blast3DNeighborhoodCells`, `pe32Explosion45Mode0CreatureHeightMatches`, `pe32EvaluateExplosion45GooeyBlobDrain` (requiring `(flags & 0x30) != 0 && (flags & 0x10) == 0`, extra `-10` penalty when `rem <= 10`), and `pe32EvaluateExplosion45Tick`.
3. **`ET 57 (0x39)` Thrown/Bouncing Artifact Projectile (`0x00499082..0x00499320`):**
   - Added `pe32EvaluateThrownArtifactTick` (`res == 0` creature impact + drop type `10`, `res in {1, 2, 3}` terrain/bound drop type `10`, in-flight looping sound `0x2c6`).
4. **Shared Falling / Waterline Landing Tick (`0x00499d75..0x00499e23`, sub-switch `0x0049a028`):**
   - Added `pe32EvaluateFallingEffectWaterlineAndLanding` (`ET 14` Fire extinguish crossing below `waterLevel`, `0x417` splash crossing below `waterLevel - 1`, 5-case landing dispatch `0 -> 0x49a240`, `1 -> 0x49a0b0`, `2|4 -> cleanup`).
5. **`ET 64 (0x40)` EVT/Artifact Failure Mana Refund (`0x00495aac..0x00495b58`):**
   - Added `pe32EvaluateEffect64CastFailure` (sound `0x3f3`, wizard refund `ManaCost << 8` unless `flag5c == 4`, effect destroy).
6. **`ET 10 (0x0a)` & `ET 71 (0x47)` SIM PRNG `0x006e1ac8` Setup Rolls (`0x00494fd9` & `0x004969ee`):**
   - Added `pe32RollEffect10AnimAdvanceSteps` (`% 8`) and `pe32RollEffect71VisualVariant` (`% 3` -> `{0x14, 0x15, 0x0d} << 4`).

> **Scope boundary:** Static PE32 disassembly recovery, pure-native C++17 unit
> tests (`tests/pe32-spell-handlers-test.cpp`), and native encounter parity
> tests (`tests/pure-native-spell-artifact-parity-test.cpp`,
> `tests/native-wizard-spellbook-test.cpp`) only. Live runtime equivalence and
> live replacement remain separate milestones.
