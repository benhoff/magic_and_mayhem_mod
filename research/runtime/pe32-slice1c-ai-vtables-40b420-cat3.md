# Slice 1C Static PE32 Audit: AI Task Vtables, `0x0040B420` (4 Switches / 247 Cases), and `AI.regional-maintenance-*` Category 3 (`nocd-40209ca7`)

- **Target binary:** `working/game-nocd/Chaos.exe` (SHA-256 `40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`).
- **Verifier & tests:** `tools/verify-pe32-slice1c-ai-audit.py`, `tests/test-pe32-slice1c-ai-audit.py`, `tests/pe32-doors-traps-ai-test.cpp`, `tests/native-wizard-wzd-ai-test.cpp`.
- **Evidence boundary:** Static PE32 disassembly, call-graph reachability, retail `CFG/Encrypted/creature.cfg` & `AI/Brain.dat` inspection, and focused native unit tests. Does **not** promote `live_equivalence` or `live_replacement`.

---

## 1. AI Task Vtables (`61` Real 7-Slot Classes, `6` Dead Prototypes, `13` Unmentioned Non-Trivial Methods)

Scanning `.rdata` (`0x005c5358..0x005c5a67`) finds **61** genuine 7-slot AI Task vtables (`Prepare`, `Clone`, `Next`, `Save`, `Lifetime`/`Execute`, `Execute`, `OnExpire`):
- **1** abstract base (`0x005c5358`) + **1** fallback Kind 0 (`0x005c53c0`).
- **53** live subclasses registered in the null-terminated factory table `0x005d8474[0..52]` (Kinds `5, 6, 8, 9, 11..59`).
- **6 completely unreachable subclasses** (**Kinds `1, 2, 3, 4, 7, 10`**) omitted from `0x005d8474[0..52]`. Their static prototype globals are only constructed in `_initterm` (`0x00401000..0x00407600`) and destroyed in `_atexit`, with **0** non-init references in the executable, **0** callers of `Clone()`, and **0** heap/stack constructions outside `_initterm`. Retail `AI/Brain.dat` likewise contains only the 7 live model keys `[6, 8, 9, 11, 12, 13, 14]` (omitting `7` and `10`).
- *(A naive 4-byte `.text`-pattern scan counts `62` starts because `0x005c59e8`—slot 3 of `0x005c59dc`—matches an unrelated 4-byte sequence in `.text`.)*

| Kind | Vtable | Prototype Global | Default Ctor (`_initterm`) | Non-Init Refs | Unmentioned Non-Trivial Methods |
| ---: | --- | --- | --- | ---: | --- |
| `1` | `0x005c58e0` | `0x005f9e90` | `0x00422c30` (`0x401005`) | `0` | `0x004404d0` (`Prepare`), `0x004406d0` (`Next`), `0x00440760` (`Execute/Lifetime`) |
| `2` | `0x005c5918` | `0x005f4510` | `0x004230f0` (`0x4011b5`) | `0` | `0x0043ed20` (`Prepare`), `0x0043ee70` (`Next`), `0x0043ef10` (`Save`) |
| `3` | `0x005c5934` | `0x005f6148` | `0x00423360` (`0x401365`) | `0` | `0x0043efa0` (`Prepare`), `0x0043f150` (`Next`) |
| `4` | `0x005c5950` | `0x005fa4e8` | `0x00425d00` (`0x401515`) | `0` | `0x0043f1e0` (`Prepare`), `0x0043f240` (`Next`) |
| `7` | `0x005c5988` | `0x005fa660` | `0x00426340` (`0x401a35`) | `0` | `0x00432fc0` (`Prepare`) |
| `10` | `0x005c59dc` | `0x005f9770` | `0x00426f70` (`0x401f75`) | `0` | `0x004379d0` (`Next`) |

- **12 of the 13** unmentioned non-trivial methods belong to these 6 dead classes (`unused_candidate`).
- **1 of the 13** is live: `0x0044a3d0` (`mov al, 1; ret 0xc`), slot 5 `Execute()` of **Kind 59 Mana Reserve** (`0x005c550c`, `factory[52]`, global `0x005f6f68`):
  - `Prepare`: `0x0044a0a0`, `Next`: `0x0044a160` (implemented as `pe32AiScoreManaReserve` in `game/simulation/pe32_spell_ai_scoring.cpp`; header comment corrected from `0x0044B6D0` to `0x0044A160`), `Save`: `0x0044a3b0` (1-byte `ret`), `Lifetime`: `0x0044a3c0` (`mov eax, 0x28; ret` = `40` ticks), `Execute`: `0x0044a3d0` (`return 1`, hold/conserve mana).
- All **8** unmentioned slot-6 `OnExpire` callbacks (`0x00434370`, `0x004367d0`, `0x004378c0`, `0x00438b80`, `0x00439e70`, `0x0043b3e0`, `0x0043c600`, `0x0043ddf0`) are verified **1-byte `ret` (`0xc3`)** no-ops (`runtime_support`).

---

## 2. `0x0040B420` (`AiComputeFactors` — 4 Switches / 247 Cases)

| Switch | Table VA | Cases | Domain |
| --- | --- | ---: | --- |
| 1. Outer group dispatch | `0x0040dfe4` → `0x0040dfcc` | `124` | `fid 1..124` → 6 groups (`OG` 56, `26`, `58`, `EG` 53, `84`, `WA` 12) |
| 2. Own-Group (`OG_*`) | `0x0040e060` | `57` | `fid 1..57` (`26` routes to loop footer `0x40c6de`) |
| 3. Enemy-Group (`EG_*`) | `0x0040e144` | `54` | `fid 59..112` (`84` routes to loop footer `0x40d959`) |
| 4. Wizard-Army (`WA_*`) | `0x0040e21c` | `12` | `fid 113..124` |
| **Total** | — | **`247`** | — |

### Reachability & Native Parity Fixes
- **67** features (`Brain67`) are passed directly to `0x0040b420` by all 7 live `Brain.dat` tasks and are implemented in `reconstruction/creature-ai/owner_{planner,group}_features.cpp` and `owner_task6_feature_inputs.cpp`.
- **27** integer slots (`1..8, 12, 13, 20, 57, 59..66, 70, 71, 78, 85, 113, 120, 123`) plus `0x0040f1b0` (`16, 18, 27, 55`) are passed via `0x0040eba0` (`AiCombineBatch`, 116 callers) and are covered in `game/simulation/pe32_spell_ai_scoring.cpp` (`pe32AiEvalGroupMetric`).
- **35** features (`11, 15..19, 21..25, 56, 67..69, 72..77, 79..83, 114..119, 121..122, 124`) are never requested by any caller in retail `Chaos.exe`.
- **Original `Chaos.exe` uncalled WA bugs:** `WA_AVERAGE_MR` (`117` @ `0x0040dbe0`) and `WA_AVERAGE_DANGER` (`121` @ `0x0040dd69`) never call `0x0052a710` to iterate creatures—they dereference stale `ebp` and hardcode divisor `esi = 1` before jumping to `0x0040c709`. Neither is called in retail `Chaos.exe`.
- **Live parity bugs found and fixed in native code:**
  1. **`EG_NWIZARDS` (`78` @ `0x0040cc5f`) & `EG_WIZARD_IN_GROUP` (`94` @ `0x0040d053`):** Unlike `OG_NWIZARDS` (`20` @ `0x0040b8b2`) and `OG_WIZARD_IN_GROUP` (`36` @ `0x0040bcf1`), enemy wizard queries do **not** filter out `+0x7c` illusions (enemy illusion wizards deceive the AI). Fixed `case 78u` in `game/simulation/pe32_spell_ai_scoring.cpp` and added `32, 33, 36, 56, 90, 91, 94, 118, 119, 122, 124`.
  2. **Native `+0x7c` illusion wiring (`apps/native-encounter/strategic_ai_wizard_tactics.cpp`):** `buildLiveCreatureMetrics()` previously derived `out.stunnedOrBlocked` only from `a.block7c` while setting `out.isIllusion` from `maint.lifespan > 0`, omitting `+0x7c` halving (`0x0040b570`/`0x40b594`/`0x40b6c5`) for native illusions and conflating Bury (`block723 == 1`). Fixed to `out.isIllusion = (a.block7c != 0u) || (maint.lifespan > 0 && a.block723 == 0u); out.stunnedOrBlocked = out.isIllusion;`, and wired `waMana`/`waMaxMana`/`waWizardDanger`/`waWizardMaxHealth`.
  3. **Per-creature `+0x7c` halving (`reconstruction/creature-ai/owner_task6_feature_inputs.cpp`):** `0x0040bb33` (`28`), `0x0040bb57` (`29`), and `0x0040bb97` (`30`) halve each `+0x7c` creature's `combatValue[0..3]` individually before summing across the group (while leaving `31` `OG_DEFENCE` unhalved at `0x0040bbbb`), rather than halving the entire group total whenever `anyFriendlyBlocked` is set.

---

## 3. `AI.regional-maintenance-*` Category 3 (Underwater)

The three dispatch tables in `0x005416d0` (`0x005421e4` cache, `0x005421f8` allowance, `0x0054220c` success) are **provably unreachable for Category `3`** in retail `Chaos.exe`:
- `0x005416d0` has **exactly 8 direct `E8` callers** in the entire binary—all inside `0x00540820` (`0x540a8b`, `0x540c0f`, `0x540d56`, `0x540e81`, `0x540fe3`, `0x541125`, `0x5411c9`, `0x54124b`)—and **0** pointer references. Those 8 calls pass only categories `{0, 0, 1, 1, 2, 2, 4, 4}`; Category `3` is never passed.
- Static graph construction (`0x0053c320` → `0x0053ce50`) has the identical 8-call structure and likewise never probes Category `3`.
- Retail `CFG/Encrypted/creature.cfg` confirms **0 of 28** species have `SwimmingAbility == 2` (`23` have `1`, `4` have `3` [species `12, 13, 14, 17`], `1` has `0` [species `22`], `0` have `2`).
- Disassembly of the dead Category `3` path in `0x005416d0`: saves `from.z`/`to.z` (`[ebp+0x5c]`/`[ebp+0x7e]`) at `0x541716`; checks working/previous `clearance[6..8]` (`[ebp+0x3a]`/`[ebp+0x69f7]`) and clamps endpoints below waterline `[0x006c5c80]` to `waterLevel - height` at `0x54184b..0x5418af`; uses allowance `125` (previously admitted) or `31` (`0x1f`) at `0x541a36`; sets `[ebp+0x3a] = 1` + max height at `0x542110`; restores saved Z coordinates at `0x542158`.
