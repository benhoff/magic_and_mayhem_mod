# Static PE32 Audit: Regional Maintenance, `kind8-vtable-*` (`.rdata` Bounds), and Minimap Dispatch Tables (`nocd-40209ca7`)

Static PE32 verification closing **21** previously incomplete dispatch tables in
`research/runtime/coverage/register.json` against No-CD `Chaos.exe` (SHA-256
`40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`), pinned by
`tools/verify-pe32-maint-kind8-minimap-tables.py` and
`tests/test-pe32-maint-kind8-minimap-tables.py`.

> **Scope note:** Static PE32 table/guard verification and register closeout
> only. Existing behavior comparison/integration statuses are unchanged; no
> `live_equivalence` or `live_replacement` claims are promoted here.

---

## 1. Three `AI.regional-maintenance-*` Category Switches (`0x005416d0`)

All three category jump tables inside `0x005416d0` have exact unsigned `> 4`
out-of-range guards, and Category 3 (underwater) was statically proved
unreachable in Slice 1C (`0x005416d0` has 8 direct `E8` callers in `0x00540820`
passing only `{0, 1, 2, 4}`, 0 pointer refs, and 0/28 retail `creature.cfg`
species have `SwimmingAbility == 2`; see `pe32-slice1c-ai-vtables-40b420-cat3.md`):

| Dispatch Table | Jump Table VA | Switch Guard | Out-of-Domain Target (`> 4`) |
| --- | --- | --- | --- |
| `AI.regional-maintenance-cache-categories` | `0x005421e4` | `0x00541758: cmp ecx, 4; ja 0x541910` | `0x00541910` (skip cache short-circuit) |
| `AI.regional-maintenance-allowance-categories` | `0x005421f8` | `0x005419b6: cmp eax, 4; ja 0x541a86` | `0x00541a86` (retain default `125` allowance) |
| `AI.regional-maintenance-success-categories` | `0x0054220c` | `0x005420d6: cmp eax, 4; ja 0x5421b4` | `0x005421b4` (skip descriptor update & exit) |

---

## 2. Sixteen `kind8-vtable-*` Vtables in `.rdata` (`0x005c73a8..0x005c7547`)

Contiguous `.rdata` layout audit proves exact slot counts across all **16**
particle/emitter vtables (**103** total slots, with only float `31.0f`
`0x41f80000` at `0x005c7490` separating `0x5c7470` and `0x5c7494`, and
`0xffffffff` sentinel at `0x005c7548`):

- **11 strictly 6-slot vtables (`0..5`, zero extra slots):**
  `5c73a8`, `5c73c0`, `5c73d8`, `5c73f0`, `5c7408`, `5c7420`, `5c7438`,
  `5c74cc`, `5c74e4`, `5c74fc`, `5c7514` (each immediately bounded in `.rdata`
  by the next vtable).
- **3 strictly 7-slot vtables (`0..6`):**
  - `kind8-vtable-5c7494`: slot `6` = `0x0054ab40` (forwards `(a, b, c)` to `0x547890(this+0x1c)`, linked in `RS.actor-emitter-family-composition`).
  - `kind8-vtable-5c74b0`: slot `6` = `0x0054ab80` (linked in `RS.actor-emitter-family-composition`).
  - `kind8-vtable-5c752c`: slot `6` = `0x0054ab80` (linked in `RS.actor-emitter-family-composition`; bounded by `0xffffffff` at `0x5c7548`).
- **2 strictly 8-slot vtables (`0..7`):**
  - `kind8-vtable-5c7450`: slot `6` = `0x0054ac90` (45 B 6-dword setter `this+0x24..0x38`), slot `7` = `0x005472b0` (`return this->+0x44->+0x798`, linked in `RS.actor-emitter-family-composition`).
  - `kind8-vtable-5c7470`: slot `6` = `0x0054ac50` (identical 45 B 6-dword setter `this+0x24..0x38`), slot `7` = `0x00547370` (`return this->+0x44->+0x110`, linked in `RS.actor-emitter-family-composition`; bounded by float `31.0f` at `0x5c7490`).

---

## 3. Two Minimap Dispatch Tables (`0x00554810`/`0x00554820` & `0x00555e08`)

- **`minimap-terrain-orientations`** (`0x00554810` fog + companion `0x00554820`
  non-fog inside `0x00553a40`):
  - Fog guard `0x00553a90: cmp eax, 3; ja 0x5547f3; jmp [4*eax + 0x554810]`.
  - Non-fog guard `0x00554240: cmp eax, 3; ja 0x5547f3; jmp [4*eax + 0x554820]`.
  - Both out-of-range (`> 3`) branches jump directly to the unlock/epilogue at
    `0x005547f3` (zero destination pixels modified), matching `renderer/minimap`
    (`RS.minimap-terrain-raster`, `comparison: recorded`), which atomically
    refuses out-of-range orientations before writing destination pixels.
- **`minimap-camera-outline-call-sites`** (`0x00555e08` inside `0x00555bd0`):
  - Exact guard `0x00555c42: cmp eax, 3; ja 0x555c67; jmp [4*eax + 0x555e08]`.
  - Four slots dispatch `0 -> 0x555c4e (call 0x5527a0)`, `1 -> 0x555c57 (call 0x552f20)`,
    `2 -> 0x555c4e (call 0x5527a0)`, `3 -> 0x555c60 (call 0x552b50)`.
  - Out-of-range (`> 3`) skips the outline draw and proceeds directly to
    `0x00555c67 (call 0x553850)` (`INPUT.camera-minimap-orientation-update`).
