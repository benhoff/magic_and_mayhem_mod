# Static PE32 Audit: `RI.queue-draw-*` & Shared Screen Tick (`0x005595d0`) Dispatch Tables (`nocd-40209ca7`)

Static PE32 verification closing the final **5** zero-unmapped dispatch tables
in `research/runtime/coverage/register.json` against No-CD `Chaos.exe` (SHA-256
`40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`), pinned by
`tools/verify-pe32-queue-draw-screen-tick-tables.py` and
`tests/test-pe32-queue-draw-screen-tick-tables.py`.

> **Scope note:** Static PE32 switch/guard/call-site/vtable-census verification
> and register closeout only. Existing behavior comparison/integration statuses
> and downstream helper/lifetime boundaries remain unchanged; no
> `live_equivalence` or `live_replacement` promotions are claimed.

---

## 1. Three `RI.queue-draw-*` Switches inside `0x005002a0` (`105` Jump Targets + `3` Default Guards)

All three contiguous 35-entry (`0..34`) jump tables in `.text` (`0x00501184..0x00501327`,
terminated by `0x90909090` NOP padding at `0x00501328`) have exact unsigned
`> 0x22` guards and all 36 logical entries (`0..34` + `other-or-default`) mapped:

| Dispatch Table | Table VA | Switch Guard | Default (`> 34`) Target |
| --- | --- | --- | --- |
| `RI.queue-draw-00501184` | `0x00501184` | `0x005003f3: cmp eax, 0x22; ja 0x50084c` | `0x0050084c` |
| `RI.queue-draw-00501210` | `0x00501210` | `0x00500934: cmp eax, 0x22; ja 0x500d05` | `0x00500d05` |
| `RI.queue-draw-0050129c` | `0x0050129c` | `0x00500d60: cmp eax, 0x22; ja 0x501126` | `0x00501126` |

---

## 2. `screen-tick-external-service-frontier` (`0x005595d0..0x0055981d`, `14` Call Endpoints)

Disassembly of the entire `0x005595d0` shared screen tick body confirms its
complete call surface consists of:
- **8 direct `E8` call targets:** `0x4a4370`, `0x4a4380`, `0x4a45b0`,
  `0x5571e0`, `0x4a5070`, `0x4a39a0`, `0x58ed80`, `0x58bf40`.
- **6 virtual call offsets:** `+0x00` (`0x5596d0`), `+0x04` (`0x55972d`),
  `+0x08` (`0x55961f`), `+0x0c` (`0x559769`), `+0x28` (`0x5597c7`),
  `+0x2c` (`0x559810`).
- **2 Win32 IAT calls** (separately bound in `register.json` `api_bindings`):
  `USER32.dll!MessageBoxA` (`0x5c520c`) and `USER32.dll!PeekMessageA` (`0x5c5264`).

---

## 3. `screen-shared-tick-concrete-targets` (`22` Vtables × `6` Offsets = `132` Concrete Targets)

Exhaustive whole-binary scan of No-CD `Chaos.exe` for the 4-byte address
`0x005595d0` confirms **exactly 22** occurrences in the entire image — all in
`.rdata` at slot `+0x10` of the 22 screen vtables (`0x5c5ebc..0x5c6978`). All
`132` (`22 × 6`) callback slot pointers at offsets `+00/+04/+08/+0c/+28/+2c`
match `register.json` with zero mismatches and zero unlisted screen vtables.
