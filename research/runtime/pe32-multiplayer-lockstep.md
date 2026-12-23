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

---

## 5. Raw NetClient Command Headers, Opcode-4 Cast Packing & `< 100 B` Lockstep Helpers (Batch 6: 9 Functions, 339 B)

Verified full-body `.text` byte anchors in `tools/verify-pe32-mp-lockstep-lt100b-helpers.py` (`9/9` functions, `339/339 B`), mirrored in `game/simulation/pe32_lockstep.{hpp,cpp}` and tested in `tests/pe32-lockstep-test.cpp` + `tests/test-pe32-mp-lockstep-lt100b-helpers.py`:

### 5.1 Raw 12-Byte (`0x0c`) NetClient Packet Header Contract
Every command enqueued on `g_netClient` (`0x006a2898` via `0x00537bd0`) or sent via `IDirectPlay::Send` begins with a 12-byte little-endian header: `{ dword flags (+0x00), dword opcode (+0x04), dword total_length (+0x08) }`:

| Entry VA | Size | Opcode | Total Length | Behavior |
| --- | ---: | ---: | ---: | --- |
| `0x005396d0` | 21 B | `0x00` | **`0x10` (16 B)** | Initializes `{0, 0x00, 0x10}` session-setup/frame-ACK header (12 B header + 4 B frame/seq dword at `+0x0c`), used by `NetHost::ReceivePacket` (`0x00537100` @ `0x00537348`) and `NetClient::ReceivePacket` (`0x00538780` @ `0x0053896e`). |
| `0x0046ee20` | 57 B | `0x1a` (26) | **`0x0c` (12 B)** | Writes `arg0` (`showPauseDialog`) to `ds:0x5d9e3c` (read by `0x0046ee90`), builds header-only `{0, 0x1a, 0x0c}`, and enqueues on `g_netClient` (`0x00537bd0`). |
| `0x0046ee60` | 46 B | `0x1b` (27) | **`0x0c` (12 B)** | Builds header-only `{0, 0x1b, 0x0c}` and enqueues on `g_netClient` (`0x00537bd0`). |
| `0x00473850` | 21 B | `0x1b` (27) | **`0x0c` (12 B)** | Void initializer `{0, 0x1b, 0x0c}` (called by `0x0046afc0` @ `0x0046afe6` before `0x00537bd0`). |
| `0x00473870` | 23 B | `0x1b` (27) | **`0x0c` (12 B)** | Constructor returning `this` with `{0, 0x1b, 0x0c}` (called by `World` pause/resume toggle at `0x0046cf4b`/`0x0046d15e`). |
| `0x00472960` | 8 B | — | — | Sets `byte [world+0x1031c] = 1` on DirectPlay host migration (`0x00538780` @ `0x00538efe`), arming the 1000 ms host timer in `World::Update` (`0x0046afc0`). |
| `0x0053a160` | 4 B | — | — | Decrements `dword [this+0x1c]` on `0x006903b8` after receiving a peer wizard lobby payload in opcode `0x12` (`0x00538780` @ `0x00538c03`). |

### 5.2 AI Cast-or-MP Dispatcher (`0x0057c6e0`, 75 B) & Opcode-4 Cast Packer (`0x00533fa0`, 84 B)
- **`0x0057c6e0` (75 B, 45 AI callers):** Signed-compares `g_numHumanPlayers` (`ds:0x6e1f0c`) against `1` (`cmp eax, 1; jle`). When `<= 1`, invokes `0x0057b710` directly on the 48-byte `CastDescriptor` (`ecx`). When `> 1`, writes header `{0, 0x04, 0x21}` (33 B total = 12 B header + 21 B payload), packs the descriptor via `0x00533fa0`, and enqueues on `g_netClient` (`0x006a2898`) via `0x00537bd0`.
- **`0x00533fa0` (84 B, exact inverse of `0x00534000`, see `research/formats/packed-cast-command.md`):** Packs a 48-byte `CastDescriptor` (`12 x u32`) into offsets **`+0x0c..+0x20` (21 B payload)** of the 33-byte (`0x21 B`) opcode-4 command:
  - `+0x0c` (1 B) ← `u8(word[0])` (`+0x00`)
  - `+0x0d, +0x0f, +0x11, +0x13, +0x15, +0x17` (2 B LE each) ← `u16(word[1..6])` (`+0x04..+0x18`)
  - `+0x19, +0x1a` (1 B each) ← `u8(word[7..8])` (`+0x1c, +0x20`; unpacked by `0x00534000` with `0xff -> 0xffffffff`)
  - `+0x1b` (1 B) — untouched padding byte (`word[9]` at `+0x24` is caller-owned and neither packed nor unpacked)
  - `+0x1c` (4 B LE) ← `u32(word[10])` (`+0x28`)
  - `+0x20` (1 B) ← `u8(word[11])` (`+0x2c`)
