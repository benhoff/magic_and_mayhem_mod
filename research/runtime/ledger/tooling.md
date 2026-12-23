# Tooling & Accounting Coverage Ledger

Record new coverage accounting, evidence storage, repository layout, and
integration/worktree tooling milestones here (newest first).

Earlier entries (2026-10 through 2026-12-13) live in
[archive-2026-10-to-12.md](archive-2026-10-to-12.md).

## PE32 CFG & True/False Guard-Clause Checklist on `512 B – 1 KB` Gameplay Functions (`nocd-40209ca7`), 2026-12-23

- Extended the Stage-2 per-function PE32 CFG & True/False guard-clause audit to
  all **141** behavior-mapped PE32 functions in the contiguous `512 B – 1,023 B`
  (`0.5 KiB – 1 KiB`) gameplay band (`{SP, CB, AI, PF, GP, CAST}`) in
  [pe32-cfg-guard-clause-checklist-512-1k.md](../pe32-cfg-guard-clause-checklist-512-1k.md)
  (`102,765 B`, `31,926` instructions, `5,298` basic blocks, `3,273` `JCC`s,
  `17` indirect switches, `446` loop back-edges, `346` exits, `1,969` calls;
  `59` target / `61` all `comparison: recorded`, `20` at `live_equivalence`,
  `82` target / `80` all `comparison: none`; `#036` `0x004ada70` (`3` JCCs),
  `#037` `0x004ba500` (`3` JCCs), and `#130` `0x0040af00` (`4` JCCs) have 100%
  of their JCCs anchored).
- Audited **1,052** binary-verified structural `JCC` guard clauses (**2,104**
  explicit True/False arms: `1,367` `[x]` verified parity, `420` `[~]`
  partial/bounded/portable-only/policy, `317` `[ ]` missing/divergent/unimplemented)
  and logged **60** prioritized guard gaps (`GAP-512B-01`..`GAP-512B-60`),
  including high-severity concrete native bugs:
  - `pe32EvaluateFireSpread` (`0x0048a540`) probing `origin.z` instead of
    `origin.z + 1`, with live fire spread disabling upward spread (`GAP-512B-01`);
  - Missing `0x004915d0` totem placement & 8-neighbor spacing validator, plus
    Guardian Totem / Totem of Life LOS, nearest-target, single-target break, and
    full-HP cure bugs (`0x00490ed0`, `0x004912d0`, `GAP-512B-02`..`GAP-512B-03`);
  - `StepPe32PestilenceTick` (`0x00507cd0`) missing early return after first
    contagion hit and reversed live PRNG draw order (`GAP-512B-09`);
  - `FindRangedOpponent` (`0x005164f0`) initializing `bestScore = 0` vs `-1`
    and omitting `stopOnFirst` mode, `HasClearShotAtCreature` (`0x00515620`)
    omitting target visibility, and `TryMeleeKnockback` (`0x00521160`) calling
    `g.legal` instead of `g.move` (`GAP-512B-10`, `GAP-512B-11`, `GAP-512B-14`);
  - Syrinx Pipes (`0x004677f0`) omitting living-wizard & creature-cap guards,
    Thor's Hammer (`0x00466f40`) omitting LOS and using `Data1=29` instead of
    Effect `0x39`, Quick-Battle `mitems.cfg` omitting `[0, 100]` weight clamp
    and mana-filtered weighted sampler (`0x00574f50`, `0x005751b0`), and
    `Map::OpenDoor` (`0x004f35d0`) clearing `Height * spanMultiplier` instead of
    `Height` slices + Hand of Glory (`0x0050f850`) depleting on first door
    (`GAP-512B-15`, `GAP-512B-16`, `GAP-512B-19`, `GAP-512B-30`, `GAP-512B-31`);
  - Live `StrategicCreatureWork` (`0x00523470`), `PeriodicTerrain`
    (`0x00522ad0`), `DeathBehavior` (`0x0050d580`), regional danger inputs
    (`0x0041f6a0`/`0x004202e0`/`0x00420e20`), Kind-15 Summon `rank == 2` guard
    (`0x004422a0`), ally obs-group strict owner+visibility (`0x00411e70`/
    `0x004121c0`/`0x00412cc0`), and live Cure / Self-Haste / Group-Haste /
    Raise-Dead / visibility wiring drift (`GAP-512B-20`..`GAP-512B-29`,
    `GAP-512B-32`..`GAP-512B-33`).
- Added deterministic binary-anchored verifier
  `tools/verify-pe32-cfg-guard-checklist-512-1k.py` and unit suite
  `tests/test-pe32-cfg-guard-checklist-512-1k.py` validating all `141/141`
  function extents against `register.json` + `binary-nocd-20261223.json`,
  exact JCC counts for the 3 low-JCC functions, and decoding all `1,052/1,052`
  cited `JCC` opcodes & branch targets directly from `Chaos.exe` (`40209ca7`).
- **Verification & scope boundary:** `verify-pe32-cfg-guard-checklist-512-1k.py
  --strict`, `tests/test-pe32-cfg-guard-checklist-512-1k.py` (`4/4` incl.
  tampered-target negative control), `tools/verify-pe32-all.py --media
  working/game-nocd --with-tests --strict`, `tests/test-re-coverage.py`,
  `tests/test-coverage-gate.py`, and `./tools/original-manifest.sh verify`.
  Static PE32 disassembly & source audit only; no `comparison: recorded`,
  `live_equivalence`, or `live_replacement` promotion is claimed.

## PE32 CFG & True/False Guard-Clause Checklist on `1 KB – 2 KB` Gameplay Functions (`nocd-40209ca7`), 2026-12-23

- Extended the Stage-2 per-function PE32 CFG & True/False guard-clause audit to
  all **72** behavior-mapped PE32 functions in the `1,024 B – 2,047 B`
  (`1 KiB – 2 KiB`) gameplay band (`{SP, CB, AI, PF, GP, CAST}`) in
  [pe32-cfg-guard-clause-checklist-1k-2k.md](../pe32-cfg-guard-clause-checklist-1k-2k.md)
  (`98,635 B`, `30,213` instructions, `4,719` basic blocks, `2,886` `JCC`s,
  `12` indirect switches, `452` loop back-edges, `156` exits, `2,017` calls;
  `24` target/all `comparison: recorded`, `6` at `live_equivalence`, `48`
  `comparison: none`; `#69` `0x00559970` `ScriptEvent::ScriptEvent` verified as
  a straight-line branchless `0`-JCC constructor).
- Audited **539** binary-verified structural `JCC` guard clauses (**1,078**
  explicit True/False arms: `758` `[x]` verified parity, `230` `[~]`
  partial/bounded/portable-only/policy, `90` `[ ]` missing/divergent/unimplemented)
  and logged **18** prioritized guard gaps (`GAP-1K-01`..`GAP-1K-18`), including:
  - Wrong death mana bounty recipient (victim's wizard instead of killer's) &
    missing wizard-death minion cascade in `Combat::health` (`0x00507971`,
    `0x00507941`, `GAP-1K-01`);
  - Ranged `/3` penalty testing `flying` instead of `isUndead (+0xf8)`, Champion
    of Chaos `SPELL_102` mapped to Pestilence instead of rolled LRC `+0x8d5`
    poison + XP, hardcoded `attackerRank = 0u`, and missing ranged illusion
    dispel (`0x00515d0d`, `0x00515e6b`, `GAP-1K-02`);
  - `performCreatureExplosion` leaving a corpse, sparing allies, and diverging on
    falloff/LOS (`0x0052018c`, `0x005202b7`, `GAP-1K-03`);
  - Wrong receiver on melee disengage in `actor_ownership.hpp:154` (`0x0051f715`,
    `GAP-1K-04`);
  - `pulseTotemOfFear` testing `a.ai.motion` instead of Levitate (`+0x798`) and
    wizard exclusion in Fear/Lorelei auras (`0x00490aa2`, `0x004909bb`,
    `GAP-1K-05`);
  - Live AI Subversion `+59` vs `-59` sign flip, Blood Lust `status821` vs
    `status778` input bug, and Excalibur wizard exclusion (`0x0044b707`,
    `0x0045cce2`, `0x0044fd8c`, `GAP-1K-06`);
  - Live `wizards_casting.cpp` `+0x7c` refusal restricted to wizards and
    omitting Spell `54` from strict same-owner (`0x0057cc73`, `0x0057cbf9`,
    `GAP-1K-07`); and weighted wizard start-pos ignoring RNG draw (`0x004f0d58`,
    `GAP-1K-08`).
- Added deterministic binary-anchored verifier
  `tools/verify-pe32-cfg-guard-checklist-1k-2k.py` and unit suite
  `tests/test-pe32-cfg-guard-checklist-1k-2k.py` validating all `72/72` function
  extents against `register.json` + `binary-nocd-20261223.json`, verifying the
  branchless body SHA-256 of `0x00559970`, and decoding all `539/539` cited
  `JCC` opcodes & branch targets directly from `Chaos.exe` (`40209ca7`).
- **Verification & scope boundary:** `verify-pe32-cfg-guard-checklist-1k-2k.py
  --strict`, `tests/test-pe32-cfg-guard-checklist-1k-2k.py` (`4/4` incl.
  tampered-target negative control), `tools/verify-pe32-all.py --media
  working/game-nocd --with-tests --strict`, `tests/test-re-coverage.py`,
  `tests/test-coverage-gate.py`, and `./tools/original-manifest.sh verify`.
  Static PE32 disassembly & source audit only; no `comparison: recorded`,
  `live_equivalence`, or `live_replacement` promotion is claimed.

## PE32 CFG & True/False Guard-Clause Checklist on `>= 2 KB` Gameplay Functions (`nocd-40209ca7`), 2026-12-23

- Authored the tracked per-function PE32 CFG & True/False guard-clause
  checklist in [pe32-cfg-guard-clause-checklist.md](../pe32-cfg-guard-clause-checklist.md)
  covering all **48** behavior-mapped PE32 functions `>= 2,048 B` (`2 KiB`) in
  `{SP, CB, AI, PF, GP, CAST}` on `master` (`269,759 B`, `78,619` instructions,
  `12,175` basic blocks, `8,096` `JCC`s, `39` indirect switches; `30` target /
  `32` all-subsystem `comparison: recorded`, `8` target / `10` all-subsystem
  `live_equivalence`, `18` target / `16` all-subsystem `comparison: none`).
- Audited **369** structural `JCC` guard clauses (**738** explicit True/False
  arms: `512` `[x]` verified parity, `159` `[~]` partial/bounded/policy, `67`
  `[ ]` missing/divergent/unimplemented) and consolidated **15** prioritized
  guard gaps (`GAP-01`..`GAP-15`), including wrong Champion ranged spell IDs in
  `speciesRangedSpell` (`0x00503467`: `101`/`102` vs `98`/`100`), trap
  mutual-exclusion divergence in `applyTrap` (`0x00569cc4`/`0x0056a1cd`),
  missing deployment `0%` HP death & Stun/Levitate/Flight setters
  (`0x005692d6`/`0x00568e59`), missing melee behavior-14 stun-skip & species
  `16`/`12` specials (`0x0050c7d2`/`0x0050c6dc`/`0x0050c763`), Subversion &
  Judgement MR-vs-wizard order (`0x0048bfed`/`0x0048d56c`), and `SpellTable::Load`
  `AllowedTargets` bitmask switch (`0x0057aa3e`).
- Added deterministic binary-anchored verifier
  `tools/verify-pe32-cfg-guard-checklist.py` and unit suite
  `tests/test-pe32-cfg-guard-checklist.py` validating all `48/48` function
  extents against `register.json` + `binary-nocd-20261223.json` and decoding
  all `369/369` cited `JCC` opcodes & branch targets directly from `Chaos.exe`
  (`40209ca7`).
- **Verification & scope boundary:** `verify-pe32-cfg-guard-checklist.py --strict`,
  `tests/test-pe32-cfg-guard-checklist.py` (`4/4` incl. tampered-target negative
  control), `tools/verify-pe32-all.py --media working/game-nocd --with-tests --strict`
  (`39/39` verifiers, `1,124` `.text` anchors, `42` test files),
  `tests/test-pe32-all.py`, and `./tools/original-manifest.sh verify`. Static
  PE32 disassembly & source audit only; no `comparison: recorded`,
  `live_equivalence`, or `live_replacement` promotion is claimed.

## Static PE32 Triage & Register Accounting for the `< 100 B` Band (`nocd-40209ca7`), 2026-12-23

- Completed static disassembly and call-graph triage of all **676** previously
  unaccounted `< 100 B` functions (**28,190 B**) in `Chaos.exe`
  (`40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`,
  inventory `binary-nocd-20261223.json`) in
  [pe32-triage-lt100b.md](../pe32-triage-lt100b.md).
- Backfilled **15** already-implemented native helpers (**916 B**)
  into 4 new provisional `recovered` behaviors
  (`AI.pe32-owner-group-and-budget-lt100b`,
  `CB.pe32-anim-ignite-and-terrain-helpers-lt100b`,
  `SP.pe32-lightning-shock-and-glow-lt100b`,
  `RE.pe32-world-cell-actor-pick-helpers-lt100b`) without modifying any existing
  behavior contracts or claiming `live_equivalence`/`live_replacement` promotions.
- Explicitly classified **470** verified non-gameplay routines
  (**20,493 B**, `69.5%` of the triaged band) in
  `research/runtime/coverage/register.json`:
  - `228` `runtime_support` (`9,685 B`: 166 MSVC 6.0 STL/iostream/string/container templates, 40 exclusive `runtime_support` callees, 17 CRT `_initterm`/`_atexit` static singleton ctors/dtors, 5 EH catch handlers),
  - `241` `legacy_only` (`10,769 B`: 166 legacy 2D UI/`Intrface.cpp`/DirectDraw/widget vtable/debug-cheat routines, 36 Win32/DirectPlay/DirectSound/WinMM/INI/`MessageBoxA`/`EXPERIEN.DAT` wrappers, 26 exclusive `legacy_only` callees, 13 `CFile`/stdio `.SAV` wrappers),
  - `1` `unused_candidate` (`39 B`: exclusive callee `0x00533850` of `0x00533620`).
- Left **191** active gameplay/simulation/AI/combat/spell/world/VFX/audio helpers
  (**6,781 B** — 12 Priority-1 micro-rules + 179 Priority-2 documented/mirrored helpers)
  unlinked in `< 100 B` (`4,250 / 4,441`, `95.7%` accounted).
- Whole-image `nocd-40209ca7` accounting rises to **6,601 / 6,871 functions
  (`96.1%`)** and **1,423,313 / 1,442,725 B (`98.7%`)** across
  **4,897** explicit classifications (game-code region `< 0x005974d0`:
  **3,305 / 3,575 functions (`92.4%`)**, **1,266,518 / 1,285,930 B (`98.5%`)**).
  Static accounting/triage only; no C++ edits and no behavior status promotions.

## Close Out Final 35 Unaccounted `250–499 B` Functions (`731 / 731 = 100.0%`, `nocd-40209ca7`), 2026-12-23

- Closed out the remaining **35** unaccounted `250–499 B` functions (**12,127 B**)
  documented in [pe32-triage-250-499b.md](../pe32-triage-250-499b.md) (§6),
  bringing the entire `250–499 B` band of `Chaos.exe` (`40209ca7`) to
  **731 / 731 (100.0%)** accounted (`0` unaccounted, `0` behavior/classification
  overlap):
  - Classified **8** verified non-gameplay routines (**2,719 B**) in
    `research/runtime/coverage/register.json`: `3` `runtime_support`
    (`0x00413e70`, `0x00417f20`, `0x0049cc80`) and `5` `legacy_only`
    (`0x00476590`, `0x00476e30`, `0x00479f80` online `EXPERIEN.DAT` training
    only; `0x004ff9a0`, `0x004ffad0` legacy DirectSound voice shutdown/retirement).
  - Recorded **27** active functions (**9,408 B**) across 7 new provisional
    `recovered` behaviors (`AI.pe32-brain-pop-step-snapshot-250b`,
    `AU.pe32-species-action-death-sound-tables-250b`,
    `CB.pe32-creature-death-and-order-dispatch-250b`,
    `FX.pe32-effect-tracking-and-vfx-emitters-250b`,
    `GP.pe32-artifact-pedestal-drop-and-evt-defaults-250b`,
    `PF.pe32-octile-heuristic-and-region-coords-250b`,
    `WORLD.pe32-army-init-250b`) with `comparison/integration/replacement: "none"`
    and all remaining unwired/audit gaps explicitly preserved in `scope`.
- Verified via `tools/finish-work.py` / `check-re-coverage.py`, zero remaining
  unaccounted `250–499 B` entries against `binary-nocd-20261223.json`, and
  `./tools/original-manifest.sh verify` (`2,927/2,927`).

## Static PE32 Triage & Register Accounting for the `100–249 B` Band (`nocd-40209ca7`), 2026-12-23

- Completed static disassembly and call-graph triage of all **462** previously
  unaccounted `100–249 B` functions (**78,173 B**) in `Chaos.exe`
  (`40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`,
  inventory `binary-nocd-20261223.json`) in
  [pe32-triage-100-249b.md](../pe32-triage-100-249b.md).
- Backfilled **7** already-implemented native helpers (**1,079 B**) into 4 new
  provisional `recovered` behaviors (`AI.pe32-spell-ai-helpers-100b`,
  `CB.pe32-combat-los-helpers-100b`, `SP.pe32-spell-aura-helpers-100b`,
  `GP.pe32-realm-arena-setup-100b`) without modifying any existing behavior
  contracts or claiming `live_equivalence`/`live_replacement` promotions.
- Explicitly classified **376** verified non-gameplay routines (**64,463 B**,
  `81.4%` of the triaged band) in `research/runtime/coverage/register.json`:
  - `158` `runtime_support` (`28,229 B`: 46 AI Task-prototype ctors/`Clone()`
    factories, 48 MSVC 6.0 STL templates, 40 CRT `_initterm`/`_atexit`
    static singleton ctors/dtors, 24 exclusive `runtime_support` callees),
  - `179` `legacy_only` (`30,019 B`: 101 legacy 2D UI/`Intrface.cpp`/DirectDraw/
    DirectSound/DirectPlay/SpellBox/RealmViewer/cursor helpers, 34 string/log/
    Win32-IAT routines, 25 exclusive `legacy_only` callees, 19 `.SAV` helpers),
  - `39` `unused_candidate` (`6,215 B`: 35 zero-reference dead routines +
    4 exclusive callees).
- Left **79** active gameplay/simulation/audio/render-producer helpers
  (**12,631 B** — 18 Priority-1 micro-rules + 61 Priority-2 documented/mirrored
  helpers) unlinked in `100–249 B` (`960 / 1039`, `92.4%` accounted).
- Whole-image `nocd-40209ca7` accounting rises to **6,116 / 6,871 functions
  (`89.0%`)** and **1,401,904 / 1,442,725 B (`97.2%`)** across
  **4,427** explicit classifications (game-code region `< 0x005974d0`:
  **2,820 / 3,575 functions (`78.9%`)**, **1,245,109 / 1,285,930 B (`96.8%`)**).
  Static accounting/triage only; no C++ edits and no behavior status promotions.

## Static PE32 Triage & Register Accounting for the `250–499 B` Band (`nocd-40209ca7`), 2026-12-23

- Completed static disassembly and call-graph triage of all **374** previously
  unaccounted `250–499 B` functions (**128,219 B**) in `Chaos.exe`
  (`40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`,
  inventory `binary-nocd-20261223.json`) in
  [pe32-triage-250-499b.md](../pe32-triage-250-499b.md).
- Backfilled **28** already-implemented Group 1 / Group 3 / Group 4 functions
  (**9,432 B**) into 3 new provisional `recovered` behaviors
  (`GP.pe32-evt-outcome-parity-250b`, `CB.pe32-group3-combat-terrain-250b`,
  `AI.pe32-group4-spell-ai-250b`) without modifying any existing behavior
  contracts or claiming `live_equivalence`/`live_replacement` promotions.
- Explicitly classified **305** verified non-gameplay routines (**104,557 B**,
  `81.6%` of the triaged band) in `research/runtime/coverage/register.json`:
  - `166` `runtime_support` (`55,701 B`: 58 `_atexit` Task-prototype dtors, 59
    zero-constant Task-prototype ctors/`Clone()` factories, 43 MSVC 6.0 STL
    templates, 6 SEH/singleton ctors/dtors),
  - `122` `legacy_only` (`42,677 B`: 73 legacy 2D UI/DirectDraw/SpellBox/
    QuickBattle/`rdtsc` FPS/cheat-hotkey helpers, 21 Win32 INI/CFG/WAVE/resource
    loaders, 28 `.SAV`/LZSS/DirectPlay/PCX helpers),
  - `17` `unused_candidate` (`6,179 B`: 6 zero-ref Mythos 16-bit ASM RLE
    blitters, 2 unused `Effect` trackers, 3 duplicate `"VERTICAL"/"HORIZONTAL"`
    stubs, 6 dead utilities).
- The 6 Group-2 spell/hazard Priority-1 micro-rules (`0x0052a150`, `0x0050cf30`,
  `0x0048a770`, `0x0048a0c0`, `0x00492890`, `0x004919d0`, `2,283 B`) landed on
  `master` in `581843174` (`SP.pe32-spell-handlers`), leaving **35** active
  gameplay/simulation/audio/VFX functions (**12,127 B** — 6 remaining
  Priority-1b AI/artifact/species-sound routines + 29 Priority-2 documented/
  mirrored helpers) unlinked in `250–499 B` (`696 / 731`, `95.2%` accounted).
- Whole-image `nocd-40209ca7` accounting rises to **5,698 / 6,871 functions
  (`82.9%`)** and **1,324,235 / 1,442,725 B (`91.8%`)** across **4,043**
  explicit classifications. Static accounting/triage only; no C++ edits and no
  behavior status promotions.

## Exclude Subcommand-Based Wine Verifiers from Static `verify-pe32-all.py` Discovery (`tools/verify-pe32-all.py`, `tests/test-pe32-all.py`), 2026-12-22

- Excluded the subcommand-based live Wine/native parity runners
  (`verify-pe32-init-parity.py` and `verify-pe32-micro-diff.py`) from the static
  `verify-pe32-*.py` `--media` auto-discovery glob in `tools/verify-pe32-all.py`
  (`EXCLUDED_VERIFIERS`), and added regression assertions in
  `tests/test-pe32-all.py`.
- Verified `python3 -B tools/verify-pe32-all.py --media working/game-nocd --with-tests --with-manifest --strict`
  (**23/23** static verifiers PASS, **360** `.text` anchors, **26/26** Python
  unit test files PASS, `original-manifest.sh verify` **2,927/2,927** PASS) and
  `python3 -B -m unittest tests/test-pe32-all.py` (**3/3** OK). Tooling runner
  fix only; no behavior status or live-replacement promotion.

## Exhaustive PE32 Tick-1 init-diff and PRNG/command-queue micro-diff verifiers — 2026-12-21

Added two headless, zero-tolerance PE32 simulation parity verifiers and narrowed
the Wine filmstrip oracle (`tools/run-differential-oracle.py`) with a curated
`--suite visual-smoke` preset (7 rendering/HUD/audio/UX scenarios):

1. **`MnmOracle.dll` v4 (`runtime/differential-oracle/oracle_observer.c`, `oracle_hooks.S`):**
   Extended from 6 to 8 prologue-verified hooks on `Chaos.exe` (`40209ca7`) by
   adding `R250::Seed` (`0x0054e170`) and post-call `R250::Next` (`0x0054e200`),
   plus `MNM_ORACLE_INIT_DUMP=1` (Tick-1 dump of `CreatureDef[0..27]` at
   `0x006a5f80`, all 8 `28x28` HTH matrices, `SpellDef[0..102]` at `0x006b1268`,
   `ObjectSpec[0..122]` + active `WorldObject[]` at `0x006b1248`, `ScriptManager`
   EVT records at `0x006f3a70`, extended `Creature[]` with read-only
   `GetMaxHealth` projection, and PoP/map header), `MNM_ORACLE_PRNG_SEED` /
   `MNM_ORACLE_LOG_PRNG=1`, direct `NetClient` (`0x006a2898` / `0x00537bd0`)
   command-queue injection (`MNM_ORACLE_CMD_SCRIPT`, opcodes `4`/`5`/`7` +
   `reseed`), and `MNM_ORACLE_STOP_TICK` (`0x006e1f14`).
2. **Headless native dumper (`apps/native-encounter/pe32_parity_dump_main.cpp`):**
   Standalone Qt-free/GL-free CLI (`native-pe32-parity-dump`) implementing
   `--init-dump` (single region or all 37 campaign regions) and `--micro-diff`
   (deterministic R250 draw extraction + per-tick actor snapshots + command
   script execution via `CampaignMissionSession::reseedSimulationRandom`).
3. **Zero-tolerance verifiers and tests (`tools/pe32_oracle_v4.py`,
   `tools/verify-pe32-init-parity.py`, `tools/verify-pe32-micro-diff.py`,
   `tests/test-pe32-init-parity.py`, `tests/test-pe32-micro-diff.py`):**
   - Unit + all-37 native integration tests pass (`37/37` regions, `28/28`
     species, `103/103` spells, `123/123` objects, native micro-diff
     determinism, and negative controls catching 1-HP, PRNG, matrix, clamp, and
     duplicate-actor regressions).
   - Live Wine verification on `Celtic:1` (`hooks=0xff`) matched `5,488/5,488`
     HTH matrix entries, `738/738` `ObjectSpec` fields, `53/53` EVT events, and
     map/PoP header bit-for-bit, while immediately exposing real native parity
     gaps for follow-up fixes (`CreatureDef.Health <= 500` on species 18/20/27,
     `ImmuneSystem >= 1` on species 22, `SpellDef.Speed` in `[1, 32]` on spells
     44/55, `BalanceAmount <= 100` on spells 55/91/92, `Celtic:1` player wizard
     `magicResist` `46` vs `45`, 6 missing tick-1 MPS world objects, and tick-1
     PRNG draw count `0` vs `4` / NetClient command-delivery latency on
     `celtic1_move_stop`).

This adds verification tooling and diagnostics only; no simulation behavior or
live-replacement status claims are promoted.

## Lossless unpublished journal storage rewrite — 2026-12-16

Unpublished `origin/master..master` history (`d5bb5dc77..3b6512bec`, 581 commits)
contained 181 historical `research/runtime/coverage/change-reviews.json` blobs
(98.4–124.6 MB) and 1 raw `research/runtime/coverage/frozen-change-reviews.jsonl`
blob (124.1 MB) exceeding GitHub's 100 MiB file limit and 50 MiB warning
threshold.

Reconstructed those 581 unpublished commits losslessly onto
`2936d863271b9a8e6e8dc19d023b847cdd30b434`:
- Sharded all 181 oversized `change-reviews.json` blobs (<= 32 MiB active shard,
  4 deduplicated SQLite-backed `research/runtime/coverage/review-archives/<sha>.json`
  shards verified for exact logical review equality).
- Replaced the 124,135,910-byte raw `frozen-change-reviews.jsonl` blob with its
  existing 104-byte SQLite pointer (`79b1e1f4...`) after storing and verifying
  its exact raw bytes in `working/coverage/evidence-pending.sqlite3`.
- Preserved every non-journal blob/tree/mode, author, committer, timestamp,
  commit message, and the final `HEAD` tree OID (`0db36a5cbda9bcf00bb2645edc597cbd5e823036`
  identical to `3b6512bec`). Max blob in `origin/master..HEAD` is now 33,498,741
  bytes (zero blobs > 50 MiB); `tools/evidence-store.py verify-push` passes
  (`776,536` pointers).
- Pinned original pre-rewrite local `master` at
  `archive/master-before-journal-rewrite-20261216` (`3b6512bec`), recorded all
  581 old-to-new commit mappings in `.evidence-commits.json`, and stored the
  machine-readable verification summary at
  `research/runtime/journal-storage-rewrite-20261216/rewrite-verification.json`.

This is a storage-only history reconstruction for GitHub publication; `origin/master`
remains an ancestor (normal fast-forward push), and no engine behavior statuses,
source files, equivalence claims, or validation proofs were renewed or altered.

## Sharded coverage register, directory-indexed review receipts, and per-subsystem ledgers — 2026-12-14

Sharded the three high-contention accounting monoliths so concurrent tasks stop
colliding on the same files during commits and rebases:

1. **Behavior register (`research/runtime/coverage/register.json`):** converted
   the 28.5 MB monolithic file into a 369 KB manifest plus 32 lossless subsystem
   shards under `research/runtime/coverage/subsystems/<SUBSYSTEM>.json` (all
   2,141 behaviors, 6,764 evidence entries, and 1,865 scenarios round-trip
   identically with zero contract-hash drift). Added `write_register`,
   `update_register_metadata`, and `load_register_from_git` in
   `tools/coverage_register.py`, excluded `subsystems/*.json` from SQLite
   pointerification in `tools/coverage_evidence.py`, and updated active tools
   and tests to load via `load_register`.
2. **Review journal (`research/runtime/coverage/change-reviews.json`):** enabled
   `receipt_index_mode: "directory"` (`tools/coverage_reviews.py --directory-mode`).
   Commits now append only a new per-commit receipt under
   `research/runtime/coverage/review-receipts/<sha>.jsonl` without modifying
   `change-reviews.json`, while preserving all 569 historically pinned receipts.
3. **Coverage ledger (`research/runtime/coverage-ledger.md`):** preserved the
   existing 43,275-line historical log verbatim at
   `research/runtime/ledger/archive-2026-10-to-12.md`, replaced
   `coverage-ledger.md` with a concise index pointing to seven per-subsystem
   ledgers under `research/runtime/ledger/`, and updated historical anchor links.

This is a lossless storage/layout refactor only; no engine behavior statuses,
equivalence claims, or original evidence hashes were altered.
