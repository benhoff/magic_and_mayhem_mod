# Static PE32 Recovery: Pathfinding Scheduler, Continuation State (`0x006df184`) & Corridor Obstacles (`Chaos.exe`)

- **Binary under inspection:** `working/game-nocd/Chaos.exe` (SHA-256 `40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`)
- **Verification tool:** `tools/verify-pe32-pathfinding-scheduler.py` (`17` `.text` byte anchors)
- **Automated tests:** `tests/test-pe32-pathfinding-scheduler.py`
- **Existing native comparison references:** `game/pathfinding/`, `research/formats/native-command-continuation.md`, `research/runtime/world-tick-loop.md`
- **Scope & evidence status:** **Static PE32 disassembly and binary-anchored formula verification only.** This document does **not** claim fresh live Wine/Win32 runtime observation (`live_equivalence`) or `live_replacement`.

---

## 1. Creature Route Budget & Periodic Stagger Scheduler (`0x0052a780..0x0052a9ee`)

Called once per advancing 20 Hz world tick from `World::Update` (`0x0046b79f`) with `this = g_creaturePool (0x006def58)`.

### 1.1 Exact `CreaturePool` (`0x006def58`) Scheduler & Continuation Layout

| Offset | Absolute VA | Field | Semantics |
| --- | --- | --- | --- |
| `+0x000` | `0x006def58` | `creatures` | Creature array base pointer (`stride = 0xe4b = 3,659` bytes) |
| `+0x004` | `0x006def5c` | `capacity` | Allocated creature pool capacity |
| `+0x228` | `0x006df180` | `activeLimit` | Upper slot bound scanned per tick |
| `+0x22c` | **`0x006df184`** | `routeContActive` | **`0` = idle, `1` = suspended route search continuation active** |
| `+0x230` | **`0x006df188`** | `routeTickBudget` | **Per-tick route search budget (`0x35 = 53` steps/tick, or `0` if `[0x006e1f44] != 0`)** |
| `+0x234` | **`0x006df18c`** | `routeReqBudget` | Per-request search step cap (`0xd2 = 210` long/regional, `0x46 = 70` short local) |
| `+0x238..+0x244` | **`0x006df190..0x006df19c`** | `contDst{X,Y,Z,Mode}` | Saved continuation target tile `(x, y, z)` and search mode |
| `+0x248` | **`0x006df1a0`** | `routeContDeferred` | Deferred continuation flag checked by `0x0051a600` (`0x0051a610`) |
| `+0x24c..+0x254` | **`0x006df1a4..0x006df1ac`** | `contSrc{X,Y,Z}` | Saved continuation actor origin `(x, y, z)` |
| `+0x258` | `0x006df1b0` | `roundRobinCursor` | Current creature slot cursor `[0, activeLimit)` for budgeted route pass |
| `+0x25c` | `0x006df1b4` | `phase20` | Modulo-`20` (`0x14`) stagger phase (`1 Hz` at 20 Hz) |
| `+0x264` | `0x006df1bc` | `phase90` | Modulo-`90` (`0x5a`) stagger phase (`0.222 Hz` / 4.5 s at 20 Hz) |

### 1.2 Pass 1 — Budgeted Round-Robin Route Execution (`0x0052a78f..0x0052a822`)

1. **Per-tick budget initialization (`0x0052a78f..0x0052a7a9`):**
   - Sets `routeTickBudget ([0x006df188]) = 53` (`0x35`).
   - If debug disable global `g_routeBudgetDisable (0x006e1f44) != 0`, forces `routeTickBudget = 0` (skipping Pass 1).
2. **Loop guard (`0x0052a7a9..0x0052a7b3`):** runs while `wrapped == 0 && routeTickBudget > 0`.
3. **Slot dispatch (`0x0052a7b5..0x0052a7f8`):**
   - Resolves creature `slot = roundRobinCursor`, requiring `[creature+0x4] != 0` (allocated) and `[creature+0xe4] != 0` (active/alive).
   - Calls `Creature::UpdateRouteAndBehavior (0x00519ae0)` → returns `eax`:
     - If `eax == 0` and `routeContActive (0x006df184) != 0`, clears `routeContActive = 0`.
     - If `routeContActive != 0` after the call (creature suspended mid-search with budget exhausted), **breaks immediately without advancing `roundRobinCursor`** so the exact same creature resumes first on the next tick.
4. **Cursor advance & single-pass wrap (`0x0052a7fa..0x0052a820`):**
   - Increments `roundRobinCursor`. If `roundRobinCursor >= activeLimit`, resets `roundRobinCursor = 0` and sets `wrapped = 1` (`esi = 1`), guaranteeing at most one full pool pass per tick even if budget remains.
   - Also exits early if `eax != 0`.

### 1.3 Pass 2 — Periodic Modulo-20 and Modulo-90 Maintenance (`0x0052a822..0x0052a9ed`)

Scans all active creatures `ebp = 0 .. activeLimit - 1`:
- **Modulo-20 (`0x14`, 1 Hz) when `ebp % 20 == phase20` (`0x0052a849..0x0052a947`):**
  - Calls `0x00522ad0`, `0x00518420`, `0x005244f0`.
  - If `0x005e1410 != 0` and `creature.species (+0xa8) != 0x16` (`22`), queries `RegionManager::FindRegion (0x0053d7d0)` on `0x006eaf08` and stores the region index in `[creature + 0xde7]`.
- **Modulo-90 (`0x5a`, 4.5 s) when `g_isMultiplayer (0x0068991c) == 0 && ebp % 90 == phase90` (`0x0052a947..0x0052a99d`):**
  - Calls `0x00523470` for eligible non-player/idle creatures.
- **Phase counter advance (`0x0052a9b2..0x0052a9e6`):**
  - `phase20 = (phase20 + 1) % 20`
  - `phase90 = (phase90 + 1) % 90`

---

## 2. Multi-Tick Continuation State Machine (`0x006df184`, `0x005128a0`, `0x0051a600`)

1. **Continuation guard (`0x0051a600..0x0051a621`):**
   - If `routeContActive (0x006df184) == 1` and `routeContDeferred (0x006df1a0) == 0`, returns `0` immediately so competing obstacle/displacement probes do not clobber the active suspended search.
2. **7-field continuation key match (`0x005130d4..0x00513134`):**
   - Resumes an existing search if and only if `routeContActive != 0` AND all 7 fields match: `(dstX, dstY, dstZ, searchMode)` against `0x006df190..0x006df19c` AND actor `(srcX, srcY, srcZ)` against `0x006df1a4..0x006df1ac`.
3. **Fresh request budget initialization (`0x00513134..0x00513162`):**
   - Marks `0x006c4ddc = 1` (fresh search reset).
   - Sets `routeReqBudget (0x006df18c) = 210` (`0xd2`).
   - If `searchMode == 0` AND `allowRegional == 0`, tightens `routeReqBudget = 70` (`0x46`).
4. **Slice step allocation & dual deduction (`0x00513162..0x00513248`):**
   - Allocates `slice = min(routeTickBudget, routeReqBudget)` and invokes A* search `0x0054b800` on `0x006c4bd0`, returning unused steps `rem` in `[esp+0x1c]`.
   - Computes `used = slice - rem` and deducts `used` from **both** `routeReqBudget` and `routeTickBudget`.
   - **Suspend vs finish decision (`0x005131d8..0x00513248`, `0x00513310`):**
     - If **`routeTickBudget <= 0 && routeReqBudget > 0`**: sets `routeContActive (0x006df184) = 1`, stores the 7 continuation key fields (`0x006df190..0x006df19c`, `0x006df1a4..0x006df1ac`), and returns **`2` (`CONTINUE`)**.
     - Otherwise (route found or `routeReqBudget <= 0`): copies result into `[creature + 0x96b]`, clears **`routeContActive (0x006df184) = 0`** (`0x00513310`), and returns `1` (path valid) or `0` (empty/failed).

---

## 3. 1-Step vs 10-Step Corridor Obstacle Scheduler (`0x0046b79a..0x0046b7dc`, `0x005404a0`)

### 3.1 `World::Update` (`0x0046afc0`) Dispatch Split (`0x0046b79a..0x0046b7dc`)

| World State (`[world + 0xfd5a]`) | Gate Flag | `0x005404a0` Calls / Tick | Purpose |
| --- | --- | ---: | --- |
| `0` (Simulation running) | `g_regionalEnabled (0x006e1f3c) != 0` | **`1`** | Steady-state incremental regional corridor repair (follows `0x0052a780` + `0x0052a9f0`) |
| `0` (Simulation running) | `g_regionalEnabled (0x006e1f3c) == 0` | **`0`** | Regional corridor maintenance disabled |
| `!= 0` (Simulation paused) | `BYTE PTR [0x006c485b] != 0` | **`10`** (`mov edi, 0xa`) | 10x background corridor/obstacle repair catch-up while paused |
| `!= 0` (Simulation paused) | `BYTE PTR [0x006c485b] == 0` | **`0`** | Paused with catch-up flag clear |

### 3.2 `RegionManager::UpdateCorridorStep` (`0x005404a0..0x00540814`, `this = 0x006eaf08`)

1. **Pause early-out (`0x005404a3..0x005404b6`):** returns immediately if `g_regionalPaused (0x006e1f48) != 0`.
2. **Priority ring buffer dequeue (`0x005404bc..0x00540550`):**
   - Active region index lives at `[this + 0x69d5]` (`-1` = idle).
   - When idle, reads `[this + 0x1b1 + head * 12]` where `head = [this + 0x69cd]`.
   - Entry mode (`+0x1b5`): `1` sets incremental flag `[this + 0x6a05] = 1`; `2` sets full flag `[this + 0x6a09] = 1`.
   - Clears popped slot to `-1`, increments `head` wrapping at **`0x541 = 1,345`** slots (`0x0054052d`), and zeroes neighbor cursor `[this + 0x69d9]` and sub-stage `[this + 0x69dd]`, `[this + 0x69e1]`.
3. **Per-call obstacle probe budget (`0x0054055e..0x0054057b`):**
   - Initializes stack budget **`[esp + 0x1c] = 10`** (`0x0a`).
   - Indexes region records with stride **`0x294 = 660` bytes** (`((idx << 5) + idx) * 5 * 4`).
4. **Torus-wrapped octagonal distance & 8-tile cutoff (`0x005405a6..0x00540617`):**
   - Computes wrapped deltas `dx = min(|x1 - x2|, mapW - |x1 - x2|)` and `dy = min(|y1 - y2|, mapH - |y1 - y2|)` using `mapW = [0x006c5494]` and `mapH = [0x006c5498]`.
   - Octagonal distance:
     $$\text{dist} = \left\lfloor \frac{2 \cdot \max(dx, dy) + \min(dx, dy)}{2} \right\rfloor$$
   - Skips any candidate region pair with **`dist > 8`** (`cmp eax, 8; jg 0x5407db`).
5. **Mixed-passability 5-tile corridor obstacle filter (`0x00540634..0x005407b0`):**
   - Probes passability (`0x004f4900` on `g_map = 0x006c5490`) for both endpoints `A` and `B`.
   - If `passable(A) != passable(B)` (one side obstructed/elevated) AND **`dist > 5`** (`cmp DWORD PTR [esp+0x10], 5; jg`), suppresses the corridor link!
6. **Neighbor slot scan & yield (`0x005407b6..0x0054080c`, `0x00540820`):**
   - Calls `0x00540820`, scanning up to **`18`** (`0x12`, stride `0x1c = 28` bytes) neighbor slots per region and consuming the `10`-probe budget via `0x005416d0`.
   - If `0x00540820` returns `0` (budget exhausted mid-region), `0x005404a0` yields immediately preserving `[this + 0x69d9]` for the next step.
   - When `[this + 0x69d9] >= regionCount ([this + 0x8])`, clears `[this + 0x69d5] = -1`.
