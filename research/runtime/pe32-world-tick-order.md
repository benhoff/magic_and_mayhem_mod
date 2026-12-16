# Static PE32 Recovery: Master 20 Hz `World::Update` Tick Order & Subsystem Scheduling (`Chaos.exe`)

- **Binary under inspection:** `working/game-nocd/Chaos.exe` (SHA-256 `40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`)
- **Verification tool:** `tools/verify-pe32-world-tick-order.py`
- **Automated tests:** `tests/test-pe32-world-tick-order.py`
- **Scope & evidence status:** **Static PE32 disassembly and binary-anchored call-order verification only.** This document does **not** claim live Wine/Win32 runtime observation (`live_equivalence`) or `live_replacement`.

## 1. Entry Point & Frame-Skip Clamps

- The outer game frame loop (`0x00576830`) invokes **`World::Update` (`0x0046afc0`)** on `g_world (0x006cbb78)` at **`0x0057689a`** whenever `appMode (0x250(%ebp)) == 2` (active battle).
- `chaos.cfg` frame-skip bounds (`0x004e4d69..0x004e4e75`):
  - `SkipXFrames` (`0x005e1418`): clamped to `[g_minFrameSkip (0x006e1efc, default 10), 11]`.
  - `MaxSkipXFrames` (`0x005e1414`): clamped to `[0, 16]`.

---

## 2. Exact Master Per-Tick Execution Order Inside `World::Update` (`0x0046afc0`)

Every advancing 20 Hz battle tick executes the following deterministic pipeline in strict sequence:

| Phase | Call Site VA | Target VA | Singleton / Stride | Subsystem Role & Gating |
| ---: | --- | --- | --- | --- |
| 1 | `0x0046b444` | `0x005383c0` | `0x006a2898` (`NetClient`) | **Lockstep command drain (`ProcessFrame`):** Executes queued network/playback commands for frame `world->0xfd62`. Returns early (`0x0046bca3`) if stalled waiting for lockstep peers! |
| 2 | `0x0046b45c` | inline | `world->0xfd62` | Increments monotonic frame counter `world->0xfd62` and notifies `0x00487b10` / `0x00485b00` (`0x006c5040`, `0x00657d78`). |
| 3 | `0x0046b488` | inline | `0x006c4830` (`g_gameTick`) | **Increments `g_gameTick` (`0x006c4830`)** (only when `world->0xfd5a == 0`, i.e. live gameplay, not paused/frozen replay). Posts quit (`0x005c5208`) if `g_gameTick == 0x006e1f14` (optional stop-tick cap). |
| 4 | `0x0046b52e..0x0046b58d` | `0x0052a710`, `0x00441560`, `0x0053d7d0` | `0x006def58`, `0x006eaf08` | Creature region-cell lookup & corridor graph positioning (`0xde7(%edi)`). |
| 5 | `0x0046b5a2..0x0046b5e3` | `4 × 0x00415c40` | `0x00690600`, `0x00644550`, ... | Per-tick strategic/team state step. |
| 6 | `0x0046b5e8..0x0046b5f9` | `0x00477060` | `0x006c3898` | **Periodic 512-tick hook:** Runs iff **`(g_gameTick & 0x1ff) == 0`** (every `512` ticks = `25.6 s` at 20 Hz). |
| 7 | `0x0046b60e` | `0x004a5070` | Global | Global mana/balance/system housekeeping. |
| 8 | `0x0046b65c..0x0046b70c` | `0x00537bd0`, `0x00537c70`, `0x00537fe0` | `0x006a2898` | Outgoing lockstep frame composition & network send (when multiplayer active). |
| 9 | `0x0046b735` | `0x00509e50` | `0x006def58` (`stride 0xe4b`) | **Per-creature base tick loop (`0..g_creatureSlotCount 0x006df180`):** Mana regen, cooldowns, timers, status decay. |
| 10 | `0x0046b74f..0x0046b795` | `8 × 0x00464ec0` | `0x006deffc + i*0x30` | **8 team/wizard controller slots (`i = 0..7`)** updated in ascending slot order. |
| 11 | `0x0046b79f` | `0x0052a780` | `0x006def58` | **Pathfinding scheduler** (`0x0052a780`, native ARM64 takeover hook point). |
| 12 | `0x0046b7a9` | `0x0052a9f0` | `0x006def58` | **Creature pool AI / movement / melee combat tick** (`0x0052a9f0`, runs **immediately after** `0x0052a780`). |
| 13 | `0x0046b7bb` / `0x0046b7d4` | `0x005404a0` | `0x006eaf08` | **Corridor obstacle update:** Runs **`1` step** when `0x006e1f3c != 0`, OR **`10` (`0xa`) steps** when `0x006c485b != 0`. |
| 14 | `0x0046b7de` | `0x004724c0` | `world` (`%esi`) | World-level actor/hazard step. |
| 15 | `0x0046b805` / `0x0046b828` | `0x004970e0` | `0x00689498` (`stride 0x22e`) | **Spell / missile pool tick** (dispatches into `0x0048b0f0`): iterates `0..0x006898dc` (`g_missileCount`) when `world->0xfd5a == 0`, or fixed **`125` (`0x7d`)** slots when `world->0xfd5a != 0`. |
| 16 | `0x0046b847` | `0x00534380` | `0x006a49c0` | **Magic Mist / fog cloud grid update** (gated on `world->0xfd5a == 0`). |
| 17 | `0x0046b851`, `0x0046b85b` | `0x004f2e20`, `0x004f3900` | `0x006c5490` | **Map animated tiles & dynamic lighting updates**. |
| 18 | `0x0046b865` | `0x00544d10` | `0x006b1248` | **Visual effects / particle pool update**. |
| 19 | `0x0046b86d`, `0x0046b878`, `0x0046b87f` | `0x00545910`, `0x004e0f00`, `0x0046f5d0` | `world+0x12`, `world+0x1c1a`, `world` | World object/projectile systems + **battle victory/defeat evaluation (`0x0046f5d0`)**. |
| 20 | `0x0046b899` | `0x00571300` | `0x00658178` | **3D sound listener update**. |
| 21 | `0x0046b8ac` | `0x00536f00` | `0x006a2928` (`NetHost`) | **Multiplayer host frame pump** (returns early to `0x0046bca3` if host stalled!). |
| 22 | `0x0046b8ce` | `0x004f7540` | `0x006c5490` | **Periodic map update:** Runs iff `g_gameTick > world->0xfdea`, then schedules next deadline `world->0xfdea = g_gameTick + g_mapUpdateInterval (0x00657cdc)`. |
| 23 | `0x0046b8f7` | `0x004f27a0` | `0x006c5490` | **Fog-of-War grid update** (iff FOW enabled `0x005e1404 != 0`). |
| 24 | `0x0046b90b`, `0x0046b915` | `0x00564e90`, `0x00564b40` | `0x006f3a70` (`ScriptMgr`) | **EVT Script VM tick:** Evaluates triggers/conditions and executes ready `EVENT_N` scripts **after** creatures, spells, map, battle victory/defeat, and FOW updates! |
| 25 | `0x0046b95f..0x0046ba49` | `0x004a45b0`, `0x0058c4a0`, `0x004d7e10`, `0x0058bf40`, `0x00574410`, `0x004da690` | UI / HUD / Camera | Post-simulation HUD, minimap, camera, and cursor refresh. |

---

## 3. Key Ordering Invariants for Native 20 Hz Simulation Parity

1. **Lockstep input drains BEFORE `g_gameTick` increments (`0x0046b444` → `0x0046b488`):** Commands queued for frame `N` execute before `g_gameTick` advances.
2. **Creatures (`0x00509e50` → `0x0052a780` → `0x0052a9f0`) ALWAYS run BEFORE Spells (`0x004970e0`):** Base creature timers/regen run first, then pathfinding, then creature AI/movement/combat, and only then active spell/missile ticks.
3. **Spells run BEFORE Magic Mist, Map/Lighting, VFX, and Battle State (`0x0046f5d0`), and EVT Scripts (`0x00564e90`/`0x00564b40`) run LAST in the simulation core (Phase 24, right after FOW `0x004f27a0`):** Any creature death, spell effect, or FOW discovery that happens during tick `T` is immediately visible to `ScriptManager` triggers on the **same tick `T`**.
4. **Pause/Freeze Guard (`world->0xfd5a != 0`):** Skips `g_gameTick` increment, skips Phases 16–24 (Mist, Map, VFX, Battle end, Sound, Host pump, FOW, EVT VM), and iterates a fixed `125`-slot spell table instead of `g_missileCount`.
