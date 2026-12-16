# PE32 Static-to-Native Parity Matrix & Live-Promotion Checklist (`Chaos.exe` `40209ca7`)

- **Reference executable:** `working/game-nocd/Chaos.exe` (SHA-256 `40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`)
- **Unified verification command:**
  ```bash
  python3 -B tools/verify-pe32-all.py --media working/game-nocd --with-tests --with-manifest --strict
  ```
- **Automated suite test:** `tests/test-pe32-all.py`
- **Scope & evidence boundary:** Every row below summarizes **static PE32 disassembly and binary-anchored config/formula verification** plus current pure-native C++ wiring status on `master`. Static recovery and native unit tests do **not** promote `live_equivalence` or `live_replacement` claims; live Wine/Win32 differential captures remain a separate validation milestone.

---

## 1. Master PE32 Subsystem Parity Matrix (`14` Verifiers, `216` `.text` Anchors)

| # | Subsystem | Static Recovery Doc | Verifier (`--strict` / `--json`) | `.text` Anchors | Unit Tests | Native C++ Wiring Status (`master`) | Remaining Proof Boundary |
| ---: | --- | --- | --- | ---: | --- | --- | --- |
| 1 | Difficulty, Campaign Rating, Portmanteau, Upgrades, `[MANA_SYSTEM]`, `[WIZARD_LEVEL]` | `research/runtime/pe32-difficulty-research-upgrade-formulas.md` | `tools/verify-pe32-progression-formulas.py` | 10 | `tests/test-pe32-progression-formulas.py` | **Wired** (`game/simulation/pe32_progression_rules.*`, `apps/native-encounter/`, `apps/qt-shell/pure_native_campaign*`) | Live Wine/Win32 differential campaign-settlement & upgrade capture |
| 2 | Combat Damage, Iron Skin, Giant, Hyperbolic MR, Stun, Creature XP / Lord / King Ranks | `research/runtime/pe32-combat-spell-rank-formulas.md` | `tools/verify-pe32-combat-formulas.py` | 13 | `tests/test-pe32-combat-formulas.py` | **Wired** (`game/simulation/pe32_gameplay_rules.*`, `apps/native-encounter/combat.cpp`, `species.cpp`) | Live Wine/Win32 shadow combat-exchange & rank-promotion capture |
| 3 | Mana Economy, Law/Chaos Balance, `[PERSONALITY]`, 5 `HTH.cfg` Creature AI Matrices | `research/runtime/pe32-ai-mana-formulas.md` | `tools/verify-pe32-ai-mana-formulas.py` | 12 | `tests/test-pe32-ai-mana-formulas.py` | **Wired** (`game/simulation/pe32_gameplay_rules.*`, `apps/native-encounter/strategic_ai.cpp`, `wizards.cpp`) | Live Wine/Win32 mana-regen & creature AI decision parity capture |
| 4 | Spell Effect Dispatch Table (`0x0048b0f0`) & Core Spell Families (17 handlers) | `research/runtime/pe32-spell-effect-families.md` | `tools/verify-pe32-spell-effects.py` | 12 | `tests/test-pe32-spell-effects.py` | **Wired** (`game/simulation/pe32_gameplay_rules.*`, `apps/native-encounter/spell_catalog.cpp`) | Live Wine/Win32 cast/impact/refund trace comparison |
| 5 | Remaining Special, Hazard, Totem, Equipment & Debuff Handlers (24 handlers → **41/41**) | `research/runtime/pe32-spell-handlers-complete.md` | `tools/verify-pe32-spell-handlers.py` | 28 | `tests/test-pe32-spell-handlers.py` | **Wired** (`game/simulation/pe32_spell_handlers.*`, `apps/native-encounter/spell_catalog.cpp`) | Live Wine/Win32 differential trace for all 41 handlers |
| 6 | `objects.cfg` Loader & Runtime Artifact / World-Object Dispatch (`0..122`) | `research/runtime/pe32-artifact-object-dispatch.md` | `tools/verify-pe32-artifact-objects.py` | 27 | `tests/test-pe32-artifact-objects.py` | **Wired** (`game/simulation/difficulty_artifacts.*`, `apps/native-encounter/{combat,spell_catalog}.cpp`) | Live Wine/Win32 pickup/activation trace |
| 7 | `EVT` / `Script*.CFG` VM (`EventType 0..9`, 60 Flags, `CheckEventConditions`, `CompleteEvent`) | `research/runtime/pe32-evt-script-vm.md` | `tools/verify-pe32-evt-vm.py` | 14 | `tests/test-pe32-evt-vm.py` | **Wired** (`game/simulation/pe32_evt_vm.*`, `game/simulation/scenario_runner.*`, `assets/scenario_script.*`) | Live multi-region script trace comparison |
| 8 | Sound-ID Dispatch (`0x00571180`, `0x00571310`, `0x0056f000`), `410` Fallback, 3D/FOW/Pan Math | `research/runtime/pe32-sound-dispatch-table.md` | `tools/verify-pe32-sound-dispatch.py` | 12 | `tests/test-pe32-sound-dispatch.py` | **Wired** (`audio/sound_catalog.*`, `apps/qt-shell/pure_native_battle_audio.*`) | Live Wine/Win32 DirectSound volume/pan/ID trace |
| 9 | Original 1998 `.SAV` Block Semantics (`ScriptState` 200/60/44, Rating `0x006e2034`/`0x006e2038`, No-CD Quirk, `0x17` Mid-Battle World) | `research/runtime/pe32-original-save-format.md` | `tools/verify-pe32-original-save.py` | 12 | `tests/test-pe32-original-save.py` | **Wired** (`assets/save_{campaign,world}.*`, `game/persistence/{campaign_import,save_library}.*`, `apps/native-encounter/campaign_mission.*`, `apps/qt-shell/pure_native_campaign*`) | Live Wine/Win32 mid-battle save round-trip equivalence capture |
| 10 | Master 20 Hz `World::Update` (`0x0046afc0`) Tick Order & Subsystem Scheduling | `research/runtime/pe32-world-tick-order.md` | `tools/verify-pe32-world-tick-order.py` | 11 | `tests/test-pe32-world-tick-order.py` | In-flight (`apps/native-encounter/`) | Native tick-order alignment + deterministic multi-tick shadow trace |
| 11 | DirectPlay / LAN Multiplayer Lobby & 28-Opcode 20 Hz Lockstep Protocol | `research/runtime/pe32-multiplayer-lockstep.md` | `tools/verify-pe32-multiplayer-lockstep.py` | 8 | `tests/test-pe32-multiplayer-lockstep.py` | **Wired** (`game/simulation/pe32_lockstep.*`, `tests/pe32-lockstep-test.cpp`) | Live Wine/Win32 DirectPlay/LAN wire capture & multi-peer differential trace |
| 12 | Doors (`CFG/doors.cfg`), Scenario Traps (`EventType 5`) & `ai.cfg` Empirical AI Curves (130 slots) | `research/runtime/pe32-doors-traps-ai-formulas.md` | `tools/verify-pe32-doors-traps-ai-formulas.py` | 21 | `tests/test-pe32-doors-traps-ai-formulas.py` | **Wired** (`game/simulation/pe32_doors_traps_ai.*`, `doors_gates.*`, `ai_decision_profile.*`, `scenario_runner.*`, `apps/native-encounter/`) | Live Wine/Win32 door/trap/AI decision trace |
| 13 | Pathfinding Scheduler (`0x0052a780`), Continuation State (`0x006df184`) & 1/10-Step Corridor Obstacles (`0x005404a0`) | `research/runtime/pe32-pathfinding-scheduler.md` | `tools/verify-pe32-pathfinding-scheduler.py` | 17 | `tests/test-pe32-pathfinding-scheduler.py` | **Wired** (`game/simulation/pe32_pathfinding_scheduler.*`, `game/simulation/world.cpp`, `apps/command-session/{native_regional_graph,native_providers,runtime}.cpp`) | Live Wine/Win32 multi-creature continuation & corridor repair trace |
| 14 | Map Tiles, Dynamic Lighting, FOW, Magic Mist & Periodic Spawn Rules | `research/runtime/pe32-map-fow-lighting.md` | `tools/verify-pe32-map-fow-lighting.py` | 19 | `tests/test-pe32-map-fow-lighting.py` | Documented / verified (`renderer/scenes/` & `apps/scene-session/` audit pending) | Native lighting/FOW/mist alignment + live tile-visibility trace |

---

## 1.5 Paired Original-x86 vs. Native-ARM64 Differential Equivalence Harness

- **Harness & runners:** `tools/pe32-differential-harness.py`, `tests/pe32_differential_vectors.h`, `tests/pe32-differential-probe.c` (freestanding static i386 binary mapping unmodified `Chaos.exe` `40209ca7` at `0x00400000` under `muvm`/`FEXInterpreter`), and `tests/pe32-differential-native.cpp` (pure-native ARM64 C++ runner linking `mnm-pe32-progression-rules`, `mnm-pe32-gameplay-rules`, `mnm-pe32-spell-handlers`, `mnm-pe32-evt-vm`, `mnm-pe32-doors-traps-ai`, and `audio/pe32_spatial_math.cpp`).
- **Unit test:** `tests/test-pe32-differential-harness.py` (plus `--negative-control` fault-injection check).
- **Recorded SQLite evidence:** `research/runtime/pe32-differential-equivalence-20261216.json` (`eb0a836f5c301af2432ef2b8e1aaeafc1e17ec9e68c4306eb9d7ae7a56c9e3a8`, **162/162 vectors passed**, `0` mismatches, negative control PASS):
  - **Exact integer match (130/130):** `0x00593A90` Wizard Level (16/16), `0x004B5D10` Upgrade Pricing (18/18), `0x00507F00` `AddMana` 24.8 fp (16/16), `0x0048EC30` + `0x0054E170`/`0x0054E200` `CheckSpellResist` & R250 PRNG (24/24 bit-exact words + bypass non-consumption), `0x00564D60` EVT `CompleteEvent` (12/12), `0x005654E0` EVT `CheckEventConditions` (20/20), `0x005715B0` 3D Audio volume/FOW/4-quadrant pan (24/24).
  - **Bounded float match (32/32, `max_abs_diff = 5.96e-08`, 1 float32 ULP):** `0x0040EA00` `AiCombineFactor` (18/18) and `0x0040EDB0` `AiApplyWizardPersonalityBias` (14/14).
- **Discrepancies caught & fixed on first paired run:** `0x00564E82` (`CompleteEvent` writes `state = 1`, not `3`, on `PostPause`/`SoundDelay`) and `0x0040EE61..0x0040EE88` (`AiApplyWizardPersonalityBias` clamps `[-1.0, 0.999]` with strict `> 1.0` matching float32 `0.01f`).
- **Scope boundary:** Establishes **headless paired binary-vs-native formula equivalence**; live Wine/Win32 gameplay `live_equivalence` and `live_replacement` remain unpromoted milestones below.

---

## 2. Explicit `live_equivalence` & `live_replacement` Promotion Checklist

Per `AGENTS.md` and `research/runtime/coverage/README.md`, static verification (`verify-pe32-all.py`) establishes **binary-anchored specification fidelity** only. Promoting any subsystem to `live_equivalence` or `live_replacement` requires:

1. **Unmodified `original/` manifest check** (`./tools/original-manifest.sh verify`, `2,927/2,927` files).
2. **Fresh scope-bound Wine/Win32 observation or shadow-parity run** against `Chaos.exe` (`40209ca7`) on the target scenario (recording exact input seed, tick count, sample size, and zero unexpected divergence).
3. **Engine-loop benchmark (`time_to_pacer` + `inside_pacer`)** for any tick-loop or rendering change, reporting `N`, median, and `p95` under matched workload boundaries.
4. **Immutable SQLite evidence storage** via `coverage_evidence.write_report` (`working/coverage/evidence-pending.sqlite3`) and sharded behavior-register updates in `research/runtime/coverage/subsystems/*.json`.
