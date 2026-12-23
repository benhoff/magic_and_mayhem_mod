# Static PE32 Audit: Remaining AI & Movement Dispatch Tables (`nocd-40209ca7`)

Static disassembly and register-closeout verification for all **14** previously
incomplete AI and movement dispatch tables in No-CD `Chaos.exe` (SHA-256
`40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`), verified by
`tools/verify-pe32-ai-dispatch-tables.py` and `tests/test-pe32-ai-dispatch-tables.py`.

> **Scope note:** This audit verifies exact PE32 switch/table structure against
> already-implemented portable native C++17 projections and updates the
> historical `register.json` dispatch-table records to `complete: true`. It
> does not alter existing behavior comparison/integration statuses or claim
> live paired `Chaos.exe` equivalence (`live_equivalence`) or `live_replacement`.

---

## 1. `AI.regional-startup-boundary-adjustment` (`0x00540130` in `0x0053fbc0`)

Disassembly at `0x0053fd40..0x0053fe0c`:
- `cmp eax, 3; ja 0x53fe0c; jmp dword ptr [4*eax + 0x540130]`
- Four valid section-rotation orientations (`0x00540130[0..3]`):
  - `0` (`0x0053fd57`): `baseX = wrapX(p.x)`, `baseY = wrapY(p.y)`
  - `1` (`0x0053fd7a`): `baseX = wrapX(p.x - 1)`, `baseY = wrapY(p.y)`
  - `2` (`0x0053fd9b`): `baseX = wrapX(p.x - 1)`, `baseY = wrapY(p.y - 1)`
  - `3` (`0x0053fdcb`): `baseX = wrapX(p.x)`, `baseY = wrapY(p.y - 1)`
- `default-out-of-domain` (`> 3`, `0x0053fe0c`): original falls through without
  initializing `[esp+0x18]`/`[esp+0x1c]` (reusing `0, 0` or the prior node's
  search origin).
- **Native match:** `reconstruction/creature-ai/regional_startup_graph.cpp`
  (`finalizeRegionalGraph` + `relocateRegionalNodes`) implements all four
  orientations identically (177,840/177,840 matched bytes on Greenhenge startup)
  and explicitly rejects `section.rotation > 3` (`std::invalid_argument`) as a
  documented excluded input domain (`AI.regional-graph-finalization`,
  `AI.greenhenge-regional-startup-finalizer`).

---

## 2. `AI.regional-danger-effect-kinds` (`0x0041f948`) & `AI.regional-danger-effect-translation` (`0x0041f95c`)

Disassembly of `0x0041f6a0` at `0x0041f775..0x0041f93d`:
- `lea eax, [esi - 0x41]; cmp eax, 0x1b; ja 0x41f925`
- `mov cl, byte ptr [eax + 0x41f95c]; jmp dword ptr [4*ecx + 0x41f948]`
- 5-entry jump table `0x0041f948[0..4]`:
  - slot `0` (`0x0041f790`, kind `65` / `0x41`): unconditional `row[2] = clamp(v + 10, 0, 255)`
  - slot `1` (`0x0041f7d2`, kind `70` / `0x46`): non-allied `row[4] = clamp(v + 20, 0, 255)`
  - slot `2` (`0x0041f847`, kind `91` / `0x5b`): non-allied `row[5] = clamp(v + 5, 0, 255)`
  - slot `3` (`0x0041f8b9`, kind `92` / `0x5c`): non-allied `row[6] = clamp(v + 20, 0, 255)`
  - slot `4` (`0x0041f925`, all other 24 in-range kinds `66..69, 71..90` and out-of-range `<65`/`>92`): loop-continue no-op
- **Native match:** `reconstruction/creature-ai/regional_danger.cpp` (`effects`)
  matches all 5 jump targets, all 28 translation entries, and the out-of-range
  no-op path (`AI.regional-danger-production`).

---

## 3. `movement-animation-events` (`0x00510e5c` in `0x005104b0`)

Disassembly at `0x005107b0..0x005108f3`:
- `call 0x464ec0; cmp eax, 0; je 0x5108f3; dec eax; cmp eax, 5; ja 0x5108ab; jmp [4*eax + 0x510e5c]`
- Complete event dispatch:
  - `0` (`0x005108f3`): exit event drain loop
  - `1` (`0x005107ce`): if `creature->+0xe0 <= 7`, jumps to `0x5108c2` (rewind + restore motion snapshots + break); else rewinds (`0x464d70`) and continues polling (`0x5108ab`)
  - `2` (`0x005108c2`): rewinds (`0x464d70`), restores residuals/step/cursor, exits loop
  - `3`, `4` (`0x005108ab`): no-op, polls next event
  - `5` (`0x005107e7`): terrain footstep sound (`0x570e80`), polls next event
  - `6` (`0x00510862`): species sound (`type==4 -> 0x203`, `type==12||15 -> 0x20e`, else no-op via `0x571310`), polls next event
  - `default-or-stop` (`> 6`, `0x005108ab`): no-op, polls next event
- **Native match:** `reconstruction/creature-ai/full_motion_action.cpp`
  (`tickMotionAction`, `AI.motion-action`, `comparison: recorded`) implements
  all 7 raw events `0..6` and the default no-op path. The separate standalone
  NS05 `reconstruction/motion/creature_motion.cpp` driver (`MV.event-0`/`MV.event-2`)
  retains its narrower bounded contract refusing non-0/2 events.

---

## 4. `AI.owner-task-factories` (`0x005d8474`, 54 entries)

The factory pointer table at `0x005d8474[0..53]` holds **53** live prototype
pointers (task kinds `5, 6, 8, 9, 11..59`) followed by the NULL terminator at
`0x005d8474[53]`. Every single live entry maps to an implemented portable
`AI.portable-campaign-*` / `AI.owner-*` behavior in `subsystems/AI.json`, and
the NULL sentinel maps to `AI.owner-task-selection` / `AI.pe32-slice1c-ai-audit`.

---

## 5. Nine `AI.wizard-kind*-vtable` Tables (63 Total Slots)

All 9 wizard task vtables (`21, 38, 39, 43, 44, 47, 48, 51, 52`) are 7-slot
tables (`0: Prepare`, `1: Clone`, `2: Next`, `3: Save`, `4: Lifetime`,
`5: Execute`, `6: OnExpire == 0x00419910`). Every slot `0..6` is verified in
`tools/verify-pe32-ai-dispatch-tables.py` and mapped to its portable evaluator
behavior (`AI.portable-campaign-*`) plus slot-5 execution behavior
(`AI.wizard-target-task` or `AI.wizard-projectile-task`).
