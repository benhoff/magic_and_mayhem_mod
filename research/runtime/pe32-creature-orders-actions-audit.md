# Static PE32 Audit: Creature Orders, Action Switches & Autonomous Substates (`nocd-40209ca7`)

- **Target binary:** `working/game-nocd/Chaos.exe` (SHA-256 `40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`).
- **Verifier & tests:** `tools/verify-pe32-creature-orders-actions.py`, `tests/test-pe32-creature-orders-actions.py`, `tests/pe32-creature-status-fsm-test.cpp`.
- **Native implementations:** `reconstruction/creature-ai/action_execution.cpp`, `reconstruction/creature-ai/action_callbacks.cpp`, `reconstruction/combat/autonomy.cpp`, `game/simulation/pe32_creature_status_fsm.{hpp,cpp}`.
- **Scope boundary:** Exhaustive static PE32 switch/branch recovery, pure-native C++17 parity tables and unit tests, and register dispatch-table closeout. Does **not** promote `live_equivalence` or `live_replacement`.

---

## Summary of Audited State Machines (6 Functions, 5 Jump Tables + 1 Branch Chain)

| Function | Entry VA | Jump Table / Index VA | Cases | Native Projection | Register Dispatch Table |
| --- | --- | --- | ---: | --- | --- |
| `Creature::SetAction` | `0x0050db60` | `0x0050e36c` | `25` (`1..25`) + default | `changeAction` (`action_execution.cpp`), `EvaluatePe32SetActionSwitch` (`pe32_creature_status_fsm.cpp`) | `AI.creature-set-action-switch` (`complete: true`) |
| `Creature::TickMeleeAction` | `0x0050e7a0` | `0x0050eb24` / `0x0050eb40` | `19` (`species 3..21`) + default | `tickMeleeAction(..., false, ...)` (`action_callbacks.cpp`), `ResolvePe32MeleeEvent4SoundId(..., false)` | `AI.creature-melee-event4-sound` (`complete: true`) |
| `Creature::TickIdleAction` | `0x0050f090` | `0x0050f32c` / `0x0050f344` | `19` (`action 1..19`) + default + `ev==6` | `tickIdleAction` (`action_callbacks.cpp`), `ResolvePe32IdleEvent3Cue` | `AI.creature-idle-event3-cue` (`complete: true`) |
| `Creature::TickAlternateMeleeAction` | `0x005170e0` | `0x00517428` / `0x00517440` | `19` (`species 3..21`) + default | `tickMeleeAction(..., true, ...)` (`action_callbacks.cpp`), `ResolvePe32MeleeEvent4SoundId(..., true)` | `AI.creature-alt-melee-event4-sound` (`complete: true`) |
| `Creature::TickAutonomousSubstate` | `0x0051c510` | `0x0051c5d4` | `9` (`1..9`) + default | `autonomousBehavior` (`autonomy.cpp`), `GetPe32AutonomousSubstateHandlerVa` | `creature-autonomous-substates` (`complete: true`) |
| `Creature::DispatchAIOrder` | `0x00520b30` | Branch chain (`2, 3, 4` + default) | `3` + default | `EvaluatePe32DispatchAiOrder` (`pe32_creature_status_fsm.cpp`) | Accounted in `CB.pe32-creature-death-and-order-dispatch-250b` |

---

## 1. `0x0050db60` (`Creature::SetAction` — Jump Table `0x0050e36c`, Cases `1..25`)

- **Entry guard (`0x0050db66..0x0050db73`):** If `+0x618` (`motion`) is nonzero and `action != 2`, returns immediately.
- **Previous-move latch (`0x0050db79..0x0050dbaa`):** Previous action `2` latches `+0x16c = 1` and copies `+0xb63` into `+0x170`; previous action `15` leaves `+0x16c` untouched; any other previous action clears `+0x16c = 0`.
- **Action write & route counters (`0x0050dbaa..0x0050dbc5`):** Writes `+0x5fc = action`; when `action != 2`, clears `+0xb77/+0xb7b/+0xb7f`.
- **Bounds check (`0x0050dbcb..0x0050dbd5`):** `dec eax; cmp eax, 0x18; ja 0x50e34c; jmp [4*eax + 0x50e36c]`.
- **All 25 arms:**
  - `1` (`0x50dbdc`): ground (`+0x108 == 0`) draws SIM PRNG `0x006e1ac8`, `(r & 0x7fffffff) % 6`, plays `0x40 + 8*roll`; airborne (`+0x108 != 0`) plays `0xf8` if `species->+0x3c != 0` else `0x120`; regular overlay (`+0x244/+0x240`) when `+0x7cd == 1`.
  - `2` (`0x50dcd1`): regular overlay only when `+0x7cd == 1`.
  - `3` (`0x50de44`): corpse animation `0x128 + 8*(+0xf4)`; no overlay.
  - `4, 5, 7, 11, 12` (`0x50e34c`): default no-op (binds NULL callback via `0x50da50`).
  - `6` (`0x50df62`): `0x70` + regular overlay.
  - `8, 9` (`0x50dd28`): `0x100`, sets `+0x164 = 1` (`readiness`), + regular overlay.
  - `10` (`0x50dda7`): resolves primary target `+0x64c`, calls `0x50e400(target)`, sets `+0x664 = 1`, increments `target->+0x668` (clamping `<= 0` to `1`), + **melee overlay** (`+0x234/+0x230`).
  - `13` (`0x50de71`): `0x10` + regular overlay.
  - `14` (`0x50dee8`): `0x90` + regular overlay.
  - `15` (`0x50dfd9`): `0x120` + regular overlay.
  - `16` (`0x50e053`): `0x108` + regular overlay.
  - `17` (`0x50e0cd`): `0x100` + regular overlay.
  - `18` (`0x50e147`): `0x50e400(nullptr)` + regular overlay.
  - `19` (`0x50e1a7`): `0xe8` + regular overlay.
  - `20` (`0x50e222`): resolves alternate target `+0x6a8`, calls `0x50e400(target)`, sets `+0x664 = 1`, increments `target->+0x668` (clamping `<= 0` to `1`), + **melee overlay** (`+0x234/+0x230`).
  - `21` (`0x50e2bf`): `0x38` + `0x513f50` (`repairOverlay`) when `+0x7cd == 1`.
  - `22` (`0x50e2e9`): `0xe8` with **loop = 1**; no overlay.
  - `23` (`0x50e319`): `0x50e3d0(0x120, 0)` + `0x513f50` when `+0x7cd == 1`.
  - `24` (`0x50e30e`): calls `0x510480()`; if zero, falls through to `0x50e3d0(0x120, 0)`; then `0x513f50` when `+0x7cd == 1`.
  - `25` (`0x50e330`): `0x50e3d0(0x100, 0)` + `0x513f50` when `+0x7cd == 1`.
- **Tail (`0x0050e34c..0x0050e368`):** Always calls `0x50da50(action)` and stores `(+0x600, +0x604)`.

---

## 2. `0x0050e7a0` (Primary Melee) & `0x005170e0` (Alternate Melee) — Event `4` Species Sound Switches

Both callbacks guard `event == 4` with `+0x855 == 0`, then subtract `3` from `species (+0xa8)` and range-check `<= 0x12` (species `3..21`):

| Species (`+0xa8`) | Index (`species - 3`) | `0x0050e7a0` (`0x0050eb24` / `0x0050eb40`) | `0x005170e0` (`0x00517428` / `0x00517440`) |
| ---: | ---: | --- | --- |
| `3` | `0` | slot `0` (`0x50e954`) -> sound `0x1a3` | slot `0` (`0x517284`) -> sound `0x1a3` |
| `5` | `2` | slot `1` (`0x50e9e5`) -> sound `0x117` | slot `1` (`0x517315`) -> sound `0x117` |
| `8` | `5` | slot `2` (`0x50ea0a`) -> sound `0x01` | **slot `5` (`0x517420`) -> no-op (omitted)** |
| `14` | `11` | slot `3` (`0x50e979`) -> sound `0x7d` | slot `2` (`0x5172a9`) -> sound `0x7d` |
| `19` | `16` | slot `4` (`0x50e9c0`) -> sound `0xfc` | slot `3` (`0x5172f0`) -> sound `0xfc` |
| `21` | `18` | slot `5` (`0x50e99b`) -> sound `0xc6` | slot `4` (`0x5172cb`) -> sound `0xc6` |
| All other `3..21` & `<3`/`>21` | — | slot `6` (`0x50eb1d`) -> no-op | slot `5` (`0x517420`) -> no-op |

Matches `attackEffect(type, alternate)` in `reconstruction/creature-ai/action_callbacks.cpp` and `ResolvePe32MeleeEvent4SoundId` in `game/simulation/pe32_creature_status_fsm.cpp`.

---

## 3. `0x0050f090` (`Creature::TickIdleAction`) — Event `3` Action Cue Switch (`0x0050f32c` / `0x0050f344`)

On `event == 3`, subtracts `1` from `action (+0x5fc)` and range-checks `<= 0x12` (actions `1..19`):
- `action == 1` (slot `0`, `0x50f28b`): `0x5705e0(this, animSeq)` (`ActionCue::idle`).
- `action == 6` (slot `1`, `0x50f29d`): `0x570a90(this)` (`ActionCue::interaction`).
- `action == 16` (slot `2`, `0x50f2ac`): `0x571310(0x36, pos)`.
- `action == 17` (slot `3`, `0x50f2cd`): `0x571310(0xc0, pos)`.
- `action == 19` (slot `4`, `0x50f2f1`): `0x570bd0(this)` (`ActionCue::remove`).
- All other 14 in-range actions (`2..5, 7..15, 18`) and `> 19` (including `22, 25`): slot `5` (`0x50f325`) no-op.
- `event == 6` (`0x50f300..0x50f324`): unconditionally plays sound `0x203` via `0x571310`.

Matches `tickIdleAction` in `reconstruction/creature-ai/action_callbacks.cpp` and `ResolvePe32IdleEvent3Cue` in `game/simulation/pe32_creature_status_fsm.cpp`.

---

## 4. `0x0051c510` (`Creature::TickAutonomousSubstate`) — Jump Table `0x0051c5d4` (`creature-autonomous-substates`)

Bounds check: `mov eax, [esi+0x684]; dec eax; cmp eax, 8; ja 0x51c5d2; jmp [4*eax + 0x51c5d4]`.
All **9** substates and the default no-op match `autonomousBehavior` in `reconstruction/combat/autonomy.cpp` (`AI.autonomous-behaviors`, verified across 30,720 paired fixtures in `NS26.autonomy-original/native`):
- `1` (`0x51c52a` -> `0x51c600`): home-radius attack (`attackAtHome(..., false)`).
- `2` (`0x51c533` -> `0x51c800`): local combat retreat.
- `3` (`0x51c53c` -> `0x51ccc0`): Troll corpse action (`corpseBehavior(..., true)`).
- `4` (`0x51c545` -> `0x51ce50`): Redcap corpse action (`corpseBehavior(..., false)`).
- `5` (`0x51c54e` -> `0x51cf90`): ally assist attack (`attackAtHome(..., true)`).
- `6` (`0x51c557` -> `0x51d200`): local hazard escape (`escapeLocal`).
- `7` (`0x51c560` inline): compares `(x, y, z)` against home `(+0xbc3, +0xbc7, +0xbcb)`; if equal calls `0x50ab30` (`reset`); else if `+0xb8b == 0` calls `0x50db60(15)` and sets `+0x688 = 1` when zero; else calls `0x510e80` (`beginMotion`).
- `8` (`0x51c5c2` -> `0x51def0`): interaction destination pursuit.
- `9` (`0x51c5cb` -> `0x51dfc0`): world-object destination pursuit.
- `default` (`< 1 || > 9`, `0x51c5d2`): immediate return no-op.

This closes `creature-autonomous-substates` to `complete: true` in `research/runtime/coverage/register.json`.

---

## 5. `0x00520b30` (`Creature::DispatchAIOrder`, 308 B, `0x00520b30..0x00520c63`)

`__thiscall void Creature::DispatchAIOrder(int orderKind, int x, int y, int z, Creature* target)` (`retl $0x14`):
- **`orderKind == 2` (`0x520c26..0x520c5a`):** Wraps `(x, y, z)` via `0x40e2c0` / `0x40e8d0` / `0x40eec0` and calls `0x50fd50(this, wrapX, wrapY, wrapZ, 0, 0, 0)`.
- **`orderKind == 3` (`0x520b84..0x520c25`):**
  1. Rejects if `target->health (+0xe4) == 0` (`0x520b88`).
  2. Rejects if `this->pendingState (+0x5f0) == 8` (`0x520b96`).
  3. Calls `0x520790(this, &cur)` (`GetCurrentOrder`); rejects if `cur.kind == 3 && cur.target == target` (`0x520bbc..0x520bc7`).
  4. If `[0x006e1f0c] > 1` (multiplayer), encodes lockstep packet `{0, ?, opcode=7, size=0x0e, actor=(uint8_t)this->slot, target=(uint8_t)target->slot}` and sends via `0x537bd0(0x006a2898, &pkt)`; else calls `0x50ad10(this, target)`.
- **`orderKind == 4` (`0x520b50..0x520b83`):** Wraps `(x, y)` via `0x40e2c0` / `0x40e8d0`, passes raw `z` verbatim, and calls `0x50cc10(this, wrapX, wrapY, rawZ)`.
- **Any other `orderKind` (`0x520b4a -> 0x520c5a`):** No-op return.

Implemented directly in `EvaluatePe32DispatchAiOrder` (`game/simulation/pe32_creature_status_fsm.{hpp,cpp}`) and tested in `tests/pe32-creature-status-fsm-test.cpp`.
