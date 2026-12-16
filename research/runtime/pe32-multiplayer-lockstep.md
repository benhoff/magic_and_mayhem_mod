# Static PE32 Recovery: DirectPlay Multiplayer Lobby & 20 Hz Lockstep Protocol (`Chaos.exe`)

- **Binary under inspection:** `working/game-nocd/Chaos.exe` (SHA-256 `40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`)
- **Config source:** `working/game-nocd/CFG/Encrypted/chaos.cfg` (`[NETWORK]`, `[BATTLE_LOG]`)
- **Verification tool:** `tools/verify-pe32-multiplayer-lockstep.py`
- **Automated tests:** `tests/test-pe32-multiplayer-lockstep.py`
- **Scope & evidence status:** **Static PE32 disassembly and binary-anchored config/switch-table verification only.** This document does **not** claim live DirectPlay/network runtime observation (`live_equivalence`) or `live_replacement`.

## 1. `[NETWORK]` & `[BATTLE_LOG]` Configuration Contract (`chaos.cfg`, `0x004e70da..0x004e7360`)

| Key | Global VA | Installed `chaos.cfg` Value | Clamp / Semantics |
| --- | --- | --- | --- |
| `messageDelayFrames_LAN` | `0x005eab08` | `3` (`150 ms` @ 20 Hz) | Clamped to **`[0, 10]`** (`cmp $0xa`) |
| `messageDelayFrames_NET` | `0x005eab0c` | `6` (`300 ms` @ 20 Hz) | Clamped to **`[0, 10]`** (`cmp $0xa`) |
| `messageDelayFrames_SERIAL` | `0x005eab10` | `6` (`300 ms` @ 20 Hz) | Clamped to **`[0, 10]`** (`cmp $0xa`) |
| `messageResendDelay` | — | `500` (`500 ms`) | Elapsed timeout before issuing a frame resend request |
| `validationMessages` | — | `TRUE` | Enables per-frame PRNG sync validation packets (opcode `3`) |
| `NumRandomSpells` | — | `10` | Random spell count in multiplayer battle setup |
| `NetworkLogging` / `NetRandomLog` / `NetEffectsLog` | — | `FALSE` / `FALSE` / `FALSE` | Diagnostic network & PRNG logging switches |
| `logBufferSize` / `logFileName` | — | `0` / `"save/event.log"` | Battle event playback log (read by `ProcessFrame` at `0x005383c0`) |

---

## 2. DirectPlay Transport Selection (`0x00535a4f..0x00535ca0`)

`0x00535a4f` switches on transport mode `this->0x130` (`1..4`, `dec %eax; cmp $3`) via 4-entry jump table `0x00535ca0`:
- `1` → `0x00535a62` (TCP/IP / Internet SP)
- `2` → `0x00535ac4` (IPX / LAN SP)
- `3` → `0x00535b6a` (Serial SP)
- `4` → `0x00535ac4` (Modem SP, shared setup path with `2`)

---

## 3. Unified 28-Opcode Wire Protocol (`0..27`)

`Chaos.exe` uses a single shared message-opcode namespace (`0..27`) partitioned cleanly across **Host Receive**, **Client Receive**, and **Lockstep Battle-Event Execution**:

### 3.1 Host Receive Dispatcher (`0x005371e0..0x005376c8`, opcodes `0..22`)
Byte-index table `0x005376c8` (23 entries) → 7-entry jump table `0x005376ac`:

| Opcode(s) | Handler VA | Role |
| --- | --- | --- |
| `0` | `0x00537509` | Client setup / session join handshake |
| `1` | `0x005371f9` | **Client lockstep frame packet:** Collected per client slot (`0x9c(%ebp,%ebx,4)`), merged into authoritative host frame broadcast |
| `19` | `0x0053751d` | Client resend-frame request |
| `20` | `0x00537542` | Lobby / ready control |
| `21` | `0x00537595` | Chat / host broadcast control |
| `22` | `0x00537568` | Disconnect / session teardown |
| `2..18` | `0x00537662` | Ignored / default no-op on host direct receive |

### 3.2 Client Receive Dispatcher (`0x00538848..0x00538fb4`, opcodes `0..24`)
Byte-index table `0x00538fb4` (25 entries) → 10-entry jump table `0x00538f8c`:

| Opcode(s) | Handler VA | Role |
| --- | --- | --- |
| `0` | `0x00538ad4` | Host setup / battle init message |
| `1` | `0x00538884` | **Authoritative host lockstep frame packet:** Enqueued for target execution frame `N` |
| `2` | `0x00538865` | Session start / ready sync |
| `16, 17, 18` | `0x00538b77`, `0x00538b9a`, `0x00538bc4` | Lobby state, chat (`"[%s]: %s"`), and resend handling |
| `23, 24` | `0x00538c0d`, `0x00538c32` | Host session control / disconnect |
| `3..15, 19..22` | `0x00538f41` | Ignored on client direct receive (opcodes `3..14` arrive embedded inside frame packet `1`) |

### 3.3 Lockstep Battle-Event Command Executor (`0x005390e8..0x0053962c`, opcodes `3..27`)
Byte-index table `0x0053962c` (25 entries for `opcode - 3`) → 16-entry jump table `0x005395ec`:

| Opcode | Handler VA | Role |
| ---: | --- | --- |
| `3` | `0x00539103` | **PRNG Lockstep Validation (`validationMessages`):** Looks up local frame PRNG entry (`stride 0x14`), compares remote PRNG word `0xc(%esi)` vs local `0xc(%eax)`. On mismatch: calls `0x0049e1b0`, dumps creature pool to **`CreatureDump.txt`** (`0x0052c8c0`), displays **`"message validation: random numbers out of synch"`** (`0x005eb00c`), and posts quit (`0x005c5208`)! |
| `4` | `0x0053919a` | Spell cast / command enqueue (`0x00534000` + `0x0057b710`) |
| `5..14` | `0x005391c8..0x0053953a` | 10 deterministic in-battle orders (move, attack, creature/wizard commands, items, stance/retreat) |
| `15..24` | `0x005392f3` | Reserved gap (session/lobby/chat opcodes handled outside battle-event payload) |
| `25` | `0x005395b8` | `g_world->0x4726c0(arg)` (player drop / surrender / battle command) |
| `26` | `0x005395cb` | `g_world->0x46ee90()` (lockstep pause / control) |
| `27` | `0x005395da` | `g_world->0x46eec0()` (lockstep resume / control) |

---

## 4. Lockstep Turn Buffer & Playback Desync Detection (`0x005383c0..0x00538488`)

Called as **Phase 1 of `World::Update`** (`0x0046b444` on `NetClient 0x006a2898`):
- In battle-log playback mode (`g_scenarioMode 0x0068991c == 0` and log reader active), reads the next 20-byte event header (`0x14` bytes via `0x0049ecf0`) and compares its recorded frame number (`ecx`) against current `world->0xfd62` (`eax`):
  - If `recorded_frame < current_frame`: logs **`"Battle event playback out of synch"`** (`0x005eaf9c` via `0x0049e680`) and posts quit (`0x005c5208`)!
  - If `recorded_frame == current_frame`: reads up to `0x400` (`1,024`) bytes of frame payload (`0x0049eb40`) and executes all embedded opcodes (`3..27`).
- In live multiplayer mode (`g_scenarioMode != 0`), `World::Update` stalls and returns early (`0x0046bca3`) until the authoritative host frame for `world->0xfd62` has arrived (after `messageDelayFrames` lookahead latency, with resend requests triggered every `messageResendDelay = 500 ms`).
